//
//  MRPlayerSettingsViewController.m
//  FSPlayerMacDemo
//
//  Created by debugly on 2024/1/24.
//  Copyright © 2024 FSPlayer Mac. All rights reserved.
//

#import "MRPlayerSettingsViewController.h"
#import <FSPlayer/FSPlayer.h>
#import "MRCocoaBindingUserDefault.h"
#import <objc/runtime.h>

static const CGFloat kSettingsPanelWidth = 320.0;
static const CGFloat kSettingsPageInsetH = 14.0;
static const CGFloat kSettingsCardInsetH = 12.0;

@interface MRSettingsFlippedStackView : NSStackView
@end

@implementation MRSettingsFlippedStackView
- (BOOL)isFlipped {
    return YES;
}
@end

@interface MRSettingsTabButton : NSButton
@property (nonatomic, copy) NSString *symbolName;
@property (nonatomic, copy) NSString *tabTitle;
@property (nonatomic, strong) NSView *pillBackground;
@property (nonatomic, strong) NSImageView *iconView;
@property (nonatomic, strong) NSTextField *titleLabel;
@property (nonatomic, assign) BOOL tabSelected;
@end

@implementation MRSettingsTabButton

- (instancetype)initWithTitle:(NSString *)title symbolName:(NSString *)symbolName
{
    self = [super initWithFrame:NSZeroRect];
    if (self) {
        _tabTitle = [title copy];
        _symbolName = [symbolName copy];
        self.title = @"";
        self.bordered = NO;
        self.bezelStyle = NSBezelStyleRecessed;
        self.translatesAutoresizingMaskIntoConstraints = NO;
        self.wantsLayer = YES;
        [self setupSubviews];
    }
    return self;
}

- (void)setupSubviews
{
    self.pillBackground = [[NSView alloc] init];
    self.pillBackground.translatesAutoresizingMaskIntoConstraints = NO;
    self.pillBackground.wantsLayer = YES;
    self.pillBackground.layer.cornerRadius = 8.0;
    self.pillBackground.layer.backgroundColor = [NSColor clearColor].CGColor;
    [self addSubview:self.pillBackground];

    self.iconView = [[NSImageView alloc] init];
    self.iconView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconView.imageScaling = NSImageScaleProportionallyDown;
    if (@available(macOS 11.0, *)) {
        NSImageSymbolConfiguration *cfg = [NSImageSymbolConfiguration configurationWithPointSize:14 weight:NSFontWeightMedium];
        NSImage *img = [[NSImage imageWithSystemSymbolName:self.symbolName accessibilityDescription:self.tabTitle] imageWithSymbolConfiguration:cfg];
        img.template = YES;
        self.iconView.image = img;
    }
    [self addSubview:self.iconView];

    self.titleLabel = [NSTextField labelWithString:self.tabTitle];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.alignment = NSTextAlignmentCenter;
    self.titleLabel.font = [NSFont systemFontOfSize:10.5 weight:NSFontWeightMedium];
    [self addSubview:self.titleLabel];

    [NSLayoutConstraint activateConstraints:@[
        [self.pillBackground.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:4],
        [self.pillBackground.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-4],
        [self.pillBackground.topAnchor constraintEqualToAnchor:self.topAnchor constant:4],
        [self.pillBackground.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-4],

        [self.iconView.centerXAnchor constraintEqualToAnchor:self.centerXAnchor],
        [self.iconView.topAnchor constraintEqualToAnchor:self.topAnchor constant:8],
        [self.iconView.widthAnchor constraintEqualToConstant:18],
        [self.iconView.heightAnchor constraintEqualToConstant:18],

        [self.titleLabel.centerXAnchor constraintEqualToAnchor:self.centerXAnchor],
        [self.titleLabel.topAnchor constraintEqualToAnchor:self.iconView.bottomAnchor constant:3],
        [self.titleLabel.leadingAnchor constraintGreaterThanOrEqualToAnchor:self.leadingAnchor constant:2],
        [self.titleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:self.trailingAnchor constant:-2],
    ]];
}

- (void)setTabSelected:(BOOL)tabSelected
{
    _tabSelected = tabSelected;
    NSColor *activeColor = [NSColor controlAccentColor];
    NSColor *inactiveColor = [NSColor colorWithWhite:1.0 alpha:0.55];

    if (@available(macOS 10.14, *)) {
        self.iconView.contentTintColor = tabSelected ? activeColor : inactiveColor;
    }
    self.titleLabel.textColor = tabSelected ? [NSColor whiteColor] : inactiveColor;
    self.titleLabel.font = [NSFont systemFontOfSize:10.5 weight:tabSelected ? NSFontWeightSemibold : NSFontWeightMedium];
    self.pillBackground.layer.backgroundColor = tabSelected
        ? [NSColor colorWithWhite:1.0 alpha:0.12].CGColor
        : [NSColor clearColor].CGColor;
    self.pillBackground.layer.borderWidth = tabSelected ? 0.5 : 0.0;
    self.pillBackground.layer.borderColor = tabSelected
        ? [NSColor colorWithWhite:1.0 alpha:0.18].CGColor
        : [NSColor clearColor].CGColor;
}

- (NSView *)hitTest:(NSPoint)point
{
    return [super hitTest:point] ? self : nil;
}

@end

static NSButton *MRCreateSwitch(void) {
    if (@available(macOS 10.15, *)) {
        NSSwitch *sw = [[NSSwitch alloc] init];
        sw.translatesAutoresizingMaskIntoConstraints = NO;
        sw.controlSize = NSControlSizeMini;
        return (NSButton *)sw;
    } else {
        NSButton *chk = [[NSButton alloc] init];
        chk.translatesAutoresizingMaskIntoConstraints = NO;
        chk.buttonType = NSButtonTypeOnOff;
        chk.title = @"";
        return chk;
    }
}

@interface MRPlayerSettingsViewController ()

@property (nonatomic, strong) NSScrollView *scrollView;

@property (nonatomic, strong) NSView *tabBar;
@property (nonatomic, strong) MRSettingsTabButton *videoTabBtn;
@property (nonatomic, strong) MRSettingsTabButton *audioTabBtn;
@property (nonatomic, strong) MRSettingsTabButton *subtitleTabBtn;
@property (nonatomic, strong) MRSettingsTabButton *moreTabBtn;
@property (nonatomic, strong) NSArray<MRSettingsTabButton *> *tabButtons;

@property (nonatomic, strong) MRSettingsFlippedStackView *videoDocView;
@property (nonatomic, strong) MRSettingsFlippedStackView *audioDocView;
@property (nonatomic, strong) MRSettingsFlippedStackView *subtitleDocView;
@property (nonatomic, strong) MRSettingsFlippedStackView *moreDocView;

@property (nonatomic, strong) NSPopUpButton *subtitlePopUpBtn;
@property (nonatomic, strong) NSPopUpButton *audioPopUpBtn;
@property (nonatomic, strong) NSPopUpButton *videoPopUpBtn;

@property (nonatomic, copy) MRPlayerSettingsCloseStreamBlock closeCurrentStream;
@property (nonatomic, copy) MRPlayerSettingsExchangeStreamBlock exchangeSelectedStream;
@property (nonatomic, copy) dispatch_block_t captureShot;

@property (nonatomic, strong) NSFont *font;
@property (nonatomic, copy, nullable) NSDictionary *mediaMeta;

@end

@implementation MRPlayerSettingsViewController

- (void)loadView
{
    self.view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, kSettingsPanelWidth, 600)];
    if (@available(macOS 10.14, *)) {
        self.view.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    }
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    [self setupViewLayout];
    if (self.mediaMeta) {
        [self updateTracks:self.mediaMeta];
    }
}

- (void)setupViewLayout
{
    // 1. Glassmorphic Dark HUD Background
    NSVisualEffectView *vibrantView = [[NSVisualEffectView alloc] initWithFrame:self.view.bounds];
    vibrantView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    vibrantView.material = NSVisualEffectMaterialHUDWindow;
    vibrantView.blendingMode = NSVisualEffectBlendingModeWithinWindow;
    vibrantView.state = NSVisualEffectStateActive;
    [self.view addSubview:vibrantView];

    // Subtle left hairline border separating panel from video
    NSView *leftBorder = [[NSView alloc] init];
    leftBorder.translatesAutoresizingMaskIntoConstraints = NO;
    leftBorder.wantsLayer = YES;
    leftBorder.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.12].CGColor;
    [self.view addSubview:leftBorder];

    // 2. Fixed top tab bar
    self.tabBar = [[NSView alloc] init];
    self.tabBar.translatesAutoresizingMaskIntoConstraints = NO;
    self.tabBar.wantsLayer = YES;
    self.tabBar.layer.backgroundColor = [NSColor colorWithWhite:0.05 alpha:0.42].CGColor;
    [self.view addSubview:self.tabBar];

    NSView *bottomBorder = [[NSView alloc] init];
    bottomBorder.translatesAutoresizingMaskIntoConstraints = NO;
    bottomBorder.wantsLayer = YES;
    bottomBorder.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.12].CGColor;
    [self.tabBar addSubview:bottomBorder];

    // 3. Tab Buttons with SF Symbols
    self.videoTabBtn = [[MRSettingsTabButton alloc] initWithTitle:@"视频" symbolName:@"film"];
    self.videoTabBtn.target = self;
    self.videoTabBtn.action = @selector(onTabClicked:);

    self.audioTabBtn = [[MRSettingsTabButton alloc] initWithTitle:@"音频" symbolName:@"speaker.wave.2"];
    self.audioTabBtn.target = self;
    self.audioTabBtn.action = @selector(onTabClicked:);

    self.subtitleTabBtn = [[MRSettingsTabButton alloc] initWithTitle:@"字幕" symbolName:@"captions.bubble"];
    self.subtitleTabBtn.target = self;
    self.subtitleTabBtn.action = @selector(onTabClicked:);

    self.moreTabBtn = [[MRSettingsTabButton alloc] initWithTitle:@"更多" symbolName:@"slider.horizontal.3"];
    self.moreTabBtn.target = self;
    self.moreTabBtn.action = @selector(onTabClicked:);

    self.tabButtons = @[self.videoTabBtn, self.audioTabBtn, self.subtitleTabBtn, self.moreTabBtn];

    NSStackView *tabsStack = [[NSStackView alloc] init];
    tabsStack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    tabsStack.distribution = NSStackViewDistributionFillEqually;
    tabsStack.spacing = 2;
    tabsStack.translatesAutoresizingMaskIntoConstraints = NO;
    for (NSView *btn in self.tabButtons) {
        [tabsStack addArrangedSubview:btn];
        [btn.heightAnchor constraintEqualToAnchor:tabsStack.heightAnchor].active = YES;
    }
    [self.tabBar addSubview:tabsStack];

    // 4. Scroll View for Content Area
    self.scrollView = [[NSScrollView alloc] init];
    self.scrollView.borderType = NSNoBorder;
    self.scrollView.drawsBackground = NO;
    self.scrollView.hasHorizontalScroller = NO;
    self.scrollView.hasVerticalScroller = YES;
    self.scrollView.autohidesScrollers = YES;
    self.scrollView.scrollerStyle = NSScrollerStyleOverlay;
    self.scrollView.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:self.scrollView];

    [NSLayoutConstraint activateConstraints:@[
        [leftBorder.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [leftBorder.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [leftBorder.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [leftBorder.widthAnchor constraintEqualToConstant:1.0],

        [self.scrollView.topAnchor constraintEqualToAnchor:self.tabBar.bottomAnchor],
        [self.scrollView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.scrollView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.scrollView.bottomAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor],

        [self.tabBar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.tabBar.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.tabBar.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.tabBar.heightAnchor constraintEqualToConstant:68],

        [bottomBorder.bottomAnchor constraintEqualToAnchor:self.tabBar.bottomAnchor],
        [bottomBorder.leadingAnchor constraintEqualToAnchor:self.tabBar.leadingAnchor],
        [bottomBorder.trailingAnchor constraintEqualToAnchor:self.tabBar.trailingAnchor],
        [bottomBorder.heightAnchor constraintEqualToConstant:0.5],

        [tabsStack.topAnchor constraintEqualToAnchor:self.tabBar.topAnchor constant:6],
        [tabsStack.leadingAnchor constraintEqualToAnchor:self.tabBar.leadingAnchor constant:8],
        [tabsStack.trailingAnchor constraintEqualToAnchor:self.tabBar.trailingAnchor constant:-8],
        [tabsStack.bottomAnchor constraintEqualToAnchor:self.tabBar.bottomAnchor constant:-6]
    ]];

    // 5. Instantiate Track Popup Buttons
    self.videoPopUpBtn = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    self.videoPopUpBtn.tag = 2;
    self.videoPopUpBtn.target = self;
    self.videoPopUpBtn.action = @selector(onSelectTrack:);

    self.audioPopUpBtn = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    self.audioPopUpBtn.tag = 1;
    self.audioPopUpBtn.target = self;
    self.audioPopUpBtn.action = @selector(onSelectTrack:);

    self.subtitlePopUpBtn = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    self.subtitlePopUpBtn.tag = 3;
    self.subtitlePopUpBtn.target = self;
    self.subtitlePopUpBtn.action = @selector(onSelectTrack:);

    // 6. Build the Four Pages
    [self buildVideoPage];
    [self buildAudioPage];
    [self buildSubtitlePage];
    [self buildMorePage];

    [self onTabClicked:self.videoTabBtn];
}

- (void)onTabClicked:(MRSettingsTabButton *)sender
{
    for (MRSettingsTabButton *btn in self.tabButtons) {
        btn.tabSelected = (btn == sender);
    }

    NSView *selectedDoc = nil;
    if (sender == self.videoTabBtn) {
        selectedDoc = self.videoDocView;
    } else if (sender == self.audioTabBtn) {
        selectedDoc = self.audioDocView;
    } else if (sender == self.subtitleTabBtn) {
        selectedDoc = self.subtitleDocView;
    } else if (sender == self.moreTabBtn) {
        selectedDoc = self.moreDocView;
    }

    if (selectedDoc) {
        self.scrollView.documentView = selectedDoc;
        [selectedDoc.widthAnchor constraintEqualToAnchor:self.scrollView.contentView.widthAnchor].active = YES;
        [self.scrollView layoutSubtreeIfNeeded];
        [self.scrollView.contentView scrollToPoint:NSZeroPoint];
        [self.scrollView reflectScrolledClipView:self.scrollView.contentView];
    }
}

#pragma mark - Unified Card & Control Builders

- (MRSettingsFlippedStackView *)createPageStackView
{
    MRSettingsFlippedStackView *stack = [[MRSettingsFlippedStackView alloc] init];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 10;
    stack.edgeInsets = NSEdgeInsetsMake(18, kSettingsPageInsetH, 18, kSettingsPageInsetH);
    return stack;
}

- (NSView *)createSectionHeaderWithTitle:(NSString *)title symbol:(nullable NSString *)symbol actionTitle:(nullable NSString *)actionTitle action:(nullable SEL)action
{
    NSView *header = [[NSView alloc] init];
    header.translatesAutoresizingMaskIntoConstraints = NO;
    [header.heightAnchor constraintEqualToConstant:22].active = YES;

    NSView *leadingAnchorView = nil;
    if (symbol.length > 0) {
        if (@available(macOS 11.0, *)) {
            NSImageSymbolConfiguration *cfg = [NSImageSymbolConfiguration configurationWithPointSize:11.5 weight:NSFontWeightSemibold];
            NSImage *img = [[NSImage imageWithSystemSymbolName:symbol accessibilityDescription:title] imageWithSymbolConfiguration:cfg];
            img.template = YES;
            NSImageView *icon = [[NSImageView alloc] init];
            icon.translatesAutoresizingMaskIntoConstraints = NO;
            icon.image = img;
            icon.contentTintColor = [NSColor colorWithWhite:1.0 alpha:0.65];
            [header addSubview:icon];
            [NSLayoutConstraint activateConstraints:@[
                [icon.leadingAnchor constraintEqualToAnchor:header.leadingAnchor constant:4],
                [icon.centerYAnchor constraintEqualToAnchor:header.centerYAnchor],
                [icon.widthAnchor constraintEqualToConstant:14],
                [icon.heightAnchor constraintEqualToConstant:14]
            ]];
            leadingAnchorView = icon;
        }
    }

    NSTextField *lbl = [NSTextField labelWithString:title];
    lbl.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold];
    lbl.textColor = [NSColor colorWithWhite:1.0 alpha:0.72];
    lbl.translatesAutoresizingMaskIntoConstraints = NO;
    [header addSubview:lbl];

    if (leadingAnchorView) {
        [lbl.leadingAnchor constraintEqualToAnchor:leadingAnchorView.trailingAnchor constant:6].active = YES;
    } else {
        [lbl.leadingAnchor constraintEqualToAnchor:header.leadingAnchor constant:4].active = YES;
    }
    [lbl.centerYAnchor constraintEqualToAnchor:header.centerYAnchor].active = YES;

    if (actionTitle.length > 0 && action != nil) {
        NSButton *btn = [NSButton buttonWithTitle:actionTitle target:self action:action];
        btn.bordered = NO;
        btn.font = [NSFont systemFontOfSize:11 weight:NSFontWeightMedium];
        btn.contentTintColor = [NSColor controlAccentColor];
        btn.translatesAutoresizingMaskIntoConstraints = NO;
        [header addSubview:btn];
        [NSLayoutConstraint activateConstraints:@[
            [btn.trailingAnchor constraintEqualToAnchor:header.trailingAnchor constant:-4],
            [btn.centerYAnchor constraintEqualToAnchor:header.centerYAnchor]
        ]];
    }

    return header;
}

- (NSView *)createCardWithRows:(NSArray<NSView *> *)rows
{
    NSView *card = [[NSView alloc] init];
    card.translatesAutoresizingMaskIntoConstraints = NO;
    card.wantsLayer = YES;
    card.layer.cornerRadius = 11.0;
    card.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.065].CGColor;
    card.layer.borderWidth = 0.5;
    card.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.13].CGColor;

    NSStackView *cardStack = [[NSStackView alloc] init];
    cardStack.translatesAutoresizingMaskIntoConstraints = NO;
    cardStack.orientation = NSUserInterfaceLayoutOrientationVertical;
    cardStack.alignment = NSLayoutAttributeLeading;
    cardStack.spacing = 0;
    cardStack.edgeInsets = NSEdgeInsetsMake(2, kSettingsCardInsetH, 2, kSettingsCardInsetH);
    [card addSubview:cardStack];

    [NSLayoutConstraint activateConstraints:@[
        [cardStack.leadingAnchor constraintEqualToAnchor:card.leadingAnchor],
        [cardStack.trailingAnchor constraintEqualToAnchor:card.trailingAnchor],
        [cardStack.topAnchor constraintEqualToAnchor:card.topAnchor],
        [cardStack.bottomAnchor constraintEqualToAnchor:card.bottomAnchor],
    ]];

    for (NSUInteger i = 0; i < rows.count; i++) {
        NSView *row = rows[i];
        [cardStack addArrangedSubview:row];
        [row.widthAnchor constraintEqualToAnchor:cardStack.widthAnchor constant:-(kSettingsCardInsetH * 2)].active = YES;

        if (i + 1 < rows.count) {
            NSView *sep = [[NSView alloc] init];
            sep.translatesAutoresizingMaskIntoConstraints = NO;
            sep.wantsLayer = YES;
            sep.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.08].CGColor;
            [sep.heightAnchor constraintEqualToConstant:0.5].active = YES;
            [cardStack addArrangedSubview:sep];
            [sep.widthAnchor constraintEqualToAnchor:cardStack.widthAnchor constant:-(kSettingsCardInsetH * 2)].active = YES;
        }
    }

    return card;
}

- (void)addSectionToPage:(NSStackView *)page title:(NSString *)title symbol:(nullable NSString *)symbol actionTitle:(nullable NSString *)actionTitle action:(nullable SEL)action cardRows:(NSArray<NSView *> *)rows
{
    NSView *header = [self createSectionHeaderWithTitle:title symbol:symbol actionTitle:actionTitle action:action];
    [page addArrangedSubview:header];
    [header.widthAnchor constraintEqualToAnchor:page.widthAnchor constant:-(kSettingsPageInsetH * 2)].active = YES;

    NSView *card = [self createCardWithRows:rows];
    [page addArrangedSubview:card];
    [card.widthAnchor constraintEqualToAnchor:page.widthAnchor constant:-(kSettingsPageInsetH * 2)].active = YES;

    [page setCustomSpacing:5 afterView:header];
    [page setCustomSpacing:14 afterView:card];
}

- (NSTextField *)createRowTitleLabel:(NSString *)text
{
    NSTextField *label = [NSTextField labelWithString:text];
    label.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
    label.textColor = [NSColor colorWithWhite:1.0 alpha:0.92];
    label.translatesAutoresizingMaskIntoConstraints = NO;
    [label setContentCompressionResistancePriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    return label;
}

- (NSView *)createPopUpRowWithLabel:(NSString *)labelTitle popUpButton:(NSPopUpButton *)popUp
{
    NSView *row = [[NSView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    [row.heightAnchor constraintEqualToConstant:36].active = YES;

    NSTextField *lbl = [self createRowTitleLabel:labelTitle];
    [row addSubview:lbl];

    popUp.controlSize = NSControlSizeSmall;
    popUp.translatesAutoresizingMaskIntoConstraints = NO;
    [row addSubview:popUp];

    [NSLayoutConstraint activateConstraints:@[
        [lbl.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
        [lbl.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],

        [popUp.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
        [popUp.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
        [popUp.leadingAnchor constraintGreaterThanOrEqualToAnchor:lbl.trailingAnchor constant:10],
        [popUp.widthAnchor constraintEqualToConstant:168]
    ]];

    return row;
}

- (NSSegmentedControl *)createSegmentedWithItems:(NSArray<NSString *> *)items defaultKey:(NSString *)key tags:(NSArray<NSNumber *> *)tags
{
    NSSegmentedControl *seg = [NSSegmentedControl segmentedControlWithLabels:items trackingMode:NSSegmentSwitchTrackingSelectOne target:nil action:nil];
    seg.controlSize = NSControlSizeSmall;
    seg.translatesAutoresizingMaskIntoConstraints = NO;

    [seg bind:@"selectedTag"
       toObject:[NSUserDefaultsController sharedUserDefaultsController]
    withKeyPath:[NSString stringWithFormat:@"values.%@", key]
        options:nil];

    if (tags && tags.count == items.count) {
        for (NSInteger i = 0; i < items.count; i++) {
            [seg setTag:[tags[i] integerValue] forSegment:i];
        }
    }
    return seg;
}

- (NSView *)createSegmentedRowWithLabel:(NSString *)labelTitle segmented:(NSSegmentedControl *)seg
{
    NSView *row = [[NSView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    [row.heightAnchor constraintEqualToConstant:36].active = YES;

    NSTextField *lbl = [self createRowTitleLabel:labelTitle];
    [row addSubview:lbl];
    [row addSubview:seg];

    [NSLayoutConstraint activateConstraints:@[
        [lbl.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
        [lbl.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],

        [seg.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
        [seg.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
        [seg.leadingAnchor constraintGreaterThanOrEqualToAnchor:lbl.trailingAnchor constant:8]
    ]];

    return row;
}

- (NSView *)createSwitchRowWithLabel:(NSString *)labelTitle toggle:(NSButton *)toggle
{
    NSView *row = [[NSView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    [row.heightAnchor constraintEqualToConstant:36].active = YES;

    NSTextField *lbl = [self createRowTitleLabel:labelTitle];
    [row addSubview:lbl];
    [row addSubview:toggle];

    [NSLayoutConstraint activateConstraints:@[
        [lbl.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
        [lbl.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],

        [toggle.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
        [toggle.centerYAnchor constraintEqualToAnchor:row.centerYAnchor]
    ]];

    return row;
}

- (NSView *)createBoundSwitchRowWithLabel:(NSString *)labelTitle defaultKey:(NSString *)keyPath toolTip:(nullable NSString *)toolTip
{
    NSButton *toggle = MRCreateSwitch();
    if (toolTip.length > 0) {
        toggle.toolTip = toolTip;
    }
    [toggle bind:NSValueBinding
        toObject:[NSUserDefaultsController sharedUserDefaultsController]
     withKeyPath:[NSString stringWithFormat:@"values.%@", keyPath]
         options:nil];
    return [self createSwitchRowWithLabel:labelTitle toggle:toggle];
}

- (NSView *)createSliderRowWithLabel:(NSString *)labelTitle defaultKey:(NSString *)key min:(double)minValue max:(double)maxValue defaultValue:(double)defValue format:(NSString *)format
{
    NSView *row = [[NSView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    [row.heightAnchor constraintEqualToConstant:52].active = YES;

    NSTextField *lbl = [self createRowTitleLabel:labelTitle];
    [row addSubview:lbl];

    // Monospaced value badge
    NSView *valBg = [[NSView alloc] init];
    valBg.translatesAutoresizingMaskIntoConstraints = NO;
    valBg.wantsLayer = YES;
    valBg.layer.cornerRadius = 5.0;
    valBg.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.08].CGColor;
    [row addSubview:valBg];

    NSTextField *valLbl = [NSTextField labelWithString:@""];
    valLbl.font = [NSFont monospacedDigitSystemFontOfSize:10.5 weight:NSFontWeightMedium];
    valLbl.textColor = [NSColor colorWithWhite:1.0 alpha:0.88];
    valLbl.alignment = NSTextAlignmentCenter;
    valLbl.translatesAutoresizingMaskIntoConstraints = NO;
    [valBg addSubview:valLbl];

    NSButton *resetBtn = [[NSButton alloc] init];
    resetBtn.bezelStyle = NSBezelStyleRecessed;
    resetBtn.controlSize = NSControlSizeMini;
    resetBtn.translatesAutoresizingMaskIntoConstraints = NO;
    resetBtn.bordered = NO;
    resetBtn.toolTip = @"重置为默认值";
    if (@available(macOS 11.0, *)) {
        NSImageSymbolConfiguration *cfg = [NSImageSymbolConfiguration configurationWithPointSize:10.5 weight:NSFontWeightMedium];
        NSImage *img = [[NSImage imageWithSystemSymbolName:@"arrow.counterclockwise" accessibilityDescription:@"重置"] imageWithSymbolConfiguration:cfg];
        img.template = YES;
        resetBtn.image = img;
        resetBtn.contentTintColor = [NSColor colorWithWhite:1.0 alpha:0.55];
    } else {
        resetBtn.title = @"↺";
    }
    [row addSubview:resetBtn];

    NSSlider *slider = [[NSSlider alloc] init];
    slider.controlSize = NSControlSizeMini;
    slider.minValue = minValue;
    slider.maxValue = maxValue;
    slider.translatesAutoresizingMaskIntoConstraints = NO;
    [row addSubview:slider];

    [slider bind:NSValueBinding
        toObject:[NSUserDefaultsController sharedUserDefaultsController]
     withKeyPath:[NSString stringWithFormat:@"values.%@", key]
         options:nil];

    __weak NSTextField *weakValLbl = valLbl;
    [[MRCocoaBindingUserDefault sharedDefault] onChange:^(id _Nonnull val, BOOL * _Nonnull r) {
        double dVal = [val doubleValue];
        dispatch_async(dispatch_get_main_queue(), ^{
            weakValLbl.stringValue = [NSString stringWithFormat:format, dVal];
        });
    } forKey:key init:YES];

    resetBtn.target = self;
    resetBtn.action = @selector(onResetSliderRow:);
    objc_setAssociatedObject(resetBtn, "reset_key", key, OBJC_ASSOCIATION_COPY_NONATOMIC);
    objc_setAssociatedObject(resetBtn, "reset_val", @(defValue), OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    [NSLayoutConstraint activateConstraints:@[
        [lbl.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
        [lbl.topAnchor constraintEqualToAnchor:row.topAnchor constant:7],

        [resetBtn.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
        [resetBtn.centerYAnchor constraintEqualToAnchor:lbl.centerYAnchor],
        [resetBtn.widthAnchor constraintEqualToConstant:18],
        [resetBtn.heightAnchor constraintEqualToConstant:18],

        [valBg.trailingAnchor constraintEqualToAnchor:resetBtn.leadingAnchor constant:-6],
        [valBg.centerYAnchor constraintEqualToAnchor:lbl.centerYAnchor],
        [valBg.heightAnchor constraintEqualToConstant:18],

        [valLbl.leadingAnchor constraintEqualToAnchor:valBg.leadingAnchor constant:6],
        [valLbl.trailingAnchor constraintEqualToAnchor:valBg.trailingAnchor constant:-6],
        [valLbl.centerYAnchor constraintEqualToAnchor:valBg.centerYAnchor],

        [slider.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
        [slider.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
        [slider.bottomAnchor constraintEqualToAnchor:row.bottomAnchor constant:-7],
    ]];

    return row;
}

- (void)onResetSliderRow:(NSButton *)sender
{
    NSString *key = objc_getAssociatedObject(sender, "reset_key");
    NSNumber *val = objc_getAssociatedObject(sender, "reset_val");
    if (key && val) {
        [MRCocoaBindingUserDefault setValue:val forKey:key];
    }
}

- (NSView *)createPathRowWithLabel:(NSString *)labelTitle url:(nullable NSURL *)url action:(SEL)action
{
    NSView *row = [[NSView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    [row.heightAnchor constraintEqualToConstant:36].active = YES;

    NSTextField *lbl = [self createRowTitleLabel:labelTitle];
    [row addSubview:lbl];

    NSPathControl *pathCtrl = [[NSPathControl alloc] init];
    pathCtrl.pathStyle = NSPathStylePopUp;
    pathCtrl.controlSize = NSControlSizeSmall;
    pathCtrl.translatesAutoresizingMaskIntoConstraints = NO;
    if (url) {
        pathCtrl.URL = url;
    }
    pathCtrl.target = self;
    pathCtrl.action = action;
    [row addSubview:pathCtrl];

    [NSLayoutConstraint activateConstraints:@[
        [lbl.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
        [lbl.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],

        [pathCtrl.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
        [pathCtrl.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
        [pathCtrl.leadingAnchor constraintGreaterThanOrEqualToAnchor:lbl.trailingAnchor constant:10],
        [pathCtrl.widthAnchor constraintEqualToConstant:168]
    ]];

    return row;
}

#pragma mark - Page Creators

- (void)buildVideoPage
{
    self.videoDocView = [self createPageStackView];

    // 1. Track
    [self addSectionToPage:self.videoDocView
                     title:@"轨道设置"
                    symbol:@"video"
               actionTitle:nil
                    action:nil
                  cardRows:@[
                      [self createPopUpRowWithLabel:@"选择视轨" popUpButton:self.videoPopUpBtn]
                  ]];

    // 2. Picture Mode
    NSSegmentedControl *aspectSeg = [self createSegmentedWithItems:@[@"原始", @"4:3", @"16:9", @"1:1"] defaultKey:@"picture_wh_ratio" tags:@[@0, @1, @2, @3]];
    NSSegmentedControl *scaleSeg = [self createSegmentedWithItems:@[@"适应", @"填充", @"拉伸"] defaultKey:@"picture_fill_mode" tags:@[@0, @1, @2]];
    NSSegmentedControl *rotateSeg = [self createSegmentedWithItems:@[@"0°", @"90°", @"180°", @"270°"] defaultKey:@"picture_ratate_mode" tags:@[@0, @1, @2, @3]];

    NSButton *hFlipSwitch = MRCreateSwitch();
    hFlipSwitch.state = NSControlStateValueOff;
    hFlipSwitch.target = self;
    hFlipSwitch.action = @selector(onHorizontalFlipAction:);

    NSButton *vFlipSwitch = MRCreateSwitch();
    vFlipSwitch.state = NSControlStateValueOff;
    vFlipSwitch.target = self;
    vFlipSwitch.action = @selector(onVerticalFlipAction:);

    [self addSectionToPage:self.videoDocView
                     title:@"画面调节"
                    symbol:@"aspectratio"
               actionTitle:nil
                    action:nil
                  cardRows:@[
                      [self createSegmentedRowWithLabel:@"画面比例" segmented:aspectSeg],
                      [self createSegmentedRowWithLabel:@"适应模式" segmented:scaleSeg],
                      [self createSegmentedRowWithLabel:@"画面旋转" segmented:rotateSeg],
                      [self createSwitchRowWithLabel:@"水平翻转" toggle:hFlipSwitch],
                      [self createSwitchRowWithLabel:@"垂直翻转" toggle:vFlipSwitch],
                  ]];

    // 3. Speed
    [self addSectionToPage:self.videoDocView
                     title:@"倍速调节"
                    symbol:@"speedometer"
               actionTitle:@"重置 1x"
                    action:@selector(onResetSpeed:)
                  cardRows:@[
                      [self createSpeedRow]
                  ]];

    // 4. Decoding
    [self addSectionToPage:self.videoDocView
                     title:@"解码与渲染"
                    symbol:@"cpu"
               actionTitle:nil
                    action:nil
                  cardRows:[self buildDecodingCardRows]];

    // 5. Color Equalizer
    [self addSectionToPage:self.videoDocView
                     title:@"色彩调节"
                    symbol:@"sun.max"
               actionTitle:@"全部重置"
                    action:@selector(onResetAllColors:)
                  cardRows:@[
                      [self createSliderRowWithLabel:@"画面亮度" defaultKey:@"color_adjust_brightness" min:0.5 max:1.5 defaultValue:1.0 format:@"%.2f"],
                      [self createSliderRowWithLabel:@"画面对比度" defaultKey:@"color_adjust_contrast" min:0.5 max:1.5 defaultValue:1.0 format:@"%.2f"],
                      [self createSliderRowWithLabel:@"画面饱和度" defaultKey:@"color_adjust_saturation" min:0.5 max:1.5 defaultValue:1.0 format:@"%.2f"],
                  ]];
}

- (void)onResetSpeed:(id)sender
{
    [MRCocoaBindingUserDefault setPlayback_speed:1.0];
}

- (void)onResetAllColors:(id)sender
{
    [MRCocoaBindingUserDefault resetValueForKey:@"color_adjust_brightness"];
    [MRCocoaBindingUserDefault resetValueForKey:@"color_adjust_contrast"];
    [MRCocoaBindingUserDefault resetValueForKey:@"color_adjust_saturation"];
}

- (void)onHorizontalFlipAction:(NSButton *)sender
{
    float degrees = (sender.state == NSControlStateValueOn) ? 180.0f : 0.0f;
    if (self.onHorizontalFlipChanged) {
        self.onHorizontalFlipChanged(degrees);
    }
}

- (void)onVerticalFlipAction:(NSButton *)sender
{
    float degrees = (sender.state == NSControlStateValueOn) ? 180.0f : 0.0f;
    if (self.onVerticalFlipChanged) {
        self.onVerticalFlipChanged(degrees);
    }
}

- (void)buildAudioPage
{
    self.audioDocView = [self createPageStackView];

    [self addSectionToPage:self.audioDocView
                     title:@"轨道设置"
                    symbol:@"waveform"
               actionTitle:nil
                    action:nil
                  cardRows:@[
                      [self createPopUpRowWithLabel:@"选择音轨" popUpButton:self.audioPopUpBtn]
                  ]];

    [self addSectionToPage:self.audioDocView
                     title:@"音频同步"
                    symbol:@"clock.arrow.circlepath"
               actionTitle:nil
                    action:nil
                  cardRows:@[
                      [self createSliderRowWithLabel:@"声音延迟" defaultKey:@"audio_delay" min:-5.0 max:5.0 defaultValue:0.0 format:@"%.2f s"]
                  ]];
}

- (void)buildSubtitlePage
{
    self.subtitleDocView = [self createPageStackView];

    [self addSectionToPage:self.subtitleDocView
                     title:@"轨道设置"
                    symbol:@"captions.bubble"
               actionTitle:nil
                    action:nil
                  cardRows:@[
                      [self createPopUpRowWithLabel:@"选择字幕" popUpButton:self.subtitlePopUpBtn]
                  ]];

    [self addSectionToPage:self.subtitleDocView
                     title:@"字幕偏好"
                    symbol:@"textformat.size"
               actionTitle:nil
                    action:nil
                  cardRows:@[
                      [self createSliderRowWithLabel:@"字幕延迟" defaultKey:@"subtitle_delay" min:-5.0 max:5.0 defaultValue:0.0 format:@"%.2f s"],
                      [self createSliderRowWithLabel:@"垂直位置" defaultKey:@"subtitle_bottom_margin" min:5 max:80 defaultValue:15 format:@"%.0f pt"],
                      [self createSliderRowWithLabel:@"字幕缩放" defaultKey:@"subtitle_scale" min:0.5 max:2.5 defaultValue:1.0 format:@"%.2f x"],
                  ]];

    [self addSectionToPage:self.subtitleDocView
                     title:@"字幕样式覆盖"
                    symbol:@"paintbrush"
               actionTitle:nil
                    action:nil
                  cardRows:[self buildSubtitleStyleCardRows]];
}

- (NSArray<NSView *> *)buildSubtitleStyleCardRows
{
    // 1. Force override
    NSView *row1 = [self createBoundSwitchRowWithLabel:@"强制覆盖字幕样式" defaultKey:@"force_override" toolTip:nil];

    // 2. Font picker row
    NSView *row2 = [[NSView alloc] init];
    row2.translatesAutoresizingMaskIntoConstraints = NO;
    [row2.heightAnchor constraintEqualToConstant:36].active = YES;

    NSTextField *fontLbl = [self createRowTitleLabel:@"字幕字体"];
    [row2 addSubview:fontLbl];

    NSTextField *fontValLb = [NSTextField labelWithString:@""];
    fontValLb.translatesAutoresizingMaskIntoConstraints = NO;
    fontValLb.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular];
    fontValLb.textColor = [NSColor colorWithWhite:1.0 alpha:0.65];
    fontValLb.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [fontValLb bind:NSValueBinding
           toObject:[NSUserDefaultsController sharedUserDefaultsController]
        withKeyPath:@"values.FontName"
            options:nil];
    [row2 addSubview:fontValLb];

    NSButton *selectBtn = [NSButton buttonWithTitle:@"选择" target:self action:@selector(onSelectFont:)];
    selectBtn.controlSize = NSControlSizeSmall;
    selectBtn.bezelStyle = NSBezelStyleRounded;
    selectBtn.translatesAutoresizingMaskIntoConstraints = NO;
    [row2 addSubview:selectBtn];

    [NSLayoutConstraint activateConstraints:@[
        [fontLbl.leadingAnchor constraintEqualToAnchor:row2.leadingAnchor],
        [fontLbl.centerYAnchor constraintEqualToAnchor:row2.centerYAnchor],

        [fontValLb.leadingAnchor constraintEqualToAnchor:fontLbl.trailingAnchor constant:8],
        [fontValLb.centerYAnchor constraintEqualToAnchor:row2.centerYAnchor],
        [fontValLb.trailingAnchor constraintLessThanOrEqualToAnchor:selectBtn.leadingAnchor constant:-6],

        [selectBtn.trailingAnchor constraintEqualToAnchor:row2.trailingAnchor],
        [selectBtn.centerYAnchor constraintEqualToAnchor:row2.centerYAnchor],
        [selectBtn.widthAnchor constraintEqualToConstant:50]
    ]];

    // 3. Colors row
    NSView *(^createColorColumn)(NSString *, NSString *) = ^NSView *(NSString *title, NSString *keyPath) {
        NSStackView *col = [[NSStackView alloc] init];
        col.translatesAutoresizingMaskIntoConstraints = NO;
        col.orientation = NSUserInterfaceLayoutOrientationVertical;
        col.alignment = NSLayoutAttributeCenterX;
        col.spacing = 4;

        NSColorWell *colorWell = [[NSColorWell alloc] init];
        colorWell.translatesAutoresizingMaskIntoConstraints = NO;
#if defined(MAC_OS_X_VERSION_13_0) && MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_13_0
        if (@available(macOS 13.0, *)) {
            colorWell.colorWellStyle = NSColorWellStyleMinimal;
        }
#endif
        [colorWell.widthAnchor constraintEqualToConstant:48].active = YES;
        [colorWell.heightAnchor constraintEqualToConstant:22].active = YES;

        NSDictionary *colorBindingOptions = @{ NSValueTransformerNameBindingOption : @"NSKeyedUnarchiveFromData" };
        [colorWell bind:NSValueBinding
               toObject:[NSUserDefaultsController sharedUserDefaultsController]
            withKeyPath:[NSString stringWithFormat:@"values.%@", keyPath]
                options:colorBindingOptions];
        [col addArrangedSubview:colorWell];

        NSTextField *label = [NSTextField labelWithString:title];
        label.font = [NSFont systemFontOfSize:10.5 weight:NSFontWeightMedium];
        label.textColor = [NSColor colorWithWhite:1.0 alpha:0.62];
        label.alignment = NSTextAlignmentCenter;
        [col addArrangedSubview:label];

        return col;
    };

    NSView *colorsRow = [[NSView alloc] init];
    colorsRow.translatesAutoresizingMaskIntoConstraints = NO;
    [colorsRow.heightAnchor constraintEqualToConstant:56].active = YES;

    NSStackView *colorStack = [[NSStackView alloc] init];
    colorStack.translatesAutoresizingMaskIntoConstraints = NO;
    colorStack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    colorStack.distribution = NSStackViewDistributionFillEqually;
    colorStack.spacing = 10;
    [colorsRow addSubview:colorStack];

    [colorStack addArrangedSubview:createColorColumn(@"主颜色", @"PrimaryColour")];
    [colorStack addArrangedSubview:createColorColumn(@"副颜色", @"SecondaryColour")];
    [colorStack addArrangedSubview:createColorColumn(@"阴影色", @"BackColour")];
    [colorStack addArrangedSubview:createColorColumn(@"边框色", @"OutlineColour")];

    [NSLayoutConstraint activateConstraints:@[
        [colorStack.leadingAnchor constraintEqualToAnchor:colorsRow.leadingAnchor],
        [colorStack.trailingAnchor constraintEqualToAnchor:colorsRow.trailingAnchor],
        [colorStack.centerYAnchor constraintEqualToAnchor:colorsRow.centerYAnchor]
    ]];

    // 4. Input rows
    NSView *(^createInputRow)(NSString *, NSString *, CGFloat) = ^NSView *(NSString *title, NSString *keyPath, CGFloat width) {
        NSView *row = [[NSView alloc] init];
        row.translatesAutoresizingMaskIntoConstraints = NO;
        [row.heightAnchor constraintEqualToConstant:36].active = YES;

        NSTextField *label = [self createRowTitleLabel:title];
        [row addSubview:label];

        NSTextField *inputField = [[NSTextField alloc] init];
        inputField.translatesAutoresizingMaskIntoConstraints = NO;
        inputField.bezelStyle = NSTextFieldRoundedBezel;
        inputField.bezeled = YES;
        inputField.drawsBackground = YES;
        inputField.backgroundColor = [NSColor colorWithWhite:0.08 alpha:0.6];
        inputField.textColor = [NSColor whiteColor];
        inputField.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular];

        [inputField bind:NSValueBinding
                toObject:[NSUserDefaultsController sharedUserDefaultsController]
             withKeyPath:[NSString stringWithFormat:@"values.%@", keyPath]
                 options:nil];
        [row addSubview:inputField];

        [NSLayoutConstraint activateConstraints:@[
            [label.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
            [label.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],

            [inputField.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
            [inputField.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
            [inputField.widthAnchor constraintEqualToConstant:width],
            [inputField.heightAnchor constraintEqualToConstant:22]
        ]];

        return row;
    };

    NSView *outlineRow = createInputRow(@"边框大小", @"Outline", 56);
    NSView *customRow = createInputRow(@"自定义样式", @"custom_style", 156);

    return @[row1, row2, colorsRow, outlineRow, customRow];
}

- (void)buildMorePage
{
    self.moreDocView = [self createPageStackView];

    // Section 1: Player Experience
    NSView *historyRow = [[NSView alloc] init];
    historyRow.translatesAutoresizingMaskIntoConstraints = NO;
    [historyRow.heightAnchor constraintEqualToConstant:36].active = YES;

    NSTextField *historyLbl = [self createRowTitleLabel:@"续播历史记录"];
    [historyRow addSubview:historyLbl];

    NSButton *historyToggle = MRCreateSwitch();
    [historyToggle bind:@"value"
               toObject:[NSUserDefaultsController sharedUserDefaultsController]
            withKeyPath:@"values.play_from_history"
                options:nil];
    [historyRow addSubview:historyToggle];

    NSButton *resetHistBtn = [NSButton buttonWithTitle:@"清除" target:self action:@selector(onResetHistory:)];
    resetHistBtn.bezelStyle = NSBezelStyleRounded;
    resetHistBtn.controlSize = NSControlSizeSmall;
    resetHistBtn.translatesAutoresizingMaskIntoConstraints = NO;
    [historyRow addSubview:resetHistBtn];

    [NSLayoutConstraint activateConstraints:@[
        [historyLbl.leadingAnchor constraintEqualToAnchor:historyRow.leadingAnchor],
        [historyLbl.centerYAnchor constraintEqualToAnchor:historyRow.centerYAnchor],

        [historyToggle.trailingAnchor constraintEqualToAnchor:historyRow.trailingAnchor],
        [historyToggle.centerYAnchor constraintEqualToAnchor:historyRow.centerYAnchor],

        [resetHistBtn.trailingAnchor constraintEqualToAnchor:historyToggle.leadingAnchor constant:-10],
        [resetHistBtn.centerYAnchor constraintEqualToAnchor:historyRow.centerYAnchor],
        [resetHistBtn.widthAnchor constraintEqualToConstant:48]
    ]];

    BOOL multiEnabled = [[NSUserDefaults standardUserDefaults] boolForKey:@"multi_renderer_enabled"];
    NSButton *mrToggle = MRCreateSwitch();
    mrToggle.state = multiEnabled ? NSControlStateValueOn : NSControlStateValueOff;
    mrToggle.target = self;
    mrToggle.action = @selector(onMultiRendererSwitchToggled:);

    [self addSectionToPage:self.moreDocView
                     title:@"播放器体验"
                    symbol:@"sparkles"
               actionTitle:nil
                    action:nil
                  cardRows:@[
                      [self createBoundSwitchRowWithLabel:@"高斯模糊背景" defaultKey:@"background_blur_enabled" toolTip:nil],
                      [self createBoundSwitchRowWithLabel:@"窗口背景透明" defaultKey:@"player_transparent" toolTip:@"设置播放器背景、父视图和窗口为透明，高斯模糊背景独立控制"],
                      historyRow,
                      [self createBoundSwitchRowWithLabel:@"精准 Seek" defaultKey:@"accurate_seek" toolTip:nil],
                      [self createBoundSwitchRowWithLabel:@"Seek 复用缓冲" defaultKey:@"seek_in_buffer" toolTip:@"Seek 目标在已缓冲范围内时直接复用缓冲的数据，不重新读取；下次播放生效"],
                      [self createBoundSwitchRowWithLabel:@"锁定窗口比例" defaultKey:@"lock_screen_ratio" toolTip:nil],
                      [self createSwitchRowWithLabel:@"多路同步渲染" toggle:mrToggle],
                  ]];

    // Section 2: Recording Settings
    NSArray<NSString *> *recFmtItems = [MRCocoaBindingUserDefault recordSupportedFormats];
    NSMutableArray<NSNumber *> *recTags = [NSMutableArray array];
    for (NSInteger i = 0; i < recFmtItems.count; i++) {
        [recTags addObject:@(i)];
    }
    NSSegmentedControl *recFmtSeg = [self createSegmentedWithItems:recFmtItems
                                                        defaultKey:@"record_format"
                                                              tags:recTags];
    recFmtSeg.target = self;
    recFmtSeg.action = @selector(onRecordFormatChanged:);
    NSString *currentRecFmt = [MRCocoaBindingUserDefault record_format_string];
    NSInteger fmtIdx = [recFmtItems indexOfObject:currentRecFmt];
    if (fmtIdx != NSNotFound) {
        recFmtSeg.selectedSegment = fmtIdx;
    }

    NSSegmentedControl *recMethodSeg = [self createSegmentedWithItems:@[@"快速", @"精确"]
                                                           defaultKey:@"record_method"
                                                                 tags:@[@0, @1]];

    [self addSectionToPage:self.moreDocView
                     title:@"录制设置"
                    symbol:@"record.circle"
               actionTitle:nil
                    action:nil
                  cardRows:@[
                      [self createPathRowWithLabel:@"保存目录" url:[MRCocoaBindingUserDefault recordDirectoryURL] action:@selector(onRecordPathCtrlChanged:)],
                      [self createSegmentedRowWithLabel:@"保存格式" segmented:recFmtSeg],
                      [self createSegmentedRowWithLabel:@"录制模式" segmented:recMethodSeg],
                  ]];

    // Section 3: Screenshot Settings
    NSPopUpButton *fmtPopUp = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (NSString *ext in @[@"jpg", @"jpeg", @"png", @"tiff", @"bmp", @"gif", @"pdf"]) {
        [fmtPopUp addItemWithTitle:ext];
    }
    [fmtPopUp bind:@"selectedValue"
          toObject:[NSUserDefaultsController sharedUserDefaultsController]
       withKeyPath:@"values.snapshot_format"
           options:nil];

    NSPopUpButton *typePopUp = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    NSArray<NSString *> *snapTypes = @[@"origin", @"screen", @"origin+subtitle", @"origin+subtitle+effect"];
    for (NSInteger i = 0; i < snapTypes.count; i++) {
        [typePopUp addItemWithTitle:snapTypes[i]];
        typePopUp.lastItem.tag = i;
    }
    [typePopUp bind:@"selectedTag"
           toObject:[NSUserDefaultsController sharedUserDefaultsController]
        withKeyPath:@"values.snapshot_type"
            options:nil];

    [self addSectionToPage:self.moreDocView
                     title:@"截图设置"
                    symbol:@"camera"
               actionTitle:nil
                    action:nil
                  cardRows:@[
                      [self createPathRowWithLabel:@"保存目录" url:[MRCocoaBindingUserDefault snapshotDirectoryURL] action:@selector(onPathCtrlChanged:)],
                      [self createPopUpRowWithLabel:@"图片格式" popUpButton:fmtPopUp],
                      [self createPopUpRowWithLabel:@"截图方式" popUpButton:typePopUp],
                  ]];

    // Section 4: Diagnostics & Reset
    NSPopUpButton *logPopUp = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (NSString *item in @[@"default", @"verbose", @"debug", @"info", @"warn", @"error", @"fatal", @"silent"]) {
        [logPopUp addItemWithTitle:item];
    }
    [logPopUp bind:@"selectedValue"
          toObject:[NSUserDefaultsController sharedUserDefaultsController]
       withKeyPath:@"values.log_level"
           options:nil];

    NSView *resetAllRow = [[NSView alloc] init];
    resetAllRow.translatesAutoresizingMaskIntoConstraints = NO;
    [resetAllRow.heightAnchor constraintEqualToConstant:38].active = YES;

    NSTextField *resetAllLbl = [self createRowTitleLabel:@"恢复默认偏好"];
    [resetAllRow addSubview:resetAllLbl];

    NSButton *resetAllBtn = [NSButton buttonWithTitle:@"全部重置" target:self action:@selector(onRestAllSettings:)];
    resetAllBtn.bezelStyle = NSBezelStyleRounded;
    resetAllBtn.controlSize = NSControlSizeSmall;
    resetAllBtn.translatesAutoresizingMaskIntoConstraints = NO;
    [resetAllRow addSubview:resetAllBtn];

    [NSLayoutConstraint activateConstraints:@[
        [resetAllLbl.leadingAnchor constraintEqualToAnchor:resetAllRow.leadingAnchor],
        [resetAllLbl.centerYAnchor constraintEqualToAnchor:resetAllRow.centerYAnchor],
        [resetAllBtn.trailingAnchor constraintEqualToAnchor:resetAllRow.trailingAnchor],
        [resetAllBtn.centerYAnchor constraintEqualToAnchor:resetAllRow.centerYAnchor]
    ]];

    [self addSectionToPage:self.moreDocView
                     title:@"调试与重置"
                    symbol:@"wrench.and.screwdriver"
               actionTitle:nil
                    action:nil
                  cardRows:@[
                      [self createPopUpRowWithLabel:@"日志级别" popUpButton:logPopUp],
                      resetAllRow
                  ]];
}

- (void)onPathCtrlChanged:(NSPathControl *)sender
{
    NSURL *selectedURL = sender.URL;
    if (selectedURL) {
        [MRCocoaBindingUserDefault setSnapshotDirectoryURL:selectedURL];
    }
}

- (void)onRecordPathCtrlChanged:(NSPathControl *)sender
{
    NSURL *selectedURL = sender.URL;
    if (selectedURL) {
        [MRCocoaBindingUserDefault setRecordDirectoryURL:selectedURL];
    }
}

- (void)onRecordFormatChanged:(NSSegmentedControl *)sender
{
    NSArray<NSString *> *recFmtItems = [MRCocoaBindingUserDefault recordSupportedFormats];
    NSInteger idx = sender.selectedSegment;
    if (idx >= 0 && idx < recFmtItems.count) {
        NSString *fmt = recFmtItems[idx];
        [MRCocoaBindingUserDefault setValue:fmt forKey:@"record_format"];
    }
}

- (void)onMultiRendererSwitchToggled:(NSButton *)sender
{
    BOOL enabled = sender.state == NSControlStateValueOn;
    [[NSUserDefaults standardUserDefaults] setBool:enabled forKey:@"multi_renderer_enabled"];
    [[NSUserDefaults standardUserDefaults] synchronize];
    if (self.onMultiRendererToggled) {
        self.onMultiRendererToggled(enabled);
    }
}

- (void)onResetHistory:(NSButton *)sender
{
    [MRCocoaBindingUserDefault clearAllPlaybackHistory];
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"提示";
    alert.informativeText = @"播放历史记录已成功清除！";
    [alert addButtonWithTitle:@"确定"];
    [alert beginSheetModalForWindow:self.view.window completionHandler:nil];
}

#pragma mark - Legacy Forwarded Callbacks

- (void)updateTracks:(NSDictionary *)mediaMeta
{
    self.mediaMeta = mediaMeta;
    if (!self.isViewLoaded) {
        return;
    }
    int audioIdx = [mediaMeta[FS_VAL_TYPE__AUDIO] intValue];
    NSLog(@"当前音频：%d", audioIdx);
    int videoIdx = [mediaMeta[FS_VAL_TYPE__VIDEO] intValue];
    NSLog(@"当前视频：%d", videoIdx);
    int subtitleIdx = [mediaMeta[FS_VAL_TYPE__SUBTITLE] intValue];
    NSLog(@"当前字幕：%d", subtitleIdx);

    [self removeAllItems];

    NSString *currentSubtitle = @"关闭字幕";
    [self addSubtitleItemWithTitle:currentSubtitle];
    NSString *currentAudio = @"关闭音轨";
    [self addAudioItemWithTitle:currentAudio];
    NSString *currentVideo = @"关闭视轨";
    [self addVideoItemWithTitle:currentVideo];

    for (NSDictionary *stream in mediaMeta[FS_KEY_STREAMS]) {
        NSString *type = stream[FS_KEY_STREAM_TYPE];
        int streamIdx = [stream[FS_KEY_STREAM_IDX] intValue];
        if ([type isEqualToString:FS_VAL_TYPE__SUBTITLE]) {
            NSString *url = stream[FS_KEY_EX_SUBTITLE_URL];
            NSString *title = nil;
            if (url) {
                title = [[url lastPathComponent] stringByRemovingPercentEncoding];
            } else {
                title = stream[FS_KEY_TITLE];
                if (title.length == 0) {
                    title = stream[FS_KEY_LANGUAGE];
                }
                if (title.length == 0) {
                    title = @"未知";
                }
            }
            title = [NSString stringWithFormat:@"%@-%d", title, streamIdx];
            if ([mediaMeta[FS_VAL_TYPE__SUBTITLE] intValue] == streamIdx) {
                currentSubtitle = title;
            }
            [self addSubtitleItemWithTitle:title];
        } else if ([type isEqualToString:FS_VAL_TYPE__AUDIO]) {
            NSString *title = stream[FS_KEY_TITLE];
            if (title.length == 0) {
                title = stream[FS_KEY_LANGUAGE];
            }
            if (title.length == 0) {
                title = @"未知";
            }
            title = [NSString stringWithFormat:@"%@-%d", title, streamIdx];
            if ([mediaMeta[FS_VAL_TYPE__AUDIO] intValue] == streamIdx) {
                currentAudio = title;
            }
            [self addAudioItemWithTitle:title];
        } else if ([type isEqualToString:FS_VAL_TYPE__VIDEO]) {
            NSString *title = stream[FS_KEY_TITLE];
            if (title.length == 0) {
                title = stream[FS_KEY_LANGUAGE];
            }
            if (title.length == 0) {
                title = @"未知";
            }
            title = [NSString stringWithFormat:@"%@-%d", title, streamIdx];
            if ([mediaMeta[FS_VAL_TYPE__VIDEO] intValue] == streamIdx) {
                currentVideo = title;
            }
            [self addVideoItemWithTitle:title];
        }
    }
    [self selectAudioItemWithTitle:currentAudio];
    [self selectVideoItemWithTitle:currentVideo];
    [self selectSubtitleItemWithTitle:currentSubtitle];
}

- (void)onCloseCurrentStream:(MRPlayerSettingsCloseStreamBlock)block
{
    self.closeCurrentStream = block;
}

- (void)onExchangeSelectedStream:(MRPlayerSettingsExchangeStreamBlock)block
{
    self.exchangeSelectedStream = block;
}

- (void)onCaptureShot:(dispatch_block_t)block
{
    self.captureShot = block;
}

- (void)onSelectTrack:(NSPopUpButton *)sender
{
    if (sender.indexOfSelectedItem == 0) {
        if (self.closeCurrentStream) {
            if (sender.tag == 1) {
                self.closeCurrentStream(FS_VAL_TYPE__AUDIO);
            } else if (sender.tag == 2) {
                self.closeCurrentStream(FS_VAL_TYPE__VIDEO);
            } else if (sender.tag == 3) {
                self.closeCurrentStream(FS_VAL_TYPE__SUBTITLE);
            }
        }
    } else {
        NSString *title = sender.selectedItem.title;
        NSArray *items = [title componentsSeparatedByString:@"-"];
        int idx = [[items lastObject] intValue];
        if (self.exchangeSelectedStream) {
            self.exchangeSelectedStream(idx);
        }
    }
}

- (void)onResetColorAdjust:(NSButton *)sender
{
    int tag = (int)sender.tag;
    NSString *key = nil;
    if (tag == 1) {
        key = @"color_adjust_brightness";
    } else if (tag == 2) {
        key = @"color_adjust_saturation";
    } else if (tag == 3) {
        key = @"color_adjust_contrast";
    }
    if (key) {
        [MRCocoaBindingUserDefault resetValueForKey:key];
    }
}

- (void)changeFont:(NSFontManager *)sender
{
    self.font = [[NSFontPanel sharedFontPanel] panelConvertFont:self.font];
    [MRCocoaBindingUserDefault setFontName:self.font.fontName];
}

- (void)onSelectFont:(NSButton *)sender
{
    NSFontManager *fontManager = [NSFontManager sharedFontManager];
    [fontManager setTarget:self];
    NSFontPanel *panel = [fontManager fontPanel:YES];
    int fontSize = [MRCocoaBindingUserDefault subtitle_scale] * 50;
    NSFont *font = [NSFont fontWithName:[MRCocoaBindingUserDefault FontName] size:fontSize];
    if (!font) {
        font = [NSFont systemFontOfSize:fontSize];
    }
    self.font = font;
    [panel setPanelFont:self.font isMultiple:NO];
    [[self.view window] makeFirstResponder:panel];
    [panel orderFront:self];
}

- (void)onSnapshot:(NSButton *)sender
{
    if (self.captureShot) {
        self.captureShot();
    }
}

- (void)onRestAllSettings:(NSButton *)sender
{
    [MRCocoaBindingUserDefault resetAll];
}

#pragma mark - Track popup modifications

- (void)exchangeToNextSubtitle
{
    NSInteger idx = [self.subtitlePopUpBtn indexOfSelectedItem];
    idx++;
    if (idx >= [self.subtitlePopUpBtn numberOfItems]) {
        idx = 0;
    }
    NSMenuItem *item = [self.subtitlePopUpBtn itemAtIndex:idx];
    if (item) {
        [self.subtitlePopUpBtn selectItem:item];
        [self onSelectTrack:self.subtitlePopUpBtn];
    }
}

- (void)removeAllItems
{
    [self.audioPopUpBtn removeAllItems];
    [self.videoPopUpBtn removeAllItems];
    [self.subtitlePopUpBtn removeAllItems];
}

- (void)addAudioItemWithTitle:(NSString *)title
{
    [self.audioPopUpBtn addItemWithTitle:title];
}

- (void)addVideoItemWithTitle:(NSString *)title
{
    [self.videoPopUpBtn addItemWithTitle:title];
}

- (void)addSubtitleItemWithTitle:(NSString *)title
{
    [self.subtitlePopUpBtn addItemWithTitle:title];
}

- (void)selectAudioItemWithTitle:(NSString *)title
{
    [self.audioPopUpBtn selectItemWithTitle:title];
}

- (void)selectVideoItemWithTitle:(NSString *)title
{
    [self.videoPopUpBtn selectItemWithTitle:title];
}

- (void)selectSubtitleItemWithTitle:(NSString *)title
{
    [self.subtitlePopUpBtn selectItemWithTitle:title];
}

#pragma mark - Speed Control Row

- (NSView *)createSpeedRow
{
    NSView *row = [[NSView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    [row.heightAnchor constraintEqualToConstant:84].active = YES;

    // 1. Slider (exponent from -2.0 to 4.0)
    NSSlider *slider = [[NSSlider alloc] init];
    slider.translatesAutoresizingMaskIntoConstraints = NO;
    slider.controlSize = NSControlSizeMini;
    slider.minValue = -2.0;
    slider.maxValue = 4.0;
    slider.numberOfTickMarks = 7;
    slider.tickMarkPosition = NSTickMarkPositionBelow;
    slider.allowsTickMarkValuesOnly = NO;
    [row addSubview:slider];

    // 2. Capsule input field on the right
    NSView *capsuleBg = [[NSView alloc] init];
    capsuleBg.translatesAutoresizingMaskIntoConstraints = NO;
    capsuleBg.wantsLayer = YES;
    capsuleBg.layer.cornerRadius = 6.0;
    capsuleBg.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.09].CGColor;
    capsuleBg.layer.borderWidth = 0.5;
    capsuleBg.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.15].CGColor;
    [row addSubview:capsuleBg];

    NSTextField *inputField = [[NSTextField alloc] init];
    inputField.translatesAutoresizingMaskIntoConstraints = NO;
    inputField.bezeled = NO;
    inputField.drawsBackground = NO;
    inputField.font = [NSFont monospacedDigitSystemFontOfSize:11.5 weight:NSFontWeightSemibold];
    inputField.textColor = [NSColor whiteColor];
    inputField.alignment = NSTextAlignmentCenter;
    [capsuleBg addSubview:inputField];

    NSTextField *xSuffix = [NSTextField labelWithString:@"x"];
    xSuffix.translatesAutoresizingMaskIntoConstraints = NO;
    xSuffix.font = [NSFont systemFontOfSize:11 weight:NSFontWeightMedium];
    xSuffix.textColor = [NSColor colorWithWhite:1.0 alpha:0.7];
    [row addSubview:xSuffix];

    // 3. Quick Preset Pills: 0.5x, 1x, 1.25x, 1.5x, 2x
    NSStackView *presetStack = [[NSStackView alloc] init];
    presetStack.translatesAutoresizingMaskIntoConstraints = NO;
    presetStack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    presetStack.distribution = NSStackViewDistributionFillEqually;
    presetStack.spacing = 6;
    [row addSubview:presetStack];

    NSArray<NSNumber *> *presets = @[@0.5, @1.0, @1.25, @1.5, @2.0];
    NSArray<NSString *> *presetTitles = @[@"0.5x", @"1x", @"1.25x", @"1.5x", @"2x"];
    NSMutableArray<NSButton *> *presetButtons = [NSMutableArray array];

    for (NSUInteger i = 0; i < presets.count; i++) {
        NSButton *btn = [NSButton buttonWithTitle:presetTitles[i] target:self action:@selector(onSpeedPresetClicked:)];
        btn.bordered = NO;
        btn.translatesAutoresizingMaskIntoConstraints = NO;
        btn.wantsLayer = YES;
        btn.layer.cornerRadius = 6.0;
        btn.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.08].CGColor;
        btn.font = [NSFont monospacedDigitSystemFontOfSize:10.5 weight:NSFontWeightMedium];
        btn.contentTintColor = [NSColor colorWithWhite:1.0 alpha:0.85];
        objc_setAssociatedObject(btn, "preset_speed", presets[i], OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        [btn.heightAnchor constraintEqualToConstant:24].active = YES;
        [presetStack addArrangedSubview:btn];
        [presetButtons addObject:btn];
    }

    __weak typeof(slider) weakSlider = slider;
    __weak typeof(inputField) weakInputField = inputField;
    NSArray<NSButton *> *capturedButtons = [presetButtons copy];

    __block BOOL isUpdating = NO;

    void (^updateUI)(double speed) = ^(double speed) {
        if (isUpdating) return;
        isUpdating = YES;

        NSString *speedStr = [NSString stringWithFormat:@"%.2f", speed];
        if ([speedStr hasSuffix:@".00"]) {
            speedStr = [speedStr substringToIndex:speedStr.length - 3];
        } else if ([speedStr hasSuffix:@"0"] && [speedStr containsString:@"."]) {
            speedStr = [speedStr substringToIndex:speedStr.length - 1];
        }
        weakInputField.stringValue = speedStr;

        double v = log2(speed);
        if (v < -2.0) v = -2.0;
        if (v > 4.0) v = 4.0;
        weakSlider.doubleValue = v;

        for (NSButton *btn in capturedButtons) {
            NSNumber *p = objc_getAssociatedObject(btn, "preset_speed");
            BOOL isActive = (fabs(p.doubleValue - speed) < 0.01);
            btn.layer.backgroundColor = isActive
                ? [[NSColor controlAccentColor] colorWithAlphaComponent:0.85].CGColor
                : [NSColor colorWithWhite:1.0 alpha:0.08].CGColor;
            btn.contentTintColor = isActive ? [NSColor whiteColor] : [NSColor colorWithWhite:1.0 alpha:0.82];
        }

        isUpdating = NO;
    };

    slider.target = self;
    slider.action = @selector(onSpeedSliderChanged:);
    objc_setAssociatedObject(slider, "update_block", updateUI, OBJC_ASSOCIATION_COPY_NONATOMIC);

    inputField.target = self;
    inputField.action = @selector(onSpeedTextChanged:);
    objc_setAssociatedObject(inputField, "update_block", updateUI, OBJC_ASSOCIATION_COPY_NONATOMIC);

    [[MRCocoaBindingUserDefault sharedDefault] onChange:^(id _Nonnull val, BOOL * _Nonnull r) {
        double speed = [val doubleValue];
        if (speed <= 0.0) speed = 1.0;
        dispatch_async(dispatch_get_main_queue(), ^{
            updateUI(speed);
        });
    } forKey:@"playback_speed" init:YES];

    [NSLayoutConstraint activateConstraints:@[
        [slider.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
        [slider.topAnchor constraintEqualToAnchor:row.topAnchor constant:12],
        [slider.trailingAnchor constraintEqualToAnchor:capsuleBg.leadingAnchor constant:-10],

        [capsuleBg.centerYAnchor constraintEqualToAnchor:slider.centerYAnchor],
        [capsuleBg.trailingAnchor constraintEqualToAnchor:xSuffix.leadingAnchor constant:-4],
        [capsuleBg.widthAnchor constraintEqualToConstant:48],
        [capsuleBg.heightAnchor constraintEqualToConstant:22],

        [inputField.leadingAnchor constraintEqualToAnchor:capsuleBg.leadingAnchor constant:2],
        [inputField.trailingAnchor constraintEqualToAnchor:capsuleBg.trailingAnchor constant:-2],
        [inputField.centerYAnchor constraintEqualToAnchor:capsuleBg.centerYAnchor],

        [xSuffix.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
        [xSuffix.centerYAnchor constraintEqualToAnchor:slider.centerYAnchor],

        [presetStack.leadingAnchor constraintEqualToAnchor:row.leadingAnchor],
        [presetStack.trailingAnchor constraintEqualToAnchor:row.trailingAnchor],
        [presetStack.bottomAnchor constraintEqualToAnchor:row.bottomAnchor constant:-10],
    ]];

    return row;
}

- (void)onSpeedPresetClicked:(NSButton *)sender
{
    NSNumber *speed = objc_getAssociatedObject(sender, "preset_speed");
    if (speed) {
        [MRCocoaBindingUserDefault setPlayback_speed:speed.doubleValue];
    }
}

- (void)onSpeedSliderChanged:(NSSlider *)sender
{
    double exponent = sender.doubleValue;
    double speed = pow(2, exponent);
    speed = round(speed * 100.0) / 100.0;

    [MRCocoaBindingUserDefault setPlayback_speed:speed];

    void (^updateUI)(double) = objc_getAssociatedObject(sender, "update_block");
    if (updateUI) {
        updateUI(speed);
    }
}

- (void)onSpeedTextChanged:(NSTextField *)sender
{
    double speed = [sender doubleValue];
    if (speed < 0.25) speed = 0.25;
    if (speed > 16.0) speed = 16.0;
    speed = round(speed * 100.0) / 100.0;

    [MRCocoaBindingUserDefault setPlayback_speed:speed];

    void (^updateUI)(double) = objc_getAssociatedObject(sender, "update_block");
    if (updateUI) {
        updateUI(speed);
    }
}

#pragma mark - Decoding Card Rows

- (NSArray<NSView *> *)buildDecodingCardRows
{
    NSView *hwRow = [self createBoundSwitchRowWithLabel:@"硬件解码" defaultKey:@"use_hw" toolTip:nil];
    NSView *copyHwRow = [self createBoundSwitchRowWithLabel:@"拷贝硬解帧数据" defaultKey:@"copy_hw_frame" toolTip:nil];

    NSPopUpButton *pixFmtPopUp = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    NSArray<NSString *> *pixItems = @[@"fcc-_es2", @"fcc-0rgb", @"fcc-argb", @"fcc-bgr0", @"fcc-bgra", @"fcc-i420", @"fcc-nv12", @"fcc-uyvy", @"fcc-rv16", @"fcc-yuv2"];
    NSArray<NSNumber *> *pixTags = @[@0, @8, @7, @6, @5, @2, @1, @3, @9, @4];
    for (NSUInteger i = 0; i < pixItems.count; i++) {
        [pixFmtPopUp addItemWithTitle:pixItems[i]];
        pixFmtPopUp.itemArray[i].tag = pixTags[i].integerValue;
    }
    [pixFmtPopUp bind:NSSelectedValueBinding
             toObject:[NSUserDefaultsController sharedUserDefaultsController]
          withKeyPath:@"values.overlay_format"
              options:nil];
    NSView *pixelFormatRow = [self createPopUpRowWithLabel:@"软解像素格式" popUpButton:pixFmtPopUp];

    NSSegmentedControl *deintSeg = [self createSegmentedWithItems:@[@"关", @"bwdif", @"yadif", @"field"]
                                                       defaultKey:@"deinterlace"
                                                             tags:@[@0, @1, @2, @3]];
    NSView *deintRow = [self createSegmentedRowWithLabel:@"反交错" segmented:deintSeg];
    NSView *hdrRow = [self createBoundSwitchRowWithLabel:@"HDR 渲染" defaultKey:@"open_hdr" toolTip:nil];

    // Container holding mutually-exclusive copyHwRow / pixelFormatRow so divider stays clean
    NSView *hwSubContainer = [[NSView alloc] init];
    hwSubContainer.translatesAutoresizingMaskIntoConstraints = NO;
    [hwSubContainer.heightAnchor constraintEqualToConstant:36].active = YES;
    [hwSubContainer addSubview:copyHwRow];
    [hwSubContainer addSubview:pixelFormatRow];
    [NSLayoutConstraint activateConstraints:@[
        [copyHwRow.leadingAnchor constraintEqualToAnchor:hwSubContainer.leadingAnchor],
        [copyHwRow.trailingAnchor constraintEqualToAnchor:hwSubContainer.trailingAnchor],
        [copyHwRow.topAnchor constraintEqualToAnchor:hwSubContainer.topAnchor],
        [copyHwRow.bottomAnchor constraintEqualToAnchor:hwSubContainer.bottomAnchor],
        [pixelFormatRow.leadingAnchor constraintEqualToAnchor:hwSubContainer.leadingAnchor],
        [pixelFormatRow.trailingAnchor constraintEqualToAnchor:hwSubContainer.trailingAnchor],
        [pixelFormatRow.topAnchor constraintEqualToAnchor:hwSubContainer.topAnchor],
        [pixelFormatRow.bottomAnchor constraintEqualToAnchor:hwSubContainer.bottomAnchor],
    ]];

    __weak NSView *weakCopyHwRow = copyHwRow;
    __weak NSView *weakPixelFormatRow = pixelFormatRow;
    [[MRCocoaBindingUserDefault sharedDefault] onChange:^(id _Nonnull val, BOOL * _Nonnull r) {
        BOOL isHwOn = [val boolValue];
        dispatch_async(dispatch_get_main_queue(), ^{
            weakCopyHwRow.hidden = !isHwOn;
            weakPixelFormatRow.hidden = isHwOn;
        });
    } forKey:@"use_hw" init:YES];

    return @[hwRow, hwSubContainer, deintRow, hdrRow];
}

- (void)setDeinterlace:(int)deinterlace
{
    _deinterlace = deinterlace;
    if (self.onDeinterlaceChanged) {
        self.onDeinterlaceChanged(deinterlace);
    }
}

@end
