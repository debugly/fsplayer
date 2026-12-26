/*
 * FSOptions.h
 *
 * Copyright (c) 2013-2015 Bilibili
 * Copyright (c) 2013-2015 Zhang Rui <bbcallen@gmail.com>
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

#import <Foundation/Foundation.h>

typedef enum FSOptionCategory {
    kIJKFFOptionCategoryFormat = 1,
    kIJKFFOptionCategoryCodec  = 2,
    kIJKFFOptionCategorySws    = 3,
    kIJKFFOptionCategoryPlayer = 4,
    kIJKFFOptionCategorySwr    = 5,
} FSOptionCategory;

struct IjkMediaPlayer;

NS_ASSUME_NONNULL_BEGIN

@interface FSOptions : NSObject

+ (FSOptions *)optionsByDefault;
+ (NSString *)defaultUserAgent;

- (void)applyTo:(struct IjkMediaPlayer *)mediaPlayer;

- (void)setOptionValue:(NSString * _Nullable)value
                forKey:(NSString *)key
            ofCategory:(FSOptionCategory)category;

- (void)setOptionIntValue:(int64_t)value
                   forKey:(NSString *)key
               ofCategory:(FSOptionCategory)category;


- (void)setFormatOptionValue:       (NSString * _Nullable)value forKey:(NSString *)key;
- (void)setCodecOptionValue:        (NSString * _Nullable)value forKey:(NSString *)key;
- (void)setSwsOptionValue:          (NSString * _Nullable)value forKey:(NSString *)key;
- (void)setPlayerOptionValue:       (NSString * _Nullable)value forKey:(NSString *)key;

- (void)setFormatOptionIntValue:    (int64_t)value forKey:(NSString *)key;
- (void)setCodecOptionIntValue:     (int64_t)value forKey:(NSString *)key;
- (void)setSwsOptionIntValue:       (int64_t)value forKey:(NSString *)key;
- (void)setPlayerOptionIntValue:    (int64_t)value forKey:(NSString *)key;

- (NSString * _Nullable)formatOptionValueForKey:(NSString *)key;

+ (NSString * _Nullable)systemHTTPProxyForURL:(NSURL *)url;
+ (NSString * _Nullable)systemHTTPProxyForURL:(NSURL *)url fromSettings:(NSDictionary * _Nullable)settings;

@property(nonatomic) BOOL showHudView;
//append extra protocol whitelist
@property(nonatomic, copy) NSString *protocolWhitelist;
/// 是否自动使用系统 HTTP/HTTPS 代理（未手动设置 format-opt `http_proxy` 时生效）。默认 NO。
@property(nonatomic) BOOL useSystemProxy;
//setup audio session use AVAudioSessionCategoryPlayback, observer and handle interrupt event on iOS platform
@property(nonatomic) BOOL automaticallySetupAudioSession;
#if !TARGET_OS_TV
/// 创建播放器前设置。默认 NO，prepare 和 start 均返回 NO。设为 YES 仅开放画中画接口。
@property(nonatomic) BOOL pictureInPictureEnabled;
#endif
//default is 0, when the value is 0, it is not turned on.
@property(nonatomic) NSTimeInterval currentPlaybackTimeNotificationInterval;

@end
NS_ASSUME_NONNULL_END
