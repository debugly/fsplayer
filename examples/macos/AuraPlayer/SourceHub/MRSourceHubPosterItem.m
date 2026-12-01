//
//  MRSourceHubPosterItem.m
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import "MRSourceHubPosterItem.h"
#import "MRTVBoxSourceManager.h"

@interface MRSourceHubPosterCardView : NSView
@property (nonatomic, copy, nullable) void (^onHoverChanged)(BOOL hovered);
@property (nonatomic, copy, nullable) void (^onClicked)(void);
@property (nonatomic, strong, nullable) NSTrackingArea *hoverArea;
@end

@implementation MRSourceHubPosterCardView

- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    if (self.hoverArea) {
        [self removeTrackingArea:self.hoverArea];
    }
    self.hoverArea = [[NSTrackingArea alloc] initWithRect:self.bounds
                                                  options:(NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect)
                                                    owner:self
                                                 userInfo:nil];
    [self addTrackingArea:self.hoverArea];
}

- (void)mouseEntered:(NSEvent *)event
{
    if (self.onHoverChanged) self.onHoverChanged(YES);
}

- (void)mouseExited:(NSEvent *)event
{
    if (self.onHoverChanged) self.onHoverChanged(NO);
}

- (void)mouseUp:(NSEvent *)event
{
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    if (NSPointInRect(pt, self.bounds) && self.onClicked) {
        self.onClicked();
    }
}

@end

@interface MRSourceHubPosterImageView : NSImageView
@property (nonatomic) BOOL fillsPoster;
@end

@implementation MRSourceHubPosterImageView

- (BOOL)wantsUpdateLayer
{
    return NO;
}

- (void)drawRect:(NSRect)dirtyRect
{
    NSSize size = self.image.size;
    NSRect bounds = self.bounds;
    if (!self.fillsPoster || size.width <= 0 || size.height <= 0 || NSIsEmptyRect(bounds)) {
        [super drawRect:dirtyRect];
        return;
    }

    CGFloat scale = MAX(NSWidth(bounds) / size.width, NSHeight(bounds) / size.height);
    CGFloat width = NSWidth(bounds) / scale;
    CGFloat height = NSHeight(bounds) / scale;
    NSRect crop = NSMakeRect((size.width - width) / 2, (size.height - height) / 2, width, height);
    [self.image drawInRect:bounds fromRect:crop operation:NSCompositingOperationSourceOver
                  fraction:1 respectFlipped:YES hints:nil];
}

@end

@interface MRSourceHubPosterItem ()
@property (nonatomic, strong) MRSourceHubPosterCardView *cardView;
@property (nonatomic, strong) MRSourceHubPosterImageView *posterImageView;
@property (nonatomic, strong) NSView *remarkBadge;
@property (nonatomic, strong) NSTextField *remarkLabel;
@property (nonatomic, strong) NSTextField *titleLabel;
@property (nonatomic, strong) NSTextField *subLabel;
@property (nonatomic, strong, nullable) MRTVBoxVodItem *vodItem;
@property (nonatomic, copy, nullable) NSString *currentPicURL;
@end

@implementation MRSourceHubPosterItem

- (void)loadView
{
    self.cardView = [[MRSourceHubPosterCardView alloc] initWithFrame:NSMakeRect(0, 0, 152, 242)];
    self.cardView.wantsLayer = YES;
    self.cardView.layer.cornerRadius = 10.0;
    self.cardView.layer.masksToBounds = YES;
    self.cardView.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.06].CGColor;
    self.cardView.layer.borderWidth = 1.0;
    self.cardView.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.08].CGColor;
    self.view = self.cardView;

    __weak typeof(self) weakSelf = self;
    self.cardView.onHoverChanged = ^(BOOL hovered) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        strongSelf.cardView.layer.borderColor = hovered
            ? [[NSColor controlAccentColor] colorWithAlphaComponent:0.9].CGColor
            : [NSColor colorWithWhite:1.0 alpha:0.08].CGColor;
        strongSelf.cardView.layer.borderWidth = hovered ? 1.5 : 1.0;
        strongSelf.cardView.layer.backgroundColor = hovered
            ? [NSColor colorWithWhite:1.0 alpha:0.11].CGColor
            : [NSColor colorWithWhite:1.0 alpha:0.06].CGColor;
    };
    self.cardView.onClicked = ^{
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (strongSelf && strongSelf.vodItem && strongSelf.onSelectItem) {
            strongSelf.onSelectItem(strongSelf.vodItem);
        }
    };

    // Poster image container
    self.posterImageView = [[MRSourceHubPosterImageView alloc] init];
    self.posterImageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.posterImageView.imageScaling = NSImageScaleNone;
    self.posterImageView.wantsLayer = YES;
    self.posterImageView.layer.backgroundColor = [NSColor colorWithWhite:0.12 alpha:1.0].CGColor;
    [self.view addSubview:self.posterImageView];

    // Remarks badge (top-right, classic Yingshicang style)
    self.remarkBadge = [[NSView alloc] init];
    self.remarkBadge.translatesAutoresizingMaskIntoConstraints = NO;
    self.remarkBadge.wantsLayer = YES;
    self.remarkBadge.layer.cornerRadius = 5.0;
    self.remarkBadge.layer.backgroundColor = [NSColor colorWithWhite:0.0 alpha:0.72].CGColor;
    [self.view addSubview:self.remarkBadge];

    self.remarkLabel = [NSTextField labelWithString:@""];
    self.remarkLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.remarkLabel.font = [NSFont systemFontOfSize:10.0 weight:NSFontWeightSemibold];
    self.remarkLabel.textColor = [NSColor colorWithRed:0.45 green:0.82 blue:1.0 alpha:1.0];
    self.remarkLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.remarkBadge addSubview:self.remarkLabel];

    // Title
    self.titleLabel = [NSTextField labelWithString:@""];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
    self.titleLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.94];
    self.titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    self.titleLabel.maximumNumberOfLines = 1;
    [self.view addSubview:self.titleLabel];

    // Subtitle (year / category)
    self.subLabel = [NSTextField labelWithString:@""];
    self.subLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.subLabel.font = [NSFont systemFontOfSize:10.5 weight:NSFontWeightRegular];
    self.subLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.50];
    self.subLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    self.subLabel.maximumNumberOfLines = 1;
    [self.view addSubview:self.subLabel];

    [NSLayoutConstraint activateConstraints:@[
        [self.posterImageView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.posterImageView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.posterImageView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.posterImageView.heightAnchor constraintEqualToConstant:194],

        [self.remarkBadge.topAnchor constraintEqualToAnchor:self.view.topAnchor constant:7],
        [self.remarkBadge.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-7],
        [self.remarkBadge.leadingAnchor constraintGreaterThanOrEqualToAnchor:self.view.leadingAnchor constant:16],
        [self.remarkBadge.heightAnchor constraintEqualToConstant:18],

        [self.remarkLabel.leadingAnchor constraintEqualToAnchor:self.remarkBadge.leadingAnchor constant:6],
        [self.remarkLabel.trailingAnchor constraintEqualToAnchor:self.remarkBadge.trailingAnchor constant:-6],
        [self.remarkLabel.centerYAnchor constraintEqualToAnchor:self.remarkBadge.centerYAnchor],

        [self.titleLabel.topAnchor constraintEqualToAnchor:self.posterImageView.bottomAnchor constant:7],
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:8],
        [self.titleLabel.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-8],

        [self.subLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:2],
        [self.subLabel.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:8],
        [self.subLabel.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-8],
    ]];
}

- (void)prepareForReuse
{
    [super prepareForReuse];
    self.currentPicURL = nil;
    self.posterImageView.image = nil;
}

- (void)configureWithVodItem:(MRTVBoxVodItem *)item
{
    self.vodItem = item;
    self.titleLabel.stringValue = item.vodName ?: @"未知影片";

    NSMutableArray<NSString *> *parts = [NSMutableArray array];
    if (item.vodYear.length > 0) [parts addObject:item.vodYear];
    if (item.typeName.length > 0) [parts addObject:item.typeName];
    if (item.vodArea.length > 0) [parts addObject:item.vodArea];
    self.subLabel.stringValue = parts.count > 0 ? [parts componentsJoinedByString:@" · "] : @"点击查看详情";

    if (item.vodRemarks.length > 0) {
        self.remarkBadge.hidden = NO;
        self.remarkLabel.stringValue = item.vodRemarks;
    } else {
        self.remarkBadge.hidden = YES;
    }

    self.currentPicURL = item.vodPic;
    self.posterImageView.fillsPoster = NO;
    if (@available(macOS 11.0, *)) {
        NSImageSymbolConfiguration *cfg = [NSImageSymbolConfiguration configurationWithPointSize:28 weight:NSFontWeightLight];
        NSImage *placeholder = [[NSImage imageWithSystemSymbolName:@"film" accessibilityDescription:nil] imageWithSymbolConfiguration:cfg];
        self.posterImageView.image = placeholder;
    } else {
        self.posterImageView.image = nil;
    }

    NSString *picURL = item.vodPic;
    if (picURL.length > 0) {
        __weak typeof(self) weakSelf = self;
        [[MRTVBoxSourceManager sharedManager] loadImageWithURLString:picURL completion:^(NSImage * _Nullable image) {
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf || ![strongSelf.currentPicURL isEqualToString:picURL]) return;
            if (image) {
                strongSelf.posterImageView.fillsPoster = YES;
                strongSelf.posterImageView.image = image;
            }
        }];
    }
}

@end
