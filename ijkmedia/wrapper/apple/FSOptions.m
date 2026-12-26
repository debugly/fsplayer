/*
 * FSOptions.m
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

#import "FSOptions.h"
#import <CFNetwork/CFNetwork.h>
#include "ijkplayer/apple/ijkplayer_apple.h"
#include "libavutil/dict.h"

#define FS_DEFAULT_WHITELIST @"concat,http,tcp,https,crypto,tls,file,bluray,smb2,dvd,rtmp,rtsp,rtp,srtp,udp"

@implementation FSOptions {
    NSMutableDictionary *_optionCategories;
    NSMutableDictionary *_playerOptions;
    NSMutableDictionary *_formatOptions;
    NSMutableDictionary *_codecOptions;
    NSMutableDictionary *_swsOptions;
    NSMutableDictionary *_swrOptions;
}

+ (NSString *)defaultUserAgent
{
    return @"fsplayer";
}

+ (FSOptions *)optionsByDefault
{
    FSOptions *options = [[FSOptions alloc] init];

    [options setPlayerOptionIntValue:30     forKey:@"max-fps"];
    [options setPlayerOptionIntValue:0      forKey:@"framedrop"];
    [options setPlayerOptionIntValue:3      forKey:@"video-pictq-size"];
    
    [options setFormatOptionIntValue:0                  forKey:@"auto_convert"];
    [options setFormatOptionIntValue:1                  forKey:@"reconnect"];
    [options setFormatOptionIntValue:30 * 1000 * 1000   forKey:@"timeout"];
    //the user-agent option is deprecated, please use user_agent option
    [options setFormatOptionValue:[self defaultUserAgent] forKey:@"user_agent"];
    //set default whitelist
    [options setFormatOptionValue:FS_DEFAULT_WHITELIST forKey:@"protocol_whitelist"];
    
    options.showHudView = NO;
    options.useSystemProxy = NO;
    
    options.automaticallySetupAudioSession = YES;
    options.currentPlaybackTimeNotificationInterval = 0;
    return options;
}

- (id)init
{
    self = [super init];
    if (self) {
        _playerOptions      = [[NSMutableDictionary alloc] init];
        _formatOptions      = [[NSMutableDictionary alloc] init];
        _codecOptions       = [[NSMutableDictionary alloc] init];
        _swsOptions         = [[NSMutableDictionary alloc] init];
        _swrOptions         = [[NSMutableDictionary alloc] init];

        _optionCategories   = [[NSMutableDictionary alloc] init];
        _optionCategories[@(FSMP_OPT_CATEGORY_PLAYER)] = _playerOptions;
        _optionCategories[@(FSMP_OPT_CATEGORY_FORMAT)] = _formatOptions;
        _optionCategories[@(FSMP_OPT_CATEGORY_CODEC)]  = _codecOptions;
        _optionCategories[@(FSMP_OPT_CATEGORY_SWS)]    = _swsOptions;
        _optionCategories[@(FSMP_OPT_CATEGORY_SWR)]    = _swrOptions;
    }
    return self;
}

- (void)applyTo:(IjkMediaPlayer *)mediaPlayer
{
    [_optionCategories enumerateKeysAndObjectsUsingBlock:^(id categoryKey, id categoryDict, BOOL *stopOuter) {
        [categoryDict enumerateKeysAndObjectsUsingBlock:^(id optKey, id optValue, BOOL *stop) {
            if ([optValue isKindOfClass:[NSNumber class]]) {
                ijkmp_set_option_int(mediaPlayer,
                                     (int)[categoryKey integerValue],
                                     [optKey UTF8String],
                                     [optValue longLongValue]);
            } else if ([optValue isKindOfClass:[NSString class]]) {
                ijkmp_set_option(mediaPlayer,
                                 (int)[categoryKey integerValue],
                                 [optKey UTF8String],
                                 [optValue UTF8String]);
            }
        }];
    }];
}

- (void)setOptionValue:(NSString *)value
                forKey:(NSString *)key
            ofCategory:(FSOptionCategory)category
{
    if (!key)
        return;

    NSMutableDictionary *options = [_optionCategories objectForKey:@(category)];
    if (options) {
        if (value) {
            [options setObject:value forKey:key];
        } else {
            [options removeObjectForKey:key];
        }
    }
}

- (void)setOptionIntValue:(int64_t)value
                   forKey:(NSString *)key
               ofCategory:(FSOptionCategory)category
{
    if (!key)
        return;

    NSMutableDictionary *options = [_optionCategories objectForKey:@(category)];
    if (options) {
        [options setObject:@(value) forKey:key];
    }
}


#pragma mark Common Helper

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

- (void)setPlayerOptionIntValue:(int64_t)value forKey:(NSString *)key
{
    [self setOptionIntValue:value forKey:key ofCategory:kIJKFFOptionCategoryPlayer];
}

- (NSString * _Nullable)formatOptionValueForKey:(NSString *)key
{
    if (!key)
        return nil;
    id value = _formatOptions[key];
    return [value isKindOfClass:[NSString class]] ? value : nil;
}

+ (BOOL)fs_host:(NSString *)host matchesExceptionPattern:(NSString *)pattern
{
    if ([pattern isEqualToString:host]) {
        return YES;
    }
    if ([pattern hasPrefix:@"*"]) {
        NSString *suffix = [pattern substringFromIndex:1];
        return suffix.length == 0 || [host hasSuffix:suffix];
    }
    if ([pattern hasPrefix:@"."]) {
        NSString *bare = [pattern substringFromIndex:1];
        return [host isEqualToString:bare] || [host hasSuffix:pattern];
    }
    if ([pattern hasSuffix:@".*"]) {
        NSString *prefix = [pattern substringToIndex:pattern.length - 1];
        return [host hasPrefix:prefix];
    }
    if ([pattern containsString:@"/"]) {
        NSString *baseIP = [[pattern componentsSeparatedByString:@"/"] firstObject];
        if ([baseIP isEqualToString:@"127.0.0.0"] && [host hasPrefix:@"127."]) return YES;
        if ([baseIP isEqualToString:@"10.0.0.0"] && [host hasPrefix:@"10."]) return YES;
        if ([baseIP isEqualToString:@"192.168.0.0"] && [host hasPrefix:@"192.168."]) return YES;
        if ([baseIP isEqualToString:@"169.254.0.0"] && [host hasPrefix:@"169.254."]) return YES;
    }
    return NO;
}

+ (NSString * _Nullable)systemHTTPProxyForURL:(NSURL *)url
{
    if (!url)
        return nil;
    CFDictionaryRef settingsRef = CFNetworkCopySystemProxySettings();
    if (!settingsRef)
        return nil;
    NSDictionary *settings = (__bridge_transfer NSDictionary *)settingsRef;
    return [self systemHTTPProxyForURL:url fromSettings:settings];
}

+ (NSString * _Nullable)systemHTTPProxyForURL:(NSURL *)url fromSettings:(NSDictionary * _Nullable)settings
{
    if (!url || !settings)
        return nil;

    NSString *scheme = url.scheme.lowercaseString;
    if (![scheme isEqualToString:@"http"] && ![scheme isEqualToString:@"https"])
        return nil;

    NSString *host = url.host.lowercaseString;
    if (host.length == 0)
        return nil;

    if ([host isEqualToString:@"localhost"] ||
        [host isEqualToString:@"127.0.0.1"] ||
        [host isEqualToString:@"::1"] ||
        [host isEqualToString:@"[::1]"]) {
        return nil;
    }

    // Use string literal keys so iOS/tvOS/macOS all compile cleanly (kCFNetworkProxiesHTTPS* / ExceptionsList are macOS-only symbols).
    NSArray *exceptions = settings[@"ExceptionsList"];
    if ([exceptions isKindOfClass:[NSArray class]]) {
        for (id entry in exceptions) {
            if (![entry isKindOfClass:[NSString class]])
                continue;
            NSString *pattern = [(NSString *)entry stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]].lowercaseString;
            if (pattern.length == 0)
                continue;
            if ([self fs_host:host matchesExceptionPattern:pattern]) {
                return nil;
            }
        }
    }

    NSString *proxyHost = nil;
    NSNumber *proxyPort = nil;

    if ([scheme isEqualToString:@"https"]) {
        NSNumber *httpsEnabled = settings[@"HTTPSEnable"];
        if ([httpsEnabled boolValue]) {
            NSString *candidateHost = settings[@"HTTPSProxy"];
            NSNumber *candidatePort = settings[@"HTTPSPort"];
            if ([candidateHost isKindOfClass:[NSString class]] && candidateHost.length > 0 &&
                [candidatePort isKindOfClass:[NSNumber class]] && candidatePort.integerValue > 0) {
                proxyHost = candidateHost;
                proxyPort = candidatePort;
            }
        }
    }

    if (!proxyHost || !proxyPort) {
        NSNumber *httpEnabled = settings[@"HTTPEnable"];
        if ([httpEnabled boolValue]) {
            NSString *candidateHost = settings[@"HTTPProxy"];
            NSNumber *candidatePort = settings[@"HTTPPort"];
            if ([candidateHost isKindOfClass:[NSString class]] && candidateHost.length > 0 &&
                [candidatePort isKindOfClass:[NSNumber class]] && candidatePort.integerValue > 0) {
                proxyHost = candidateHost;
                proxyPort = candidatePort;
            }
        }
    }

    if (!proxyHost || !proxyPort)
        return nil;

    return [NSString stringWithFormat:@"http://%@:%ld", proxyHost, (long)proxyPort.integerValue];
}

- (void)setProtocolWhitelist:(NSString *)protocolWhitelist
{
    if ([_protocolWhitelist isEqualToString:protocolWhitelist]) {
        return;
    }
    _protocolWhitelist = [protocolWhitelist copy];
    NSString *whitelist;
    //ijkmp_set_option(_mediaPlayer,FSMP_OPT_CATEGORY_FORMAT,"safe", 0);
    if (protocolWhitelist.length > 0) {
        //httpproxy
        whitelist = [NSString stringWithFormat:@"%@,%@",FS_DEFAULT_WHITELIST,protocolWhitelist];
    } else {
        whitelist = FS_DEFAULT_WHITELIST;
    }
    [self setFormatOptionValue:whitelist forKey:@"protocol_whitelist"];
}

@end
