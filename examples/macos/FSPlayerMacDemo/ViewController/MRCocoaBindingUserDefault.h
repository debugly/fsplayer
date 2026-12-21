//
//  MRCocoaBindingUserDefault.h
//  FSPlayerMacDemo
//
//  Created by debugly on 2024/1/25.
//  Copyright © 2024 FSPlayer Mac. All rights reserved.
//

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN
@class NSColor;
@interface MRCocoaBindingUserDefault : NSObject

+ (void)initUserDefaults;
+ (void)resetAll;

+ (void)setValue:(id)value forKey:(NSString *)key;
+ (void)resetValueForKey:(NSString *)key;
+ (id)anyForKey:(NSString *)key;
+ (BOOL)boolForKey:(NSString *)key;
+ (NSString *)stringForKey:(NSString *)key;
+ (MRCocoaBindingUserDefault *)sharedDefault;
//block BOOL means after invoke wheather stop ovserve and remove the observer
- (void)onChange:(void(^)(id,BOOL*))observer forKey:(NSString *)key;
- (void)onChange:(void(^)(id,BOOL*))observer forKey:(NSString *)key init:(BOOL)init;
@end

@interface MRCocoaBindingUserDefault (util)

+ (float)volume;
+ (void)setVolume:(float)aVolume;

+ (float)playback_speed;
+ (void)setPlayback_speed:(float)speed;

+ (NSURL *)snapshotDirectoryURL;
+ (void)setSnapshotDirectoryURL:(NSURL *)url;

+ (NSURL *)recordDirectoryURL;
+ (void)setRecordDirectoryURL:(NSURL *)url;
+ (NSArray<NSString *> *)recordSupportedFormats;
+ (int)record_format;
+ (NSString *)record_format_string;
+ (int)record_method;
+ (BOOL)record_method_is_exact;

+ (void)clearAllPlaybackHistory;

+ (NSArray *)savedPlaylist;
+ (void)setSavedPlaylist:(nullable NSArray *)playlist;
+ (nullable NSString *)savedPlayingURL;
+ (void)setSavedPlayingURL:(nullable NSString *)url;

+ (NSString *)log_level;

+ (float)color_adjust_brightness;
+ (float)color_adjust_saturation;
+ (float)color_adjust_contrast;

+ (int)picture_fill_mode;
+ (int)picture_wh_ratio;
+ (int)picture_ratate_mode;
+ (int)picture_flip_mode;

+ (BOOL)copy_hw_frame;
+ (BOOL)use_hw;
+ (void)setUse_hw:(BOOL)use_hw;
+ (BOOL)open_hdr;

+ (BOOL)accurate_seek;
+ (BOOL)seek_in_buffer;
+ (int)seek_step;
+ (int)lock_screen_ratio;
+ (int)play_from_history;

+ (int)open_gzip;
+ (int)use_dns_cache;
+ (int)dns_cache_period;

+ (NSString *)FontName;
+ (void)setFontName:(NSString *)font_name;
+ (float)subtitle_scale;
+ (int)subtitle_bottom_margin;
+ (float)subtitle_delay;
+ (float)Outline;
+ (NSColor *)PrimaryColour;
+ (NSColor *)SecondaryColour;
+ (NSColor *)BackColour;
+ (NSColor *)OutlineColour;
+ (int)force_override;
+ (NSString *)custom_style;

+ (float)audio_delay;
+ (int)deinterlace;
+ (void)setDeinterlace:(int)deinterlace;
+ (NSString *)overlay_format;
+ (int)snapshot_type;

@end

NS_ASSUME_NONNULL_END
