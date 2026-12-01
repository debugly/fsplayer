//
//  MRSourceHubConfigSheetViewController.h
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import <Cocoa/Cocoa.h>

NS_ASSUME_NONNULL_BEGIN

@interface MRSourceHubConfigSheetViewController : NSViewController

/// Called when the user confirms loading a remote URL or local JSON path.
@property (nonatomic, copy, nullable) void (^onLoadSource)(NSString *urlString, BOOL append);

/// Called when the user removes one or clears all active sources so the parent can refresh.
@property (nonatomic, copy, nullable) void (^onActiveSourcesChanged)(void);

/// Called when the user closes the sheet.
@property (nonatomic, copy, nullable) void (^onClose)(void);

@end

NS_ASSUME_NONNULL_END
