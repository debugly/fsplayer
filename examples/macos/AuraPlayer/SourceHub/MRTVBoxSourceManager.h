//
//  MRTVBoxSourceManager.h
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import <Cocoa/Cocoa.h>
#import "MRTVBoxModels.h"

NS_ASSUME_NONNULL_BEGIN

typedef void (^MRTVBoxConfigCompletion)(MRTVBoxConfig * _Nullable config, NSError * _Nullable error);
typedef void (^MRTVBoxHomeCompletion)(NSArray<MRTVBoxCategory *> *categories, NSArray<MRTVBoxVodItem *> *vods, NSError * _Nullable error);
typedef void (^MRTVBoxVodListCompletion)(NSArray<MRTVBoxVodItem *> *vods, NSInteger pageCount, NSError * _Nullable error);
typedef void (^MRTVBoxVodDetailCompletion)(MRTVBoxVodItem * _Nullable detail, NSError * _Nullable error);
typedef void (^MRTVBoxImageCompletion)(NSImage * _Nullable image);

@interface MRTVBoxSourceManager : NSObject

+ (instancetype)sharedManager;

@property (nonatomic, strong, readonly, nullable) MRTVBoxConfig *currentConfig;
@property (nonatomic, strong, readonly, nullable) MRTVBoxSite *currentSite;
@property (nonatomic, copy, readonly) NSArray<NSDictionary<NSString *, NSString *> *> *savedSubscriptions;
@property (nonatomic, copy, readonly, nullable) NSString *activeSubscriptionURL;
@property (nonatomic, copy, readonly) NSArray<NSString *> *activeSubscriptionURLs;

/// Preprocess TVBox JSON (strip UTF-8 BOM and // or /* */ comments outside string literals).
+ (nullable id)parseLenientJSONData:(NSData *)data error:(NSError * _Nullable * _Nullable)error;

/// Register a security-scoped bookmark & sandbox cache for a user-selected local JSON file URL.
- (void)registerSecurityScopedBookmarkForFileURL:(NSURL *)fileURL;

/// Subscription persistence
- (void)saveSubscriptionWithName:(NSString *)name url:(NSString *)url;
- (void)removeSubscriptionWithURL:(NSString *)url;
- (void)removeActiveSubscriptionURL:(NSString *)url;
- (void)clearActiveSubscriptions;

/// Load single-repo or multi-repo TVBox JSON (or direct MacCMS API URL) from HTTP(S) or local file path.
- (void)loadConfigFromURLString:(NSString *)urlString completion:(MRTVBoxConfigCompletion)completion;

/// Load config and optionally append/merge its sites, lives, and repos into the current active config.
- (void)loadConfigFromURLString:(NSString *)urlString append:(BOOL)append completion:(MRTVBoxConfigCompletion)completion;

/// Load and aggregate multiple persisted config URLs in order (used on startup restore).
- (void)loadConfigsFromURLStrings:(NSArray<NSString *> *)urlStrings completion:(MRTVBoxConfigCompletion)completion;

/// Select active site
- (void)selectSite:(MRTVBoxSite *)site;

/// Fetch categories & initial home recommendations for a JSON CMS site.
- (void)fetchHomeForSite:(MRTVBoxSite *)site completion:(MRTVBoxHomeCompletion)completion;

/// Fetch paginated items for a specific category (pass nil or empty typeId for all).
- (void)fetchCategory:(nullable NSString *)typeId
                 site:(MRTVBoxSite *)site
                 page:(NSInteger)page
           completion:(MRTVBoxVodListCompletion)completion;

/// Search VOD items on a site.
- (void)searchKeyword:(NSString *)keyword
                 site:(MRTVBoxSite *)site
                 page:(NSInteger)page
           completion:(MRTVBoxVodListCompletion)completion;

/// Fetch full detail (including play sources & episodes) for a specific VOD item.
- (void)fetchDetailForVodId:(NSString *)vodId
                       site:(MRTVBoxSite *)site
                 completion:(MRTVBoxVodDetailCompletion)completion;

/// Cached asynchronous poster image loader.
- (void)loadImageWithURLString:(nullable NSString *)urlString completion:(MRTVBoxImageCompletion)completion;

/// Resolve web share URLs (e.g. /share/...) into direct playable .m3u8 / .mp4 stream URLs if needed.
- (void)resolvePlayableURL:(NSString *)rawURL completion:(void (^)(NSString *resolvedURL))completion;

@end

NS_ASSUME_NONNULL_END
