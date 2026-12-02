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

@property(nonatomic) BOOL showHudView;
//append extra protocol whitelist
@property(nonatomic, copy) NSString *protocolWhitelist;
//setup audio session use AVAudioSessionCategoryPlayback, observer and handle interrupt event on iOS platform
@property(nonatomic) BOOL automaticallySetupAudioSession;
#if !TARGET_OS_TV
/// 控制器在首次调用 startPictureInPicture 时创建。默认 NO，手动会话结束后释放控制器。
/// 创建播放器前设为 YES 可保留该控制器，允许 iOS 在后续切到后台时自动进入画中画。
@property(nonatomic) BOOL allowsAutomaticPictureInPicture;
#endif
//default is 0, when the value is 0, it is not turned on.
@property(nonatomic) NSTimeInterval currentPlaybackTimeNotificationInterval;

@end
NS_ASSUME_NONNULL_END
