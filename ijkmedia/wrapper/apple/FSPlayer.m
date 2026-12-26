/*
 * FSPlayer.m
 *
 * Copyright (c) 2013 Bilibili
 * Copyright (c) 2013 Zhang Rui <bbcallen@gmail.com>
 * Copyright (c) 2019 debugly <qianlongxu@gmail.com>
 *
 * This file is part of FSPlayer.
 *
 * FSPlayer is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FSPlayer is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FSPlayer; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#import "FSPlayer.h"
#import "FSMetalView.h"
#import "FSHudCardView.h"
#import "FSMediaPlayback.h"
#import "FSMediaModule.h"
#import "FSNotificationManager.h"
#import "ijkioapplication.h"
#include "string.h"
#if TARGET_OS_IOS || TARGET_OS_TV
#import <AVFoundation/AVFoundation.h>
#endif
#if !TARGET_OS_TV
#import <AVKit/AVKit.h>
#endif

#include "../ijkmedia/ijkplayer/apple/ijkplayer_apple.h"
#include "../ijkmedia/ijkplayer/ijkmeta.h"
#include "../ijkmedia/ijkplayer/ff_ffmsg_queue.h"
#include "ijksdl/apple/ijk_vout_common.h"
#include "../ijkmedia/ijkplayer/ff_ffmsg_queue.h"

static void (^_logHandler)(FSLogLevel level, NSString *tag, NSString *msg);

// It means you didn't call shutdown if you found this object leaked.
@interface FSWeakHolder : NSObject
@property (nonatomic, weak) FSPlayer *player;
@end

@implementation FSWeakHolder
- (void)dealloc {
    av_log(NULL, AV_LOG_DEBUG, "FSWeakHolder dealloc\n");
}
@end

@interface FSPlayer()

@property (nonatomic, copy) NSString *content;

@end


@interface FSPlayerMessage : NSObject

@property (nonatomic, assign) AVMessage *msg;

@end

@implementation FSPlayerMessage
{
@public
    AVMessage m_msg;
}

- (AVMessage *)msg
{
    return &m_msg;
}

@end

@interface FSPlayerMessagePool : NSObject

- (FSPlayerMessagePool *)init;
- (FSPlayerMessage *) obtain;
- (void) recycle:(FSPlayerMessage *)msg;

@end

@implementation FSPlayerMessagePool{
    NSMutableArray *_array;
}

- (FSPlayerMessagePool *)init
{
    self = [super init];
    if (self) {
        _array = [[NSMutableArray alloc] init];
    }
    return self;
}

- (FSPlayerMessage *) obtain
{
    FSPlayerMessage *msg = nil;

    @synchronized(self) {
        NSUInteger count = [_array count];
        if (count > 0) {
            msg = [_array objectAtIndex:count - 1];
            [_array removeLastObject];
        }
    }

    if (!msg)
        msg = [[FSPlayerMessage alloc] init];

    return msg;
}

- (void) recycle:(FSPlayerMessage *)msg
{
    if (!msg)
        return;
    msg_free_res(msg.msg);
    @synchronized(self) {
        if ([_array count] <= 10)
            [_array addObject:msg];
    }
}

@end
#if !TARGET_OS_TV
PIP_API_AVAILABLE
@interface FSPlayer () <AVPictureInPictureControllerDelegate, AVPictureInPictureSampleBufferPlaybackDelegate>
// 画中画激活状态（对外 readonly，见 FSPlayer.h）
@property (nonatomic, readwrite) BOOL isPictureInPictureActive;
@property (nonatomic, assign) BOOL pictureInPictureEnabled;
@property (nonatomic, assign) BOOL pipStartPending;
@property (nonatomic, assign) BOOL pipDestroyOnStop;
@property (nonatomic, strong) AVPictureInPictureController *pipController;
@property (nonatomic, strong) AVPictureInPictureControllerContentSource *pipContentSource;
- (void)syncPictureInPicturePlaybackState PIP_API_AVAILABLE;
- (void)teardownPictureInPicture PIP_API_AVAILABLE;
- (void)pictureInPictureStateDidChange:(BOOL)active error:(nullable NSError *)error PIP_API_AVAILABLE;
@end
#endif

@implementation FSPlayer {
    IjkMediaPlayer *_mediaPlayer;
    UIView<FSVideoOutputProtocol>* _videoRendering;
    FSPlayerMessagePool *_msgPool;

    NSInteger _videoWidth;
    NSInteger _videoHeight;
    NSInteger _sampleAspectRatioNumerator;
    NSInteger _sampleAspectRatioDenominator;
    NSInteger _videoZRotateDegrees;
    BOOL      _seeking;
    NSInteger _bufferingTime;
    NSInteger _bufferingPosition;

    BOOL _keepScreenOnWhilePlaying;
    
    AVAppAsyncStatistic _asyncStat;
    IjkIOAppCacheStatistic _cacheStat;
    FSHudCardView *_hudCardView;
#if TARGET_OS_IOS || TARGET_OS_TV
    FSNotificationManager *_notificationManager;
    BOOL _playingBeforeInterruption;
    BOOL _pauseOnBackgroundAndResumeOnForeground;
    BOOL _enteredBackground;
    BOOL _appPlaybackSuspended;
    BOOL _resumePlaybackOnForeground;
    BOOL _resumePlaybackAfterPrepare;
#endif
    int _enableAccurateSeek;
    BOOL _canUpdateAccurateSeek;
    
    __weak NSTimer *_playbackTimeNotifiTimer;
    NSTimeInterval _playbackTimeNotifiInterval;
    
    __weak FSWeakHolder *_weakHolder;
}

@synthesize view = _view;
@synthesize duration;
@synthesize playableDuration;
@synthesize bufferingProgress = _bufferingProgress;

@synthesize numberOfBytesTransferred = _numberOfBytesTransferred;

@synthesize isPreparedToPlay = _isPreparedToPlay;
@synthesize playbackState = _playbackState;
@synthesize playbackSchedule = _playbackSchedule;
@synthesize loadState = _loadState;

@synthesize naturalSize = _naturalSize;
@synthesize scalingMode = _scalingMode;
@synthesize shouldAutoplay = _shouldAutoplay;

@synthesize monitor = _monitor;
@synthesize shouldShowHudView           = _shouldShowHudView;
@synthesize isSeekBuffering = _isSeekBuffering;
@synthesize isAudioSync = _isAudioSync;
@synthesize isVideoSync = _isVideoSync;
@synthesize subtitlePreference = _subtitlePreference;

static void FSPlayerSafeDestroy(FSPlayer *player, BOOL synchronous) {
    __block IjkMediaPlayer *mediaPlayer = player->_mediaPlayer;
    if (!mediaPlayer) {
        return;
    }
    __block FSHudCardView *hudCardView = player->_hudCardView;
    __block UIView<FSVideoOutputProtocol> *view = player->_view;
    __block NSTimer *playbackTimeNotifiTimer = player->_playbackTimeNotifiTimer;
    __block FSWeakHolder *weakHolder = player->_weakHolder;
    
#if TARGET_OS_IOS || TARGET_OS_TV
    [player unregisterApplicationObservers];
#endif
    
    player->_mediaPlayer = nil;
    player->_videoRendering = nil;
    player->_view = nil;
    player->_hudCardView = nil;
    player->_playbackTimeNotifiTimer = nil;
    player->_weakHolder = nil;
    
    player->_segmentOpenDelegate    = nil;
    player->_tcpOpenDelegate        = nil;
    player->_httpOpenDelegate       = nil;
    player->_liveOpenDelegate       = nil;
    player->_nativeInvokeDelegate   = nil;
    
    void(^UIHandler)(void) = ^{
        [FSMediaModule sharedModule].mediaModuleIdleTimerDisabled = NO;
        /// VideoRendering在父视图移除
        if ([view respondsToSelector:@selector(registerRefreshCurrentPicObserver:)]) {
            [view registerRefreshCurrentPicObserver:nil];
        }
        if ([view respondsToSelector:@selector(destroy)]) {
            [view destroy];
        }
        [view removeFromSuperview];
        view = nil;
        [hudCardView removeFromSuperview];
        hudCardView = nil;
        /// currentPlaybackTime
        [playbackTimeNotifiTimer invalidate];
        playbackTimeNotifiTimer = nil;
    };
    if ([NSThread isMainThread]) {
        UIHandler();
    } else {
        dispatch_async(dispatch_get_main_queue(), UIHandler);
    }
    
    NSLog(@"ijkmp will shutdown sync:%d", synchronous);
    
    void (^destroyBlock)(void) = ^{
        ijkmp_stop(mediaPlayer);
        ijkmp_shutdown(mediaPlayer);
        ijkmp_dec_ref_p(&mediaPlayer);
        
        // ijk资源全部释放完毕后，再销毁weakHolder，避免野指针
        // WeakHolder引用计数-1
        if (weakHolder) {
            CFRelease((__bridge CFTypeRef)weakHolder);
            weakHolder = nil;
        }
    };
    
    if (synchronous) {
        destroyBlock();
    } else {
        dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), destroyBlock);
    }
}

- (void)setScreenOn: (BOOL)on
{
    [FSMediaModule sharedModule].mediaModuleIdleTimerDisabled = on;
    // [UIApplication sharedApplication].idleTimerDisabled = on;
}

- (void)_initWithContent:(NSString *)content
                 options:(FSOptions *)options
          videoRendering:(UIView <FSVideoOutputProtocol> * _Nullable)videoRendering
          audioRendering:(id<FSAudioRenderingProtocol>)audioRendering
{
    // init media resource
    self.content = content;
    
    ijkmp_global_init();
    ijkmp_global_set_inject_callback(ijkff_inject_callback);

    if (options == nil)
        options = [FSOptions optionsByDefault];

    // init fields
    _scalingMode = FSScalingModeAspectFit;
    _shouldAutoplay = YES;
    _canUpdateAccurateSeek = YES;
    _playbackTimeNotifiInterval = options.currentPlaybackTimeNotificationInterval;
#if !TARGET_OS_TV
    if (@available(iOS 15.0, macOS 12.0, *)) {
        self.pictureInPictureEnabled = options.pictureInPictureEnabled;
    }
#endif
    
    memset(&_asyncStat, 0, sizeof(_asyncStat));
    memset(&_cacheStat, 0, sizeof(_cacheStat));

    _monitor = [[FSMonitor alloc] init];

    // init player
    _mediaPlayer = ijkmp_apple_create(media_player_msg_loop);
    _msgPool = [[FSPlayerMessagePool alloc] init];
    
    FSWeakHolder *weakHolder = [[FSWeakHolder alloc] init];
    weakHolder.player = self;
    _weakHolder = weakHolder;

    // WeakHolder引用计数+1
    void *retainWeakHolder = (void *)CFRetain((__bridge CFTypeRef)weakHolder);
    ijkmp_set_weak_thiz(_mediaPlayer, retainWeakHolder);
    ijkmp_set_inject_opaque(_mediaPlayer, retainWeakHolder);
    ijkmp_set_ijkio_inject_opaque(_mediaPlayer, retainWeakHolder);
    
    ijkmp_set_option_int(_mediaPlayer, FSMP_OPT_CATEGORY_PLAYER, "start-on-prepared", _shouldAutoplay ? 1 : 0);

    _view = _videoRendering = videoRendering;
    if (videoRendering) {
        ijkmp_apple_set_glview(_mediaPlayer, videoRendering);
        __weak typeof(self) wself = self;
        if ([videoRendering respondsToSelector:@selector(registerRefreshCurrentPicObserver:)]) {
            [videoRendering registerRefreshCurrentPicObserver:^{
                __strong typeof(wself) self = wself;
                if (self->_mediaPlayer) {
                    ijkmp_refresh_picture(self->_mediaPlayer);
                }
            }];
        }
        
        // init hud
        _hudCardView = [[FSHudCardView alloc] initWithFrame:CGRectZero];
        [_hudCardView appendTitle:([videoRendering respondsToSelector:@selector(name)]
                                  ? [videoRendering name] : NSStringFromClass([videoRendering class]))];
        self.shouldShowHudView = options.showHudView;
    } else {
        [options setPlayerOptionIntValue:1 forKey:@"display_disable"];
        [options setPlayerOptionIntValue:0 forKey:@"subtitle_mix"];
    }
    
    ijkmp_apple_set_automatically_setup_audio_session(_mediaPlayer, options.automaticallySetupAudioSession);
    
    if (audioRendering) {
        ijkmp_apple_set_audio_controller(_mediaPlayer, audioRendering);
    }
    
    ijkmp_set_option(_mediaPlayer, FSMP_OPT_CATEGORY_PLAYER, "overlay-format", "fcc-_es2");
    
    _subtitlePreference = fs_subtitle_default_preference();
    
    [options applyTo:_mediaPlayer];
    
    NSString *activeProxy = [options formatOptionValueForKey:@"http_proxy"];
    if (activeProxy.length == 0 && options.useSystemProxy && content.length > 0) {
        NSURL *contentURL = [NSURL URLWithString:content];
        if (contentURL) {
            activeProxy = [FSOptions systemHTTPProxyForURL:contentURL];
            if (activeProxy.length > 0) {
                ijkmp_set_option(_mediaPlayer, FSMP_OPT_CATEGORY_FORMAT, "http_proxy", [activeProxy UTF8String]);
            }
        }
    }
    if (activeProxy.length > 0) {
        NSString *whitelist = [options formatOptionValueForKey:@"protocol_whitelist"];
        if (whitelist.length == 0) {
            whitelist = @"concat,http,tcp,https,crypto,tls,file,bluray,smb2,dvd,rtmp,rtsp,rtp,srtp,udp";
        }
        NSArray<NSString *> *protos = [whitelist componentsSeparatedByString:@","];
        if (![protos containsObject:@"httpproxy"]) {
            whitelist = [whitelist stringByAppendingString:@",httpproxy"];
            ijkmp_set_option(_mediaPlayer, FSMP_OPT_CATEGORY_FORMAT, "protocol_whitelist", [whitelist UTF8String]);
        }
        [self setHudValue:[NSString stringWithFormat:@"http-proxy: %@", activeProxy] forKey:@"http-proxy"];
    }
    
    // init extra
    _keepScreenOnWhilePlaying = YES;
    [self setScreenOn:YES];

#if TARGET_OS_IOS || TARGET_OS_TV
    _pauseOnBackgroundAndResumeOnForeground = NO;
    /* Set audio session to mediaplayback */
    if (options.automaticallySetupAudioSession) {
        NSError *error = nil;
        [[AVAudioSession sharedInstance] setCategory:AVAudioSessionCategoryPlayback error:&error];
        if (error) {
            NSString *msg = [error localizedDescription];
            if (!msg) {
                msg = @"unknown";
            }
            av_log(NULL, AV_LOG_ERROR, "AVAudioSession.setCategory(Playback) failed: %s\n", [msg UTF8String]);
        }
    }
    _notificationManager = [[FSNotificationManager alloc] init];
    [self registerApplicationObserversWithOptions:options];
#endif
}

- (id)initWithContentURL:(NSURL *)aUrl withOptions:(FSOptions *)options
{
    //[absoluteString] 遇到中文，不会解码，因此需要 stringByRemovingPercentEncoding
    //[path] 遇到中文，会解码，因此不需要 stringByRemovingPercentEncoding
    //http、smb2 等网络协议，请求时会自定对path百分号编码，所以移除与否不影响
    //bluray: 会先解码一次，不存在中文编码/打不开流问题
    //ftp 协议不会先自动解码，所以就少了一次解码的过程，导致不能播放
    //播放器需要的是字符串，从 NSURL 到字符串的过程中很容易有误判，导致少一次解码，如果改成解码，也可能会导致多解码一次，仍旧引发不能播放问题
    NSString *filePath = nil;
    if ([aUrl isFileURL]) {
        filePath = [aUrl path];
    } else {
        filePath = [aUrl absoluteString];
    }
    return [self initWithContent:filePath options:options];
}

- (id)initWithMoreContent:(NSURL *)aUrl
              withOptions:(FSOptions *)options
               withGLView:(UIView<FSVideoOutputProtocol> *)glView
{
    NSString *filePath = nil;
    if ([aUrl isFileURL]) {
        filePath = [aUrl path];
    } else {
        filePath = [aUrl absoluteString];
    }
    return [self initWithContent:filePath options:options videoRendering:glView];
}

- (id)initWithMoreContent:(NSURL *)aUrl
              withOptions:(FSOptions *)options
        withViewRendering:(UIView<FSVideoOutputProtocol> *)videoRendering
       withAudioRendering:(id<FSAudioRenderingProtocol>)audioRendering
{
    NSString *filePath = nil;
    if ([aUrl isFileURL]) {
        filePath = [aUrl path];
    } else {
        filePath = [aUrl absoluteString];
    }
    return [self initWithContent:filePath options:options videoRendering:videoRendering audioRendering:audioRendering];
}

- (id)initWithContent:(NSString *)content
              options:(FSOptions * _Nullable)options
{
    UIView<FSVideoOutputProtocol> *videoRendering = [[FSMetalView alloc] initWithFrame:CGRectZero];

    return [self initWithContent:content options:options videoRendering:videoRendering];
}

- (id)initWithContent:(NSString *)content
              options:(FSOptions * _Nullable)options
       videoRendering:(UIView<FSVideoOutputProtocol> * _Nullable)videoRendering
{
    return [self initWithContent:content options:options videoRendering:videoRendering audioRendering:nil];
}

- (id)initWithContent:(NSString *)content
              options:(FSOptions * _Nullable)options
       audioRendering:(id<FSAudioRenderingProtocol> _Nullable)audioRendering
{
    UIView<FSVideoOutputProtocol> *videoRendering = [[FSMetalView alloc] initWithFrame:CGRectZero];

    return [self initWithContent:content options:options videoRendering:videoRendering audioRendering:audioRendering];
}

- (id)initWithContent:(NSString *)content
              options:(FSOptions * _Nullable)options
        videoRendering:(UIView<FSVideoOutputProtocol> * _Nullable)videoRendering
       audioRendering:(id<FSAudioRenderingProtocol> _Nullable)audioRendering
{
    self = [super init];
    if (self) {
        // init video and audio sink
        [self _initWithContent:content options:options videoRendering:videoRendering audioRendering:audioRendering];
    }
    return self;
}

- (void)dealloc
{
    FSPlayerSafeDestroy(self, NO);

#if !TARGET_OS_TV
    if (@available(iOS 15.0, macOS 12.0, *)) {
        [self teardownPictureInPicture];
    }
#endif

    av_log(NULL, AV_LOG_DEBUG, "FSPlayer dealloc\n");
}

- (void)setShouldAutoplay:(BOOL)shouldAutoplay
{
    _shouldAutoplay = shouldAutoplay;

    if (!_mediaPlayer)
        return;

    ijkmp_set_option_int(_mediaPlayer, FSMP_OPT_CATEGORY_PLAYER, "start-on-prepared", _shouldAutoplay ? 1 : 0);
}

- (BOOL)shouldAutoplay
{
    return _shouldAutoplay;
}

- (void)prepareToPlay
{
    if (!_mediaPlayer)
        return;

    [self setScreenOn:_keepScreenOnWhilePlaying];
    NSString *render = [self.view respondsToSelector:@selector(name)]
        ? [self.view name] : NSStringFromClass([self.view class]);
    [self setHudValue:render forKey:@"v-renderer"];
    
    if (self.content) {
        [self setHudValue:self.content forKey:@"path"];
    }
    
    //如果是 http://ss.com/xxx.iso?q=b&c=a 则使用 bluray:// 协议打开
    NSString *contentURL = self.content;
    if ([[[contentURL pathExtension] lowercaseString] hasPrefix:@"iso"]) {
        contentURL = [@"bluray://" stringByAppendingString:contentURL];
    }
    
    ijkmp_set_data_source(_mediaPlayer, [contentURL UTF8String]);
    ijkmp_set_option_int(_mediaPlayer, FSMP_OPT_CATEGORY_FORMAT, "safe", 0); // for concat demuxer
    ijkmp_set_subtitle_preference(_mediaPlayer, &_subtitlePreference);
    
    _monitor.prepareStartTick = (int64_t)SDL_GetTickHR();
    ijkmp_prepare_async(_mediaPlayer);
}

- (BOOL)loadThenActiveSubtitle:(NSURL *)url
{
    if (!_mediaPlayer || !url)
        return NO;
    NSString *file = [url isFileURL] ? [url path] : [url absoluteString];
    int ret = ijkmp_add_active_external_subtitle(_mediaPlayer, [file UTF8String]);
    return ret == 0;
}

- (BOOL)loadSubtitleOnly:(NSURL *)url
{
    if (!_mediaPlayer || !url)
        return NO;
    NSString *file = [url isFileURL] ? [url path] : [url absoluteString];
    int ret = ijkmp_addOnly_external_subtitle(_mediaPlayer, [file UTF8String]);
    return ret == 0;
}

- (BOOL)loadSubtitlesOnly:(NSArray<NSURL *> *)urlArr
{
    if (!_mediaPlayer || urlArr.count == 0)
        return NO;
    const char *files[512] = {0};
    NSUInteger maxCount = MIN(urlArr.count, 512);
    for (int i = 0; i < maxCount; i++) {
        NSURL *url = [urlArr objectAtIndex:i];
        NSString *filePath = [url isFileURL] ? [url path] : [url absoluteString];
        const char *file = [filePath UTF8String];
        files[i] = file;
    }
    
    int ret = ijkmp_addOnly_external_subtitles(_mediaPlayer, files, (int)maxCount);
    return ret > 0;
}

- (void)play
{
#if TARGET_OS_IOS || TARGET_OS_TV
    if (_appPlaybackSuspended) {
        _resumePlaybackOnForeground = YES;
        return;
    }
#endif
    if (!_mediaPlayer)
        return;

    [self setScreenOn:_keepScreenOnWhilePlaying];
    [self startHudTimerIfNeed];

    ijkmp_start(_mediaPlayer);
#if !TARGET_OS_TV
    // 同步画中画窗口的播放/暂停按钮与进度推进
    if (@available(iOS 15.0, macOS 12.0, *)) {
        [self syncPictureInPicturePlaybackState];
    }
#endif
}

- (void)pause
{
#if TARGET_OS_IOS || TARGET_OS_TV
    _resumePlaybackOnForeground = NO;
    _resumePlaybackAfterPrepare = NO;
    _playingBeforeInterruption = NO;
#endif
    if (!_mediaPlayer)
        return;

    ijkmp_pause(_mediaPlayer);
#if !TARGET_OS_TV
    if (@available(iOS 15.0, macOS 12.0, *)) {
        [self syncPictureInPicturePlaybackState];
    }
#endif
}

- (void)stop
{
#if TARGET_OS_IOS || TARGET_OS_TV
    _resumePlaybackOnForeground = NO;
    _resumePlaybackAfterPrepare = NO;
    _playingBeforeInterruption = NO;
#endif
    if (!_mediaPlayer)
        return;

#if !TARGET_OS_TV
    // 停止播放时同步退出画中画，避免留下一个不再更新的画中画窗口
    if (@available(iOS 15.0, macOS 12.0, *)) {
        [self stopPictureInPicture];
    }
#endif

    [self setScreenOn:NO];
    [self stopHudTimer];
    ijkmp_stop(_mediaPlayer);
}

- (void)shutdownSync:(BOOL)sync
{
    if (!_mediaPlayer)
        return;
    
    FSPlayerSafeDestroy(self, sync);
    // FSPlayerSafeDestroy会异步调用ijkmp_stop，这里需要及时更新下
    void (^finishShutdown)(void) = ^{
#if !TARGET_OS_TV
        if (@available(iOS 15.0, macOS 12.0, *)) {
            [self destroyPictureInPictureController];
        }
#endif
        [self updateAndNotifyPlaybackScheduleWithState:MP_STATE_STOPPED];
    };
    if ([NSThread isMainThread]) {
        finishShutdown();
    } else {
        dispatch_async(dispatch_get_main_queue(), finishShutdown);
    }

    [self didShutdown];
}

- (void)shutdown
{
    [self shutdownSync:NO];
}

- (void)didShutdown
{
}

- (BOOL)isPlaying
{
    if (!_mediaPlayer)
        return NO;

    return ijkmp_is_playing(_mediaPlayer);
}

inline static int getPlayerOption(FSOptionCategory category)
{
    int mp_category = -1;
    switch (category) {
        case kIJKFFOptionCategoryFormat:
            mp_category = FSMP_OPT_CATEGORY_FORMAT;
            break;
        case kIJKFFOptionCategoryCodec:
            mp_category = FSMP_OPT_CATEGORY_CODEC;
            break;
        case kIJKFFOptionCategorySws:
            mp_category = FSMP_OPT_CATEGORY_SWS;
            break;
        case kIJKFFOptionCategoryPlayer:
            mp_category = FSMP_OPT_CATEGORY_PLAYER;
            break;
        default:
            NSLog(@"unknown option category: %d\n", category);
    }
    return mp_category;
}

- (void)setOptionValue:(NSString *)value
                forKey:(NSString *)key
            ofCategory:(FSOptionCategory)category
{
    assert(_mediaPlayer);
    if (!_mediaPlayer)
        return;

    ijkmp_set_option(_mediaPlayer, getPlayerOption(category), [key UTF8String], [value UTF8String]);
}

- (void)setOptionIntValue:(int64_t)value
                   forKey:(NSString *)key
               ofCategory:(FSOptionCategory)category
{
    assert(_mediaPlayer);
    if (!_mediaPlayer)
        return;

    ijkmp_set_option_int(_mediaPlayer, getPlayerOption(category), [key UTF8String], value);
}

#ifdef __APPLE__
void ffp_apple_log_extra_vprint(int level, const char *tag, const char *fmt, va_list ap)
{
    FSLogLevel curr_lv = [FSPlayer getLogLevel];
    if (level < curr_lv) {
        return;
    }
    
    if (_logHandler) {
        if (fmt) {
            if (0 == strcmp("\n", fmt)) {
                //_logHandler(level, @"", @"\n");
            } else {
                char buffer[1024] = {0};
                vsnprintf(buffer, sizeof(buffer) -1, fmt, ap);
                
                NSString *tagStr = tag ? [[NSString alloc] initWithUTF8String:tag] : @"";
                NSString *msgStr = [[NSString alloc] initWithUTF8String:buffer];
                _logHandler(level, tagStr, msgStr);
            }
        }
    } else {
        if (fmt) {
            if (0 == strcmp("\n", fmt)) {
                vprintf(fmt, ap);
            } else {
                char new_fmt[256];
                snprintf(new_fmt, sizeof(new_fmt), "[%s]%s", tag, fmt);
                vprintf(new_fmt, ap);
            }
        }
    }
}

void ffp_apple_log_extra_print(int level, const char *tag, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    ffp_apple_log_extra_vprint(level, tag, fmt, args);
    va_end(args);
}
#endif
+ (void)setLogReport:(BOOL)preferLogReport
{
    ijkmp_global_set_log_report(preferLogReport ? 1 : 0);
}

+ (void)setLogLevel:(FSLogLevel)logLevel
{
    ijkmp_global_set_log_level(logLevel);
}

+ (FSLogLevel)getLogLevel
{
    return ijkmp_global_get_log_level();
}

+ (void)setLogHandler:(void (^)(FSLogLevel, NSString *, NSString *))handler
{
    _logHandler = handler;
}

+ (NSDictionary *)supportedDecoders
{
    void *iterate_data = NULL;
    const AVCodec *codec = NULL;
    NSMutableDictionary *codesByType = [NSMutableDictionary dictionary];
    
    while (NULL != (codec = av_codec_iterate(&iterate_data))) {
        NSMutableDictionary *dic = [NSMutableDictionary dictionary];
        if (NULL != codec->name) {
            NSString *name = [[NSString alloc]initWithUTF8String:codec->name];
            [dic setObject:name forKey:@"name"];
        }
        if (NULL != codec->long_name) {
            NSString *longName = [[NSString alloc]initWithUTF8String:codec->long_name];
            [dic setObject:longName forKey:@"longName"];
        }
        [dic setObject:[NSString stringWithFormat:@"%d",codec->id] forKey:@"id"];
        
        if (av_codec_is_encoder(codec)) {
            if (av_codec_is_decoder(codec)) {
                [dic setObject:@"Encoder,Decoder" forKey:@"type"];
            } else {
                [dic setObject:@"Encoder" forKey:@"type"];
            }
        } else if (av_codec_is_decoder(codec)) {
            [dic setObject:@"Decoder" forKey:@"type"];
        }
        
        NSString *typeKey = nil;
        
        if (codec->type == AVMEDIA_TYPE_VIDEO) {
            typeKey = @"Video";
        } else if (codec->type == AVMEDIA_TYPE_AUDIO) {
            typeKey = @"Audio";
        } else {
            typeKey = @"Other";
        }
        
        NSMutableArray *codecArr = [codesByType objectForKey:typeKey];
        
        if (!codecArr) {
            codecArr = [NSMutableArray array];
            [codesByType setObject:codecArr forKey:typeKey];
        }
        [codecArr addObject:dic];
    }
    return [codesByType copy];
}

+ (BOOL)isHardwareDecodeSupportedForHEVC
{
    static dispatch_once_t onceToken;
    static BOOL supported = NO;
    dispatch_once(&onceToken, ^{
        supported = is_videotoolbox_supported_hevc();
    });
    return supported;
}

+ (NSString *)playerVersion
{
    return [[NSString alloc] initWithUTF8String:ijkmp_version()];
}

+ (NSString *)ffmpegVersion
{
    return [[NSString alloc] initWithUTF8String:av_version_info()];
}

- (FSPlayerPlaybackSchedule)playbackScheduleFromState:(int)state
{
    switch (state) {
        case MP_STATE_IDLE:
            return FSPlayerPlaybackScheduleIdle;
        case MP_STATE_INITIALIZED:
            return FSPlayerPlaybackScheduleInitialized;
        case MP_STATE_ASYNC_PREPARING:
            return FSPlayerPlaybackSchedulePreparing;
        case MP_STATE_PREPARED:
            return FSPlayerPlaybackSchedulePrepared;
        case MP_STATE_STARTED:
            return FSPlayerPlaybackScheduleStarted;
        case MP_STATE_PAUSED:
            return FSPlayerPlaybackSchedulePaused;
        case MP_STATE_COMPLETED:
            return FSPlayerPlaybackScheduleCompleted;
        case MP_STATE_STOPPED:
            return FSPlayerPlaybackScheduleStopped;
        case MP_STATE_ERROR:
            return FSPlayerPlaybackScheduleError;
        case MP_STATE_END:
            return FSPlayerPlaybackScheduleStopped;
        default:
            return FSPlayerPlaybackScheduleIdle;
    }
    return FSPlayerPlaybackScheduleStopped;
}

- (FSPlayerPlaybackState)playbackState
{
    FSPlayerPlaybackState mpState = FSPlayerPlaybackStateStopped;
    switch (self.playbackSchedule) {
        case FSPlayerPlaybackScheduleStopped:
        case FSPlayerPlaybackScheduleCompleted:
        case FSPlayerPlaybackScheduleError:
            mpState = FSPlayerPlaybackStateStopped;
            break;
        case FSPlayerPlaybackScheduleIdle:
        case FSPlayerPlaybackScheduleInitialized:
        case FSPlayerPlaybackSchedulePreparing:
        case FSPlayerPlaybackSchedulePaused:
            mpState = FSPlayerPlaybackStatePaused;
            break;
        case FSPlayerPlaybackSchedulePrepared:
            if (self.shouldAutoplay) {
                if (_seeking)
                    mpState = FSPlayerPlaybackStateSeekingForward;
                else
                    mpState = FSPlayerPlaybackStatePlaying;
            } else {
                mpState = FSPlayerPlaybackStatePaused;
            }
            break;
        case FSPlayerPlaybackScheduleStarted: {
            if (_seeking)
                mpState = FSPlayerPlaybackStateSeekingForward;
            else
                mpState = FSPlayerPlaybackStatePlaying;
            break;
        }
    }
    return mpState;
}

- (FSPlayerPlaybackSchedule)playbackSchedule
{
    return _playbackSchedule;
}

- (void)updateAndNotifyPlaybackScheduleWithState:(int)state
{
    FSPlayerPlaybackSchedule schedule = [self playbackScheduleFromState:state];
    if (_playbackSchedule != schedule) {
        _playbackSchedule = schedule;
        [[NSNotificationCenter defaultCenter]
         postNotificationName:FSPlayerPlaybackStateDidChangeNotification
         object:self];
    }
#if !TARGET_OS_TV
    // 播放结束/出错/暂停等状态变化后，刷新画中画窗口的播放按钮与进度（进度条停住）。
    if (@available(iOS 15.0, macOS 12.0, *)) {
        [self syncPictureInPicturePlaybackState];
    }
#endif
}

- (void)setCurrentPlaybackTime:(NSTimeInterval)aCurrentPlaybackTime
{
    if (!_mediaPlayer)
        return;

    _seeking = YES;
    _canUpdateAccurateSeek = NO;
    
    [[NSNotificationCenter defaultCenter]
     postNotificationName:FSPlayerPlaybackStateDidChangeNotification
     object:self];

    _bufferingPosition = 0;
    ijkmp_seek_to(_mediaPlayer, aCurrentPlaybackTime * 1000);
}

- (NSTimeInterval)currentPlaybackTime
{
    if (!_mediaPlayer)
        return 0.0f;

    NSTimeInterval ret = ijkmp_get_current_position(_mediaPlayer);
    if (isnan(ret) || isinf(ret))
        return -1;

    return ret / 1000;
}

- (void)setCurrentAudioExtraDelay:(float)delay
{
    if (!_mediaPlayer) {
        return;
    }
        
    ijkmp_set_audio_extra_delay(_mediaPlayer, delay);
}

- (float)currentAudioExtraDelay
{
    if (!_mediaPlayer) {
        return 0;
    }
    return ijkmp_get_audio_extra_delay(_mediaPlayer);
}

- (void)setCurrentSubtitleExtraDelay:(float)delay
{
    if (!_mediaPlayer) {
        return;
    }
    ijkmp_set_subtitle_extra_delay(_mediaPlayer, delay);
}

- (float)currentSubtitleExtraDelay
{
    if (!_mediaPlayer) {
        return 0;
    }
    return ijkmp_get_subtitle_extra_delay(_mediaPlayer);
}

- (NSTimeInterval)duration
{
    if (!_mediaPlayer)
        return 0.0f;

    NSTimeInterval ret = ijkmp_get_duration(_mediaPlayer);
    if (isnan(ret) || isinf(ret))
        return -1;

    return ret / 1000;
}

- (NSTimeInterval)playableDuration
{
    if (!_mediaPlayer)
        return 0.0f;

    NSTimeInterval demux_cache = ((NSTimeInterval)ijkmp_get_playable_duration(_mediaPlayer)) / 1000;
    int64_t buf_forwards = _asyncStat.buf_forwards;
    int64_t bit_rate = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_BIT_RATE, 0);

    if (buf_forwards > 0 && bit_rate > 0) {
        NSTimeInterval io_cache = ((float)buf_forwards) * 8 / bit_rate;
        demux_cache += io_cache;
    }
    return demux_cache;
}

- (CGSize)naturalSize
{
    return _naturalSize;
}

- (void)changeNaturalSize
{
    CGSize naturalSize = CGSizeZero;
    if (_sampleAspectRatioNumerator > 0 && _sampleAspectRatioDenominator > 0) {
        naturalSize = CGSizeMake(1.0f * _videoWidth * _sampleAspectRatioNumerator / _sampleAspectRatioDenominator, _videoHeight);
    } else {
        naturalSize = CGSizeMake(_videoWidth, _videoHeight);
    }
    
    if (CGSizeEqualToSize(self->_naturalSize, naturalSize)) {
        return;
    }
    
    if (naturalSize.width > 0 && naturalSize.height > 0) {
        [self willChangeValueForKey:@"naturalSize"];
        self->_naturalSize = naturalSize;
        [self didChangeValueForKey:@"naturalSize"];
#if TARGET_OS_IOS || TARGET_OS_TV
        [[NSNotificationCenter defaultCenter]
         postNotificationName:FSPlayerNaturalSizeAvailableNotification
         object:self userInfo:@{@"size":NSStringFromCGSize(self->_naturalSize)}];
#else
        [[NSNotificationCenter defaultCenter]
         postNotificationName:FSPlayerNaturalSizeAvailableNotification
         object:self userInfo:@{@"size":NSStringFromSize(self->_naturalSize)}];
#endif
    }
}

- (NSInteger)videoZRotateDegrees
{
    return _videoZRotateDegrees;
}

- (void)setScalingMode:(FSScalingMode) aScalingMode
{
    FSScalingMode newScalingMode = aScalingMode;
    if ([self.view respondsToSelector:@selector(setScalingMode:)]) {
        ((UIView<FSVideoRenderingProtocol> *)self.view).scalingMode = aScalingMode;
    }
    _scalingMode = newScalingMode;
}

#if TARGET_OS_IOS
- (UIImage *)thumbnailImageAtCurrentTime
{
    if ([_view conformsToProtocol:@protocol(FSVideoRenderingProtocol)]) {
        UIView<FSVideoRenderingProtocol>* glView = (UIView<FSVideoRenderingProtocol>*)_view;
        return [glView snapshot];
    }

    return nil;
}
#endif

- (CGFloat)fpsAtOutput
{
    return _mediaPlayer ? ijkmp_get_property_float(_mediaPlayer, FFP_PROP_FLOAT_VIDEO_OUTPUT_FRAMES_PER_SECOND, .0f) : .0f;
}

#pragma mark FSHudController

- (NSDictionary *)allHudItem
{
    if (self.shouldShowHudView && _hudCardView != nil) {
        [self refreshHudView];
    }
    return [_hudCardView allHudItem];
}

- (void)setHudValue:(NSString *)value forKey:(NSString *)key
{
    if ([[NSThread currentThread] isMainThread]) {
        [_hudCardView setHudValue:value forKey:key];
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            [self setHudValue:value forKey:key];
        });
    }
}

inline static NSString *formatedDurationMilli(int64_t duration) {
    if (duration == 0) {
        return @"0 s";
    } else if (labs(duration) >=  1000) {
        return [NSString stringWithFormat:@"%.2f s", ((float)duration) / 1000];
    } else {
        return [NSString stringWithFormat:@"%ld ms", (long)duration];
    }
}

inline static NSString *formatedDurationBytesAndBitrate(int64_t bytes, int64_t bitRate) {
    if (bitRate <= 0) {
        return @"inf";
    }
    return formatedDurationMilli(((float)bytes) * 8 * 1000 / bitRate);
}

inline static NSString *formatedSize(int64_t bytes) {
    if (bytes < 0) {
        bytes = - bytes;
    }
    if (bytes >= 100 * 1024) {
        return [NSString stringWithFormat:@"%.2f MB", ((float)bytes) / 1000 / 1024];
    } else if (bytes >= 100) {
        return [NSString stringWithFormat:@"%.1f KB", ((float)bytes) / 1000];
    } else {
        return [NSString stringWithFormat:@"%ld B", (long)bytes];
    }
}

inline static NSString *formatedSpeed(int64_t bytes, int64_t elapsed_milli) {
    if (elapsed_milli <= 0) {
        return @"N/A";
    }

    if (bytes <= 0) {
        return @"0";
    }

    float bytes_per_sec = ((float)bytes) * 1000.f /  elapsed_milli;
    if (bytes_per_sec >= 1000 * 1000) {
        return [NSString stringWithFormat:@"%.2f MB/s", ((float)bytes_per_sec) / 1000 / 1000];
    } else if (bytes_per_sec >= 1000) {
        return [NSString stringWithFormat:@"%.1f KB/s", ((float)bytes_per_sec) / 1000];
    } else {
        return [NSString stringWithFormat:@"%ld B/s", (long)bytes_per_sec];
    }
}

- (NSString *)coderNameWithVdecType:(int)vdec
{
    switch (vdec) {
        case FFP_PROPV_DECODER_AVCODEC:
            return [NSString stringWithFormat:@"avcodec %d.%d.%d",
                                 LIBAVCODEC_VERSION_MAJOR,
                                 LIBAVCODEC_VERSION_MINOR,
                                 LIBAVCODEC_VERSION_MICRO];
        case FFP_PROPV_DECODER_AVCODEC_HW:
            return [NSString stringWithFormat:@"avcodec-hw %d.%d.%d",
                                 LIBAVCODEC_VERSION_MAJOR,
                                 LIBAVCODEC_VERSION_MINOR,
                                 LIBAVCODEC_VERSION_MICRO];
        default:
            return @"N/A";
    }
}

- (int64_t)currentDownloadSpeed
{
    if (!_mediaPlayer) {
        return 0;
    }
    return ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_TCP_SPEED, 0);
}

- (void)refreshHudView
{
    if (_mediaPlayer == nil)
        return;

    float vdps = ijkmp_get_property_float(_mediaPlayer, FFP_PROP_FLOAT_VIDEO_DECODE_FRAMES_PER_SECOND, .0f);
    float vfps = ijkmp_get_property_float(_mediaPlayer, FFP_PROP_FLOAT_VIDEO_OUTPUT_FRAMES_PER_SECOND, .0f);

    if (_videoWidth > 0 && _videoHeight > 0) {
        long long w = _videoWidth;
        long long h = _videoHeight;
        
        long long sar_num = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_VIDEO_SAR_NUM, 0);
        long long sar_den = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_VIDEO_SAR_DEN, 0);
        
        NSDictionary *vMeta = _monitor.videoMeta;
        if (sar_num <= 0 || sar_den <= 0) {
            sar_num = [vMeta[@FSM_KEY_SAR_NUM] longLongValue];
            sar_den = [vMeta[@FSM_KEY_SAR_DEN] longLongValue];
        }
        
        if (sar_num <= 0 || sar_den <= 0) {
            sar_num = 1;
            sar_den = 1;
        }

        long long dar_w = w * sar_num;
        long long dar_h = h * sar_den;
        long long a = dar_w, b = dar_h;
        while (b > 0) { long long t = a % b; a = b; b = t; }
        
        long long simp_w = (a > 0) ? dar_w / a : dar_w;
        long long simp_h = (a > 0) ? dar_h / a : dar_h;
        
        if (sar_num != 1 || sar_den != 1) {
            [self setHudValue:[NSString stringWithFormat:@"%dx%d (%lld:%lld) [SAR %lld:%lld]", (int)w, (int)h, simp_w, simp_h, sar_num, sar_den] forKey:@"resolution"];
        } else {
            [self setHudValue:[NSString stringWithFormat:@"%dx%d (%lld:%lld)", (int)w, (int)h, simp_w, simp_h] forKey:@"resolution"];
        }
    }

    NSDictionary *vMeta = _monitor.videoMeta;

    NSString *shortCodec = vMeta[@FSM_KEY_CODEC_NAME];
    NSString *vProfile = vMeta[@FSM_KEY_CODEC_PROFILE];
    NSString *vdecoder = _monitor.vdecoder;
    
    NSString *codecWithProfile = (vProfile && vProfile.length > 0) ? [NSString stringWithFormat:@"%@ [%@]", shortCodec, vProfile] : shortCodec;
    NSString *vdecStr = [NSString stringWithFormat:@"%@ (%@)", codecWithProfile, vdecoder];
    [self setHudValue:vdecStr forKey:@"vdec"];
    
    NSString *pixFmt = vMeta[@FSM_KEY_CODEC_PIXEL_FORMAT];
    NSString *colorRange = vMeta[@FSM_KEY_COLOR_RANGE];
    NSString *chromaLoc = vMeta[@FSM_KEY_CHROMA_LOCATION];
    
    NSString *vFormatStr = [NSString stringWithFormat:@"%@ levels: %@ chroma: %@", pixFmt, colorRange, chromaLoc];
    [self setHudValue:vFormatStr forKey:@"v-format"];
    
    NSString *cSpace = vMeta[@FSM_KEY_COLOR_SPACE];
    NSString *cPrim  = vMeta[@FSM_KEY_COLOR_PRIMARIES];
    NSString *cTrc   = vMeta[@FSM_KEY_COLOR_TRANSFER];
    
    NSMutableArray *vColorParts = [NSMutableArray array];
    if (cSpace.length > 0) {
        [vColorParts addObject:[NSString stringWithFormat:@"matrix: %@", cSpace]];
    }
    if (cPrim.length > 0) {
        [vColorParts addObject:[NSString stringWithFormat:@"prim: %@", cPrim]];
    }
    if (cTrc.length > 0) {
        [vColorParts addObject:[NSString stringWithFormat:@"trc: %@", cTrc]];
    }
    
    if (vColorParts.count > 0) {
        NSString *vColorStr = [vColorParts componentsJoinedByString:@" "];
        [self setHudValue:vColorStr forKey:@"v-color"];
    }
    
    NSDictionary *aMeta = _monitor.audioMeta;
    if (aMeta) {
        NSMutableArray *audioParts = [NSMutableArray array];
        
        NSString *aCodecName = aMeta[@FSM_KEY_CODEC_NAME] ?: aMeta[@FSM_KEY_CODEC_LONG_NAME];
        if (aCodecName && aCodecName.length > 0) {
            [audioParts addObject:aCodecName];
        }
        
        int sampleRate = [aMeta[@FSM_KEY_SAMPLE_RATE] intValue];
        if (sampleRate > 0) {
            [audioParts addObject:[NSString stringWithFormat:@"%dHz", sampleRate]];
        }
        
        NSString *aDesc = aMeta[@FSM_KEY_DESCRIBE];
        NSString *aSampleFmt = aMeta[@FSM_KEY_CODEC_PIXEL_FORMAT];
        if (aDesc.length > 0 || aSampleFmt.length > 0) {
            NSString *aFmtStr = [[NSString stringWithFormat:@"%@ %@", aDesc ?: @"", aSampleFmt ?: @""] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
            if (aFmtStr.length > 0) {
                [audioParts addObject:aFmtStr];
            }
        }
        
        int64_t aBitrate = [aMeta[@FSM_KEY_BITRATE] longLongValue];
        if (aBitrate > 0) {
            [audioParts addObject:[NSString stringWithFormat:@"%"PRId64" kbps", aBitrate / 1000]];
        }
        
        if (audioParts.count > 0) {
            NSString *fullAudioStr = [audioParts componentsJoinedByString:@" "];
            [self setHudValue:fullAudioStr forKey:@"a-codec"];
        }
    }
    
    [self setHudValue:[NSString stringWithFormat:@"prepared: %@", formatedDurationMilli(_monitor.prepareLatency)] forKey:@"prepared"];
    [self setHudValue:[NSString stringWithFormat:@"first-frame: %@", formatedDurationMilli(_monitor.firstVideoFrameLatency)] forKey:@"first-frame"];
    if (_monitor.lastSeekFrameLatency > 0) {
        [self setHudValue:[NSString stringWithFormat:@"seek-frame: %@", formatedDurationMilli(_monitor.lastSeekFrameLatency)] forKey:@"seek-frame"];
    }

    [self setHudValue:[NSString stringWithFormat:@"drop count/rate: %d / %.2f", [self dropFrameCount], [self dropFrameRate]] forKey:@"drop-frame(c/r)"];
    
    [self setHudValue:[NSString stringWithFormat:@"fps(d/o/c): %.2f / %.2f / %.2f", vdps, vfps, self.fpsInMeta] forKey:@"fps(d/o/c)"];
    
    int sam_remaining = ijkmp_get_frame_cache_remaining(_mediaPlayer, 1);
    int pic_remaining = ijkmp_get_frame_cache_remaining(_mediaPlayer, 2);
    int sub_remaining = ijkmp_get_frame_cache_remaining(_mediaPlayer, 3);
    [self setHudValue:[NSString stringWithFormat:@"frames(a,v,s): %d,%d,%d", sam_remaining, pic_remaining, sub_remaining] forKey:@"frames(a,v,s)"];
    
    int64_t vcacheb = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_VIDEO_CACHED_BYTES, 0);
    int64_t acacheb = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_AUDIO_CACHED_BYTES, 0);
    int64_t vcached = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_VIDEO_CACHED_DURATION, 0);
    int64_t acached = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_AUDIO_CACHED_DURATION, 0);
    int64_t vcachep = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_VIDEO_CACHED_PACKETS, 0);
    int64_t acachep = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_AUDIO_CACHED_PACKETS, 0);
    [self setHudValue:[NSString stringWithFormat:@"v-cache: %@, %@, %"PRId64" packets",
                          formatedDurationMilli(vcached),
                          formatedSize(vcacheb),
                          vcachep]
                  forKey:@"v-cache"];
    [self setHudValue:[NSString stringWithFormat:@"a-cache: %@, %@, %"PRId64" packets",
                          formatedDurationMilli(acached),
                          formatedSize(acacheb),
                          acachep]
                  forKey:@"a-cache"];

    float avdelay = ijkmp_get_property_float(_mediaPlayer, FFP_PROP_FLOAT_AVDELAY, .0f);
    float vmdiff  = ijkmp_get_property_float(_mediaPlayer, FFP_PROP_FLOAT_VMDIFF, .0f);
    [self setHudValue:[NSString stringWithFormat:@"delay: %.3f  a-v: %.3f", avdelay, -vmdiff] forKey:@"delay-avdiff"];

    if ([self.content containsString:@"ijkio:cache"]) {
        int64_t bitRate = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_BIT_RATE, 0);
        [self setHudValue:[NSString stringWithFormat:@"cache-forwards: -%@, %@",
                             formatedSize(_cacheStat.cache_file_forwards),
                              formatedDurationBytesAndBitrate(_cacheStat.cache_file_forwards, bitRate)] forKey:@"cache-forwards"];
        [self setHudValue:[NSString stringWithFormat:@"cache-physical-pos: %@", formatedSize(_cacheStat.cache_physical_pos)] forKey:@"cache-physical-pos"];
        [self setHudValue:[NSString stringWithFormat:@"cache-file-pos: %@", formatedSize(_cacheStat.cache_file_pos)] forKey:@"cache-file-pos"];
        [self setHudValue:[NSString stringWithFormat:@"cache-bytes: %@", formatedSize(_cacheStat.cache_count_bytes)] forKey:@"cache-bytes"];
        [self setHudValue:[NSString stringWithFormat:@"async-backward: -%@, %@",
                              formatedSize(_asyncStat.buf_backwards),
                              formatedDurationBytesAndBitrate(_asyncStat.buf_backwards, bitRate)]
                      forKey:@"async-backward"];
        [self setHudValue:[NSString stringWithFormat:@"async-forward: +%@, %@",
                              formatedSize(_asyncStat.buf_forwards),
                              formatedDurationBytesAndBitrate(_asyncStat.buf_forwards, bitRate)]
                      forKey:@"async-forward"];
    }
    
    int64_t tcpSpeed = [self currentDownloadSpeed];
    [self setHudValue:[NSString stringWithFormat:@"tcp-spd: %@", formatedSpeed(tcpSpeed, 1000)]
               forKey:@"tcp-spd"];

    if (self.monitor.httpUrl) {
        [self setHudValue:[NSString stringWithFormat:@"t-preroll: %@", formatedDurationMilli(_monitor.lastPrerollDuration)] forKey:@"t-preroll"];
        
        [self setHudValue:[NSString stringWithFormat:@"t-http-open: %@ / %d",
                           formatedDurationMilli(_monitor.lastHttpOpenDuration),
                           _monitor.httpOpenCount]
                   forKey:@"t-http-open"];
        [self setHudValue:[NSString stringWithFormat:@"t-http-seek: %@ / %d",
                           formatedDurationMilli(_monitor.lastHttpSeekDuration),
                           _monitor.httpSeekCount]
                   forKey:@"t-http-seek"];
    }
}

- (void)startHudTimerIfNeed
{
    if (!_shouldShowHudView)
        return;

    if (_hudCardView == nil)
        return;
    
    if ([[NSThread currentThread] isMainThread]) {
        if (self.view != nil) {
            [_hudCardView setHidden:NO];
            [self.view addSubview:_hudCardView];
            _hudCardView.translatesAutoresizingMaskIntoConstraints = NO;
            [NSLayoutConstraint activateConstraints:@[
                [_hudCardView.topAnchor constraintEqualToAnchor:self.view.topAnchor constant:64.0],
                [_hudCardView.rightAnchor constraintEqualToAnchor:self.view.rightAnchor constant:-12.0],
                [_hudCardView.widthAnchor constraintEqualToConstant:300.0],
                [_hudCardView.bottomAnchor constraintLessThanOrEqualToAnchor:self.view.bottomAnchor constant:-12.0]
            ]];
            
            //create PlaybackTimeNotifi Timer
            [self createPlaybackTimeNotifiTimerIfNeed];
        }
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            [self startHudTimerIfNeed];
        });
    }
}

- (void)stopHudTimer
{
    if ([[NSThread currentThread] isMainThread]) {
        [_hudCardView setHidden:YES];
        [_hudCardView removeFromSuperview];
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            [self stopHudTimer];
        });
    }
}

- (void)setShouldShowHudView:(BOOL)shouldShowHudView
{
    if (shouldShowHudView == _shouldShowHudView) {
        return;
    }
    _shouldShowHudView = shouldShowHudView;
    if (shouldShowHudView)
        [self startHudTimerIfNeed];
    else
        [self stopHudTimer];
}

- (void)setAudioSamplesCallback:(void (^)(int16_t *, int, int, int))audioSamplesCallback
{
    _audioSamplesCallback = audioSamplesCallback;

    if (!_mediaPlayer) {
        return;
    }
    if (audioSamplesCallback) {
        ijkmp_set_audio_sample_observer(_mediaPlayer, ijkff_audio_samples_callback);
    } else {
        ijkmp_set_audio_sample_observer(_mediaPlayer, NULL);
    }
}

- (void)enableAccurateSeek:(BOOL)open
{
    if (!_mediaPlayer) {
        return;
    }
    if (_canUpdateAccurateSeek) {
        _enableAccurateSeek = 0;
        ijkmp_set_enable_accurate_seek(_mediaPlayer, open);
    } else {
        //record it
        _enableAccurateSeek = open ? 1 : 2;
    }
}

- (void)stepToNextFrame
{
    if (!_mediaPlayer) {
        return;
    }
    ijkmp_step_to_next_frame(_mediaPlayer);
}

- (BOOL)shouldShowHudView
{
    return _shouldShowHudView;
}

- (void)setPlaybackRate:(float)playbackRate
{
    if (!_mediaPlayer)
        return;

    return ijkmp_set_playback_rate(_mediaPlayer, playbackRate);
}

- (float)playbackRate
{
    if (!_mediaPlayer)
        return 0.0f;

    return ijkmp_get_property_float(_mediaPlayer, FFP_PROP_FLOAT_PLAYBACK_RATE, 0.0f);
}

- (void)setPlaybackVolume:(float)volume
{
    if (!_mediaPlayer)
        return;
    return ijkmp_set_playback_volume(_mediaPlayer, volume);
}

- (float)playbackVolume
{
    if (!_mediaPlayer)
        return 0.0f;
    return ijkmp_get_property_float(_mediaPlayer, FFP_PROP_FLOAT_PLAYBACK_VOLUME, 1.0f);
}

- (void)setPlaybackLoop:(int)playbackLoop {
    if (!_mediaPlayer)
        return;
    return ijkmp_set_loop(_mediaPlayer, playbackLoop);
}

- (int)playbackLoop {
    if (!_mediaPlayer)
        return 1;
    return ijkmp_get_loop(_mediaPlayer);
}

- (int64_t)getFileSize
{
    if (!_mediaPlayer)
        return 0;
    return ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_LOGICAL_FILE_SIZE, 0);
}

- (int64_t)trafficStatistic
{
    if (!_mediaPlayer)
        return 0;
    return ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_TRAFFIC_STATISTIC_BYTE_COUNT, 0);
}

- (float)dropFrameRate
{
    if (!_mediaPlayer)
        return 0;
    return ijkmp_get_property_float(_mediaPlayer, FFP_PROP_FLOAT_DROP_FRAME_RATE, 0.0f);
}

- (int)dropFrameCount
{
    if (!_mediaPlayer)
        return 0;
    return (int)ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_FLOAT_DROP_FRAME_COUNT, 0);
}

inline static void fillMetaInternal(NSMutableDictionary *meta, IjkMediaMeta *rawMeta, const char *name, NSString *defaultValue)
{
    if (!meta || !rawMeta || !name)
        return;

    NSString *key = [NSString stringWithUTF8String:name];
    const char *value = ijkmeta_get_string_l(rawMeta, name);

    NSString *str = nil;
    if (value && strlen(value) > 0) {
        str = [NSString stringWithUTF8String:value];
        if (!str) {
            //"\xce޼\xab\xb5\xe7Ӱ-bbs.wujidy.com" is nil !!
            //try gbk encoding.
            NSStringEncoding gbkEncoding = CFStringConvertEncodingToNSStringEncoding(kCFStringEncodingGB_18030_2000);
            NSData *data = [[NSData alloc]initWithBytes:value length:strlen(value)];
            //无极电影-bbs.wujidy.com
            str = [[NSString alloc]initWithData:data encoding:gbkEncoding];
        }
        if (str) {
            [meta setObject:str forKey:key];
        } else {
            NSLog(@"unkonwn encoding for meta %s",name);
        }
    } else if (defaultValue) {
        [meta setObject:defaultValue forKey:key];
    } else {
        [meta removeObjectForKey:key];
    }
}

- (void)updateICYMeta:(IjkMediaMeta*)rawMeta
{
    if (!rawMeta) {
        return;
    }
    ijkmeta_lock(rawMeta);
    NSMutableDictionary *newMediaMeta = [[NSMutableDictionary alloc] init];
    fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_BR, nil);
    fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_DESC, nil);
    fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_GENRE, nil);
    fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_NAME, nil);
    fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_PUB, nil);
    fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_URL, nil);
    fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_ST, nil);
    fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_SU, nil);
    
    NSMutableDictionary *dic = [NSMutableDictionary dictionaryWithDictionary:_monitor.mediaMeta];
    [dic addEntriesFromDictionary:newMediaMeta];
    _monitor.mediaMeta = [dic copy];
    ijkmeta_unlock(rawMeta);
}

- (void) traverseIJKMetaData:(IjkMediaMeta*)rawMeta
{
    if (rawMeta) {
        ijkmeta_lock(rawMeta);

        NSMutableDictionary *newMediaMeta = [[NSMutableDictionary alloc] init];

        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_FORMAT, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_DURATION_US, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_START_US, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_BITRATE, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ARTIST, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ALBUM, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_TYER, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ENCODER, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_MINOR_VER, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_COMPATIBLE_BRANDS, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_MAJOR_BRAND, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_LYRICS, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_BR, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_DESC, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_GENRE, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_NAME, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_PUB, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_URL, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_ST, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_ICY_SU, nil);        
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_VIDEO_STREAM, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_AUDIO_STREAM, nil);
        fillMetaInternal(newMediaMeta, rawMeta, FSM_KEY_TIMEDTEXT_STREAM, nil);
        
        int64_t video_stream = ijkmeta_get_int64_l(rawMeta, FSM_KEY_VIDEO_STREAM, -1);
        int64_t audio_stream = ijkmeta_get_int64_l(rawMeta, FSM_KEY_AUDIO_STREAM, -1);
        int64_t subtitle_stream = ijkmeta_get_int64_l(rawMeta, FSM_KEY_TIMEDTEXT_STREAM, -1);
        if (-1 == video_stream) {
            _monitor.videoMeta = nil;
        }
        if (-1 == audio_stream) {
            _monitor.audioMeta = nil;
        }
        if (-1 == subtitle_stream) {
            _monitor.subtitleMeta = nil;
        }
        
        NSMutableArray *streams = [[NSMutableArray alloc] init];

        size_t count = ijkmeta_get_children_count_l(rawMeta);
        for(size_t i = 0; i < count; ++i) {
            IjkMediaMeta *streamRawMeta = ijkmeta_get_child_l(rawMeta, i);
            NSMutableDictionary *streamMeta = [[NSMutableDictionary alloc] init];

            if (streamRawMeta) {
                fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_TYPE, FS_VAL_TYPE__UNKNOWN);
                const char *type = ijkmeta_get_string_l(streamRawMeta, FSM_KEY_TYPE);
                if (type) {
                    fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_CODEC_NAME, nil);
                    fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_CODEC_PROFILE, nil);
                    fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_CODEC_LONG_NAME, nil);
                    fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_CODEC_PIXEL_FORMAT, nil);
                    fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_BITRATE, nil);
                    fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_STREAM_IDX, nil);
                    if (0 == strcmp(type, FSM_VAL_TYPE__VIDEO)) {
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_WIDTH, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_HEIGHT, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_FPS_NUM, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_FPS_DEN, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_TBR_NUM, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_TBR_DEN, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_SAR_NUM, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_SAR_DEN, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_COLOR_SPACE, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_COLOR_RANGE, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_COLOR_PRIMARIES, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_COLOR_TRANSFER, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_CHROMA_LOCATION, nil);

                        if (video_stream == i || video_stream == -1 || !_monitor.videoMeta) {
                            _monitor.videoMeta = streamMeta;

                            int64_t fps_num = ijkmeta_get_int64_l(streamRawMeta, FSM_KEY_FPS_NUM, 0);
                            int64_t fps_den = ijkmeta_get_int64_l(streamRawMeta, FSM_KEY_FPS_DEN, 0);
                            if (fps_num > 0 && fps_den > 0) {
                                _fpsInMeta = ((CGFloat)(fps_num)) / fps_den;
                            }
                        }

                    } else if (0 == strcmp(type, FSM_VAL_TYPE__AUDIO)) {
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_SAMPLE_RATE, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_LANGUAGE, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_DESCRIBE, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_TITLE, nil);
                        if (audio_stream == i || audio_stream == -1 || !_monitor.audioMeta) {
                            _monitor.audioMeta = streamMeta;
                        }
                    } else if (0 == strcmp(type, FSM_VAL_TYPE__TIMEDTEXT)) {
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_LANGUAGE, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_TITLE, nil);
                        fillMetaInternal(streamMeta, streamRawMeta, FSM_KEY_EX_SUBTITLE_URL, nil);
                        if (subtitle_stream == i) {
                            _monitor.subtitleMeta = streamMeta;
                        }
                    } else if (0 == strcmp(type, FSM_VAL_TYPE__CHAPTER)) {
                        NSMutableArray *chapterMetaArr = [NSMutableArray array];
                        size_t count = ijkmeta_get_children_count_l(streamRawMeta);
                        for (size_t i = 0; i < count; ++i) {
                            IjkMediaMeta *chapterRawMeta = ijkmeta_get_child_l(streamRawMeta, i);
                            NSMutableDictionary *chapterMeta = [[NSMutableDictionary alloc] init];
                            fillMetaInternal(chapterMeta, chapterRawMeta, FSM_META_KEY_ID, nil);
                            fillMetaInternal(chapterMeta, chapterRawMeta, FSM_META_KEY_START, nil);
                            fillMetaInternal(chapterMeta, chapterRawMeta, FSM_META_KEY_END, nil);
                            //fill title meta only,expand other later
                            fillMetaInternal(chapterMeta, chapterRawMeta, FSM_META_KEY_TITLE, nil);
                            [chapterMetaArr addObject:chapterMeta];
                        }
                        _monitor.chapterMetaArr = chapterMetaArr.count > 0 ? chapterMetaArr : nil;
                    }
                }
            }

            [streams addObject:streamMeta];
        }

        [newMediaMeta setObject:streams forKey:FS_KEY_STREAMS];

        ijkmeta_unlock(rawMeta);
        _monitor.mediaMeta = newMediaMeta;
    }
}

- (void)updateMonitor4VideoDecoder:(int64_t)vdec
{
    _monitor.vdecoder = [self coderNameWithVdecType:(int)vdec];
}

- (NSString *)averrToString:(int)errnum
{
    char errbuf[128] = { '\0' };
    const char *errbuf_ptr = errbuf;

    if (av_strerror(errnum, errbuf, sizeof(errbuf)) < 0) {
        errbuf_ptr = strerror(AVUNERROR(errnum));
    }
    return [[NSString alloc] initWithUTF8String:errbuf];
}

- (void)postEvent: (FSPlayerMessage *)msg
{
    if (!_mediaPlayer || !msg) {
        return;
    }

    AVMessage *avmsg = msg.msg;
    switch (avmsg->what) {
        case FFP_MSG_FLUSH:
            break;
        case FFP_MSG_WARNING: {
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerRecvWarningNotification
             object:self userInfo:@{FSPlayerWarningReasonUserInfoKey: @(avmsg->arg1)}];
        }
            break;
        case FFP_MSG_ERROR: {
            [self setScreenOn:NO];

            //maybe player was destroyed after reveive FSPlayerDidFinishNotification,so add the manual call
            [self updateAndNotifyPlaybackScheduleWithState:MP_STATE_ERROR];
            
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerCurrentPlaybackTimeDidChangeNotification
             object:self];

            [[NSNotificationCenter defaultCenter]
                postNotificationName:FSPlayerDidFinishNotification
                object:self
                userInfo:@{
                    FSPlayerDidFinishReasonUserInfoKey: @(FSFinishReasonPlaybackError),
                    @"msg":[self averrToString:avmsg->arg1],@"code": @(avmsg->arg1)}];
            break;
        }
        case FFP_MSG_SELECTED_STREAM_CHANGED:  {//stream changed msg
            IjkMediaMeta *rawMeta = ijkmp_get_meta_l(_mediaPlayer);
            [self traverseIJKMetaData:rawMeta];
            [[NSNotificationCenter defaultCenter] postNotificationName:FSPlayerSelectedStreamDidChangeNotification object:self];
            break;
        }
        case FFP_MSG_SELECTING_STREAM_FAILED:  {//select stream failed
            int *code = avmsg->obj;
            [[NSNotificationCenter defaultCenter] postNotificationName:FSPlayerSelectingStreamDidFailed object:self userInfo:@{FSPlayerSelectingStreamIDUserInfoKey : @(avmsg->arg1),FSPlayerPreSelectingStreamIDUserInfoKey : @(avmsg->arg2), FSPlayerSelectingStreamErrUserInfoKey : @(*code)}];
            break;
        }
        case FFP_MSG_PREPARED: {
            _monitor.prepareLatency = (int64_t)SDL_GetTickHR() - _monitor.prepareStartTick;
            //prepared not send,beacuse FFP_MSG_VIDEO_DECODER_OPEN event already send
            //int64_t vdec = ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_VIDEO_DECODER, FFP_PROPV_DECODER_UNKNOWN);
            //[self updateMonitor4VideoDecoder:vdec];

            IjkMediaMeta *rawMeta = ijkmp_get_meta_l(_mediaPlayer);
            [self traverseIJKMetaData:rawMeta];
            
            ijkmp_set_playback_rate(_mediaPlayer, [self playbackRate]);
            ijkmp_set_playback_volume(_mediaPlayer, [self playbackVolume]);

            [self startHudTimerIfNeed];
            [self createPlaybackTimeNotifiTimerIfNeed];
            
            _isPreparedToPlay = YES;
#if TARGET_OS_IOS || TARGET_OS_TV
            // The foreground notification can arrive while prepare is still
            // running, when ijkmp_start would reject the request.
            if (_resumePlaybackAfterPrepare && !_appPlaybackSuspended && self.shouldAutoplay) {
                _resumePlaybackAfterPrepare = NO;
                [self play];
            }
#endif
            
            [self updateAndNotifyPlaybackScheduleWithState:MP_STATE_PREPARED];
            
            [[NSNotificationCenter defaultCenter] postNotificationName:FSPlayerIsPreparedToPlayNotification object:self];
            _loadState = FSPlayerLoadStatePlayable | FSPlayerLoadStatePlaythroughOK;

            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerCurrentPlaybackTimeDidChangeNotification
             object:self];
            
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerBufferingDidChangeNotification
             object:self];
            
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerLoadStateDidChangeNotification
             object:self];
            break;
        }
        case FFP_MSG_COMPLETED: {

            [self setScreenOn:NO];
            //maybe player was destroyed after reveive FSPlayerDidFinishNotification,so add the manual call
            [self updateAndNotifyPlaybackScheduleWithState:MP_STATE_COMPLETED];
            
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerCurrentPlaybackTimeDidChangeNotification
             object:self];
            
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerDidFinishNotification
             object:self
             userInfo:@{FSPlayerDidFinishReasonUserInfoKey: @(FSFinishReasonPlaybackEnded)}];
            break;
        }
        case FFP_MSG_VIDEO_SIZE_CHANGED:
            if (avmsg->arg1 > 0)
                _videoWidth = avmsg->arg1;
            if (avmsg->arg2 > 0)
                _videoHeight = avmsg->arg2;
            [self changeNaturalSize];
            break;
        case FFP_MSG_SAR_CHANGED:
            if (avmsg->arg1 > 0)
                _sampleAspectRatioNumerator = avmsg->arg1;
            if (avmsg->arg2 > 0)
                _sampleAspectRatioDenominator = avmsg->arg2;
            [self changeNaturalSize];
            break;
        case FFP_MSG_BUFFERING_START: {
            _monitor.lastPrerollStartTick = (int64_t)SDL_GetTickHR();

            _loadState = FSPlayerLoadStateStalled;
            _isSeekBuffering = avmsg->arg1;

            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerLoadStateDidChangeNotification
             object:self];
            _isSeekBuffering = 0;
            break;
        }
        case FFP_MSG_BUFFERING_END: {
            _monitor.lastPrerollDuration = (int64_t)SDL_GetTickHR() - _monitor.lastPrerollStartTick;

            _loadState = FSPlayerLoadStatePlayable | FSPlayerLoadStatePlaythroughOK;
            _isSeekBuffering = avmsg->arg1;

            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerLoadStateDidChangeNotification
             object:self];
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerPlaybackStateDidChangeNotification
             object:self];
            _isSeekBuffering = 0;
            break;
        }
        case FFP_MSG_BUFFERING_UPDATE: {
            BOOL update = NO;
            if (_bufferingPosition != avmsg->arg1) {
                _bufferingPosition = avmsg->arg1;
                update = YES;
            }
            
            if (_bufferingProgress != avmsg->arg2) {
                _bufferingProgress = avmsg->arg2;
                update = YES;
            }
            
            if (update) {
                [[NSNotificationCenter defaultCenter]
                 postNotificationName:FSPlayerBufferingDidChangeNotification
                 object:self];
            }
        }
            break;
        case FFP_MSG_BUFFERING_BYTES_UPDATE:
            // NSLog(@"FFP_MSG_BUFFERING_BYTES_UPDATE: %d\n", avmsg->arg1);
            break;
        case FFP_MSG_BUFFERING_TIME_UPDATE:
            _bufferingTime       = avmsg->arg1;
            // NSLog(@"FFP_MSG_BUFFERING_TIME_UPDATE: %d\n", avmsg->arg1);
            break;
        case FFP_MSG_PLAYBACK_STATE_CHANGED:
            [self updateAndNotifyPlaybackScheduleWithState:avmsg->arg1];
            break;
        case FFP_MSG_SEEK_COMPLETE: {
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerDidSeekCompleteNotification
             object:self
             userInfo:@{FSPlayerDidSeekCompleteTargetKey: @(avmsg->arg1),
                        FSPlayerDidSeekCompleteErrorKey: @(avmsg->arg2)}];
            
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerCurrentPlaybackTimeDidChangeNotification
             object:self];

            _seeking = NO;
#if !TARGET_OS_TV
            // seek 后把新的播放位置同步给画中画窗口的进度条
            if (@available(iOS 15.0, macOS 12.0, *)) {
                [self syncPictureInPicturePlaybackState];
            }
#endif
            break;
        }
        case FFP_MSG_VIDEO_DECODER_OPEN: {
            [self updateMonitor4VideoDecoder:avmsg->arg1];
            if (self.shouldShowHudView && _hudCardView != nil) {
                [self refreshHudView];
            }
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerVideoDecoderOpenNotification
             object:self];
            break;
        }
        case FFP_MSG_VIDEO_RENDERING_START: {
            _monitor.firstVideoFrameLatency = (int64_t)SDL_GetTickHR() - _monitor.prepareStartTick;
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerFirstVideoFrameRenderedNotification
             object:self];
            break;
        }
        case FFP_MSG_AUDIO_RENDERING_START: {
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerFirstAudioFrameRenderedNotification
             object:self];
            break;
        }
        case FFP_MSG_AUDIO_DECODED_START: {
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerFirstAudioFrameDecodedNotification
             object:self];
            break;
        }
        case FFP_MSG_VIDEO_DECODED_START: {
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerFirstVideoFrameDecodedNotification
             object:self];
            break;
        }
        case FFP_MSG_OPEN_INPUT: {
            _monitor.openInputLatency = (int64_t)SDL_GetTickHR() - _monitor.prepareStartTick;
            const char *name = avmsg->obj;
            NSString *str = nil;
            if (name) {
                str = [[NSString alloc] initWithUTF8String:name];
            }
            if (!str) {
                str = @"";
            }
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerOpenInputNotification
             object:self
             userInfo:@{@"name": str}];
            break;
        }
        case FFP_MSG_FIND_STREAM_INFO: {
            _monitor.findStreamInfoLatency = (int64_t)SDL_GetTickHR() - _monitor.prepareStartTick;
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerFindStreamInfoNotification
             object:self];
            break;
        }
        case FFP_MSG_COMPONENT_OPEN: {
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerComponentOpenNotification
             object:self];
            break;
        }
        case FFP_MSG_ACCURATE_SEEK_COMPLETE: {
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerAccurateSeekCompleteNotification
             object:self
             userInfo:@{FSPlayerDidAccurateSeekCompleteCurPos: @(avmsg->arg1)}];
            
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerCurrentPlaybackTimeDidChangeNotification
             object:self];
            break;
        }
        case FFP_MSG_VIDEO_SEEK_RENDERING_START: {
            _isVideoSync = avmsg->arg1;
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerSeekVideoStartNotification
             object:self];
            _isVideoSync = 0;
            break;
        }
        case FFP_MSG_AUDIO_SEEK_RENDERING_START: {
            _isAudioSync = avmsg->arg1;
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerSeekAudioStartNotification
             object:self];
            _isAudioSync = 0;
            break;
        }
        case FFP_MSG_VIDEO_Z_ROTATE_DEGREE:
            if (_videoZRotateDegrees != avmsg->arg1) {
                _videoZRotateDegrees = avmsg->arg1;
                
                [[NSNotificationCenter defaultCenter]
                         postNotificationName:FSPlayerZRotateAvailableNotification
                         object:self userInfo:@{@"degrees":@(_videoZRotateDegrees)}];
            }
            break;
        case FFP_MSG_NO_CODEC_FOUND: {
            NSString *name = [NSString stringWithCString:avcodec_get_name(avmsg->arg1) encoding:NSUTF8StringEncoding];
            [[NSNotificationCenter defaultCenter]
                     postNotificationName:FSPlayerNoCodecFoundNotification
             object:self userInfo:@{@"codecName":name}];
            break;
        }
        case FFP_MSG_AFTER_SEEK_FIRST_FRAME: {
            int du = avmsg->arg1;
            if (_enableAccurateSeek > 0) {
                ijkmp_set_enable_accurate_seek(_mediaPlayer, _enableAccurateSeek == 1);
                _enableAccurateSeek = 0;
            }
            _monitor.lastSeekFrameLatency = du;
            [self setHudValue:[NSString stringWithFormat:@"seek-frame: %@", formatedDurationMilli(du)] forKey:@"seek-frame"];
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerAfterSeekFirstVideoFrameDisplayNotification
             object:self userInfo:@{@"du" : @(du)}];
            _canUpdateAccurateSeek = YES;
            break;
        }
        case FFP_MSG_VIDEO_DECODER_FATAL: {
            int code = avmsg->arg1;
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerVideoDecoderFatalNotification
             object:self userInfo:@{@"code" : @(code),@"msg" : [self averrToString:code]}];
            break;
        }
        case FFP_MSG_ICY_META_CHANGED: {
            IjkMediaMeta *rawMeta = ijkmp_get_meta_l(_mediaPlayer);
            [self updateICYMeta:rawMeta];
            [[NSNotificationCenter defaultCenter]
             postNotificationName:FSPlayerICYMetaChangedNotification
             object:self userInfo:nil];
            break;
        }
        default:
            // NSLog(@"unknown FFP_MSG_xxx(%d)\n", avmsg->what);
            break;
    }

    [_msgPool recycle:msg];
}

- (FSPlayerMessage *) obtainMessage {
    return [_msgPool obtain];
}

static int media_player_msg_loop(void* arg)
{
    @autoreleasepool {
        IjkMediaPlayer *mp = (IjkMediaPlayer*)arg;
        FSWeakHolder *weakHolder = (__bridge FSWeakHolder *)ijkmp_get_weak_thiz(mp);
        __weak FSPlayer *ffpController = weakHolder.player;
        while (ffpController && mp) {
            @autoreleasepool {
                FSPlayerMessage *msg = [ffpController obtainMessage];
                if (!msg)
                    break;

                int retval = ijkmp_get_msg(mp, msg.msg, 1);
                if (retval < 0)
                    break;

                // block-get should never return 0
                assert(retval > 0);
                [ffpController performSelectorOnMainThread:@selector(postEvent:) withObject:msg waitUntilDone:NO];
            }
        }
        return 0;
    }
}

- (void)createPlaybackTimeNotifiTimerIfNeed
{
    if (!_playbackTimeNotifiTimer && (_playbackTimeNotifiInterval > 0 || self.shouldShowHudView)) {
        __weak __typeof(self) weakSelf = self;
        NSTimeInterval interval = _playbackTimeNotifiInterval;
        if (interval <= 0) {
            interval = 0.5;
        }
        _playbackTimeNotifiTimer = [NSTimer scheduledTimerWithTimeInterval:interval repeats:YES block:^(NSTimer *timer) {
            __strong __typeof(weakSelf) self = weakSelf;
            [self onPlaybackTimeTick];
        }];
    }
}

- (void)onPlaybackTimeTick
{
    if (!_mediaPlayer || !self.isPlaying) {
        return;
    }
    
    if (self.shouldShowHudView && _hudCardView != nil) {
        [self refreshHudView];
    }
    
    if (_playbackTimeNotifiInterval > 0) {
        [[NSNotificationCenter defaultCenter]
         postNotificationName:FSPlayerCurrentPlaybackTimeDidChangeNotification
         object:self];
    }
}

#pragma mark av_format_control_message

static int onInjectIOControl(FSPlayer *mpc, id<FSMediaUrlOpenDelegate> delegate, int type, void *data, size_t data_size)
{
    AVAppIOControl *realData = data;
    assert(realData);
    assert(sizeof(AVAppIOControl) == data_size);
    realData->is_handled     = NO;
    realData->is_url_changed = NO;

    if (delegate == nil)
        return 0;

    NSString *urlString = [NSString stringWithUTF8String:realData->url];

    FSMediaUrlOpenData *openData =
    [[FSMediaUrlOpenData alloc] initWithUrl:urlString
                                       event:(FSMediaEvent)type
                                segmentIndex:realData->segment_index
                                retryCounter:realData->retry_counter];

    [delegate willOpenUrl:openData];
    if (openData.error < 0)
        return -1;

    if (openData.isHandled) {
        realData->is_handled = YES;
        if (openData.isUrlChanged && openData.url != nil) {
            realData->is_url_changed = YES;
            const char *newUrlUTF8 = [openData.url UTF8String];
            strlcpy(realData->url, newUrlUTF8, sizeof(realData->url));
            realData->url[sizeof(realData->url) - 1] = 0;
        }
    }
    
    return 0;
}

static int onInjectTcpIOControl(FSPlayer *mpc, id<FSMediaUrlOpenDelegate> delegate, int type, void *data, size_t data_size)
{
    AVAppTcpIOControl *realData = data;
    assert(realData);
    assert(sizeof(AVAppTcpIOControl) == data_size);

    switch (type) {
        case FSMediaCtrl_WillTcpOpen:

            break;
        case FSMediaCtrl_DidTcpOpen:
            mpc->_monitor.tcpError = realData->error;
            mpc->_monitor.remoteIp = [NSString stringWithUTF8String:realData->ip];
            break;
        default:
            assert(!"unexcepted type for tcp io control");
            break;
    }

    if (delegate == nil) {
        [mpc setHudValue: [NSString stringWithFormat:@"%@ %d", mpc->_monitor.remoteIp, realData->fd] forKey:@"tcp-info"];
        return 0;
    }

    NSString *urlString = [NSString stringWithUTF8String:realData->ip];

    FSMediaUrlOpenData *openData =
    [[FSMediaUrlOpenData alloc] initWithUrl:urlString
                                       event:(FSMediaEvent)type
                                segmentIndex:0
                                retryCounter:0];
    openData.fd = realData->fd;

    [delegate willOpenUrl:openData];
    if (openData.error < 0)
        return -1;
    [mpc setHudValue: [NSString stringWithFormat:@"%@ %d %@", mpc->_monitor.remoteIp, realData->fd, openData.msg?:@"unknown"] forKey:@"tcp-info"];
    return 0;
}

static int onInjectAsyncStatistic(FSPlayer *mpc, int type, void *data, size_t data_size)
{
    AVAppAsyncStatistic *realData = data;
    assert(realData);
    assert(sizeof(AVAppAsyncStatistic) == data_size);

    mpc->_asyncStat = *realData;
    return 0;
}

static int onInectIJKIOStatistic(FSPlayer *mpc, int type, void *data, size_t data_size)
{
    IjkIOAppCacheStatistic *realData = data;
    assert(realData);
    assert(sizeof(IjkIOAppCacheStatistic) == data_size);

    mpc->_cacheStat = *realData;
    return 0;
}

static int64_t calculateElapsed(int64_t begin, int64_t end)
{
    if (begin <= 0)
        return -1;

    if (end < begin)
        return -1;

    return end - begin;
}

static int onInjectOnHttpEvent(FSPlayer *mpc, int type, void *data, size_t data_size)
{
    AVAppHttpEvent *realData = data;
    assert(realData);
    assert(sizeof(AVAppHttpEvent) == data_size);

    NSMutableDictionary *dict = [[NSMutableDictionary alloc] init];
    NSURL        *nsurl   = nil;
    FSMonitor *monitor = mpc->_monitor;
    NSString     *url  = monitor.httpUrl;
    NSString     *host = monitor.httpHost;
    int64_t       elapsed = 0;

    id<FSMediaNativeInvokeDelegate> delegate = mpc.nativeInvokeDelegate;

    switch (type) {
        case AVAPP_EVENT_WILL_HTTP_OPEN:
            url   = [NSString stringWithUTF8String:realData->url];
            nsurl = [NSURL URLWithString:url];
            host  = nsurl.host;

            monitor.httpUrl      = url;
            monitor.httpHost     = host;
            monitor.httpOpenTick = SDL_GetTickHR();

            if (delegate != nil) {
                dict[FSMediaEventAttrKey_host]         = host ?: @"";
                dict[FSMediaEventAttrKey_url]          = monitor.httpUrl ?: @"";
                [delegate invoke:type attributes:dict];
            }
            break;
        case AVAPP_EVENT_DID_HTTP_OPEN:
            elapsed = calculateElapsed(monitor.httpOpenTick, SDL_GetTickHR());
            monitor.httpError = realData->error;
            monitor.httpCode  = realData->http_code;
            monitor.filesize  = realData->filesize;
            monitor.httpOpenCount++;
            monitor.httpOpenTick = 0;
            monitor.lastHttpOpenDuration = elapsed;
            [mpc setHudValue:@(realData->http_code).stringValue forKey:@"http-code"];

            if (delegate != nil) {
                dict[FSMediaEventAttrKey_time_of_event]    = @(elapsed).stringValue;
                dict[FSMediaEventAttrKey_url]              = monitor.httpUrl ?: @"";
                dict[FSMediaEventAttrKey_host]             = host ?: @"";
                dict[FSMediaEventAttrKey_error]            = @(realData->error).stringValue;
                dict[FSMediaEventAttrKey_http_code]        = @(realData->http_code).stringValue;
                dict[FSMediaEventAttrKey_file_size]        = @(realData->filesize).stringValue;
                [delegate invoke:type attributes:dict];
            }
            break;
        case AVAPP_EVENT_WILL_HTTP_SEEK:
            monitor.httpSeekTick = SDL_GetTickHR();

            if (delegate != nil) {
                dict[FSMediaEventAttrKey_host]         = host ?: @"";
                dict[FSMediaEventAttrKey_offset]       = @(realData->offset).stringValue;
                [delegate invoke:type attributes:dict];
            }
            break;
        case AVAPP_EVENT_DID_HTTP_SEEK:
            elapsed = calculateElapsed(monitor.httpSeekTick, SDL_GetTickHR());
            monitor.httpError = realData->error;
            monitor.httpCode  = realData->http_code;
            monitor.httpSeekCount++;
            monitor.httpSeekTick = 0;
            monitor.lastHttpSeekDuration = elapsed;
            [mpc setHudValue:@(realData->http_code).stringValue forKey:@"http-code"];

            if (delegate != nil) {
                dict[FSMediaEventAttrKey_time_of_event]    = @(elapsed).stringValue;
                dict[FSMediaEventAttrKey_url]              = monitor.httpUrl ?: @"";
                dict[FSMediaEventAttrKey_host]             = host ?: @"";
                dict[FSMediaEventAttrKey_offset]           = @(realData->offset).stringValue;
                dict[FSMediaEventAttrKey_error]            = @(realData->error).stringValue;
                dict[FSMediaEventAttrKey_http_code]        = @(realData->http_code).stringValue;
                [delegate invoke:type attributes:dict];
            }
            break;
    }

    return 0;
}

// NOTE: could be called from multiple thread
static int ijkff_inject_callback(void *opaque, int message, void *data, size_t data_size)
{
    FSWeakHolder *weakHolder = (__bridge FSWeakHolder*)opaque;
    FSPlayer *mpc = weakHolder.player;
    if (!mpc)
        return 0;

    switch (message) {
        case AVAPP_CTRL_WILL_CONCAT_SEGMENT_OPEN:
            return onInjectIOControl(mpc, mpc.segmentOpenDelegate, message, data, data_size);
        case AVAPP_CTRL_WILL_TCP_OPEN:
            return onInjectTcpIOControl(mpc, mpc.tcpOpenDelegate, message, data, data_size);
        case AVAPP_CTRL_WILL_HTTP_OPEN:
            return onInjectIOControl(mpc, mpc.httpOpenDelegate, message, data, data_size);
        case AVAPP_CTRL_WILL_LIVE_OPEN:
            return onInjectIOControl(mpc, mpc.liveOpenDelegate, message, data, data_size);
        case AVAPP_EVENT_ASYNC_STATISTIC:
            return onInjectAsyncStatistic(mpc, message, data, data_size);
        case FSIOAPP_EVENT_CACHE_STATISTIC:
            return onInectIJKIOStatistic(mpc, message, data, data_size);
        case AVAPP_CTRL_DID_TCP_OPEN:
            return onInjectTcpIOControl(mpc, mpc.tcpOpenDelegate, message, data, data_size);
        case AVAPP_EVENT_WILL_HTTP_OPEN:
        case AVAPP_EVENT_DID_HTTP_OPEN:
        case AVAPP_EVENT_WILL_HTTP_SEEK:
        case AVAPP_EVENT_DID_HTTP_SEEK:
            return onInjectOnHttpEvent(mpc, message, data, data_size);
        default: {
            return 0;
        }
    }
}

static int ijkff_audio_samples_callback(void *opaque, int16_t *samples, int sampleSize, int sampleRate, int channels)
{
    FSWeakHolder *weakHolder = (__bridge FSWeakHolder*)opaque;
    FSPlayer *mpc = weakHolder.player;
    if (!mpc)
        return 0;

    if (mpc.audioSamplesCallback) {
        mpc.audioSamplesCallback(samples, sampleSize, sampleRate, channels);
        return 0;
    } else {
        return -1;
    }
}

#pragma mark Option Conventionce

- (void)setFormatOptionValue:(NSString *)value forKey:(NSString *)key
{
    [self setOptionValue:value forKey:key ofCategory:kIJKFFOptionCategoryFormat];
}

- (void)setCodecOptionValue:(NSString *)value forKey:(NSString *)key
{
    [self setOptionValue:value forKey:key ofCategory:kIJKFFOptionCategoryCodec];
}

- (void)setSwsOptionValue:(NSString *)value forKey:(NSString *)key
{
    [self setOptionValue:value forKey:key ofCategory:kIJKFFOptionCategorySws];
}

- (void)setPlayerOptionValue:(NSString *)value forKey:(NSString *)key
{
    [self setOptionValue:value forKey:key ofCategory:kIJKFFOptionCategoryPlayer];
}

- (void)setFormatOptionIntValue:(int64_t)value forKey:(NSString *)key
{
    [self setOptionIntValue:value forKey:key ofCategory:kIJKFFOptionCategoryFormat];
}

- (void)setCodecOptionIntValue:(int64_t)value forKey:(NSString *)key
{
    [self setOptionIntValue:value forKey:key ofCategory:kIJKFFOptionCategoryCodec];
}

- (void)setSwsOptionIntValue:(int64_t)value forKey:(NSString *)key
{
    [self setOptionIntValue:value forKey:key ofCategory:kIJKFFOptionCategorySws];
}

@synthesize deinterlace = _deinterlace;

- (void)setPlayerOptionIntValue:(int64_t)value forKey:(NSString *)key
{
    [self setOptionIntValue:value forKey:key ofCategory:kIJKFFOptionCategoryPlayer];
}

- (void)setDeinterlace:(int)deinterlace
{
    _deinterlace = deinterlace;
    if (_mediaPlayer) {
        ijkmp_set_deinterlace(_mediaPlayer, deinterlace);
    } else {
        [self setPlayerOptionIntValue:deinterlace forKey:@"deinterlace"];
    }
}

- (int)deinterlace
{
    if (_mediaPlayer) {
        return ijkmp_get_deinterlace(_mediaPlayer);
    }
    return _deinterlace;
}

- (void)setMaxBufferSize:(int)maxBufferSize
{
    [self setPlayerOptionIntValue:maxBufferSize forKey:@"max-buffer-size"];
}

- (BOOL)switchVideoDecoder:(BOOL)hardware
{
    if (!_mediaPlayer)
        return NO;
        
    // 1. Set the option "videotoolbox_hwaccel"
    [self setPlayerOptionIntValue:hardware forKey:@"videotoolbox_hwaccel"];
    
    // 2. Reload the video stream/decoder (which internally caches current position and seeks)
    int r = ijkmp_reload_video_stream(_mediaPlayer);
    if (r <= 0) {
        return NO;
    }
    
    // Update monitor value immediately and refresh HUD!
    [self updateMonitor4VideoDecoder:hardware ? FFP_PROPV_DECODER_AVCODEC_HW : FFP_PROPV_DECODER_AVCODEC];
    if (self.shouldShowHudView && _hudCardView != nil) {
        [self refreshHudView];
    }
    
    return YES;
}

#if TARGET_OS_IOS || TARGET_OS_TV
#pragma mark app state changed

- (void)registerApplicationObserversWithOptions:(FSOptions *)options
{
    if (options.automaticallySetupAudioSession) {
        [_notificationManager addObserver:self
                                 selector:@selector(audioSessionInterrupt:)
                                     name:AVAudioSessionInterruptionNotification
                                   object:nil];
    }

    [_notificationManager addObserver:self
                             selector:@selector(applicationWillResignActive)
                                 name:UIApplicationWillResignActiveNotification
                               object:nil];

    [_notificationManager addObserver:self
                             selector:@selector(applicationDidEnterBackground)
                                 name:UIApplicationDidEnterBackgroundNotification
                               object:nil];

    [_notificationManager addObserver:self
                             selector:@selector(applicationDidBecomeActive)
                                 name:UIApplicationDidBecomeActiveNotification
                               object:nil];

    [_notificationManager addObserver:self
                             selector:@selector(applicationWillTerminate)
                                 name:UIApplicationWillTerminateNotification
                               object:nil];
}

- (void)unregisterApplicationObservers
{
    [_notificationManager removeAllObservers:self];
}

- (void)audioSessionInterrupt:(NSNotification *)notification
{
    int reason = [[[notification userInfo] valueForKey:AVAudioSessionInterruptionTypeKey] intValue];
    switch (reason) {
        case AVAudioSessionInterruptionTypeBegan: {
            av_log(NULL, AV_LOG_DEBUG, "audioSessionInterrupt: begin\n");
            switch (self.playbackState) {
                case FSPlayerPlaybackStatePaused:
                case FSPlayerPlaybackStateStopped:
                    _playingBeforeInterruption = NO;
                    break;
                default:
                    _playingBeforeInterruption = YES;
                    break;
            }
            if (_appPlaybackSuspended)
                _playingBeforeInterruption = _resumePlaybackOnForeground;
            // Preserve lifecycle resume intent during a system audio interruption.
            if (_mediaPlayer)
                ijkmp_pause(_mediaPlayer);
            @try {
                [[AVAudioSession sharedInstance] setActive:NO error:nil];
            } @catch (NSException *exception) {
                av_log(NULL, AV_LOG_ERROR, "failed to inactive AVAudioSession\n");
            }
            break;
        }
        case AVAudioSessionInterruptionTypeEnded: {
            av_log(NULL, AV_LOG_DEBUG, "audioSessionInterrupt: end\n");
            [[AVAudioSession sharedInstance] setActive:YES error:nil];
            if (_playingBeforeInterruption) {
                [self play];
            }
            break;
        }
    }
}

- (void)applicationWillResignActive
{
#if TARGET_OS_IOS
    if (@available(iOS 15.0, *)) {
        if (self.isPictureInPictureActive)
            return;
    }
#endif
    if (!_pauseOnBackgroundAndResumeOnForeground || _appPlaybackSuspended)
        return;

    _appPlaybackSuspended = YES;
    _resumePlaybackOnForeground = self.isPlaying || (!self.isPreparedToPlay && self.shouldAutoplay);
    self.shouldAutoplay = NO;
    // Bypass the public pause method: this pause preserves the user's play intent.
    if (_mediaPlayer)
        ijkmp_pause(_mediaPlayer);
    av_log(NULL, AV_LOG_INFO, "app lifecycle: paused player=%p time=%.3f resume=%d\n",
           _mediaPlayer, self.currentPlaybackTime, _resumePlaybackOnForeground);
}

- (void)applicationDidEnterBackground
{
    _enteredBackground = YES;
    [self applicationWillResignActive];
}

- (void)applicationDidBecomeActive
{
    BOOL wasInBackground = _enteredBackground;
    _enteredBackground = NO;
    [self resumePlaybackAfterAppSuspension:wasInBackground];
}

- (void)resumePlaybackAfterAppSuspension:(BOOL)wasInBackground
{
    if (!_appPlaybackSuspended)
        return;

    _appPlaybackSuspended = NO;
    BOOL resume = _resumePlaybackOnForeground;
    _resumePlaybackOnForeground = NO;
    if (!resume || !_mediaPlayer)
        return;

    // Queue recovery before resuming. Keep the player, clocks and displayed frame;
    // rebuilding the stream and seeking here can skip frames or clear the picture.
    if (wasInBackground)
        ijkmp_restart_video_decoder_from_keyframe(_mediaPlayer);
    self.shouldAutoplay = YES;
    av_log(NULL, AV_LOG_INFO, "app lifecycle: resuming player=%p time=%.3f\n",
           _mediaPlayer, self.currentPlaybackTime);
    _resumePlaybackAfterPrepare = !self.isPreparedToPlay;
    if (!_resumePlaybackAfterPrepare)
        [self play];
}

- (void)applicationWillTerminate
{
    [self applicationWillResignActive];
}

- (void)autoResumeOnForeground:(BOOL)enabled
{
    _pauseOnBackgroundAndResumeOnForeground = enabled;
    if (enabled && [UIApplication sharedApplication].applicationState != UIApplicationStateActive)
        [self applicationWillResignActive];
    else if (!enabled && _appPlaybackSuspended)
        [self applicationDidBecomeActive];
}

#endif

#if !TARGET_OS_TV

#pragma mark - Picture in Picture

- (BOOL)isPictureInPictureSupported
{
    if (![AVPictureInPictureController isPictureInPictureSupported]) {
        return NO;
    }
    UIView<FSVideoRenderingProtocol> *view = (UIView<FSVideoRenderingProtocol> *)self.view;
    return view != nil && [view respondsToSelector:@selector(preparePictureInPicture)];
}

/// 准备画中画内容层与控制器（幂等），失败返回 NO。
- (BOOL)preparePictureInPictureController
{
    if (!self.pictureInPictureEnabled || !_mediaPlayer) {
        return NO;
    }
    if (self.pipController) {
        self.pipDestroyOnStop = NO;
        return YES;
    }
    if (![self isPictureInPictureSupported]) {
        av_log(NULL, AV_LOG_WARNING, "FSPlayer: picture in picture is not supported\n");
        return NO;
    }
    UIView<FSVideoRenderingProtocol> *view = (UIView<FSVideoRenderingProtocol> *)self.view;
    if (![view preparePictureInPicture]) {
        av_log(NULL, AV_LOG_ERROR, "FSPlayer: render view can not prepare picture in picture content layer\n");
        return NO;
    }
    CALayer *contentLayer = [view pictureInPictureContentLayer];
    if (!contentLayer) {
        av_log(NULL, AV_LOG_ERROR, "FSPlayer: picture in picture content layer is nil\n");
        return NO;
    }
    AVPictureInPictureControllerContentSource *source =
        [[AVPictureInPictureControllerContentSource alloc] initWithSampleBufferDisplayLayer:(AVSampleBufferDisplayLayer *)contentLayer
                                                                          playbackDelegate:self];
    // 内容源自己留一份强引用：避免系统启动画中画时内容源已释放。
    self.pipContentSource = source;
    self.pipController = [[AVPictureInPictureController alloc] initWithContentSource:source];
    self.pipController.delegate = self;
#if TARGET_OS_IOS
    self.pipController.canStartPictureInPictureAutomaticallyFromInline = YES;
#endif
    // 进度由播放器维护，画中画窗口不限制用户拖拽方向
    self.pipController.requiresLinearPlayback = NO;
    av_log(NULL, AV_LOG_INFO, "FSPlayer: picture in picture controller prepared\n");
    // 控制器刚建好时同步一次时长/进度/播放状态，避免画中画窗口首次出现时时长为空。
    [self syncPictureInPicturePlaybackState];
    return self.pipController != nil;
}

- (BOOL)startPictureInPicture
{
    if (![self preparePictureInPictureController]) {
        return NO;
    }
    if (self.pipStartPending || self.isPictureInPictureActive) {
        return YES;
    }
    // 真机上，新控制器可能已报告 possible，但在创建它的同一轮主队列启动会被忽略。
    AVPictureInPictureController *controller = self.pipController;
    self.pipStartPending = YES;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!self.pipStartPending || controller != self.pipController) {
            return;
        }
        self.pipStartPending = NO;
        if (!self->_mediaPlayer || self.isPictureInPictureActive) {
            return;
        }
        if (!controller.isPictureInPicturePossible) {
            NSError *error = [NSError errorWithDomain:@"FSPlayer.PictureInPicture" code:1
                                             userInfo:@{NSLocalizedDescriptionKey: @"Picture in Picture is currently unavailable"}];
            [self pictureInPictureStateDidChange:NO error:error];
            return;
        }
        [self syncPictureInPicturePlaybackState];
        [controller startPictureInPicture];
    });
    return YES;
}

- (void)stopPictureInPicture
{
    self.pipStartPending = NO;
    if (self.pipController.isPictureInPictureActive || self.pipController.isPictureInPictureSuspended) {
        [self.pipController stopPictureInPicture];
    }
}

- (void)destroyPictureInPictureController
{
    self.pipStartPending = NO;
    if (self.isPictureInPictureActive || self.pipController.isPictureInPictureActive || self.pipController.isPictureInPictureSuspended) {
        self.pipDestroyOnStop = YES;
        [self stopPictureInPicture];
    } else {
        [self teardownPictureInPicture];
    }
}

/// 把当前播放进度与播放/暂停状态同步给画中画窗口。
/// AVKit 会缓存 AVPictureInPictureSampleBufferPlaybackDelegate 的返回值，必须调用
/// invalidatePlaybackState 才会重新查询时间轴与暂停状态；同时驱动内容层的
/// controlTimebase，使画中画窗口显示正确的进度/时长。需在主线程调用。
- (void)syncPictureInPicturePlaybackState
{
    if (!self.pipController) {
        return;
    }
    void (^work)(void) = ^{
        if (!self.pipController) {
            return;
        }
        UIView<FSVideoRenderingProtocol> *view = (UIView<FSVideoRenderingProtocol> *)self.view;
        if ([view respondsToSelector:@selector(updatePictureInPictureTimebaseWithTime:rate:)]) {
            [view updatePictureInPictureTimebaseWithTime:self.currentPlaybackTime
                                                    rate:self.isPlaying ? 1.0f : 0.0f];
        }
        [self.pipController invalidatePlaybackState];
    };
    if ([NSThread isMainThread]) {
        work();
    } else {
        dispatch_async(dispatch_get_main_queue(), work);
    }
}

// 保留旧版公开属性的 getter，兼容已经编译的宿主。
- (id)pictureInPictureController PIP_API_AVAILABLE
{
    return self.pipController;
}

- (void)teardownPictureInPicture
{
    self.isPictureInPictureActive = NO;
    self.pipStartPending = NO;
    self.pipDestroyOnStop = NO;
    self.pipController.delegate = nil;
    if (self.pipController.isPictureInPictureActive) {
        [self.pipController stopPictureInPicture];
    }
    self.pipController.contentSource = nil;
    self.pipContentSource = nil;
    self.pipController = nil;
}

- (void)pictureInPictureStateDidChange:(BOOL)active error:(nullable NSError *)error
{
    if (self.isPictureInPictureActive != active) {
        self.isPictureInPictureActive = active;
        UIView<FSVideoRenderingProtocol> *view = (UIView<FSVideoRenderingProtocol> *)self.view;
        if ([view respondsToSelector:@selector(setPictureInPictureActive:)]) {
            view.pictureInPictureActive = active;
        }
#if TARGET_OS_IOS
        if (!active && _enteredBackground)
            [self applicationWillResignActive];
#endif
    }
    if (!active && self.pipDestroyOnStop) {
        [self teardownPictureInPicture];
    }
    NSDictionary *userInfo = error ? @{FSPlayerPictureInPictureErrorUserInfoKey: error} : nil;
    [[NSNotificationCenter defaultCenter] postNotificationName:FSPlayerPictureInPictureStateDidChangeNotification
                                                        object:self
                                                      userInfo:userInfo];
}

#pragma mark AVPictureInPictureControllerDelegate

- (void)pictureInPictureControllerWillStartPictureInPicture:(AVPictureInPictureController *)pictureInPictureController PIP_API_AVAILABLE
{
    av_log(NULL, AV_LOG_INFO, "FSPlayer: picture in picture will start\n");
#if TARGET_OS_IOS
    // 退后台时 willResignActive 可能先于 AVKit，恢复当时由生命周期暂停的播放。
    [self resumePlaybackAfterAppSuspension:_enteredBackground];
#endif
    // 画中画窗口立即取内容层的画面，从这一刻开始持续喂帧
    [self pictureInPictureStateDidChange:YES error:nil];
}

- (void)pictureInPictureControllerDidStartPictureInPicture:(AVPictureInPictureController *)pictureInPictureController PIP_API_AVAILABLE
{
    av_log(NULL, AV_LOG_INFO, "FSPlayer: picture in picture did start\n");
    if (self.pipDestroyOnStop) {
        [self stopPictureInPicture];
    }
}

- (void)pictureInPictureController:(AVPictureInPictureController *)pictureInPictureController
    failedToStartPictureInPictureWithError:(NSError *)error PIP_API_AVAILABLE
{
    av_log(NULL, AV_LOG_ERROR, "FSPlayer: picture in picture failed to start:%s\n", [[error localizedDescription] UTF8String]);
    [self pictureInPictureStateDidChange:NO error:error];
}

- (void)pictureInPictureControllerWillStopPictureInPicture:(AVPictureInPictureController *)pictureInPictureController PIP_API_AVAILABLE
{
    av_log(NULL, AV_LOG_INFO, "FSPlayer: picture in picture will stop\n");
    UIView<FSVideoRenderingProtocol> *view = (UIView<FSVideoRenderingProtocol> *)self.view;
    if ([view respondsToSelector:@selector(pictureInPictureWillStop)]) {
        [view pictureInPictureWillStop];
    }
}

- (void)pictureInPictureControllerDidStopPictureInPicture:(AVPictureInPictureController *)pictureInPictureController PIP_API_AVAILABLE
{
    av_log(NULL, AV_LOG_INFO, "FSPlayer: picture in picture did stop\n");
    [self pictureInPictureStateDidChange:NO error:nil];
}

- (void)pictureInPictureController:(AVPictureInPictureController *)pictureInPictureController
    restoreUserInterfaceForPictureInPictureStopWithCompletionHandler:(void (^)(BOOL restored))completionHandler PIP_API_AVAILABLE
{
    av_log(NULL, AV_LOG_INFO, "FSPlayer: picture in picture restore user interface\n");
    // 界面层级由宿主管理：FSPlayer 是播放器对象而非 UIViewController，不能用它去
    // present 任何控制器（旧实现 `presentViewController:self` 会直接崩溃）。把恢复
    // 动作交给宿主回调，宿主恢复完界面后再回调 completionHandler。
    void (^handler)(void (^)(BOOL)) = self.pictureInPictureRestoreUIHandler;
    if (handler) {
        handler(completionHandler ?: ^(BOOL restored){});
    } else if (completionHandler) {
        // 宿主未提供恢复逻辑：直接告知系统完成，避免卡住画中画停止流程。
        completionHandler(YES);
    }
}

#pragma mark AVPictureInPictureSampleBufferPlaybackDelegate

- (void)pictureInPictureController:(AVPictureInPictureController *)pictureInPictureController setPlaying:(BOOL)playing PIP_API_AVAILABLE
{
    av_log(NULL, AV_LOG_INFO, "FSPlayer: picture in picture setPlaying:%d\n", (int)playing);
    if (playing) {
        [self play];
    } else {
        [self pause];
    }
}

- (CMTimeRange)pictureInPictureControllerTimeRangeForPlayback:(AVPictureInPictureController *)pictureInPictureController PIP_API_AVAILABLE
{
    NSTimeInterval duration = self.duration;
    if (duration > 0 && isfinite(duration)) {
        return CMTimeRangeMake(kCMTimeZero, CMTimeMakeWithSeconds(duration, 600));
    }
    // 直播/未知时长：不显示进度
    return kCMTimeRangeInvalid;
}

- (BOOL)pictureInPictureControllerIsPlaybackPaused:(AVPictureInPictureController *)pictureInPictureController PIP_API_AVAILABLE
{
    return ![self isPlaying];
}

- (void)pictureInPictureController:(AVPictureInPictureController *)pictureInPictureController
                    skipByInterval:(CMTime)skipInterval
                 completionHandler:(void (^)(void))completionHandler PIP_API_AVAILABLE
{
    NSTimeInterval interval = CMTimeGetSeconds(skipInterval);
    if (isfinite(interval) && interval != 0) {
        NSTimeInterval target = self.currentPlaybackTime + interval;
        NSTimeInterval duration = self.duration;
        if (duration > 0 && isfinite(duration)) {
            target = MAX(0.0, MIN(target, duration - 0.1));
        } else if (target < 0) {
            target = 0;
        }
        av_log(NULL, AV_LOG_INFO, "FSPlayer: picture in picture skip %.1fs to %.1fs\n", interval, target);
        self.currentPlaybackTime = target;
    }
    if (completionHandler) {
        completionHandler();
    }
}

- (void)pictureInPictureController:(AVPictureInPictureController *)pictureInPictureController
           didTransitionToRenderSize:(CMVideoDimensions)newRenderSize PIP_API_AVAILABLE
{
    av_log(NULL, AV_LOG_INFO, "FSPlayer: picture in picture render size:%dx%d\n", newRenderSize.width, newRenderSize.height);
}

- (BOOL)pictureInPictureControllerShouldProhibitBackgroundAudioPlayback:(AVPictureInPictureController *)pictureInPictureController PIP_API_AVAILABLE
{
    // 是否继续播放由播放器自己决定（画中画激活期间不会因进后台而暂停）
    return NO;
}

#endif

#pragma mark - exchange Selected Stream

- (void)exchangeSelectedStream:(int)streamIdx
{
    if (_mediaPlayer) {
        //通过seek解决切换内嵌字幕，内嵌音轨后不能立马生效问题
        long pst = ijkmp_get_current_position(_mediaPlayer);
        int r = ijkmp_set_stream_selected(_mediaPlayer, streamIdx, 1);
        if (r > 0) {
            ijkmp_seek_to(_mediaPlayer, pst);
        }
    }
}

- (void)closeCurrentStream:(NSString *)streamType
{
    if (!_mediaPlayer) {
        return;
    }
    NSDictionary *dic = self.monitor.mediaMeta;
    if (dic[streamType] != nil) {
        int streamIdx = [dic[streamType] intValue];
        if (streamIdx > -1) {
             ijkmp_set_stream_selected(_mediaPlayer,streamIdx,0);
        }
    }
}

- (void)setSubtitlePreference:(FSSubtitlePreference)subtitlePreference
{
    if (!FSSubtitlePreferenceIsEqual(&_subtitlePreference, &subtitlePreference)) {
        _subtitlePreference = subtitlePreference;
        
        if (!_mediaPlayer) {
            return;
        }
        ijkmp_set_subtitle_preference(_mediaPlayer, &subtitlePreference);
    }
}

#pragma mark set audio channel

- (void)setAudioChannel:(FSAudioChannel)config
{
    if (!_mediaPlayer) {
        return;
    }
    ijkmp_set_property_int64(_mediaPlayer, FFP_PROP_INT64_CHANNEL_CONFIG, config);
}

- (FSAudioChannel)getAudioChanne
{
    if (!_mediaPlayer) {
        return FSAudioChannelStereo;
    }
    return (int)ijkmp_get_property_int64(_mediaPlayer, FFP_PROP_INT64_CHANNEL_CONFIG, FSAudioChannelStereo);
}

- (NSArray <NSString *> *)getInputFormatExtensions
{
    if (!_mediaPlayer) {
        return nil;
    }
    const char *exts = ijkmp_get_iformat_extensions(_mediaPlayer);
    if (exts) {
        return [[NSString stringWithCString:exts encoding:NSUTF8StringEncoding] componentsSeparatedByString:@","];
    }
    return nil;
}

#pragma mark record video

- (int)startFastRecord:(NSString *)filePath
{
    if (!_mediaPlayer)
        return -1000;
    return ijkmp_start_fast_record(_mediaPlayer, [filePath UTF8String]);
}

- (int)stopFastRecord
{
    return ijkmp_stop_fast_record(_mediaPlayer);
}

- (int)startExactRecord:(NSString *)filePath
{
    if (!_mediaPlayer)
        return -1000;
    return ijkmp_start_exact_record(_mediaPlayer, [filePath UTF8String]);
}

- (int)stopExactRecord
{
    if (!_mediaPlayer) {
        return -1000;
    }
    return ijkmp_stop_exact_record(_mediaPlayer);
}

- (float)currentVMDiff
{
    if (!_mediaPlayer)
        return 0;
    return ijkmp_get_property_float(_mediaPlayer, FFP_PROP_FLOAT_VMDIFF, .0f);
}

- (NSURL *)contentURL
{
    if ([self.content hasPrefix:@"/"]) {
        return [NSURL fileURLWithPath:self.content];
    }
    NSURL *url = [NSURL URLWithString:self.content];
    if (!url && self.content) {
        NSString *escaped = [self.content stringByAddingPercentEncodingWithAllowedCharacters:[NSCharacterSet URLQueryAllowedCharacterSet]];
        if (escaped) {
            url = [NSURL URLWithString:escaped];
        }
    }
    return url;
}

@end
