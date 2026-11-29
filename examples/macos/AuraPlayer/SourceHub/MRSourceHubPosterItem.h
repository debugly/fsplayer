//
//  MRSourceHubPosterItem.h
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import <Cocoa/Cocoa.h>
#import "MRTVBoxModels.h"

NS_ASSUME_NONNULL_BEGIN

@interface MRSourceHubPosterItem : NSCollectionViewItem

@property (nonatomic, copy, nullable) void (^onSelectItem)(MRTVBoxVodItem *item);

- (void)configureWithVodItem:(MRTVBoxVodItem *)item;

@end

NS_ASSUME_NONNULL_END
