//
//  MRSourceHubDetailViewController.h
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import <Cocoa/Cocoa.h>
#import "MRTVBoxModels.h"

NS_ASSUME_NONNULL_BEGIN

typedef void (^MRSourceHubPlayEpisodeBlock)(MRTVBoxVodItem *vodItem, MRTVBoxPlaySource *playSource, NSInteger episodeIndex);

@interface MRSourceHubDetailViewController : NSViewController

@property (nonatomic, copy, nullable) MRSourceHubPlayEpisodeBlock onPlayEpisode;
@property (nonatomic, copy, nullable) dispatch_block_t onClose;

- (instancetype)initWithVodItem:(MRTVBoxVodItem *)vodItem site:(MRTVBoxSite *)site;

@end

NS_ASSUME_NONNULL_END
