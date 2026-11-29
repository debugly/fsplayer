//
//  MRSourceHubViewController.h
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import <Cocoa/Cocoa.h>

NS_ASSUME_NONNULL_BEGIN

typedef void (^MRSourceHubPlayBatchBlock)(NSArray<NSString *> *urls, NSDictionary<NSString *, NSDictionary *> *metadata, NSInteger startIndex);
typedef void (^MRSourceHubOpenLiveBlock)(NSString *liveURL);

@interface MRSourceHubViewController : NSViewController

@property (nonatomic, copy, nullable) MRSourceHubPlayBatchBlock onPlayBatch;
@property (nonatomic, copy, nullable) MRSourceHubOpenLiveBlock onOpenLive;

@end

NS_ASSUME_NONNULL_END
