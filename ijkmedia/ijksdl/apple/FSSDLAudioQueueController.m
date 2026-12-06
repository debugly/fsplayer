/*
 * FSSDLAudioQueueController.m
 *
 * Copyright (c) 2013-2014 Bilibili
 * Copyright (c) 2013-2014 Zhang Rui <bbcallen@gmail.com>
 * Copyright (c) 2019 debugly <qianlongxu@gmail.com>
 *
 * based on https://github.com/kolyvan/kxmovie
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

#import "FSSDLAudioQueueController.h"
#import "FSSDLAudioKit.h"
#import "ijksdl_log.h"
#import <AVFoundation/AVFoundation.h>
#include "ijksdl/ijksdl_aout.h"

#define kIJKAudioQueueNumberBuffers (3)

@interface FSSDLAudioQueueWeakHolder : NSObject
@property (nonatomic, weak) FSSDLAudioQueueController *controller;
@end

@implementation FSSDLAudioQueueWeakHolder
- (void)dealloc {
    ALOGD("FSSDLAudioQueueWeakHolder dealloc\n");
}
@end

@implementation FSSDLAudioQueueController {
    AudioQueueRef _audioQueueRef;
    AudioQueueBufferRef _audioQueueBufferRefArray[kIJKAudioQueueNumberBuffers];
    _Atomic(BOOL) _isPaused;
    _Atomic(BOOL) _isStopped;
    
    volatile BOOL _isAborted;
    NSRecursiveLock *_lock;
    
    __weak FSSDLAudioQueueWeakHolder *_weakHolder;
}
@synthesize automaticallySetupAudioSession = _automaticallySetupAudioSession;

- (BOOL)isSupportAudioSpec:(FSAudioSpec *)aSpec err:(NSError *__autoreleasing *)outErr
{
    if (aSpec == NULL) {
        if (outErr) {
            *outErr = [NSError errorWithDomain:@"fsplayer.audioqueue" code:1 userInfo:@{NSLocalizedDescriptionKey:@"Spec is nil"}];
        }
        return NO;
    }
    
    if (aSpec.format != FSAudioSpecS16) {
        if (outErr) *outErr = [NSError errorWithDomain:@"fsplayer.audioqueue" code:2 userInfo:@{NSLocalizedDescriptionKey:[NSString stringWithFormat:@"unsupported format %d", (int)aSpec.format]}];
        return NO;
    }
    
    if (aSpec.channels > 2) {
        if (outErr) *outErr = [NSError errorWithDomain:@"fsplayer.audioqueue" code:3 userInfo:@{NSLocalizedDescriptionKey:[NSString stringWithFormat:@"unsupported channels %d", (int)aSpec.channels]}];
        return NO;
    }
    
    /* Get the current format */
    AudioStreamBasicDescription streamDescription = {0};
    FSSDLGetAudioStreamBasicDescriptionFromSpec(aSpec, &streamDescription);
    
    FSSDLCalculateAudioSpec(aSpec);
    
    if (aSpec.size == 0) {
        if (outErr) *outErr = [NSError errorWithDomain:@"fsplayer.audioqueue" code:4 userInfo:@{NSLocalizedDescriptionKey:[NSString stringWithFormat:@"unexcepted audio spec size,format %d,channels %d,samples %d", (int)aSpec.format, (int)aSpec.channels,(int)aSpec.samples]}];
        return NO;
    }
    
    FSSDLAudioQueueWeakHolder *weakHolder = [[FSSDLAudioQueueWeakHolder alloc] init];
    weakHolder.controller = self;
    
    // WeakHolder引用计数+1
    void *retainWeakHolder = (void *)CFRetain((__bridge CFTypeRef)weakHolder);
    /* Set the desired format */
    AudioQueueRef audioQueueRef;
    OSStatus status = AudioQueueNewOutput(&streamDescription,
                                          FSSDLAudioQueueOuptutCallback,
                                          retainWeakHolder,
                                          NULL,
                                          kCFRunLoopCommonModes,
                                          0,
                                          &audioQueueRef);
    if (status != noErr) {
        CFRelease(retainWeakHolder);
        if (outErr) *outErr = [NSError errorWithDomain:@"fsplayer.audioqueue" code:5 userInfo:@{NSLocalizedDescriptionKey:[NSString stringWithFormat:@"AudioQueueNewOutput failed:%d",status]}];
        return NO;
    }
    
    UInt32 propValue = 1;
    AudioQueueSetProperty(audioQueueRef, kAudioQueueProperty_EnableTimePitch, &propValue, sizeof(propValue));
    propValue = 1;
    AudioQueueSetProperty(audioQueueRef, kAudioQueueProperty_TimePitchBypass, &propValue, sizeof(propValue));
    propValue = kAudioQueueTimePitchAlgorithm_Spectral;
    AudioQueueSetProperty(audioQueueRef, kAudioQueueProperty_TimePitchAlgorithm, &propValue, sizeof(propValue));
    
    _isPaused = YES;
    for (int i = 0; i < kIJKAudioQueueNumberBuffers; i++) {
        AudioQueueBufferRef buffer = NULL;
        status = AudioQueueAllocateBuffer(audioQueueRef, aSpec.size, &buffer);
        if (status == noErr && (!buffer || !buffer->mAudioData))
            status = kAudioQueueErr_InvalidBuffer;
        if (status == noErr) {
            buffer->mAudioDataByteSize = aSpec.size;
            memset(buffer->mAudioData, 0, aSpec.size);
            status = AudioQueueEnqueueBuffer(audioQueueRef, buffer, 0, NULL);
        }
        if (status != noErr) {
            if (outErr) *outErr = [NSError errorWithDomain:@"fsplayer.audioqueue" code:7 userInfo:@{NSLocalizedDescriptionKey:[NSString stringWithFormat:@"AudioQueue buffer setup failed:%d",status]}];
            goto fail;
        }
        _audioQueueBufferRefArray[i] = buffer;
    }

    _spec = aSpec;
    _isStopped = NO;
    status = AudioQueueStart(audioQueueRef, NULL);
    _isPaused = status != noErr;
#if TARGET_OS_IOS
    // iOS can deny playback while prepare finishes in the background. Keep
    // the negotiated format and buffers so play can start this queue on resume.
    if (status == AVAudioSessionErrorCodeCannotStartPlaying ||
        status == AVAudioSessionErrorCodeUnspecified) {
        ALOGW("AudioQueueStart deferred (%d)\n", (int)status);
        status = noErr;
    }
#endif
    if (status != noErr) {
        if (outErr) *outErr = [NSError errorWithDomain:@"fsplayer.audioqueue" code:6 userInfo:@{NSLocalizedDescriptionKey:[NSString stringWithFormat:@"AudioQueueStart failed:%d",status]}];
        goto fail;
    }

    _lock = [[NSRecursiveLock alloc] init];
    _weakHolder = weakHolder;
    _audioQueueRef = audioQueueRef;
    
    return YES;

fail:
    AudioQueueDispose(audioQueueRef, true);
    CFRelease(retainWeakHolder);
    _spec = nil;
    return NO;
}

- (void)dealloc
{
    [self close];
}

- (void)play
{
    [self synchronized:^{
        if (!_audioQueueRef) {
            return;
        }
        if (_isStopped) {
            return;
        }
        
        if (self.spec.callback) {
            self.spec.callback(self.spec.userdata, NULL, 0);
        }
        
#if TARGET_OS_IOS
        if (_automaticallySetupAudioSession) {
            NSError *error = nil;
            [[AVAudioSession sharedInstance] setActive:YES error:&error];
            if (error) {
                NSString *msg = [error localizedDescription];
                if (!msg) {
                    msg = @"unknown";
                }
                ALOGE("AVAudioSession.setActive(YES) failed: %s\n", [msg UTF8String]);
            }
        }
#endif
        OSStatus status = AudioQueueStart(_audioQueueRef, NULL);
        _isPaused = status != noErr;
        if (status != noErr) {
            ALOGE("AudioQueueStart failed (%d)\n", (int)status);
        }
    }];
}

- (void)pause
{
    [self synchronized:^{
        if (!_audioQueueRef) {
            return;
        }
        if (_isStopped) {
            return;
        }
        
        _isPaused = YES;
        OSStatus status = AudioQueuePause(_audioQueueRef);
        if (status != noErr) {
            ALOGE("AudioQueuePause failed (%d)\n", (int)status);
        }
    }];
}

- (void)flush
{
    [self synchronized:^{
        if (!_audioQueueRef) {
            return;
        }
        if (_isStopped) {
            return;
        }
        
        if (_isPaused == YES) {
            for (int i = 0; i < kIJKAudioQueueNumberBuffers; i++)
            {
                if (_audioQueueBufferRefArray[i] && _audioQueueBufferRefArray[i]->mAudioData) {
                    _audioQueueBufferRefArray[i]->mAudioDataByteSize = _spec.size;
                    memset(_audioQueueBufferRefArray[i]->mAudioData, 0, _spec.size);
                }
            }
        } else {
            AudioQueueFlush(_audioQueueRef);
        }
    }];
}

- (void)stop
{
    [self synchronized:^{
        if (!_audioQueueRef) {
            return;
        }
        if (_isStopped) {
            return;
        }
        _isStopped = YES;
        
        // do not lock AudioQueueStop, or may be run into deadlock
        AudioQueueStop(_audioQueueRef, true);
        AudioQueueDispose(_audioQueueRef, true);
    }];
}

- (void)close
{
    [self stop];
    
    [self synchronized:^{
        _audioQueueRef = nil;
        
        if (_weakHolder) {
            CFRelease((__bridge CFTypeRef)_weakHolder);
            _weakHolder = nil;
        }
    }];
}

- (void)setPlaybackRate:(float)playbackRate
{
    [self synchronized:^{
        if (!_audioQueueRef) {
            return;
        }
        if (fabsf(playbackRate - 1.0f) <= 0.000001) {
            UInt32 propValue = 1;
            AudioQueueSetProperty(_audioQueueRef, kAudioQueueProperty_TimePitchBypass, &propValue, sizeof(propValue));
            AudioQueueSetParameter(_audioQueueRef, kAudioQueueParam_PlayRate, 1.0f);
        } else {
            UInt32 propValue = 0;
            AudioQueueSetProperty(_audioQueueRef, kAudioQueueProperty_TimePitchBypass, &propValue, sizeof(propValue));
            AudioQueueSetParameter(_audioQueueRef, kAudioQueueParam_PlayRate, playbackRate);
        }
    }];
}

- (void)setPlaybackVolume:(float)playbackVolume
{
    [self synchronized:^{
        if (!_audioQueueRef) {
            return;
        }
        float aq_volume = playbackVolume;
        if (fabsf(aq_volume - 1.0f) <= 0.000001) {
            AudioQueueSetParameter(_audioQueueRef, kAudioQueueParam_Volume, 1.f);
        } else {
            AudioQueueSetParameter(_audioQueueRef, kAudioQueueParam_Volume, aq_volume);
        }
    }];
}

- (double)get_latency_seconds
{
    return ((double)(kIJKAudioQueueNumberBuffers)) * _spec.samples / _spec.freq;
}

- (void)synchronized:(NS_NOESCAPE void(^)(void))work
{
    [_lock lock];
    work();
    [_lock unlock];
}

static void FSSDLAudioQueueOuptutCallback(void * inUserData, AudioQueueRef inAQ, AudioQueueBufferRef inBuffer) {
    @autoreleasepool {
        if (inUserData == NULL || inAQ == NULL || inBuffer == NULL) {
            return;
        }
        
        FSSDLAudioQueueWeakHolder *weakHolder = (__bridge FSSDLAudioQueueWeakHolder *)inUserData;
        FSSDLAudioQueueController *aqController = weakHolder.controller;
        if (!aqController) {
            return;
        }
        if (aqController->_isPaused || aqController->_isStopped) {
            memset(inBuffer->mAudioData, aqController.spec.silence, inBuffer->mAudioDataByteSize);
        } else {
            if (*aqController.spec.callback != NULL) {
                (*aqController.spec.callback)(aqController.spec.userdata, inBuffer->mAudioData, inBuffer->mAudioDataByteSize);
            }
        }
        
        AudioQueueEnqueueBuffer(inAQ, inBuffer, 0, NULL);
    }
}

@end
