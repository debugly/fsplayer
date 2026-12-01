//
//  MRTVBoxModels.m
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import "MRTVBoxModels.h"

static NSString *MRSafeString(id value) {
    if ([value isKindOfClass:[NSString class]]) {
        return value;
    }
    if ([value isKindOfClass:[NSNumber class]]) {
        return [(NSNumber *)value stringValue];
    }
    return @"";
}

@implementation MRTVBoxRepoItem
@end

@implementation MRTVBoxSite

- (BOOL)isJSONSupported
{
    if (self.type == 1) {
        return self.api.length > 0;
    }
    // Also allow direct HTTP JSON API endpoints even if type was omitted
    return (self.type == 0 || self.type == 1) && ([self.api hasPrefix:@"http://"] || [self.api hasPrefix:@"https://"]);
}

@end

@implementation MRTVBoxLiveSource
@end

@implementation MRTVBoxCategory
@end

@implementation MRTVBoxPlayEpisode
@end

@implementation MRTVBoxPlaySource
@end

@implementation MRTVBoxVodItem

+ (instancetype)itemFromDictionary:(NSDictionary *)dict siteKey:(nullable NSString *)siteKey
{
    MRTVBoxVodItem *item = [[MRTVBoxVodItem alloc] init];
    item.vodId = MRSafeString(dict[@"vod_id"]);
    item.vodName = MRSafeString(dict[@"vod_name"]);
    item.vodPic = MRSafeString(dict[@"vod_pic"]);
    item.vodRemarks = MRSafeString(dict[@"vod_remarks"]);
    item.typeName = MRSafeString(dict[@"type_name"]);
    item.vodYear = MRSafeString(dict[@"vod_year"]);
    item.vodArea = MRSafeString(dict[@"vod_area"]);
    item.vodActor = MRSafeString(dict[@"vod_actor"]);
    item.vodDirector = MRSafeString(dict[@"vod_director"]);
    item.siteKey = siteKey;

    NSString *rawContent = MRSafeString(dict[@"vod_content"]);
    if (rawContent.length > 0) {
        // Strip basic HTML tags often returned by MacCMS descriptions
        NSRegularExpression *regex = [NSRegularExpression regularExpressionWithPattern:@"<[^>]+>" options:0 error:nil];
        NSString *cleaned = [regex stringByReplacingMatchesInString:rawContent options:0 range:NSMakeRange(0, rawContent.length) withTemplate:@""];
        cleaned = [cleaned stringByReplacingOccurrencesOfString:@"&nbsp;" withString:@" "];
        item.vodContent = [cleaned stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    }

    NSString *playFrom = MRSafeString(dict[@"vod_play_from"]);
    NSString *playURL = MRSafeString(dict[@"vod_play_url"]);
    item.playSources = [self parsePlayFrom:playFrom playURL:playURL];
    return item;
}

+ (NSArray<MRTVBoxPlaySource *> *)parsePlayFrom:(nullable NSString *)playFrom playURL:(nullable NSString *)playURL
{
    if (playURL.length == 0) {
        return @[];
    }

    NSArray<NSString *> *fromParts = playFrom.length > 0 ? [playFrom componentsSeparatedByString:@"$$$"] : @[];
    NSArray<NSString *> *urlGroups = [playURL componentsSeparatedByString:@"$$$"];

    NSMutableArray<MRTVBoxPlaySource *> *sources = [NSMutableArray array];
    for (NSUInteger i = 0; i < urlGroups.count; i++) {
        NSString *groupStr = urlGroups[i];
        NSString *sourceName = (i < fromParts.count && fromParts[i].length > 0)
            ? fromParts[i]
            : [NSString stringWithFormat:@"线路 %lu", (unsigned long)(i + 1)];

        NSArray<NSString *> *epParts = [groupStr componentsSeparatedByString:@"#"];
        NSMutableArray<MRTVBoxPlayEpisode *> *episodes = [NSMutableArray array];
        for (NSUInteger j = 0; j < epParts.count; j++) {
            NSString *epStr = [epParts[j] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
            if (epStr.length == 0) continue;

            NSRange sep = [epStr rangeOfString:@"$"];
            MRTVBoxPlayEpisode *ep = [[MRTVBoxPlayEpisode alloc] init];
            if (sep.location != NSNotFound) {
                ep.title = [epStr substringToIndex:sep.location];
                ep.url = [epStr substringFromIndex:sep.location + 1];
            } else {
                ep.title = [NSString stringWithFormat:@"第 %lu 集", (unsigned long)(j + 1)];
                ep.url = epStr;
            }
            if (ep.title.length == 0) {
                ep.title = [NSString stringWithFormat:@"第 %lu 集", (unsigned long)(j + 1)];
            }
            if (ep.url.length > 0) {
                [episodes addObject:ep];
            }
        }

        if (episodes.count > 0) {
            MRTVBoxPlaySource *src = [[MRTVBoxPlaySource alloc] init];
            src.sourceName = sourceName;
            src.episodes = episodes;
            [sources addObject:src];
        }
    }

    // Sort play sources so direct m3u8/mp4 lines (e.g. lzm3u8, ffm3u8) come before web /share/ lines
    [sources sortUsingComparator:^NSComparisonResult(MRTVBoxPlaySource *a, MRTVBoxPlaySource *b) {
        BOOL aIsM3U8 = ([a.sourceName.lowercaseString containsString:@"m3u8"] ||
                        [a.episodes.firstObject.url.lowercaseString containsString:@".m3u8"] ||
                        [a.episodes.firstObject.url.lowercaseString containsString:@".mp4"]);
        BOOL bIsM3U8 = ([b.sourceName.lowercaseString containsString:@"m3u8"] ||
                        [b.episodes.firstObject.url.lowercaseString containsString:@".m3u8"] ||
                        [b.episodes.firstObject.url.lowercaseString containsString:@".mp4"]);
        if (aIsM3U8 != bIsM3U8) {
            return aIsM3U8 ? NSOrderedAscending : NSOrderedDescending;
        }
        return NSOrderedSame;
    }];

    return sources;
}

@end

@implementation MRTVBoxConfig

- (BOOL)isMultiRepo
{
    return self.repos.count > 0 && self.sites.count == 0;
}

@end
