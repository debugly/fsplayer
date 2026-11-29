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
static NSString * const kAuraLocalFileBookmarksKey = @"aura_tvbox_local_bookmarks_v1";

@interface MRTVBoxSourceManager ()
@property (nonatomic, strong, nullable) MRTVBoxConfig *currentConfig;
@property (nonatomic, strong, nullable) MRTVBoxSite *currentSite;
@property (nonatomic, assign) NSUInteger configLoadToken;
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
            @"User-Agent": @"Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/126.0.0.0 Safari/537.36",
            @"Accept": @"application/json, text/plain, */*"
        };
        _session = [NSURLSession sessionWithConfiguration:cfg];
        _imageCache = [[NSCache alloc] init];
        _imageCache.countLimit = 240;
    }
    return self;
}

#pragma mark - Local Sandbox Bookmark & Cache Management

- (nullable NSString *)sandboxCacheDirectory
{
    NSArray<NSString *> *paths = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
    NSString *baseDir = paths.firstObject;
    if (baseDir.length == 0) return nil;
    NSString *cacheDir = [baseDir stringByAppendingPathComponent:@"AuraSourceCache"];
    [[NSFileManager defaultManager] createDirectoryAtPath:cacheDir withIntermediateDirectories:YES attributes:nil error:nil];
    return cacheDir;
}

- (nullable NSString *)cachedFilePathForOriginalPath:(NSString *)originalPath
{
    NSString *cacheDir = [self sandboxCacheDirectory];
    if (!cacheDir || originalPath.length == 0) return nil;
    NSString *fileName = [NSString stringWithFormat:@"%lu_%@", (unsigned long)[originalPath hash], [originalPath lastPathComponent]];
    return [cacheDir stringByAppendingPathComponent:fileName];
}

- (void)cacheLocalJSONData:(NSData *)data forOriginalPath:(NSString *)originalPath
{
    if (data.length == 0 || originalPath.length == 0) return;
    NSString *cachePath = [self cachedFilePathForOriginalPath:originalPath];
    if (cachePath) {
        [data writeToFile:cachePath atomically:YES];
    }
}

- (void)registerSecurityScopedBookmarkForFileURL:(NSURL *)fileURL
{
    if (!fileURL.isFileURL) return;
    NSString *path = fileURL.path;
    if (path.length == 0) return;

    NSError *bmError = nil;
    NSData *bookmark = [fileURL bookmarkDataWithOptions:(NSURLBookmarkCreationWithSecurityScope | NSURLBookmarkCreationSecurityScopeAllowOnlyReadAccess)
                         includingResourceValuesForKeys:nil
                                          relativeToURL:nil
                                                  error:&bmError];
    if (bookmark.length > 0) {
        NSDictionary *existing = [[NSUserDefaults standardUserDefaults] dictionaryForKey:kAuraLocalFileBookmarksKey];
        NSMutableDictionary *mut = existing ? [existing mutableCopy] : [NSMutableDictionary dictionary];
        mut[path] = bookmark;
        [[NSUserDefaults standardUserDefaults] setObject:mut forKey:kAuraLocalFileBookmarksKey];
        [[NSUserDefaults standardUserDefaults] synchronize];
    }

    NSData *rawData = [NSData dataWithContentsOfURL:fileURL];
    if (rawData.length > 0) {
        [self cacheLocalJSONData:rawData forOriginalPath:path];
    }
}

- (nullable NSData *)readLocalFileWithSandboxSupport:(NSString *)rawPath error:(NSError * _Nullable * _Nullable)outError
{
    NSURL *initialURL = [rawPath hasPrefix:@"file://"] ? [NSURL URLWithString:rawPath] : [NSURL fileURLWithPath:rawPath];
    NSString *path = initialURL.path ?: rawPath;

    // 1. Try security-scoped bookmark first (persists across app restarts)
    NSDictionary *bookmarks = [[NSUserDefaults standardUserDefaults] dictionaryForKey:kAuraLocalFileBookmarksKey];
    NSData *bookmarkData = [bookmarks isKindOfClass:[NSDictionary class]] ? bookmarks[path] : nil;
    if ([bookmarkData isKindOfClass:[NSData class]] && bookmarkData.length > 0) {
        BOOL isStale = NO;
        NSError *resolveErr = nil;
        NSURL *resolvedURL = [NSURL URLByResolvingBookmarkData:bookmarkData
                                                       options:NSURLBookmarkResolutionWithSecurityScope
                                                 relativeToURL:nil
                                           bookmarkDataIsStale:&isStale
                                                         error:&resolveErr];
        if (resolvedURL) {
            BOOL accessed = [resolvedURL startAccessingSecurityScopedResource];
            NSError *readErr = nil;
            NSData *data = [NSData dataWithContentsOfURL:resolvedURL options:0 error:&readErr];
            if (isStale && data.length > 0) {
                [self registerSecurityScopedBookmarkForFileURL:resolvedURL];
            }
            if (accessed) {
                [resolvedURL stopAccessingSecurityScopedResource];
            }
            if (data.length > 0) {
                [self cacheLocalJSONData:data forOriginalPath:path];
                return data;
            }
        }
    }

    // 2. Try direct file read (succeeds during current NSOpenPanel session or non-sandboxed paths)
    NSError *directErr = nil;
    NSData *directData = [NSData dataWithContentsOfURL:initialURL options:0 error:&directErr];
    if (directData.length > 0) {
        [self registerSecurityScopedBookmarkForFileURL:initialURL];
        return directData;
    }

    // 3. Fallback to sandbox container cache copy (handles restarts if file was previously loaded without a bookmark)
    NSString *cachePath = [self cachedFilePathForOriginalPath:path];
    if (cachePath && [[NSFileManager defaultManager] isReadableFileAtPath:cachePath]) {
        NSData *cachedData = [NSData dataWithContentsOfFile:cachePath];
        if (cachedData.length > 0) {
            return cachedData;
        }
    }

    if (outError) {
        *outError = directErr ?: [NSError errorWithDomain:NSCocoaErrorDomain
                                                     code:NSFileReadNoPermissionError
                                                 userInfo:@{NSLocalizedDescriptionKey: @"沙盒无权直接读取该本地文件，请通过「选择本地 JSON…」授权"}];
    }
    return nil;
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

    if ([rawStr hasPrefix:@"\uFEFF"]) {
        rawStr = [rawStr substringFromIndex:1];
    }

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
    NSUInteger token = ++self.configLoadToken;
    NSString *trimmed = [urlString stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (trimmed.length == 0) {
        if (completion) {
            NSError *err = [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-2 userInfo:@{NSLocalizedDescriptionKey: @"请输入有效的 JSON 源地址"}];
            dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, err); });
        }
        return;
    }

    BOOL isLocalFile = ([trimmed hasPrefix:@"/"] || [trimmed hasPrefix:@"file://"]);

    // If user pasted a direct MacCMS endpoint URL, construct a single-site config directly
    if (!isLocalFile && ([trimmed containsString:@"api.php/provide/vod"] || [trimmed containsString:@"/provide/vod"])) {
        NSURL *u = [NSURL URLWithString:trimmed];
        MRTVBoxConfig *config = [[MRTVBoxConfig alloc] init];
        config.sourceURL = trimmed;
        config.title = u.host.length > 0 ? u.host : @"直连采集源";

        MRTVBoxSite *directSite = [[MRTVBoxSite alloc] init];
        directSite.key = config.title;
        directSite.name = config.title;
        directSite.type = 1;
        directSite.api = trimmed;
        directSite.searchable = YES;
        config.sites = @[directSite];
        config.repos = @[];
        config.lives = @[];

        dispatch_async(dispatch_get_main_queue(), ^{
            if (self.configLoadToken != token) {
                if (completion) completion(nil, [NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorCancelled userInfo:nil]);
                return;
            }
            self.currentConfig = config;
            self.currentSite = directSite;
            [self saveSubscriptionWithName:config.title url:trimmed];
            if (completion) completion(config, nil);
        });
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
        NSURL *parsedURL = isLocalFile ? [NSURL fileURLWithPath:trimmed] : [NSURL URLWithString:trimmed];
        config.title = (!isLocalFile && parsedURL.host.length > 0) ? parsedURL.host : [trimmed lastPathComponent];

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
            if (self.configLoadToken != token) {
                if (completion) completion(nil, [NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorCancelled userInfo:nil]);
                return;
            }
            self.currentConfig = config;
            [self saveSubscriptionWithName:config.title url:trimmed];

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

    if (isLocalFile) {
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            NSError *readErr = nil;
            NSData *data = [self readLocalFileWithSandboxSupport:trimmed error:&readErr];
            handleData(data, readErr);
        });
    } else {
        NSURL *reqURL = [NSURL URLWithString:trimmed];
        if (!reqURL) {
            NSString *encoded = [trimmed stringByAddingPercentEncodingWithAllowedCharacters:[NSCharacterSet URLFragmentAllowedCharacterSet]];
            reqURL = [NSURL URLWithString:encoded];
        }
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
    NSString *apiStr = [site.api stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    NSURLComponents *comps = [NSURLComponents componentsWithString:apiStr];
    if (!comps) {
        NSString *encoded = [apiStr stringByAddingPercentEncodingWithAllowedCharacters:[NSCharacterSet URLFragmentAllowedCharacterSet]];
        comps = [NSURLComponents componentsWithString:encoded];
    }
    if (!comps) return nil;
    NSMutableArray<NSURLQueryItem *> *items = [NSMutableArray array];
    for (NSURLQueryItem *item in comps.queryItems) {
        if (!params[item.name]) [items addObject:item];
    }
    for (NSString *k in params) {
        [items addObject:[NSURLQueryItem queryItemWithName:k value:params[k]]];
    }
    comps.queryItems = items;
    return comps.URL;
}

- (void)appendCategoriesFromJSON:(NSDictionary *)json toArray:(NSMutableArray<MRTVBoxCategory *> *)categories
{
    if ([json[@"class"] isKindOfClass:[NSArray class]]) {
        for (id c in json[@"class"]) {
            if (![c isKindOfClass:[NSDictionary class]]) continue;
            MRTVBoxCategory *cat = [[MRTVBoxCategory alloc] init];
            id tid = c[@"type_id"];
            id pid = c[@"type_pid"];
            cat.typeId = [tid isKindOfClass:[NSNumber class]] ? [(NSNumber *)tid stringValue] : ([tid isKindOfClass:[NSString class]] ? tid : @"");
            cat.typePid = [pid isKindOfClass:[NSNumber class]] ? [(NSNumber *)pid stringValue] : ([pid isKindOfClass:[NSString class]] ? pid : @"0");
            cat.typeName = [c[@"type_name"] isKindOfClass:[NSString class]] ? c[@"type_name"] : @"";
            if (cat.typeId.length > 0 && cat.typeName.length > 0) {
                [categories addObject:cat];
            }
        }
    }
}

- (void)fetchHomeForSite:(MRTVBoxSite *)site completion:(MRTVBoxHomeCompletion)completion
{
    if (!site.isJSONSupported) {
        NSError *err = [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-10 userInfo:@{NSLocalizedDescriptionKey: @"当前站点为非标准 JSON 源（如 JAR/Spider），请切换到标准 JSON 采集站点"}];
        dispatch_async(dispatch_get_main_queue(), ^{ if (completion) completion(@[], @[], err); });
        return;
    }

    NSURL *listURL = [self buildAPIURLForSite:site params:@{@"ac": @"list"}];
    NSURL *detailURL = [self buildAPIURLForSite:site params:@{@"ac": @"videolist", @"pg": @"1"}];

    // Fetch ac=list first, then ac=videolist sequentially to avoid anti-CC concurrent rate-limiting on MacCMS servers
    [[self.session dataTaskWithURL:listURL completionHandler:^(NSData *listData, NSURLResponse *listResp, NSError *listError) {
        NSMutableArray<MRTVBoxCategory *> *categories = [NSMutableArray array];
        NSMutableArray<MRTVBoxVodItem *> *fallbackVods = [NSMutableArray array];

        if (!listError && listData.length > 0) {
            id json = [MRTVBoxSourceManager parseLenientJSONData:listData error:nil];
            if ([json isKindOfClass:[NSDictionary class]]) {
                [self appendCategoriesFromJSON:json toArray:categories];
                if ([json[@"list"] isKindOfClass:[NSArray class]]) {
                    for (id v in json[@"list"]) {
                        if ([v isKindOfClass:[NSDictionary class]]) {
                            [fallbackVods addObject:[MRTVBoxVodItem itemFromDictionary:v siteKey:site.key]];
                        }
                    }
                }
            }
        }

        [[self.session dataTaskWithURL:detailURL completionHandler:^(NSData *detailData, NSURLResponse *detailResp, NSError *detailError) {
            NSMutableArray<MRTVBoxVodItem *> *vods = [NSMutableArray array];
            if (!detailError && detailData.length > 0) {
                id json = [MRTVBoxSourceManager parseLenientJSONData:detailData error:nil];
                if ([json isKindOfClass:[NSDictionary class]]) {
                    if (categories.count == 0) {
                        [self appendCategoriesFromJSON:json toArray:categories];
                    }
                    if ([json[@"list"] isKindOfClass:[NSArray class]]) {
                        for (id v in json[@"list"]) {
                            if ([v isKindOfClass:[NSDictionary class]]) {
                                [vods addObject:[MRTVBoxVodItem itemFromDictionary:v siteKey:site.key]];
                            }
                        }
                    }
                }
            }

            if (vods.count == 0 && fallbackVods.count > 0) {
                vods = fallbackVods;
            }

            // Show leaf categories first because parent categories may have no direct items.
            if (categories.count > 1) {
                NSMutableSet<NSString *> *parentIdsWithChildren = [NSMutableSet set];
                for (MRTVBoxCategory *c in categories) {
                    if (c.typePid.length > 0 && ![c.typePid isEqualToString:@"0"]) {
                        [parentIdsWithChildren addObject:c.typePid];
                    }
                }
                if (parentIdsWithChildren.count > 0 && categories.count > parentIdsWithChildren.count) {
                    NSMutableArray<MRTVBoxCategory *> *leafFirst = [NSMutableArray array];
                    NSMutableArray<MRTVBoxCategory *> *parents = [NSMutableArray array];
                    for (MRTVBoxCategory *c in categories) {
                        if ([parentIdsWithChildren containsObject:c.typeId]) {
                            [parents addObject:c];
                        } else {
                            [leafFirst addObject:c];
                        }
                    }
                    [leafFirst addObjectsFromArray:parents];
                    [categories setArray:leafFirst];
                }
            }

            NSError *finalErr = (categories.count == 0 && vods.count == 0)
                ? (detailError ?: listError ?: [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-11 userInfo:@{NSLocalizedDescriptionKey: @"站点未返回有效的 JSON 影片数据，可尝试切换其他站点"}])
                : nil;

            dispatch_async(dispatch_get_main_queue(), ^{
                if (completion) {
                    completion(categories, vods, finalErr);
                }
            });
        }] resume];
    }] resume];
}

- (void)fetchCategory:(nullable NSString *)typeId site:(MRTVBoxSite *)site page:(NSInteger)page completion:(MRTVBoxVodListCompletion)completion
{
    if (!site.isJSONSupported) {
        NSError *err = [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-10 userInfo:@{NSLocalizedDescriptionKey: @"当前站点不支持标准 JSON 采集请求"}];
        dispatch_async(dispatch_get_main_queue(), ^{ if (completion) completion(@[], 1, err); });
        return;
    }

    NSMutableDictionary *params = [NSMutableDictionary dictionaryWithDictionary:@{
        @"ac": @"videolist",
        @"pg": [NSString stringWithFormat:@"%ld", (long)MAX(1, page)]
    }];
    if (typeId.length > 0) {
        params[@"t"] = typeId;
    }

    NSURL *url = [self buildAPIURLForSite:site params:params];
    if (!url) {
        NSError *error = [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-2 userInfo:@{NSLocalizedDescriptionKey: @"站点 API 地址无效"}];
        dispatch_async(dispatch_get_main_queue(), ^{ if (completion) completion(@[], 1, error); });
        return;
    }
    [[self.session dataTaskWithURL:url completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        NSError *parseErr = error;
        id json = (!error && data.length > 0) ? [MRTVBoxSourceManager parseLenientJSONData:data error:&parseErr] : nil;
        NSArray *list = [json isKindOfClass:[NSDictionary class]] && [json[@"list"] isKindOfClass:[NSArray class]] ? json[@"list"] : nil;
        if (!list) {
            NSError *responseError = parseErr ?: [NSError errorWithDomain:@"MRTVBoxSourceManager" code:-11 userInfo:@{NSLocalizedDescriptionKey: @"站点未返回有效的频道数据"}];
            dispatch_async(dispatch_get_main_queue(), ^{
                if (completion) completion(@[], 1, responseError);
            });
            return;
        }
        NSMutableArray<MRTVBoxVodItem *> *items = [NSMutableArray array];
        NSInteger pageCount = 1;
        if ([json[@"pagecount"] respondsToSelector:@selector(integerValue)]) {
            pageCount = MAX(1, [json[@"pagecount"] integerValue]);
        }
        for (id v in list) {
            if ([v isKindOfClass:[NSDictionary class]]) {
                [items addObject:[MRTVBoxVodItem itemFromDictionary:v siteKey:site.key]];
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion) completion(items, pageCount, nil);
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
        @"ac": @"videolist",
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
        @"ac": @"videolist",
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

#pragma mark - Web Share Page M3U8 Resolver

+ (BOOL)isDirectMediaStreamURL:(NSString *)urlString
{
    NSString *lower = urlString.lowercaseString;
    for (NSString *ext in @[@".m3u8", @".mp4", @".flv", @".mkv", @".ts", @".mov", @"rtmp://", @"rtsp://"]) {
        if ([lower containsString:ext]) {
            return YES;
        }
    }
    return NO;
}

- (void)resolvePlayableURL:(NSString *)rawURL completion:(void (^)(NSString *resolvedURL))completion
{
    if (rawURL.length == 0 || [MRTVBoxSourceManager isDirectMediaStreamURL:rawURL]) {
        if (completion) completion(rawURL);
        return;
    }

    NSURL *pageURL = [NSURL URLWithString:rawURL];
    if (!pageURL) {
        if (completion) completion(rawURL);
        return;
    }

    [[self.session dataTaskWithURL:pageURL completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        NSString *extracted = nil;
        if (!error && data.length > 0) {
            NSString *html = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
            if (html.length > 0) {
                html = [html stringByReplacingOccurrencesOfString:@"\\/" withString:@"/"];
                // Match var main = "...m3u8..." or any quoted "...m3u8..." URL in the share page
                NSArray<NSString *> *patterns = @[
                    @"var\\s+main\\s*=\\s*[\"']([^\"']+\\.m3u8[^\"']*)[\"']",
                    @"[\"']((?:https?://|/)[^\"'\\s]+\\.m3u8[^\"'\\s]*)[\"']"
                ];
                for (NSString *pat in patterns) {
                    NSRegularExpression *re = [NSRegularExpression regularExpressionWithPattern:pat options:NSRegularExpressionCaseInsensitive error:nil];
                    NSTextCheckingResult *match = [re firstMatchInString:html options:0 range:NSMakeRange(0, html.length)];
                    if (match && match.numberOfRanges > 1) {
                        NSString *candidate = [html substringWithRange:[match rangeAtIndex:1]];
                        if ([candidate hasPrefix:@"http://"] || [candidate hasPrefix:@"https://"]) {
                            extracted = candidate;
                        } else if ([candidate hasPrefix:@"/"]) {
                            NSURL *resolved = [NSURL URLWithString:candidate relativeToURL:pageURL];
                            extracted = resolved.absoluteString;
                        }
                        if (extracted.length > 0) break;
                    }
                }
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion) completion(extracted.length > 0 ? extracted : rawURL);
        });
    }] resume];
}

@end
