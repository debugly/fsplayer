//
//  MRSourceHubViewController.m
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import "MRSourceHubViewController.h"
#import "MRTVBoxModels.h"
#import "MRTVBoxSourceManager.h"
#import "MRSourceHubPosterItem.h"
#import "MRSourceHubDetailViewController.h"
#import "MRTextField.h"
#import <objc/runtime.h>

static NSUserInterfaceItemIdentifier const kPosterItemIdentifier = @"MRSourceHubPosterItem";

@interface MRLiveButtonContent : NSStackView
@end

@implementation MRLiveButtonContent
- (NSView *)hitTest:(NSPoint)point
{
    return nil;
}
@end

@interface MRSourceHubTopBarView : NSView
@end

@implementation MRSourceHubTopBarView

- (BOOL)acceptsFirstMouse:(NSEvent *)event
{
    return YES;
}

- (BOOL)mouseDownCanMoveWindow
{
    return YES;
}

- (void)mouseDown:(NSEvent *)event
{
    if (event.clickCount == 2) {
        NSString *action = [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleActionOnDoubleClick"];
        if ([action isEqualToString:@"Minimize"]) {
            [self.window miniaturize:nil];
        } else if (![action isEqualToString:@"None"]) {
            [self.window performZoom:nil];
        }
        return;
    }
    [self.window performWindowDragWithEvent:event];
}

@end

@interface MRSourceHubPassThroughView : NSView
@end

@implementation MRSourceHubPassThroughView
- (NSView *)hitTest:(NSPoint)point
{
    return nil;
}
@end

@interface MRSourceHubPassThroughLabel : NSTextField
@end

@implementation MRSourceHubPassThroughLabel
- (NSView *)hitTest:(NSPoint)point
{
    return nil;
}
@end

@interface MRSourceHubActionButton : NSButton
@end

@implementation MRSourceHubActionButton
- (NSView *)hitTest:(NSPoint)point
{
    if (!self.isEnabled) {
        return nil;
    }
    return [super hitTest:point];
}
@end

@interface MRSourceHubViewController () <NSCollectionViewDataSource, NSCollectionViewDelegate, NSSearchFieldDelegate>

// Top bar
@property (nonatomic, strong) NSLayoutConstraint *topBarLeadingConstraint;
@property (nonatomic, strong) NSPopUpButton *repoPopUp;
@property (nonatomic, strong) NSPopUpButton *sitePopUp;
@property (nonatomic, strong) NSSearchField *searchField;
@property (nonatomic, strong) NSButton *liveButton;
@property (nonatomic, strong) NSButton *configButton;

// Category bar
@property (nonatomic, strong) NSScrollView *categoryScrollView;
@property (nonatomic, strong) NSStackView *categoryStackView;
@property (nonatomic, strong) NSMutableArray<NSButton *> *categoryButtons;

// Poster wall
@property (nonatomic, strong) NSScrollView *collectionScrollView;
@property (nonatomic, strong) NSCollectionView *collectionView;
@property (nonatomic, strong) NSView *emptyStateView;
@property (nonatomic, strong) NSTextField *emptyTitleLabel;
@property (nonatomic, strong) NSTextField *emptySubLabel;
@property (nonatomic, strong) NSProgressIndicator *loadingSpinner;

// Bottom pagination bar
@property (nonatomic, strong) NSTextField *statusLabel;
@property (nonatomic, strong) NSButton *prevPageBtn;
@property (nonatomic, strong) NSTextField *pageLabel;
@property (nonatomic, strong) NSButton *nextPageBtn;

// State
@property (nonatomic, copy) NSArray<MRTVBoxCategory *> *categories;
@property (nonatomic, copy) NSArray<MRTVBoxVodItem *> *vodItems;
@property (nonatomic, copy, nullable) NSString *selectedCategoryId;
@property (nonatomic, copy, nullable) NSString *activeSearchKeyword;
@property (nonatomic, assign) NSInteger currentPage;
@property (nonatomic, assign) NSInteger totalPages;
@property (nonatomic, copy) NSArray<MRTVBoxRepoItem *> *currentMultiRepos;
@property (nonatomic, assign) NSUInteger requestToken;
@property (nonatomic, assign) BOOL loadingConfig;
@property (nonatomic, assign) BOOL loadingHome;

@end

@implementation MRSourceHubViewController

- (instancetype)init
{
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        self.title = @"Aura 影视库";
        _categories = @[];
        _vodItems = @[];
        _categoryButtons = [NSMutableArray array];
        _currentPage = 1;
        _totalPages = 1;
    }
    return self;
}

- (void)loadView
{
    self.view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 980, 660)];
    if (@available(macOS 10.14, *)) {
        self.view.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    }
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    [self setupLayout];
    [self autoLoadLastSubscription];
}

- (void)viewDidAppear
{
    [super viewDidAppear];
    NSWindow *window = self.view.window;
    if (window) {
        window.styleMask |= NSWindowStyleMaskFullSizeContentView;
        window.titleVisibility = NSWindowTitleHidden;
        window.titlebarAppearsTransparent = YES;
        if (@available(macOS 11.0, *)) {
            window.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
        }
    }
    [self updateTopBarLeadingInset];
}

- (void)viewDidLayout
{
    [super viewDidLayout];
    [self updateTopBarLeadingInset];
}

- (void)updateTopBarLeadingInset
{
    if (!self.topBarLeadingConstraint) return;
    CGFloat leadingInset = 78.0;
    NSWindow *window = self.view.window;
    if (window) {
        if ((window.styleMask & NSWindowStyleMaskFullScreen) != 0) {
            leadingInset = 18.0;
        } else {
            NSButton *zoomButton = [window standardWindowButton:NSWindowZoomButton];
            if (zoomButton && !zoomButton.hidden && zoomButton.window == window) {
                NSRect zoomRectInView = [self.view convertRect:zoomButton.bounds fromView:zoomButton];
                leadingInset = MAX(78.0, ceil(NSMaxX(zoomRectInView)) + 16.0);
            }
        }
    }
    if (fabs(self.topBarLeadingConstraint.constant - leadingInset) > 0.5) {
        self.topBarLeadingConstraint.constant = leadingInset;
    }
}

#pragma mark - Layout (Yingshicang Style)

- (void)setupLayout
{
    self.view.wantsLayer = YES;
    self.view.layer.backgroundColor = [NSColor colorWithRed:0.07 green:0.08 blue:0.10 alpha:1.0].CGColor;

    // 1. Top Header Bar (Merged into transparent window titlebar)
    MRSourceHubTopBarView *topBar = [[MRSourceHubTopBarView alloc] init];
    topBar.translatesAutoresizingMaskIntoConstraints = NO;
    topBar.wantsLayer = YES;
    topBar.layer.backgroundColor = [NSColor colorWithRed:0.10 green:0.11 blue:0.14 alpha:1.0].CGColor;
    [self.view addSubview:topBar];

    MRSourceHubPassThroughView *topBorder = [[MRSourceHubPassThroughView alloc] init];
    topBorder.translatesAutoresizingMaskIntoConstraints = NO;
    topBorder.wantsLayer = YES;
    topBorder.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.09].CGColor;
    [topBar addSubview:topBorder];

    MRSourceHubPassThroughLabel *brandLabel = [MRSourceHubPassThroughLabel labelWithString:@"影视库"];
    brandLabel.translatesAutoresizingMaskIntoConstraints = NO;
    brandLabel.font = [NSFont systemFontOfSize:16 weight:NSFontWeightBold];
    brandLabel.textColor = [NSColor whiteColor];
    [brandLabel setContentCompressionResistancePriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    [topBar addSubview:brandLabel];

    self.repoPopUp = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    self.repoPopUp.focusRingType = NSFocusRingTypeNone;
    self.repoPopUp.translatesAutoresizingMaskIntoConstraints = NO;
    self.repoPopUp.controlSize = NSControlSizeSmall;
    [self.repoPopUp setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    self.repoPopUp.target = self;
    self.repoPopUp.action = @selector(onRepoChanged:);
    self.repoPopUp.hidden = YES;
    [topBar addSubview:self.repoPopUp];

    self.sitePopUp = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    self.sitePopUp.focusRingType = NSFocusRingTypeNone;
    self.sitePopUp.translatesAutoresizingMaskIntoConstraints = NO;
    self.sitePopUp.bordered = NO;
    self.sitePopUp.font = [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold];
    self.sitePopUp.wantsLayer = YES;
    self.sitePopUp.layer.cornerRadius = 7;
    self.sitePopUp.layer.backgroundColor = [NSColor colorWithRed:0.15 green:0.19 blue:0.25 alpha:1].CGColor;
    self.sitePopUp.layer.borderWidth = 1;
    self.sitePopUp.layer.borderColor = [NSColor colorWithRed:0.43 green:0.65 blue:0.90 alpha:0.35].CGColor;
    self.sitePopUp.accessibilityLabel = @"资源站点";
    self.sitePopUp.target = self;
    self.sitePopUp.action = @selector(onSiteChanged:);
    [self.sitePopUp addItemWithTitle:@"未配置站点"];
    [topBar addSubview:self.sitePopUp];

    self.searchField = [[NSSearchField alloc] init];
    self.searchField.focusRingType = NSFocusRingTypeNone;
    self.searchField.translatesAutoresizingMaskIntoConstraints = NO;
    self.searchField.placeholderString = @"搜索影片名…";
    self.searchField.controlSize = NSControlSizeLarge;
    self.searchField.font = [NSFont systemFontOfSize:14];
    self.searchField.bezelStyle = NSTextFieldRoundedBezel;
    NSLayoutConstraint *searchWidth = [self.searchField.widthAnchor constraintEqualToConstant:220];
    searchWidth.priority = NSLayoutPriorityDefaultHigh;
    searchWidth.active = YES;
    self.searchField.delegate = self;
    self.searchField.target = self;
    self.searchField.action = @selector(onSearchSubmitted:);
    [topBar addSubview:self.searchField];

    self.liveButton = [MRSourceHubActionButton buttonWithTitle:@"直播" target:self action:@selector(onLiveClicked:)];
    self.liveButton.focusRingType = NSFocusRingTypeNone;
    self.liveButton.translatesAutoresizingMaskIntoConstraints = NO;
    self.liveButton.bordered = NO;
    self.liveButton.font = [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold];
    self.liveButton.wantsLayer = YES;
    self.liveButton.layer.cornerRadius = 13;
    NSColor *liveTint = [NSColor colorWithRed:1 green:0.55 blue:0.55 alpha:1];
    self.liveButton.contentTintColor = liveTint;
    self.liveButton.layer.backgroundColor = [liveTint colorWithAlphaComponent:0.13].CGColor;
    self.liveButton.layer.borderWidth = 1;
    self.liveButton.layer.borderColor = [liveTint colorWithAlphaComponent:0.35].CGColor;
    if (@available(macOS 11.0, *)) {
        NSImage *symbol = [NSImage imageWithSystemSymbolName:@"antenna.radiowaves.left.and.right" accessibilityDescription:nil];
        if (symbol) {
            NSTextField *label = [NSTextField labelWithString:self.liveButton.title];
            label.font = self.liveButton.font;
            label.textColor = liveTint;
            NSImageView *icon = [NSImageView imageViewWithImage:symbol];
            icon.imageScaling = NSImageScaleProportionallyUpOrDown;
            icon.contentTintColor = liveTint;
            MRLiveButtonContent *content = [MRLiveButtonContent stackViewWithViews:@[icon, label]];
            content.orientation = NSUserInterfaceLayoutOrientationHorizontal;
            content.alignment = NSLayoutAttributeCenterY;
            content.spacing = 4;
            content.translatesAutoresizingMaskIntoConstraints = NO;
            self.liveButton.accessibilityLabel = label.stringValue;
            self.liveButton.title = @"";
            [self.liveButton addSubview:content];
            [NSLayoutConstraint activateConstraints:@[
                [icon.widthAnchor constraintEqualToConstant:14],
                [icon.heightAnchor constraintEqualToConstant:14],
                [content.centerXAnchor constraintEqualToAnchor:self.liveButton.centerXAnchor],
                [content.centerYAnchor constraintEqualToAnchor:self.liveButton.centerYAnchor],
            ]];
        }
    }
    self.liveButton.alphaValue = 0.45;
    self.liveButton.enabled = NO;
    [topBar addSubview:self.liveButton];

    self.configButton = [NSButton buttonWithTitle:@"配置源" target:self action:@selector(onConfigSourceClicked:)];
    self.configButton.focusRingType = NSFocusRingTypeNone;
    self.configButton.translatesAutoresizingMaskIntoConstraints = NO;
    self.configButton.bordered = NO;
    self.configButton.wantsLayer = YES;
    self.configButton.layer.cornerRadius = 6.0;
    self.configButton.layer.backgroundColor = [NSColor controlAccentColor].CGColor;
    self.configButton.font = [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold];
    self.configButton.contentTintColor = [NSColor whiteColor];
    [topBar addSubview:self.configButton];

    // 2. Category Bar
    NSView *catBar = [[NSView alloc] init];
    catBar.translatesAutoresizingMaskIntoConstraints = NO;
    catBar.wantsLayer = YES;
    catBar.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.03].CGColor;
    [self.view addSubview:catBar];

    self.categoryScrollView = [[NSScrollView alloc] init];
    self.categoryScrollView.translatesAutoresizingMaskIntoConstraints = NO;
    self.categoryScrollView.borderType = NSNoBorder;
    self.categoryScrollView.drawsBackground = NO;
    self.categoryScrollView.hasHorizontalScroller = NO;
    self.categoryScrollView.hasVerticalScroller = NO;
    [catBar addSubview:self.categoryScrollView];

    self.categoryStackView = [[NSStackView alloc] init];
    self.categoryStackView.translatesAutoresizingMaskIntoConstraints = NO;
    self.categoryStackView.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    self.categoryStackView.alignment = NSLayoutAttributeCenterY;
    self.categoryStackView.spacing = 8;
    self.categoryStackView.edgeInsets = NSEdgeInsetsMake(0, 16, 0, 16);
    self.categoryScrollView.documentView = self.categoryStackView;

    // 3. Poster Collection View
    NSCollectionViewFlowLayout *layout = [[NSCollectionViewFlowLayout alloc] init];
    layout.itemSize = NSMakeSize(152, 242);
    layout.minimumInteritemSpacing = 14;
    layout.minimumLineSpacing = 16;
    layout.sectionInset = NSEdgeInsetsMake(16, 18, 16, 18);

    self.collectionView = [[NSCollectionView alloc] init];
    self.collectionView.collectionViewLayout = layout;
    self.collectionView.dataSource = self;
    self.collectionView.delegate = self;
    self.collectionView.backgroundColors = @[[NSColor clearColor]];
    self.collectionView.selectable = YES;
    [self.collectionView registerClass:[MRSourceHubPosterItem class] forItemWithIdentifier:kPosterItemIdentifier];

    self.collectionScrollView = [[NSScrollView alloc] init];
    self.collectionScrollView.translatesAutoresizingMaskIntoConstraints = NO;
    self.collectionScrollView.borderType = NSNoBorder;
    self.collectionScrollView.drawsBackground = NO;
    self.collectionScrollView.hasVerticalScroller = YES;
    self.collectionScrollView.autohidesScrollers = YES;
    self.collectionScrollView.documentView = self.collectionView;
    [self.view addSubview:self.collectionScrollView];

    // 4. Empty State Overlay
    self.emptyStateView = [[NSView alloc] init];
    self.emptyStateView.translatesAutoresizingMaskIntoConstraints = NO;
    self.emptyStateView.hidden = YES;
    [self.view addSubview:self.emptyStateView];

    self.emptyTitleLabel = [NSTextField labelWithString:@"尚未导入 JSON 影视源"];
    self.emptyTitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.emptyTitleLabel.font = [NSFont systemFontOfSize:17 weight:NSFontWeightSemibold];
    self.emptyTitleLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.9];
    self.emptyTitleLabel.alignment = NSTextAlignmentCenter;
    [self.emptyStateView addSubview:self.emptyTitleLabel];

    self.emptySubLabel = [NSTextField wrappingLabelWithString:@"支持 TVBox 单仓 JSON、多仓 JSON（urls）、苹果 CMS JSON 接口及本地 .json 文件"];
    self.emptySubLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.emptySubLabel.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightRegular];
    self.emptySubLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.55];
    self.emptySubLabel.alignment = NSTextAlignmentCenter;
    [self.emptyStateView addSubview:self.emptySubLabel];

    NSButton *emptyCTA = [NSButton buttonWithTitle:@"导入 / 配置 JSON 源" target:self action:@selector(onConfigSourceClicked:)];
    emptyCTA.focusRingType = NSFocusRingTypeNone;
    emptyCTA.translatesAutoresizingMaskIntoConstraints = NO;
    emptyCTA.bordered = NO;
    emptyCTA.wantsLayer = YES;
    emptyCTA.layer.cornerRadius = 8.0;
    emptyCTA.layer.backgroundColor = [NSColor controlAccentColor].CGColor;
    emptyCTA.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    emptyCTA.contentTintColor = [NSColor whiteColor];
    [self.emptyStateView addSubview:emptyCTA];

    self.loadingSpinner = [[NSProgressIndicator alloc] init];
    self.loadingSpinner.translatesAutoresizingMaskIntoConstraints = NO;
    self.loadingSpinner.style = NSProgressIndicatorStyleSpinning;
    self.loadingSpinner.controlSize = NSControlSizeRegular;
    self.loadingSpinner.displayedWhenStopped = NO;
    [self.view addSubview:self.loadingSpinner];

    // 5. Bottom Pagination Bar
    NSView *bottomBar = [[NSView alloc] init];
    bottomBar.translatesAutoresizingMaskIntoConstraints = NO;
    bottomBar.wantsLayer = YES;
    bottomBar.layer.backgroundColor = [NSColor colorWithRed:0.10 green:0.11 blue:0.14 alpha:1.0].CGColor;
    [self.view addSubview:bottomBar];

    self.statusLabel = [NSTextField labelWithString:@"就绪"];
    self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusLabel.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular];
    self.statusLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.6];
    self.statusLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [bottomBar addSubview:self.statusLabel];

    self.prevPageBtn = [NSButton buttonWithTitle:@"上一页" target:self action:@selector(onPrevPage:)];
    self.prevPageBtn.focusRingType = NSFocusRingTypeNone;
    self.prevPageBtn.translatesAutoresizingMaskIntoConstraints = NO;
    self.prevPageBtn.bezelStyle = NSBezelStyleRounded;
    self.prevPageBtn.controlSize = NSControlSizeSmall;
    self.prevPageBtn.enabled = NO;
    [bottomBar addSubview:self.prevPageBtn];

    self.pageLabel = [NSTextField labelWithString:@"1 / 1"];
    self.pageLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.pageLabel.font = [NSFont monospacedDigitSystemFontOfSize:11.5 weight:NSFontWeightMedium];
    self.pageLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.85];
    self.pageLabel.alignment = NSTextAlignmentCenter;
    [bottomBar addSubview:self.pageLabel];

    self.nextPageBtn = [NSButton buttonWithTitle:@"下一页" target:self action:@selector(onNextPage:)];
    self.nextPageBtn.focusRingType = NSFocusRingTypeNone;
    self.nextPageBtn.translatesAutoresizingMaskIntoConstraints = NO;
    self.nextPageBtn.bezelStyle = NSBezelStyleRounded;
    self.nextPageBtn.controlSize = NSControlSizeSmall;
    self.nextPageBtn.enabled = NO;
    [bottomBar addSubview:self.nextPageBtn];

    self.topBarLeadingConstraint = [brandLabel.leadingAnchor constraintEqualToAnchor:topBar.leadingAnchor constant:78];

    [NSLayoutConstraint activateConstraints:@[
        // Top bar
        [topBar.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [topBar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [topBar.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [topBar.heightAnchor constraintEqualToConstant:48],

        [topBorder.bottomAnchor constraintEqualToAnchor:topBar.bottomAnchor],
        [topBorder.leadingAnchor constraintEqualToAnchor:topBar.leadingAnchor],
        [topBorder.trailingAnchor constraintEqualToAnchor:topBar.trailingAnchor],
        [topBorder.heightAnchor constraintEqualToConstant:0.5],

        self.topBarLeadingConstraint,
        [brandLabel.centerYAnchor constraintEqualToAnchor:topBar.centerYAnchor],

        [self.sitePopUp.leadingAnchor constraintEqualToAnchor:brandLabel.trailingAnchor constant:14],
        [self.sitePopUp.centerYAnchor constraintEqualToAnchor:topBar.centerYAnchor],
        [self.sitePopUp.heightAnchor constraintEqualToConstant:28],
        [self.sitePopUp.widthAnchor constraintGreaterThanOrEqualToConstant:130],
        [self.sitePopUp.widthAnchor constraintLessThanOrEqualToConstant:220],

        [self.repoPopUp.leadingAnchor constraintEqualToAnchor:self.sitePopUp.trailingAnchor constant:8],
        [self.repoPopUp.centerYAnchor constraintEqualToAnchor:topBar.centerYAnchor],
        [self.repoPopUp.widthAnchor constraintLessThanOrEqualToConstant:150],

        [self.configButton.trailingAnchor constraintEqualToAnchor:topBar.trailingAnchor constant:-18],
        [self.configButton.centerYAnchor constraintEqualToAnchor:topBar.centerYAnchor],
        [self.configButton.widthAnchor constraintEqualToConstant:72],
        [self.configButton.heightAnchor constraintEqualToConstant:26],

        [self.liveButton.trailingAnchor constraintEqualToAnchor:self.configButton.leadingAnchor constant:-10],
        [self.liveButton.centerYAnchor constraintEqualToAnchor:topBar.centerYAnchor],
        [self.liveButton.widthAnchor constraintEqualToConstant:68],
        [self.liveButton.heightAnchor constraintEqualToConstant:26],

        [self.searchField.trailingAnchor constraintEqualToAnchor:self.liveButton.leadingAnchor constant:-10],
        [self.searchField.centerYAnchor constraintEqualToAnchor:topBar.centerYAnchor],
        [self.searchField.leadingAnchor constraintGreaterThanOrEqualToAnchor:self.repoPopUp.trailingAnchor constant:8],
        [self.searchField.heightAnchor constraintEqualToConstant:32],
        [self.searchField.widthAnchor constraintLessThanOrEqualToConstant:220],
        [self.searchField.widthAnchor constraintGreaterThanOrEqualToConstant:120],

        // Category bar
        [catBar.topAnchor constraintEqualToAnchor:topBar.bottomAnchor],
        [catBar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [catBar.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [catBar.heightAnchor constraintEqualToConstant:42],

        [self.categoryScrollView.topAnchor constraintEqualToAnchor:catBar.topAnchor],
        [self.categoryScrollView.bottomAnchor constraintEqualToAnchor:catBar.bottomAnchor],
        [self.categoryScrollView.leadingAnchor constraintEqualToAnchor:catBar.leadingAnchor],
        [self.categoryScrollView.trailingAnchor constraintEqualToAnchor:catBar.trailingAnchor],
        [self.categoryStackView.leadingAnchor constraintEqualToAnchor:self.categoryScrollView.contentView.leadingAnchor],
        [self.categoryStackView.topAnchor constraintEqualToAnchor:self.categoryScrollView.contentView.topAnchor],
        [self.categoryStackView.heightAnchor constraintEqualToAnchor:catBar.heightAnchor],

        // Poster wall
        [self.collectionScrollView.topAnchor constraintEqualToAnchor:catBar.bottomAnchor],
        [self.collectionScrollView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.collectionScrollView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.collectionScrollView.bottomAnchor constraintEqualToAnchor:bottomBar.topAnchor],

        // Empty state
        [self.emptyStateView.centerXAnchor constraintEqualToAnchor:self.collectionScrollView.centerXAnchor],
        [self.emptyStateView.centerYAnchor constraintEqualToAnchor:self.collectionScrollView.centerYAnchor],
        [self.emptyStateView.widthAnchor constraintEqualToConstant:440],
        [self.emptyStateView.heightAnchor constraintEqualToConstant:140],

        [self.emptyTitleLabel.topAnchor constraintEqualToAnchor:self.emptyStateView.topAnchor],
        [self.emptyTitleLabel.centerXAnchor constraintEqualToAnchor:self.emptyStateView.centerXAnchor],

        [self.emptySubLabel.topAnchor constraintEqualToAnchor:self.emptyTitleLabel.bottomAnchor constant:8],
        [self.emptySubLabel.leadingAnchor constraintEqualToAnchor:self.emptyStateView.leadingAnchor],
        [self.emptySubLabel.trailingAnchor constraintEqualToAnchor:self.emptyStateView.trailingAnchor],

        [emptyCTA.topAnchor constraintEqualToAnchor:self.emptySubLabel.bottomAnchor constant:18],
        [emptyCTA.centerXAnchor constraintEqualToAnchor:self.emptyStateView.centerXAnchor],
        [emptyCTA.widthAnchor constraintEqualToConstant:176],
        [emptyCTA.heightAnchor constraintEqualToConstant:34],

        [self.loadingSpinner.centerXAnchor constraintEqualToAnchor:self.collectionScrollView.centerXAnchor],
        [self.loadingSpinner.centerYAnchor constraintEqualToAnchor:self.collectionScrollView.centerYAnchor],

        // Bottom bar
        [bottomBar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [bottomBar.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [bottomBar.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [bottomBar.heightAnchor constraintEqualToConstant:40],

        [self.statusLabel.leadingAnchor constraintEqualToAnchor:bottomBar.leadingAnchor constant:18],
        [self.statusLabel.centerYAnchor constraintEqualToAnchor:bottomBar.centerYAnchor],
        [self.statusLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.prevPageBtn.leadingAnchor constant:-16],

        [self.nextPageBtn.trailingAnchor constraintEqualToAnchor:bottomBar.trailingAnchor constant:-18],
        [self.nextPageBtn.centerYAnchor constraintEqualToAnchor:bottomBar.centerYAnchor],

        [self.pageLabel.trailingAnchor constraintEqualToAnchor:self.nextPageBtn.leadingAnchor constant:-10],
        [self.pageLabel.centerYAnchor constraintEqualToAnchor:bottomBar.centerYAnchor],
        [self.pageLabel.widthAnchor constraintGreaterThanOrEqualToConstant:52],

        [self.prevPageBtn.trailingAnchor constraintEqualToAnchor:self.pageLabel.leadingAnchor constant:-10],
        [self.prevPageBtn.centerYAnchor constraintEqualToAnchor:bottomBar.centerYAnchor],
    ]];
}

#pragma mark - Config & Data Loading

- (void)autoLoadLastSubscription
{
    NSArray<NSString *> *urls = [MRTVBoxSourceManager sharedManager].activeSubscriptionURLs;
    if (urls.count > 1) {
        [self loadAggregatedConfigsFromURLs:urls];
    } else if (urls.count == 1) {
        [self loadConfigFromURL:urls.firstObject isSubRepo:NO append:NO];
    } else {
        self.emptyStateView.hidden = NO;
    }
}

- (void)clearDisplayedContent
{
    self.selectedCategoryId = nil;
    self.activeSearchKeyword = nil;
    self.searchField.stringValue = @"";
    self.currentPage = 1;
    self.totalPages = 1;
    self.categories = @[];
    self.vodItems = @[];
    [self rebuildCategoryButtons];
    [self.collectionView reloadData];
    [self updatePaginationUI];
}

- (void)applyLoadedConfig:(MRTVBoxConfig *)config isSubRepo:(BOOL)isSubRepo append:(BOOL)append previousSite:(nullable MRTVBoxSite *)previousSite
{
    // Handle multi-repo (影视仓 urls)
    if (config.isMultiRepo && !isSubRepo) {
        self.currentMultiRepos = config.repos;
        [self.repoPopUp removeAllItems];
        for (MRTVBoxRepoItem *r in config.repos) {
            [self.repoPopUp addItemWithTitle:r.name];
        }
        self.repoPopUp.hidden = NO;
        MRTVBoxRepoItem *firstRepo = config.repos.firstObject;
        if (firstRepo) {
            [self loadConfigFromURL:firstRepo.url isSubRepo:YES append:append];
        }
        return;
    }

    if (!isSubRepo && !append) {
        self.currentMultiRepos = @[];
        self.repoPopUp.hidden = YES;
    }

    // Populate site dropdown
    [self.sitePopUp removeAllItems];
    MRTVBoxSite *activeSite = [MRTVBoxSourceManager sharedManager].currentSite;
    for (MRTVBoxSite *s in config.sites) {
        NSString *label = s.isJSONSupported ? s.name : [NSString stringWithFormat:@"%@ (非JSON)", s.name];
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:label action:NULL keyEquivalent:@""];
        item.representedObject = s;
        [self.sitePopUp.menu addItem:item];
        if (s == activeSite) {
            [self.sitePopUp selectItem:item];
        }
    }
    if (config.sites.count == 0) {
        [self.sitePopUp addItemWithTitle:@"无可用站点"];
    }

    self.liveButton.enabled = (config.lives.count > 0);
    self.liveButton.alphaValue = self.liveButton.enabled ? 1 : 0.45;

    if (activeSite) {
        if (append && activeSite == previousSite && self.vodItems.count > 0) {
            // Appended a pure live source (or duplicate site); keep current grid intact and update status.
            self.statusLabel.stringValue = [NSString stringWithFormat:@"已追加源 · 共 %lu 个站点 · %lu 个直播源",
                                            (unsigned long)config.sites.count,
                                            (unsigned long)config.lives.count];
        } else {
            [self loadHomeForSite:activeSite];
        }
    } else if (config.lives.count > 0) {
        [self clearDisplayedContent];
        self.statusLabel.stringValue = [NSString stringWithFormat:@"已加载 %lu 个直播源，可点击右上角「直播」播放", (unsigned long)config.lives.count];
        self.emptyStateView.hidden = NO;
        self.emptyTitleLabel.stringValue = @"已加载直播源";
        self.emptySubLabel.stringValue = @"点击右上角「直播」按钮即可展开频道播放，或继续追加点播 JSON 源";
    } else {
        [self clearDisplayedContent];
        self.statusLabel.stringValue = @"配置已加载，但未找到可解析站点";
        self.emptyTitleLabel.stringValue = @"无可用站点";
        self.emptySubLabel.stringValue = @"当前配置未包含可解析的点播站点，请重新配置或追加其他 JSON 源";
        self.emptyStateView.hidden = NO;
    }
}

- (void)loadAggregatedConfigsFromURLs:(NSArray<NSString *> *)urls
{
    NSUInteger token = ++self.requestToken;
    self.loadingConfig = YES;
    self.loadingHome = NO;
    self.sitePopUp.enabled = NO;
    self.searchField.enabled = NO;
    [self setLoading:YES status:[NSString stringWithFormat:@"正在恢复 %lu 个已汇集影视源…", (unsigned long)urls.count]];
    __weak typeof(self) weakSelf = self;
    [[MRTVBoxSourceManager sharedManager] loadConfigsFromURLStrings:urls completion:^(MRTVBoxConfig * _Nullable config, NSError * _Nullable error) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf || strongSelf.requestToken != token) return;
        strongSelf.loadingConfig = NO;
        strongSelf.sitePopUp.enabled = YES;
        strongSelf.searchField.enabled = YES;
        [strongSelf setLoading:NO status:nil];

        if (error || !config) {
            strongSelf.statusLabel.stringValue = [NSString stringWithFormat:@"加载失败：%@", error.localizedDescription ?: @"未知错误"];
            strongSelf.emptyStateView.hidden = (strongSelf.vodItems.count > 0);
            strongSelf.emptyTitleLabel.stringValue = @"源加载失败";
            strongSelf.emptySubLabel.stringValue = error.localizedDescription ?: @"请检查网络或 JSON 格式后重试";
            return;
        }
        [strongSelf applyLoadedConfig:config isSubRepo:NO append:NO previousSite:nil];
    }];
}

- (void)loadConfigFromURL:(NSString *)urlString isSubRepo:(BOOL)isSubRepo
{
    [self loadConfigFromURL:urlString isSubRepo:isSubRepo append:NO];
}

- (void)loadConfigFromURL:(NSString *)urlString isSubRepo:(BOOL)isSubRepo append:(BOOL)append
{
    NSUInteger token = ++self.requestToken;
    MRTVBoxSite *previousSite = [MRTVBoxSourceManager sharedManager].currentSite;
    self.loadingConfig = YES;
    self.loadingHome = NO;
    self.sitePopUp.enabled = NO;
    self.searchField.enabled = NO;
    [self setLoading:YES status:[NSString stringWithFormat:@"%@：%@", append ? @"正在追加源" : @"正在加载源", urlString]];
    __weak typeof(self) weakSelf = self;
    [[MRTVBoxSourceManager sharedManager] loadConfigFromURLString:urlString append:append completion:^(MRTVBoxConfig * _Nullable config, NSError * _Nullable error) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf || strongSelf.requestToken != token) return;
        strongSelf.loadingConfig = NO;
        strongSelf.sitePopUp.enabled = YES;
        strongSelf.searchField.enabled = YES;
        [strongSelf setLoading:NO status:nil];

        if (error || !config) {
            BOOL isLocalPath = ([urlString hasPrefix:@"/"] || [urlString hasPrefix:@"file://"]);
            BOOL isPermissionDenied = ([error.domain isEqualToString:NSCocoaErrorDomain] && error.code == NSFileReadNoPermissionError);
            if (isLocalPath && isPermissionDenied) {
                [strongSelf promptReauthorizeLocalFileAtPath:urlString];
                return;
            }
            strongSelf.statusLabel.stringValue = [NSString stringWithFormat:@"加载失败：%@", error.localizedDescription ?: @"未知错误"];
            strongSelf.emptyStateView.hidden = (strongSelf.vodItems.count > 0);
            strongSelf.emptyTitleLabel.stringValue = @"源加载失败";
            strongSelf.emptySubLabel.stringValue = error.localizedDescription ?: @"请检查网络或 JSON 格式后重试";
            return;
        }

        [strongSelf applyLoadedConfig:config isSubRepo:isSubRepo append:append previousSite:previousSite];
    }];
}

- (void)loadHomeForSite:(MRTVBoxSite *)site
{
    NSUInteger token = ++self.requestToken;
    self.loadingHome = YES;
    self.searchField.enabled = NO;
    self.selectedCategoryId = nil;
    self.activeSearchKeyword = nil;
    self.searchField.stringValue = @"";
    self.currentPage = 1;
    self.totalPages = 1;
    self.categories = @[];
    self.vodItems = @[];
    [self rebuildCategoryButtons];
    [self.collectionView reloadData];
    [self updatePaginationUI];

    [self setLoading:YES status:[NSString stringWithFormat:@"正在加载「%@」首页…", site.name]];
    __weak typeof(self) weakSelf = self;
    [[MRTVBoxSourceManager sharedManager] fetchHomeForSite:site completion:^(NSArray<MRTVBoxCategory *> *categories, NSArray<MRTVBoxVodItem *> *vods, NSError * _Nullable error) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf || strongSelf.requestToken != token) return;
        strongSelf.loadingHome = NO;
        strongSelf.searchField.enabled = YES;
        [strongSelf setLoading:NO status:nil];

        strongSelf.categories = categories;
        strongSelf.vodItems = vods;
        [strongSelf rebuildCategoryButtons];
        [strongSelf.collectionView reloadData];
        [strongSelf updatePaginationUI];

        if (error && vods.count == 0) {
            strongSelf.statusLabel.stringValue = error.localizedDescription;
            strongSelf.emptyTitleLabel.stringValue = site.name;
            strongSelf.emptySubLabel.stringValue = error.localizedDescription;
            strongSelf.emptyStateView.hidden = NO;
        } else {
            strongSelf.statusLabel.stringValue = [NSString stringWithFormat:@"当前站点：%@ · 共 %lu 部影片", site.name, (unsigned long)vods.count];
            strongSelf.emptyStateView.hidden = (vods.count > 0);
            if (vods.count == 0) {
                strongSelf.emptyTitleLabel.stringValue = site.name;
                strongSelf.emptySubLabel.stringValue = @"该分类暂无影片，可尝试点击上方其他频道";
            }
        }
    }];
}

- (void)loadCurrentPage
{
    MRTVBoxSite *site = self.sitePopUp.selectedItem.representedObject;
    if (!site || self.loadingConfig) return;

    NSUInteger token = ++self.requestToken;
    NSString *categoryID = self.selectedCategoryId;
    self.vodItems = @[];
    [self.collectionView reloadData];

    __weak typeof(self) weakSelf = self;
    if (self.activeSearchKeyword.length > 0) {
        [self setLoading:YES status:[NSString stringWithFormat:@"正在「%@」搜索「%@」…", site.name, self.activeSearchKeyword]];
        [[MRTVBoxSourceManager sharedManager] searchKeyword:self.activeSearchKeyword site:site page:self.currentPage completion:^(NSArray<MRTVBoxVodItem *> *vods, NSInteger pageCount, NSError * _Nullable error) {
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf || strongSelf.requestToken != token) return;
            [strongSelf setLoading:NO status:nil];
            strongSelf.vodItems = vods;
            strongSelf.totalPages = pageCount;
            [strongSelf.collectionView reloadData];
            [strongSelf updatePaginationUI];
            strongSelf.statusLabel.stringValue = [NSString stringWithFormat:@"%@ · 搜索「%@」：找到 %lu 条结果", site.name, strongSelf.activeSearchKeyword, (unsigned long)vods.count];
            strongSelf.emptyStateView.hidden = (vods.count > 0);
            if (vods.count == 0) {
                strongSelf.emptyTitleLabel.stringValue = @"未找到相关影片";
                strongSelf.emptySubLabel.stringValue = @"可以尝试切换右上角站点或更换关键词";
            }
        }];
    } else {
        [self setLoading:YES status:[NSString stringWithFormat:@"正在加载「%@」第 %ld 页…", site.name, (long)self.currentPage]];
        [[MRTVBoxSourceManager sharedManager] fetchCategory:categoryID site:site page:self.currentPage completion:^(NSArray<MRTVBoxVodItem *> *vods, NSInteger pageCount, NSError * _Nullable error) {
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf || strongSelf.requestToken != token) return;
            [strongSelf setLoading:NO status:nil];
            strongSelf.vodItems = vods;
            strongSelf.totalPages = pageCount;
            [strongSelf.collectionView reloadData];
            [strongSelf updatePaginationUI];
            strongSelf.statusLabel.stringValue = error
                ? [NSString stringWithFormat:@"%@ · 频道加载失败", site.name]
                : [NSString stringWithFormat:@"当前站点：%@ · 本页 %lu 部", site.name, (unsigned long)vods.count];
            strongSelf.emptyStateView.hidden = (vods.count > 0);
            if (vods.count == 0) {
                strongSelf.emptyTitleLabel.stringValue = site.name;
                NSMutableArray<NSString *> *children = [NSMutableArray array];
                for (MRTVBoxCategory *category in strongSelf.categories) {
                    if ([category.typePid isEqualToString:categoryID]) {
                        [children addObject:category.typeName];
                    }
                }
                strongSelf.emptySubLabel.stringValue = error.localizedDescription ?: (children.count > 0
                    ? [NSString stringWithFormat:@"当前频道暂无影片，可选择子频道：%@", [children componentsJoinedByString:@"、"]]
                    : @"当前频道暂无影片");
            }
        }];
    }
}

#pragma mark - Category Bar UI

- (void)rebuildCategoryButtons
{
    for (NSView *sub in [self.categoryStackView.arrangedSubviews copy]) {
        [self.categoryStackView removeArrangedSubview:sub];
        [sub removeFromSuperview];
    }
    [self.categoryButtons removeAllObjects];

    NSMutableArray<NSDictionary *> *tabs = [NSMutableArray arrayWithObject:@{@"id": @"", @"name": @"推荐"}];
    for (MRTVBoxCategory *c in self.categories) {
        [tabs addObject:@{@"id": c.typeId, @"name": c.typeName}];
    }

    for (NSUInteger i = 0; i < tabs.count; i++) {
        NSString *title = tabs[i][@"name"];
        NSButton *btn = [NSButton buttonWithTitle:title target:self action:@selector(onCategoryClicked:)];
        btn.focusRingType = NSFocusRingTypeNone;
        btn.tag = (NSInteger)i;
        btn.bordered = NO;
        btn.wantsLayer = YES;
        btn.layer.cornerRadius = 13.0;
        btn.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
        btn.translatesAutoresizingMaskIntoConstraints = NO;
        [btn.heightAnchor constraintEqualToConstant:26].active = YES;
        [btn.widthAnchor constraintGreaterThanOrEqualToConstant:52].active = YES;
        [self.categoryStackView addArrangedSubview:btn];
        [self.categoryButtons addObject:btn];
    }
    [self updateCategoryHighlight];
}

- (void)updateCategoryHighlight
{
    for (NSUInteger i = 0; i < self.categoryButtons.count; i++) {
        NSButton *btn = self.categoryButtons[i];
        BOOL isSelected = NO;
        if (i == 0 && self.selectedCategoryId.length == 0 && self.activeSearchKeyword.length == 0) {
            isSelected = YES;
        } else if (i > 0 && (i - 1) < self.categories.count) {
            isSelected = [self.categories[i - 1].typeId isEqualToString:self.selectedCategoryId];
        }
        btn.layer.backgroundColor = isSelected
            ? [NSColor controlAccentColor].CGColor
            : [NSColor colorWithWhite:1.0 alpha:0.06].CGColor;
        btn.contentTintColor = isSelected ? [NSColor whiteColor] : [NSColor colorWithWhite:1.0 alpha:0.78];
    }
}

- (void)onCategoryClicked:(NSButton *)sender
{
    if (self.loadingConfig || self.loadingHome || ![self.categoryButtons containsObject:sender]) return;

    self.activeSearchKeyword = nil;
    self.searchField.stringValue = @"";
    self.currentPage = 1;
    self.totalPages = 1;
    [self updatePaginationUI];
    if (sender.tag == 0) {
        self.selectedCategoryId = nil;
    } else if ((sender.tag - 1) < (NSInteger)self.categories.count) {
        self.selectedCategoryId = self.categories[sender.tag - 1].typeId;
    }
    [self updateCategoryHighlight];
    [self loadCurrentPage];
}

#pragma mark - Actions

- (void)onRepoChanged:(NSPopUpButton *)sender
{
    NSInteger idx = sender.indexOfSelectedItem;
    if (idx >= 0 && idx < (NSInteger)self.currentMultiRepos.count) {
        [self loadConfigFromURL:self.currentMultiRepos[idx].url isSubRepo:YES];
    }
}

- (void)onSiteChanged:(NSPopUpButton *)sender
{
    MRTVBoxSite *site = sender.selectedItem.representedObject;
    if (site && !self.loadingConfig) {
        [[MRTVBoxSourceManager sharedManager] selectSite:site];
        [self loadHomeForSite:site];
    }
}

- (void)onSearchSubmitted:(NSSearchField *)sender
{
    if (self.loadingConfig || self.loadingHome) return;

    NSString *kw = [sender.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    self.activeSearchKeyword = kw.length > 0 ? kw : nil;
    self.currentPage = 1;
    [self updateCategoryHighlight];
    [self loadCurrentPage];
}

- (void)onLiveClicked:(id)sender
{
    MRTVBoxConfig *cfg = [MRTVBoxSourceManager sharedManager].currentConfig;
    if (cfg.lives.count == 0) return;

    if (cfg.lives.count == 1) {
        if (self.onOpenLive) {
            self.onOpenLive(cfg.lives.firstObject.url);
        }
        return;
    }

    NSMenu *menu = [[NSMenu alloc] init];
    for (MRTVBoxLiveSource *live in cfg.lives) {
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:live.name action:@selector(onSelectLiveMenuItem:) keyEquivalent:@""];
        item.target = self;
        item.representedObject = live.url;
        [menu addItem:item];
    }
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, self.liveButton.bounds.size.height + 4) inView:self.liveButton];
}

- (void)onSelectLiveMenuItem:(NSMenuItem *)item
{
    NSString *url = item.representedObject;
    if (url.length > 0 && self.onOpenLive) {
        self.onOpenLive(url);
    }
}

- (void)promptReauthorizeLocalFileAtPath:(NSString *)rawPath
{
    NSURL *fileURL = [rawPath hasPrefix:@"file://"] ? [NSURL URLWithString:rawPath] : [NSURL fileURLWithPath:rawPath];
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.message = [NSString stringWithFormat:@"macOS 沙盒需要一次性授权读取本地源「%@」（授权后重启将自动保持权限）", [fileURL lastPathComponent] ?: @"JSON"];
    panel.prompt = @"授权并加载";
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    if (fileURL) {
        panel.directoryURL = [fileURL URLByDeletingLastPathComponent];
        panel.nameFieldStringValue = [fileURL lastPathComponent] ?: @"";
    }
    if ([panel runModal] == NSModalResponseOK && panel.URL) {
        [[MRTVBoxSourceManager sharedManager] registerSecurityScopedBookmarkForFileURL:panel.URL];
        [self loadConfigFromURL:panel.URL.path isSubRepo:NO];
    } else {
        self.statusLabel.stringValue = @"未授予本地文件读取权限";
        self.emptyStateView.hidden = (self.vodItems.count > 0);
        self.emptyTitleLabel.stringValue = @"需要本地文件授权";
        self.emptySubLabel.stringValue = @"由于 macOS 沙盒限制，请点击「导入 / 配置 JSON 源」->「选择本地 JSON…」授权一次";
    }
}

- (void)onHistoryPopUpChanged:(NSPopUpButton *)sender
{
    NSTextField *urlField = objc_getAssociatedObject(sender, "target_url_field");
    NSString *histURL = sender.selectedItem.representedObject;
    if (urlField && histURL.length > 0) {
        urlField.stringValue = histURL;
    }
}

- (void)onConfigSourceClicked:(id)sender
{
    NSArray<NSString *> *activeURLs = [MRTVBoxSourceManager sharedManager].activeSubscriptionURLs;

    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"配置影视库 JSON 源";
    if (activeURLs.count > 0) {
        alert.informativeText = [NSString stringWithFormat:@"输入远程 JSON 订阅链接（支持多仓 urls、单仓 sites、lives 或苹果 CMS JSON），或从本地导入 .json 文件（当前已汇集 %lu 个源）：", (unsigned long)activeURLs.count];
    } else {
        alert.informativeText = @"输入远程 JSON 订阅链接（支持多仓 urls、单仓 sites、lives 或苹果 CMS JSON），或从本地导入 .json 文件：";
    }
    [alert addButtonWithTitle:@"确定并加载"];
    [alert addButtonWithTitle:@"选择本地 JSON…"];
    [alert addButtonWithTitle:@"取消"];
    for (NSButton *button in alert.buttons) button.focusRingType = NSFocusRingTypeNone;

    NSView *accessory = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 420, 102)];

    MRTextField *urlField = [[MRTextField alloc] initWithFrame:NSMakeRect(0, 72, 420, 26)];
    urlField.focusRingType = NSFocusRingTypeNone;
    urlField.placeholderString = @"https://example.com/tvbox.json";
    urlField.stringValue = (activeURLs.count == 0) ? ([MRTVBoxSourceManager sharedManager].activeSubscriptionURL ?: @"") : @"";
    [accessory addSubview:urlField];

    NSArray<NSDictionary<NSString *, NSString *> *> *saved = [MRTVBoxSourceManager sharedManager].savedSubscriptions;
    NSPopUpButton *historyPopUp = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 38, 420, 24) pullsDown:NO];
    historyPopUp.focusRingType = NSFocusRingTypeNone;
    [historyPopUp addItemWithTitle:@"历史订阅源快速填入…"];
    for (NSDictionary *entry in saved) {
        NSString *label = [NSString stringWithFormat:@"%@  (%@)", entry[@"name"], entry[@"url"]];
        [historyPopUp addItemWithTitle:label];
        historyPopUp.lastItem.representedObject = entry[@"url"];
    }
    historyPopUp.enabled = (saved.count > 0);
    historyPopUp.target = self;
    historyPopUp.action = @selector(onHistoryPopUpChanged:);
    objc_setAssociatedObject(historyPopUp, "target_url_field", urlField, OBJC_ASSOCIATION_ASSIGN);
    [accessory addSubview:historyPopUp];

    NSTextField *modeLabel = [NSTextField labelWithString:@"导入方式："];
    modeLabel.font = [NSFont systemFontOfSize:12];
    modeLabel.frame = NSMakeRect(0, 7, 68, 18);
    [accessory addSubview:modeLabel];

    NSSegmentedControl *modeControl = [NSSegmentedControl segmentedControlWithLabels:@[@"追加（汇集多源）", @"覆盖（替换现有）"]
                                                                        trackingMode:NSSegmentSwitchTrackingSelectOne
                                                                              target:nil
                                                                              action:NULL];
    modeControl.frame = NSMakeRect(70, 4, 260, 24);
    modeControl.selectedSegment = 0; // 默认追加
    modeControl.focusRingType = NSFocusRingTypeNone;
    [accessory addSubview:modeControl];

    alert.accessoryView = accessory;
    [alert.window setInitialFirstResponder:urlField];

    NSModalResponse resp = [alert runModal];
    BOOL shouldAppend = (modeControl.selectedSegment == 0);
    if (resp == NSAlertFirstButtonReturn) {
        NSString *chosenURL = [urlField.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        if (chosenURL.length > 0) {
            [self loadConfigFromURL:chosenURL isSubRepo:NO append:shouldAppend];
        }
    } else if (resp == NSAlertSecondButtonReturn) {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        if ([panel runModal] == NSModalResponseOK && panel.URL) {
            [[MRTVBoxSourceManager sharedManager] registerSecurityScopedBookmarkForFileURL:panel.URL];
            [self loadConfigFromURL:panel.URL.path isSubRepo:NO append:shouldAppend];
        }
    }
}

- (void)onPrevPage:(id)sender
{
    if (!self.loadingConfig && self.currentPage > 1) {
        self.currentPage--;
        [self loadCurrentPage];
    }
}

- (void)onNextPage:(id)sender
{
    if (!self.loadingConfig && self.currentPage < self.totalPages) {
        self.currentPage++;
        [self loadCurrentPage];
    }
}

- (void)setLoading:(BOOL)loading status:(nullable NSString *)status
{
    if (loading) {
        self.emptyStateView.hidden = YES;
        [self.loadingSpinner startAnimation:nil];
        if (status.length > 0) self.statusLabel.stringValue = status;
    } else {
        [self.loadingSpinner stopAnimation:nil];
    }
}

- (void)updatePaginationUI
{
    self.pageLabel.stringValue = [NSString stringWithFormat:@"%ld / %ld", (long)self.currentPage, (long)MAX(1, self.totalPages)];
    self.prevPageBtn.enabled = (self.currentPage > 1);
    self.nextPageBtn.enabled = (self.currentPage < self.totalPages);
}

#pragma mark - NSCollectionViewDataSource

- (NSInteger)collectionView:(NSCollectionView *)collectionView numberOfItemsInSection:(NSInteger)section
{
    return self.vodItems.count;
}

- (NSCollectionViewItem *)collectionView:(NSCollectionView *)collectionView itemForRepresentedObjectAtIndexPath:(NSIndexPath *)indexPath
{
    MRSourceHubPosterItem *item = [collectionView makeItemWithIdentifier:kPosterItemIdentifier forIndexPath:indexPath];
    if (indexPath.item < (NSInteger)self.vodItems.count) {
        [item configureWithVodItem:self.vodItems[indexPath.item]];
        __weak typeof(self) weakSelf = self;
        item.onSelectItem = ^(MRTVBoxVodItem *vod) {
            [weakSelf openDetailForVodItem:vod];
        };
    }
    return item;
}

- (void)openDetailForVodItem:(MRTVBoxVodItem *)vod
{
    MRTVBoxSite *site = self.sitePopUp.selectedItem.representedObject;
    if (!site || self.loadingConfig) return;

    MRSourceHubDetailViewController *detailVC = [[MRSourceHubDetailViewController alloc] initWithVodItem:vod site:site];
    __weak typeof(self) weakSelf = self;
    __weak typeof(detailVC) weakDetail = detailVC;
    detailVC.onClose = ^{
        if (weakDetail) {
            [weakSelf dismissViewController:weakDetail];
        }
    };
    detailVC.onPlayEpisode = ^(MRTVBoxVodItem *vodItem, MRTVBoxPlaySource *playSource, NSInteger episodeIndex) {
        NSInteger targetIdx = (episodeIndex >= 0 && episodeIndex < (NSInteger)playSource.episodes.count) ? episodeIndex : 0;
        MRTVBoxPlayEpisode *selectedEp = playSource.episodes[targetIdx];

        if (weakDetail) {
            [weakSelf dismissViewController:weakDetail];
        }

        [weakSelf setLoading:YES status:[NSString stringWithFormat:@"正在准备播放「%@ - %@」…", vodItem.vodName, selectedEp.title]];
        [[MRTVBoxSourceManager sharedManager] resolvePlayableURL:selectedEp.url completion:^(NSString *resolvedURL) {
            [weakSelf setLoading:NO status:[NSString stringWithFormat:@"正在播放：%@ - %@", vodItem.vodName, selectedEp.title]];
            NSMutableArray<NSString *> *urls = [NSMutableArray array];
            NSMutableDictionary<NSString *, NSDictionary *> *meta = [NSMutableDictionary dictionary];
            for (NSUInteger i = 0; i < playSource.episodes.count; i++) {
                MRTVBoxPlayEpisode *ep = playSource.episodes[i];
                NSString *finalURL = (i == (NSUInteger)targetIdx) ? resolvedURL : ep.url;
                [urls addObject:finalURL];
                NSString *epTitle = [NSString stringWithFormat:@"%@ - %@", vodItem.vodName, ep.title];
                meta[finalURL] = @{
                    @"title": epTitle,
                    @"logo": vodItem.vodPic ?: @"",
                    @"group": playSource.sourceName ?: @""
                };
            }
            if (weakSelf.onPlayBatch && urls.count > 0) {
                weakSelf.onPlayBatch(urls, meta, targetIdx);
            }
        }];
    };

    CGFloat width = NSWidth(self.view.window.contentView.bounds);
    if (width > 0) {
        NSSize size = NSMakeSize(width, NSHeight(detailVC.view.frame));
        [detailVC.view setFrameSize:size];
        [detailVC.view.widthAnchor constraintEqualToConstant:width].active = YES;
        detailVC.preferredContentSize = size;
    }
    [self presentViewControllerAsSheet:detailVC];
}

@end
