//
//  MRTVBoxSourceManager.m
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import "MRTVBoxSourceManager.h"

static NSString * const kAuraSavedSubscriptionsKey = @"aura_tvbox_subscriptions_v1";
static NSString * const kAuraActiveSubscriptionKey = @"aura_tvbox_active_url_v1";
static NSString * const kAuraActiveSiteKey = @"aura_tvbox_active_site_key_v1";

@interface MRTVBoxSourceManager ()
@property (nonatomic, strong, nullable) MRTVBoxConfig *currentConfig;
@property (nonatomic, strong, nullable) MRTVBoxSite *currentSite;
@property (nonatomic, strong) NSURLSession *session;
@property (nonatomic, strong) NSCache<NSString *, NSImage *> *imageCache;
@end

@implementation MRTVBoxSourceManager

+ (instancetype)sharedManager
{
    static MRTVBoxSourceManager *instance = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        instance = [[MRTVBoxSourceManager alloc] init];
    });
    return instance;
}

- (instancetype)init
{
    self = [super init];
    if (self) {
        NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration defaultSessionConfiguration];
        cfg.timeoutIntervalForRequest = 15.0;
        cfg.timeoutIntervalForResource = 30.0;
        cfg.HTTPAdditionalHeaders = @{
            @"User-Agent": @"Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) AuraPlayer/1.0 Safari/537.36"
        };
        _session = [NSURLSession sessionWithConfiguration:cfg];
        _imageCache = [[NSCache alloc] init];
        _imageCache.countLimit = 240;
    }
    return self;
}

#pragma mark - Subscriptions Persistence

- (NSArray<NSDictionary<NSString *, NSString *> *> *)savedSubscriptions
{
    NSArray *arr = [[NSUserDefaults standardUserDefaults] arrayForKey:kAuraSavedSubscriptionsKey];
    if ([arr isKindOfClass:[NSArray class]]) {
        return arr;
    }
    return @[];
}

- (nullable NSString *)activeSubscriptionURL
{
    return [[NSUserDefaults standardUserDefaults] stringForKey:kAuraActiveSubscriptionKey];
}

- (void)saveSubscriptionWithName:(NSString *)name url:(NSString *)url
{
    NSString *trimmedURL = [url stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (trimmedURL.length == 0) return;

    NSString *displayName = [name stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (displayName.length == 0) {
        NSURL *u = [NSURL URLWithString:trimmedURL];
        displayName = u.host.length > 0 ? u.host : [trimmedURL lastPathComponent];
        if (displayName.length == 0) displayName = @"自定义源";
    }

    NSMutableArray *list = [self.savedSubscriptions mutableCopy];
    NSInteger existingIdx = NSNotFound;
    for (NSUInteger i = 0; i < list.count; i++) {
        if ([list[i][@"url"] isEqualToString:trimmedURL]) {
            existingIdx = i;
            break;
        }
    }
    NSDictionary *entry = @{@"name": displayName, @"url": trimmedURL};
    if (existingIdx != NSNotFound) {
        list[existingIdx] = entry;
    } else {
        [list insertObject:entry atIndex:0];
    }

    [[NSUserDefaults standardUserDefaults] setObject:list forKey:kAuraSavedSubscriptionsKey];
    [[NSUserDefaults standardUserDefaults] setObject:trimmedURL forKey:kAuraActiveSubscriptionKey];
    [[NSUserDefaults standardUserDefaults] synchronize];
}

- (void)removeSubscriptionWithURL:(NSString *)url
{
    NSMutableArray *list = [self.savedSubscriptions mutableCopy];
    NSPredicate *pred = [NSPredicate predicateWithBlock:^BOOL(NSDictionary *obj, NSDictionary *bindings) {
        return ![obj[@"url"] isEqualToString:url];
    }];
    [list filterUsingPredicate:pred];
    [[NSUserDefaults standardUserDefaults] setObject:list forKey:kAuraSavedSubscriptionsKey];
    if ([self.activeSubscriptionURL isEqualToString:url]) {
        NSString *nextURL = list.count > 0 ? list.firstObject[@"url"] : nil;
        [[NSUserDefaults standardUserDefaults] setObject:nextURL forKey:kAuraActiveSubscriptionKey];
    }
    [[NSUserDefaults standardUserDefaults] synchronize];
}

- (void)selectSite:(MRTVBoxSite *)site
{
    self.currentSite = site;
    if (site.key.length > 0) {
        [[NSUserDefaults standardUserDefaults] setObject:site.key forKey:kAuraActiveSiteKey];
    }
}

#pragma mark - Lenient JSON Preprocessor

+ (NSString *)stripCommentsFromJSONString:(NSString *)input
{
    if (input.length == 0) return input;
    NSMutableString *out = [NSMutableString stringWithCapacity:input.length];
    BOOL inString = NO;
    BOOL escaped = NO;
    NSUInteger len = input.length;
    NSUInteger i = 0;

    while (i < len) {
        unichar c = [input characterAtIndex:i];
        if (inString) {
            [out appendFormat:@"%C", c];
            if (escaped) {
                escaped = NO;
            } else if (c == '\\') {
                escaped = YES;
            } else if (c == '"') {
                inString = NO;
            }
            i++;
            continue;
        }

        if (c == '"') {
            inString = YES;
            [out appendFormat:@"%C", c];
            i++;
            continue;
        }

        // Line comment //
        if (c == '/' && i + 1 < len && [input characterAtIndex:i + 1] == '/') {
            i += 2;
            while (i < len) {
                unichar nc = [input characterAtIndex:i];
                if (nc == '\n' || nc == '\r') {
                    [out appendFormat:@"%C", nc];
                    i++;
                    break;
                }
                i++;
            }
            continue;
        }

        // Block comment /* ... */
        if (c == '/' && i + 1 < len && [input characterAtIndex:i + 1] == '*') {
            i += 2;
            while (i + 1 < len) {
                if ([input characterAtIndex:i] == '*' && [input characterAtIndex:i + 1] == '/') {
                    i += 2;
                    break;
                }
                i++;
            }
            continue;
        }

        [out appendFormat:@"%C", c];
        i++;
    }
    return out;
}

+ (nullable id)parseLenientJSONData:(NSData *)data error:(NSError * _Nullable * _Nullable)error
{
    if (data.length == 0) {
        if (error) {
            *error = [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-1 userInfo:@{NSLocalizedDescriptionKey: @"返回内容为空"}];
        }
        return nil;
    }

    // Fast path: standard JSON
    NSError *fastErr = nil;
    id obj = [NSJSONSerialization JSONObjectWithData:data options:NSJSONReadingAllowFragments error:&fastErr];
    if (obj) {
        return obj;
    }

    NSString *rawStr = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (!rawStr) {
        rawStr = [[NSString alloc] initWithData:data encoding:NSISOLatin1StringEncoding];
    }
    if (!rawStr) {
        if (error) *error = fastErr;
        return nil;
    }

    // Strip UTF-8 BOM if present
    if ([rawStr hasPrefix:@"\uFEFF"]) {
        rawStr = [rawStr substringFromIndex:1];
    }

    // Support TVBox "**<base64>" obfuscated configs
    NSRange starRange = [rawStr rangeOfString:@"**"];
    if (starRange.location != NSNotFound && starRange.location < 64) {
        NSString *b64 = [[rawStr substringFromIndex:starRange.location + 2] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        NSData *decoded = [[NSData alloc] initWithBase64EncodedString:b64 options:NSDataBase64DecodingIgnoreUnknownCharacters];
        if (decoded.length > 0) {
            NSString *decodedStr = [[NSString alloc] initWithData:decoded encoding:NSUTF8StringEncoding];
            if (decodedStr.length > 0) {
                rawStr = decodedStr;
            }
        }
    }

    NSString *cleaned = [self stripCommentsFromJSONString:rawStr];
    NSData *cleanedData = [cleaned dataUsingEncoding:NSUTF8StringEncoding];
    return [NSJSONSerialization JSONObjectWithData:cleanedData options:NSJSONReadingAllowFragments error:error];
}

#pragma mark - Config Loading

- (void)loadConfigFromURLString:(NSString *)urlString completion:(MRTVBoxConfigCompletion)completion
{
    NSString *trimmed = [urlString stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (trimmed.length == 0) {
        if (completion) {
            NSError *err = [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-2 userInfo:@{NSLocalizedDescriptionKey: @"请输入有效的 JSON 源地址"}];
            dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, err); });
        }
        return;
    }

    void (^handleData)(NSData *, NSError *) = ^(NSData *data, NSError *netErr) {
        if (netErr || data.length == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (completion) completion(nil, netErr ?: [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-3 userInfo:@{NSLocalizedDescriptionKey: @"无法获取源内容"}]);
            });
            return;
        }

        NSError *parseErr = nil;
        id json = [MRTVBoxSourceManager parseLenientJSONData:data error:&parseErr];
        if (![json isKindOfClass:[NSDictionary class]]) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (completion) completion(nil, parseErr ?: [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-4 userInfo:@{NSLocalizedDescriptionKey: @"JSON 格式无效"}]);
            });
            return;
        }

        NSDictionary *dict = (NSDictionary *)json;
        MRTVBoxConfig *config = [[MRTVBoxConfig alloc] init];
        config.sourceURL = trimmed;
        NSURL *parsedURL = [NSURL URLWithString:trimmed];
        config.title = parsedURL.host.length > 0 ? parsedURL.host : [trimmed lastPathComponent];

        // 1. Multi-repo (影视仓 urls)
        NSArray *rawUrls = dict[@"urls"];
        if ([rawUrls isKindOfClass:[NSArray class]] && rawUrls.count > 0) {
            NSMutableArray<MRTVBoxRepoItem *> *repos = [NSMutableArray array];
            for (id item in rawUrls) {
                if (![item isKindOfClass:[NSDictionary class]]) continue;
                NSString *u = item[@"url"];
                NSString *n = item[@"name"];
                if ([u isKindOfClass:[NSString class]] && u.length > 0) {
                    MRTVBoxRepoItem *repo = [[MRTVBoxRepoItem alloc] init];
                    repo.url = u;
                    repo.name = ([n isKindOfClass:[NSString class]] && n.length > 0) ? n : u;
                    [repos addObject:repo];
                }
            }
            config.repos = repos;
        }

        // 2. Sites (TVBox single-repo)
        NSArray *rawSites = dict[@"sites"];
        NSMutableArray<MRTVBoxSite *> *sites = [NSMutableArray array];
        if ([rawSites isKindOfClass:[NSArray class]]) {
            for (id item in rawSites) {
                if (![item isKindOfClass:[NSDictionary class]]) continue;
                MRTVBoxSite *site = [[MRTVBoxSite alloc] init];
                site.key = [item[@"key"] isKindOfClass:[NSString class]] ? item[@"key"] : @"";
                site.name = [item[@"name"] isKindOfClass:[NSString class]] ? item[@"name"] : site.key;
                site.type = [item[@"type"] respondsToSelector:@selector(integerValue)] ? [item[@"type"] integerValue] : 1;
                site.api = [item[@"api"] isKindOfClass:[NSString class]] ? item[@"api"] : @"";
                site.searchable = [item[@"searchable"] respondsToSelector:@selector(boolValue)] ? [item[@"searchable"] boolValue] : YES;
                if ([item[@"ext"] isKindOfClass:[NSString class]]) {
                    site.ext = item[@"ext"];
                }
                if (site.name.length > 0 && site.api.length > 0) {
                    [sites addObject:site];
                }
            }
        } else if ([dict[@"class"] isKindOfClass:[NSArray class]] || [dict[@"list"] isKindOfClass:[NSArray class]]) {
            // Direct MacCMS JSON API URL pasted directly
            MRTVBoxSite *directSite = [[MRTVBoxSite alloc] init];
            directSite.key = @"direct_cms";
            directSite.name = config.title.length > 0 ? config.title : @"直连采集源";
            directSite.type = 1;
            directSite.api = trimmed;
            directSite.searchable = YES;
            [sites addObject:directSite];
        }
        config.sites = sites;

        // 3. Lives
        NSArray *rawLives = dict[@"lives"];
        NSMutableArray<MRTVBoxLiveSource *> *lives = [NSMutableArray array];
        if ([rawLives isKindOfClass:[NSArray class]]) {
            for (id item in rawLives) {
                if (![item isKindOfClass:[NSDictionary class]]) continue;
                NSString *liveURL = [item[@"url"] isKindOfClass:[NSString class]] ? item[@"url"] : nil;
                NSString *liveName = [item[@"name"] isKindOfClass:[NSString class]] ? item[@"name"] : @"直播源";
                if (liveURL.length > 0) {
                    MRTVBoxLiveSource *ls = [[MRTVBoxLiveSource alloc] init];
                    ls.name = liveName;
                    ls.url = liveURL;
                    [lives addObject:ls];
                }
            }
        }
        config.lives = lives;

        dispatch_async(dispatch_get_main_queue(), ^{
            self.currentConfig = config;
            [self saveSubscriptionWithName:config.title url:trimmed];

            // Pick best default site (prefer JSON CMS site)
            NSString *lastSiteKey = [[NSUserDefaults standardUserDefaults] stringForKey:kAuraActiveSiteKey];
            MRTVBoxSite *chosen = nil;
            for (MRTVBoxSite *s in config.sites) {
                if (lastSiteKey.length > 0 && [s.key isEqualToString:lastSiteKey]) {
                    chosen = s;
                    break;
                }
            }
            if (!chosen) {
                for (MRTVBoxSite *s in config.sites) {
                    if (s.isJSONSupported) {
                        chosen = s;
                        break;
                    }
                }
            }
            if (!chosen && config.sites.count > 0) {
                chosen = config.sites.firstObject;
            }
            self.currentSite = chosen;

            if (completion) completion(config, nil);
        });
    };

    if ([trimmed hasPrefix:@"/"] || [trimmed hasPrefix:@"file://"]) {
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            NSURL *fileURL = [trimmed hasPrefix:@"file://"] ? [NSURL URLWithString:trimmed] : [NSURL fileURLWithPath:trimmed];
            NSError *readErr = nil;
            NSData *data = [NSData dataWithContentsOfURL:fileURL options:0 error:&readErr];
            handleData(data, readErr);
        });
    } else {
        NSURL *reqURL = [NSURL URLWithString:trimmed];
        if (!reqURL) {
            NSError *err = [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-2 userInfo:@{NSLocalizedDescriptionKey: @"URL 格式不正确"}];
            dispatch_async(dispatch_get_main_queue(), ^{ if (completion) completion(nil, err); });
            return;
        }
        NSURLSessionDataTask *task = [self.session dataTaskWithURL:reqURL completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
            handleData(data, error);
        }];
        [task resume];
    }
}

#pragma mark - CMS API Requests

- (NSURL *)buildAPIURLForSite:(MRTVBoxSite *)site params:(NSDictionary<NSString *, NSString *> *)params
{
    NSURLComponents *comps = [NSURLComponents componentsWithString:site.api];
    if (!comps) return nil;
    NSMutableArray<NSURLQueryItem *> *items = comps.queryItems ? [comps.queryItems mutableCopy] : [NSMutableArray array];
    for (NSString *k in params) {
        [items addObject:[NSURLQueryItem queryItemWithName:k value:params[k]]];
    }
    comps.queryItems = items;
    return comps.URL;
}

- (void)fetchHomeForSite:(MRTVBoxSite *)site completion:(MRTVBoxHomeCompletion)completion
{
    if (!site.isJSONSupported) {
        NSError *err = [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-10 userInfo:@{NSLocalizedDescriptionKey: @"当前站点为非标准 JSON 源（如 JAR/Spider），请切换到标准 JSON 采集站点"}];
        dispatch_async(dispatch_get_main_queue(), ^{ if (completion) completion(@[], @[], err); });
        return;
    }

    NSURL *listURL = [self buildAPIURLForSite:site params:@{@"ac": @"list"}];
    NSURL *detailURL = [self buildAPIURLForSite:site params:@{@"ac": @"detail", @"pg": @"1"}];

    dispatch_group_t group = dispatch_group_create();
    __block NSArray<MRTVBoxCategory *> *categories = @[];
    __block NSArray<MRTVBoxVodItem *> *vods = @[];
    __block NSError *lastError = nil;

    if (listURL) {
        dispatch_group_enter(group);
        [[self.session dataTaskWithURL:listURL completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
            if (!error && data.length > 0) {
                id json = [MRTVBoxSourceManager parseLenientJSONData:data error:nil];
                if ([json isKindOfClass:[NSDictionary class]] && [json[@"class"] isKindOfClass:[NSArray class]]) {
                    NSMutableArray<MRTVBoxCategory *> *cats = [NSMutableArray array];
                    for (id c in json[@"class"]) {
                        if (![c isKindOfClass:[NSDictionary class]]) continue;
                        MRTVBoxCategory *cat = [[MRTVBoxCategory alloc] init];
                        id tid = c[@"type_id"];
                        cat.typeId = [tid isKindOfClass:[NSNumber class]] ? [(NSNumber *)tid stringValue] : ([tid isKindOfClass:[NSString class]] ? tid : @"");
                        cat.typeName = [c[@"type_name"] isKindOfClass:[NSString class]] ? c[@"type_name"] : @"";
                        if (cat.typeId.length > 0 && cat.typeName.length > 0) {
                            [cats addObject:cat];
                        }
                    }
                    categories = cats;
                }
            } else if (error) {
                lastError = error;
            }
            dispatch_group_leave(group);
        }] resume];
    }

    if (detailURL) {
        dispatch_group_enter(group);
        [[self.session dataTaskWithURL:detailURL completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
            if (!error && data.length > 0) {
                id json = [MRTVBoxSourceManager parseLenientJSONData:data error:nil];
                if ([json isKindOfClass:[NSDictionary class]] && [json[@"list"] isKindOfClass:[NSArray class]]) {
                    NSMutableArray<MRTVBoxVodItem *> *items = [NSMutableArray array];
                    for (id v in json[@"list"]) {
                        if (![v isKindOfClass:[NSDictionary class]]) continue;
                        [items addObject:[MRTVBoxVodItem itemFromDictionary:v siteKey:site.key]];
                    }
                    vods = items;
                }
            } else if (error) {
                lastError = error;
            }
            dispatch_group_leave(group);
        }] resume];
    }

    dispatch_group_notify(group, dispatch_get_main_queue(), ^{
        if (completion) {
            completion(categories, vods, (categories.count == 0 && vods.count == 0) ? lastError : nil);
        }
    });
}

- (void)fetchCategory:(nullable NSString *)typeId site:(MRTVBoxSite *)site page:(NSInteger)page completion:(MRTVBoxVodListCompletion)completion
{
    if (!site.isJSONSupported) {
        NSError *err = [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-10 userInfo:@{NSLocalizedDescriptionKey: @"当前站点不支持标准 JSON 采集请求"}];
        dispatch_async(dispatch_get_main_queue(), ^{ if (completion) completion(@[], 1, err); });
        return;
    }

    NSMutableDictionary *params = [NSMutableDictionary dictionaryWithDictionary:@{
        @"ac": @"detail",
        @"pg": [NSString stringWithFormat:@"%ld", (long)MAX(1, page)]
    }];
    if (typeId.length > 0) {
        params[@"t"] = typeId;
    }

    NSURL *url = [self buildAPIURLForSite:site params:params];
    [[self.session dataTaskWithURL:url completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        if (error || data.length == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (completion) completion(@[], 1, error);
            });
            return;
        }
        NSError *parseErr = nil;
        id json = [MRTVBoxSourceManager parseLenientJSONData:data error:&parseErr];
        NSMutableArray<MRTVBoxVodItem *> *items = [NSMutableArray array];
        NSInteger pageCount = 1;
        if ([json isKindOfClass:[NSDictionary class]]) {
            if ([json[@"pagecount"] respondsToSelector:@selector(integerValue)]) {
                pageCount = MAX(1, [json[@"pagecount"] integerValue]);
            }
            if ([json[@"list"] isKindOfClass:[NSArray class]]) {
                for (id v in json[@"list"]) {
                    if ([v isKindOfClass:[NSDictionary class]]) {
                        [items addObject:[MRTVBoxVodItem itemFromDictionary:v siteKey:site.key]];
                    }
                }
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion) completion(items, pageCount, items.count > 0 ? nil : parseErr);
        });
    }] resume];
}

- (void)searchKeyword:(NSString *)keyword site:(MRTVBoxSite *)site page:(NSInteger)page completion:(MRTVBoxVodListCompletion)completion
{
    if (!site.isJSONSupported) {
        NSError *err = [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-10 userInfo:@{NSLocalizedDescriptionKey: @"当前站点不支持标准 JSON 搜索"}];
        dispatch_async(dispatch_get_main_queue(), ^{ if (completion) completion(@[], 1, err); });
        return;
    }

    NSURL *url = [self buildAPIURLForSite:site params:@{
        @"ac": @"detail",
        @"wd": keyword ?: @"",
        @"pg": [NSString stringWithFormat:@"%ld", (long)MAX(1, page)]
    }];
    [[self.session dataTaskWithURL:url completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        if (error || data.length == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (completion) completion(@[], 1, error);
            });
            return;
        }
        NSError *parseErr = nil;
        id json = [MRTVBoxSourceManager parseLenientJSONData:data error:&parseErr];
        NSMutableArray<MRTVBoxVodItem *> *items = [NSMutableArray array];
        NSInteger pageCount = 1;
        if ([json isKindOfClass:[NSDictionary class]]) {
            if ([json[@"pagecount"] respondsToSelector:@selector(integerValue)]) {
                pageCount = MAX(1, [json[@"pagecount"] integerValue]);
            }
            if ([json[@"list"] isKindOfClass:[NSArray class]]) {
                for (id v in json[@"list"]) {
                    if ([v isKindOfClass:[NSDictionary class]]) {
                        [items addObject:[MRTVBoxVodItem itemFromDictionary:v siteKey:site.key]];
                    }
                }
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion) completion(items, pageCount, parseErr);
        });
    }] resume];
}

- (void)fetchDetailForVodId:(NSString *)vodId site:(MRTVBoxSite *)site completion:(MRTVBoxVodDetailCompletion)completion
{
    if (!site.isJSONSupported || vodId.length == 0) {
        dispatch_async(dispatch_get_main_queue(), ^{ if (completion) completion(nil, nil); });
        return;
    }

    NSURL *url = [self buildAPIURLForSite:site params:@{
        @"ac": @"detail",
        @"ids": vodId
    }];
    [[self.session dataTaskWithURL:url completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        if (error || data.length == 0) {
            dispatch_async(dispatch_get_main_queue(), ^{ if (completion) completion(nil, error); });
            return;
        }
        id json = [MRTVBoxSourceManager parseLenientJSONData:data error:nil];
        MRTVBoxVodItem *detail = nil;
        if ([json isKindOfClass:[NSDictionary class]] && [json[@"list"] isKindOfClass:[NSArray class]]) {
            id first = [(NSArray *)json[@"list"] firstObject];
            if ([first isKindOfClass:[NSDictionary class]]) {
                detail = [MRTVBoxVodItem itemFromDictionary:first siteKey:site.key];
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion) completion(detail, nil);
        });
    }] resume];
}

#pragma mark - Poster Image Cache

- (void)loadImageWithURLString:(nullable NSString *)urlString completion:(MRTVBoxImageCompletion)completion
{
    if (urlString.length == 0) {
        if (completion) completion(nil);
        return;
    }
    NSImage *cached = [self.imageCache objectForKey:urlString];
    if (cached) {
        if (completion) completion(cached);
        return;
    }
    NSURL *url = [NSURL URLWithString:urlString];
    if (!url) {
        if (completion) completion(nil);
        return;
    }
    [[self.session dataTaskWithURL:url completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        NSImage *img = nil;
        if (!error && data.length > 0) {
            img = [[NSImage alloc] initWithData:data];
            if (img) {
                [self.imageCache setObject:img forKey:urlString];
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion) completion(img);
        });
    }] resume];
}

@end
