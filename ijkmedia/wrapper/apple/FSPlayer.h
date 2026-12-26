/*
 * FSPlayer.h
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

#import <FSPlayer/FSMediaPlayback.h>
#import <FSPlayer/FSMonitor.h>
#import <FSPlayer/FSOptions.h>
#import <FSPlayer/FSVideoOutputProtocol.h>
#import <FSPlayer/FSAudioRenderingProtocol.h>

// media meta
#define FS_KEY_FORMAT               @"format"
#define FS_KEY_DURATION_US          @"duration_us"
#define FS_KEY_START_US             @"start_us"
#define FS_KEY_BITRATE              @"bitrate"
#define FS_KEY_ENCODER              @"encoder"
#define FS_KEY_MINOR_VER            @"minor_version"
#define FS_KEY_COMPATIBLE_BRANDS    @"compatible_brands"
#define FS_KEY_MAJOR_BRAND          @"major_brand"
#define FS_KEY_LYRICS               @"LYRICS"
#define FS_KEY_ARTIST               @"artist"
#define FS_KEY_ALBUM                @"album"
#define FS_KEY_TYER                 @"TYER"
//icy header
#define FS_KEY_ICY_BR               @"icy-br"
#define FS_KEY_ICY_DESC             @"icy-description"
#define FS_KEY_ICY_GENRE            @"icy-genre"
#define FS_KEY_ICY_NAME             @"icy-name"
#define FS_KEY_ICY_PUB              @"icy-pub"
#define FS_KEY_ICY_URL              @"icy-url"
//icy meta
#define FS_KEY_ICY_ST               @"StreamTitle"
#define FS_KEY_ICY_SU               @"StreamUrl"

// stream meta
#define FS_KEY_STREAM_TYPE          @"type"
#define FS_VAL_TYPE__VIDEO          @"video"
#define FS_VAL_TYPE__AUDIO          @"audio"
#define FS_VAL_TYPE__SUBTITLE       @"timedtext"
#define FS_VAL_TYPE__UNKNOWN        @"unknown"

#define FS_KEY_CODEC_NAME           @"codec_name"
#define FS_KEY_CODEC_PROFILE        @"codec_profile"
#define FS_KEY_CODEC_LONG_NAME      @"codec_long_name"
#define FS_KEY_STREAM_IDX           @"stream_idx"

// stream: video
#define FS_KEY_WIDTH                @"width"
#define FS_KEY_HEIGHT               @"height"
#define FS_KEY_FPS_NUM              @"fps_num"
#define FS_KEY_FPS_DEN              @"fps_den"
#define FS_KEY_TBR_NUM              @"tbr_num"
#define FS_KEY_TBR_DEN              @"tbr_den"
#define FS_KEY_SAR_NUM              @"sar_num"
#define FS_KEY_SAR_DEN              @"sar_den"

// stream: audio
#define FS_KEY_SAMPLE_RATE          @"sample_rate"
#define FS_KEY_DESCRIBE             @"describe"
//audio meta also has "title" and "language" key
//#define FS_KEY_TITLE          @"title"
//#define FS_KEY_LANGUAGE       @"language"

// stream: subtitle
#define FS_KEY_TITLE                @"title"
#define FS_KEY_LANGUAGE             @"language"
#define FS_KEY_EX_SUBTITLE_URL      @"ex_subtile_url"
#define FS_KEY_STREAMS              @"streams"

typedef enum FSLogLevel {
    FS_LOG_UNKNOWN = 0,
    FS_LOG_DEFAULT = 1,
    FS_LOG_VERBOSE = 2,
    FS_LOG_DEBUG   = 3,
    FS_LOG_INFO    = 4,
    FS_LOG_WARN    = 5,
    FS_LOG_ERROR   = 6,
    FS_LOG_FATAL   = 7,
    FS_LOG_SILENT  = 8,
} FSLogLevel;

NS_ASSUME_NONNULL_BEGIN
@interface FSPlayer : NSObject <FSMediaPlayback>

- (id)initWithContentURL:(NSURL *)aUrl
             withOptions:(FSOptions * _Nullable)options __deprecated_msg("Use -initWithContent:options: instead");

- (id)initWithMoreContent:(NSURL *)aUrl
              withOptions:(FSOptions * _Nullable)options
               withGLView:(UIView<FSVideoOutputProtocol> * _Nullable)glView __deprecated_msg("Use -initWithContent:options:videoRendering instead");

- (id)initWithMoreContent:(NSURL *)aUrl
              withOptions:(FSOptions * _Nullable)options
        withViewRendering:(UIView<FSVideoOutputProtocol> * _Nullable)videoRendering
       withAudioRendering:(id<FSAudioRenderingProtocol> _Nullable)audioRendering __deprecated_msg("Use -initWithContent:options:videoRendering:audioRendering instead");

- (id)initWithContent:(NSString *)content
              options:(FSOptions * _Nullable)options;

- (id)initWithContent:(NSString *)content
              options:(FSOptions * _Nullable)options
       videoRendering:(UIView<FSVideoOutputProtocol> * _Nullable)videoRendering;

- (id)initWithContent:(NSString *)content
              options:(FSOptions * _Nullable)options
        videoRendering:(UIView<FSVideoOutputProtocol> * _Nullable)videoRendering
       audioRendering:(id<FSAudioRenderingProtocol> _Nullable)audioRendering;

- (void)prepareToPlay;
- (void)play;
- (void)pause;
- (void)stop;
- (BOOL)isPlaying;
- (int64_t)trafficStatistic;
- (float)dropFrameRate;
- (int)dropFrameCount;
- (void)setHudValue:(NSString * _Nullable)value forKey:(NSString *)key;

+ (void)setLogReport:(BOOL)preferLogReport;
+ (void)setLogLevel:(FSLogLevel)logLevel;
+ (FSLogLevel)getLogLevel;
+ (void)setLogHandler:(void (^_Nullable)(FSLogLevel level,  NSString * _Nonnull tag,  NSString * _Nonnull msg))handler;

+ (NSDictionary *)supportedDecoders;
+ (BOOL)isHardwareDecodeSupportedForHEVC;
///1.0.7
+ (NSString *)playerVersion;
///n7.1.3-32-g23d663f
+ (NSString *)ffmpegVersion;

@property(nonatomic, readonly) CGFloat fpsInMeta;
@property(nonatomic, readonly) CGFloat fpsAtOutput;
@property(nonatomic) BOOL shouldShowHudView;
@property(nonatomic) int deinterlace;
//when sampleSize is -1,the samples is NULL,means needs reset and refresh ui.
@property(nonatomic, copy) void (^audioSamplesCallback)(int16_t * _Nullable samples, int sampleSize, int sampleRate, int channels);

- (NSDictionary *)allHudItem;

- (void)setOptionValue:(NSString *)value
                forKey:(NSString *)key
            ofCategory:(FSOptionCategory)category;

- (void)setOptionIntValue:(int64_t)value
                   forKey:(NSString *)key
               ofCategory:(FSOptionCategory)category;

- (void)setFormatOptionValue:       (NSString *)value forKey:(NSString *)key;
- (void)setCodecOptionValue:        (NSString *)value forKey:(NSString *)key;
- (void)setSwsOptionValue:          (NSString *)value forKey:(NSString *)key;
- (void)setPlayerOptionValue:       (NSString *)value forKey:(NSString *)key;

- (void)setFormatOptionIntValue:    (int64_t)value forKey:(NSString *)key;
- (void)setCodecOptionIntValue:     (int64_t)value forKey:(NSString *)key;
- (void)setSwsOptionIntValue:       (int64_t)value forKey:(NSString *)key;
- (void)setPlayerOptionIntValue:    (int64_t)value forKey:(NSString *)key;

@property (nonatomic, retain, nullable) id<FSMediaUrlOpenDelegate> segmentOpenDelegate;
@property (nonatomic, retain, nullable) id<FSMediaUrlOpenDelegate> tcpOpenDelegate;
@property (nonatomic, retain, nullable) id<FSMediaUrlOpenDelegate> httpOpenDelegate;
@property (nonatomic, retain, nullable) id<FSMediaUrlOpenDelegate> liveOpenDelegate;
@property (nonatomic, retain, nullable) id<FSMediaNativeInvokeDelegate> nativeInvokeDelegate;

- (void)didShutdown;

#pragma mark Picture in Picture

#if !TARGET_OS_TV
/// 是否支持画中画：需要 iOS 15.0+/macOS 12.0+、系统与设备支持画中画，
/// 并且当前渲染视图（默认 FSMetalView）提供画中画内容层。独立于 FSOptions.pictureInPictureEnabled。
- (BOOL)isPictureInPictureSupported PIP_API_AVAILABLE;
/// 画中画当前是否激活；进入/退出/启动失败都会发
/// FSPlayerPictureInPictureStateDidChangeNotification。
@property (nonatomic, readonly) BOOL isPictureInPictureActive PIP_API_AVAILABLE;
/// 在主线程预备内容源及控制器，不打开小窗。重复调用可复用控制器。
/// 要启用后台自动画中画，可在播放视图已显示后调用，建议在首帧就绪时调用。
- (BOOL)preparePictureInPictureController PIP_API_AVAILABLE;
/// 在主线程取消待启动请求并销毁控制器。小窗已打开时先退出，待停止回调时释放。
- (void)destroyPictureInPictureController PIP_API_AVAILABLE;
/// 在主线程请求进入画中画，首次调用会按需准备控制器。返回 YES 表示已受理请求，
/// 进入或异步启动失败通过 FSPlayerPictureInPictureStateDidChangeNotification 通知。
- (BOOL)startPictureInPicture PIP_API_AVAILABLE;
/// 退出画中画并保留控制器。宿主可在退出通知中调用 destroyPictureInPictureController。
- (void)stopPictureInPicture PIP_API_AVAILABLE;
/// 系统请求从画中画恢复 App 界面（用户点了画中画窗口的“返回 App”按钮）时回调。
/// 宿主应在此恢复自己的播放器界面（例如重新 present 播放页），恢复完成后调用
/// completionHandler(YES)。未设置时 FSPlayer 直接调用 completionHandler(YES)，不做
/// 任何界面操作。FSPlayer 不是 UIViewController，不应、也无法代替宿主管理界面层级。
@property (nonatomic, copy, nullable) void (^pictureInPictureRestoreUIHandler)(void (^completionHandler)(BOOL restored)) PIP_API_AVAILABLE;
#endif

@property (nonatomic, readonly) FSMonitor *monitor;

@end
NS_ASSUME_NONNULL_END
