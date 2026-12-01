//
//  MRTVBoxModels.h
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface MRTVBoxRepoItem : NSObject
@property (nonatomic, copy) NSString *name;
@property (nonatomic, copy) NSString *url;
@end

@interface MRTVBoxSite : NSObject
@property (nonatomic, copy) NSString *key;
@property (nonatomic, copy) NSString *name;
@property (nonatomic, assign) NSInteger type; // 0: XML, 1: JSON CMS, 3: Spider/JS
@property (nonatomic, copy) NSString *api;
@property (nonatomic, assign) BOOL searchable;
@property (nonatomic, copy, nullable) NSString *ext;
@property (nonatomic, readonly) BOOL isJSONSupported;
@end

@interface MRTVBoxLiveSource : NSObject
@property (nonatomic, copy) NSString *name;
@property (nonatomic, copy) NSString *url;
@end

@interface MRTVBoxCategory : NSObject
@property (nonatomic, copy) NSString *typeId;
@property (nonatomic, copy, nullable) NSString *typePid;
@property (nonatomic, copy) NSString *typeName;
@end

@interface MRTVBoxPlayEpisode : NSObject
@property (nonatomic, copy) NSString *title;
@property (nonatomic, copy) NSString *url;
@end

@interface MRTVBoxPlaySource : NSObject
@property (nonatomic, copy) NSString *sourceName;
@property (nonatomic, copy) NSArray<MRTVBoxPlayEpisode *> *episodes;
@end

@interface MRTVBoxVodItem : NSObject
@property (nonatomic, copy) NSString *vodId;
@property (nonatomic, copy) NSString *vodName;
@property (nonatomic, copy, nullable) NSString *vodPic;
@property (nonatomic, copy, nullable) NSString *vodRemarks;
@property (nonatomic, copy, nullable) NSString *typeName;
@property (nonatomic, copy, nullable) NSString *vodYear;
@property (nonatomic, copy, nullable) NSString *vodArea;
@property (nonatomic, copy, nullable) NSString *vodActor;
@property (nonatomic, copy, nullable) NSString *vodDirector;
@property (nonatomic, copy, nullable) NSString *vodContent;
@property (nonatomic, copy) NSArray<MRTVBoxPlaySource *> *playSources;
@property (nonatomic, copy, nullable) NSString *siteKey;

+ (instancetype)itemFromDictionary:(NSDictionary *)dict siteKey:(nullable NSString *)siteKey;
+ (NSArray<MRTVBoxPlaySource *> *)parsePlayFrom:(nullable NSString *)playFrom playURL:(nullable NSString *)playURL;
@end

@interface MRTVBoxConfig : NSObject
@property (nonatomic, copy) NSString *sourceURL;
@property (nonatomic, copy) NSString *title;
@property (nonatomic, copy) NSArray<MRTVBoxRepoItem *> *repos;
@property (nonatomic, copy) NSArray<MRTVBoxSite *> *sites;
@property (nonatomic, copy) NSArray<MRTVBoxLiveSource *> *lives;
@property (nonatomic, readonly) BOOL isMultiRepo;
@end

NS_ASSUME_NONNULL_END
