//
//  MRSourceHubDetailViewController.m
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import "MRSourceHubDetailViewController.h"
#import "MRTVBoxSourceManager.h"

@interface MRDetailFlippedView : NSView
@end
@implementation MRDetailFlippedView
- (BOOL)isFlipped { return YES; }
@end

@interface MRSourceHubDetailViewController ()
@property (nonatomic, assign) CGFloat episodeLayoutWidth;
@property (nonatomic, strong) MRTVBoxVodItem *vodItem;
@property (nonatomic, strong) MRTVBoxSite *site;
@property (nonatomic, assign) NSInteger selectedSourceIndex;

@property (nonatomic, strong) NSImageView *posterView;
@property (nonatomic, strong) NSTextField *titleLabel;
@property (nonatomic, strong) NSTextField *metaLabel;
@property (nonatomic, strong) NSTextField *directorLabel;
@property (nonatomic, strong) NSTextField *castLabel;
@property (nonatomic, strong) NSTextField *synopsisLabel;
@property (nonatomic, strong) NSSegmentedControl *sourceSegmented;
@property (nonatomic, strong) NSScrollView *episodesScrollView;
@property (nonatomic, strong) MRDetailFlippedView *episodesContainer;
@property (nonatomic, strong) NSProgressIndicator *spinner;
@property (nonatomic, strong) NSButton *playFirstBtn;
@end

@implementation MRSourceHubDetailViewController

- (instancetype)initWithVodItem:(MRTVBoxVodItem *)vodItem site:(MRTVBoxSite *)site
{
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        _vodItem = vodItem;
        _site = site;
        _selectedSourceIndex = 0;
    }
    return self;
}

- (void)loadView
{
    self.view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 740, 520)];
    if (@available(macOS 10.14, *)) {
        self.view.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    }
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    [self setupUI];
    [self populateUI];

    if (self.vodItem.playSources.count == 0 && self.vodItem.vodId.length > 0) {
        [self loadFullDetail];
    }
}

- (void)setupUI
{
    self.view.wantsLayer = YES;
    self.view.layer.backgroundColor = [NSColor colorWithRed:0.09 green:0.10 blue:0.12 alpha:1.0].CGColor;

    // Top bar with Back / Close button
    NSButton *closeBtn = [NSButton buttonWithTitle:@"返回" target:self action:@selector(onCloseClicked:)];
    closeBtn.focusRingType = NSFocusRingTypeNone;
    closeBtn.translatesAutoresizingMaskIntoConstraints = NO;
    closeBtn.bezelStyle = NSBezelStyleRounded;
    closeBtn.controlSize = NSControlSizeRegular;
    [self.view addSubview:closeBtn];

    // Poster
    self.posterView = [[NSImageView alloc] init];
    self.posterView.translatesAutoresizingMaskIntoConstraints = NO;
    self.posterView.imageScaling = NSImageScaleAxesIndependently;
    self.posterView.wantsLayer = YES;
    self.posterView.layer.cornerRadius = 10.0;
    self.posterView.layer.masksToBounds = YES;
    self.posterView.layer.backgroundColor = [NSColor colorWithWhite:0.16 alpha:1.0].CGColor;
    [self.view addSubview:self.posterView];

    // Right info area
    self.titleLabel = [NSTextField labelWithString:@""];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.font = [NSFont systemFontOfSize:22 weight:NSFontWeightBold];
    self.titleLabel.textColor = [NSColor whiteColor];
    self.titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.view addSubview:self.titleLabel];

    self.metaLabel = [NSTextField labelWithString:@""];
    self.metaLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.metaLabel.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    self.metaLabel.textColor = [NSColor colorWithRed:0.45 green:0.82 blue:1.0 alpha:1.0];
    [self.view addSubview:self.metaLabel];

    self.directorLabel = [NSTextField labelWithString:@""];
    self.directorLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    self.castLabel = [NSTextField wrappingLabelWithString:@""];
    self.castLabel.lineBreakMode = NSLineBreakByWordWrapping;
    self.castLabel.maximumNumberOfLines = 2;
    self.castLabel.cell.truncatesLastVisibleLine = YES;
    NSStackView *credits = [NSStackView stackViewWithViews:@[self.directorLabel, self.castLabel]];
    credits.orientation = NSUserInterfaceLayoutOrientationVertical;
    credits.alignment = NSLayoutAttributeLeading;
    credits.spacing = 2;
    credits.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:credits];
    for (NSTextField *label in @[self.directorLabel, self.castLabel]) {
        label.font = [NSFont systemFontOfSize:12];
        label.textColor = [NSColor colorWithWhite:1.0 alpha:0.65];
        [label setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        [label.widthAnchor constraintEqualToAnchor:credits.widthAnchor].active = YES;
    }

    self.synopsisLabel = [NSTextField wrappingLabelWithString:@""];
    self.synopsisLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.synopsisLabel.font = [NSFont systemFontOfSize:12 weight:NSFontWeightRegular];
    self.synopsisLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.78];
    self.synopsisLabel.maximumNumberOfLines = 4;
    self.synopsisLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.view addSubview:self.synopsisLabel];

    self.playFirstBtn = [NSButton buttonWithTitle:@"▶  立即播放" target:self action:@selector(onPlayFirstClicked:)];
    self.playFirstBtn.focusRingType = NSFocusRingTypeNone;
    self.playFirstBtn.translatesAutoresizingMaskIntoConstraints = NO;
    self.playFirstBtn.bordered = NO;
    self.playFirstBtn.wantsLayer = YES;
    self.playFirstBtn.layer.cornerRadius = 8.0;
    self.playFirstBtn.layer.backgroundColor = [NSColor controlAccentColor].CGColor;
    self.playFirstBtn.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    self.playFirstBtn.contentTintColor = [NSColor whiteColor];
    [self.view addSubview:self.playFirstBtn];

    // Divider
    NSView *divider = [[NSView alloc] init];
    divider.translatesAutoresizingMaskIntoConstraints = NO;
    divider.wantsLayer = YES;
    divider.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.10].CGColor;
    [self.view addSubview:divider];

    // Play source switcher header
    NSTextField *epHeader = [NSTextField labelWithString:@"选集与线路"];
    epHeader.translatesAutoresizingMaskIntoConstraints = NO;
    epHeader.font = [NSFont systemFontOfSize:14 weight:NSFontWeightSemibold];
    epHeader.textColor = [NSColor whiteColor];
    [self.view addSubview:epHeader];

    self.sourceSegmented = [NSSegmentedControl segmentedControlWithLabels:@[@"默认线路"]
                                                             trackingMode:NSSegmentSwitchTrackingSelectOne
                                                                   target:self
                                                                   action:@selector(onSourceChanged:)];
    self.sourceSegmented.focusRingType = NSFocusRingTypeNone;
    self.sourceSegmented.translatesAutoresizingMaskIntoConstraints = NO;
    self.sourceSegmented.controlSize = NSControlSizeSmall;
    [self.view addSubview:self.sourceSegmented];

    // Episodes scroll area
    self.episodesScrollView = [[NSScrollView alloc] init];
    self.episodesScrollView.translatesAutoresizingMaskIntoConstraints = NO;
    self.episodesScrollView.borderType = NSNoBorder;
    self.episodesScrollView.drawsBackground = NO;
    self.episodesScrollView.hasVerticalScroller = YES;
    self.episodesScrollView.autohidesScrollers = YES;
    [self.view addSubview:self.episodesScrollView];

    self.episodesContainer = [[MRDetailFlippedView alloc] initWithFrame:NSMakeRect(0, 0, 700, 180)];
    self.episodesScrollView.documentView = self.episodesContainer;

    self.spinner = [[NSProgressIndicator alloc] init];
    self.spinner.translatesAutoresizingMaskIntoConstraints = NO;
    self.spinner.style = NSProgressIndicatorStyleSpinning;
    self.spinner.controlSize = NSControlSizeSmall;
    self.spinner.displayedWhenStopped = NO;
    [self.view addSubview:self.spinner];

    [NSLayoutConstraint activateConstraints:@[
        [closeBtn.topAnchor constraintEqualToAnchor:self.view.topAnchor constant:16],
        [closeBtn.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-20],

        [self.posterView.topAnchor constraintEqualToAnchor:self.view.topAnchor constant:20],
        [self.posterView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:24],
        [self.posterView.widthAnchor constraintEqualToConstant:150],
        [self.posterView.heightAnchor constraintEqualToConstant:215],

        [self.titleLabel.topAnchor constraintEqualToAnchor:self.posterView.topAnchor],
        [self.titleLabel.leadingAnchor constraintEqualToAnchor:self.posterView.trailingAnchor constant:20],
        [self.titleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:closeBtn.leadingAnchor constant:-12],

        [self.metaLabel.topAnchor constraintEqualToAnchor:self.titleLabel.bottomAnchor constant:8],
        [self.metaLabel.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [self.metaLabel.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-24],

        [credits.topAnchor constraintEqualToAnchor:self.metaLabel.bottomAnchor constant:8],
        [credits.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [credits.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-24],

        [self.synopsisLabel.topAnchor constraintEqualToAnchor:credits.bottomAnchor constant:8],
        [self.synopsisLabel.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [self.synopsisLabel.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-24],

        [self.playFirstBtn.leadingAnchor constraintEqualToAnchor:self.titleLabel.leadingAnchor],
        [self.playFirstBtn.bottomAnchor constraintEqualToAnchor:self.posterView.bottomAnchor],
        [self.playFirstBtn.widthAnchor constraintEqualToConstant:136],
        [self.playFirstBtn.heightAnchor constraintEqualToConstant:34],

        [divider.topAnchor constraintEqualToAnchor:self.posterView.bottomAnchor constant:18],
        [divider.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:24],
        [divider.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-24],
        [divider.heightAnchor constraintEqualToConstant:1],

        [epHeader.topAnchor constraintEqualToAnchor:divider.bottomAnchor constant:14],
        [epHeader.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:24],

        [self.sourceSegmented.centerYAnchor constraintEqualToAnchor:epHeader.centerYAnchor],
        [self.sourceSegmented.leadingAnchor constraintEqualToAnchor:epHeader.trailingAnchor constant:14],
        [self.sourceSegmented.trailingAnchor constraintLessThanOrEqualToAnchor:self.view.trailingAnchor constant:-24],

        [self.episodesScrollView.topAnchor constraintEqualToAnchor:epHeader.bottomAnchor constant:12],
        [self.episodesScrollView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:24],
        [self.episodesScrollView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-24],
        [self.episodesScrollView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor constant:-18],

        [self.spinner.centerXAnchor constraintEqualToAnchor:self.episodesScrollView.centerXAnchor],
        [self.spinner.centerYAnchor constraintEqualToAnchor:self.episodesScrollView.centerYAnchor],
    ]];
}

- (void)loadFullDetail
{
    [self.spinner startAnimation:nil];
    __weak typeof(self) weakSelf = self;
    [[MRTVBoxSourceManager sharedManager] fetchDetailForVodId:self.vodItem.vodId site:self.site completion:^(MRTVBoxVodItem * _Nullable detail, NSError * _Nullable error) {
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        [strongSelf.spinner stopAnimation:nil];
        if (detail) {
            strongSelf.vodItem = detail;
            [strongSelf populateUI];
        }
    }];
}

- (void)populateUI
{
    self.titleLabel.stringValue = self.vodItem.vodName ?: @"未知影片";

    NSMutableArray<NSString *> *metaParts = [NSMutableArray array];
    if (self.vodItem.vodRemarks.length > 0) [metaParts addObject:self.vodItem.vodRemarks];
    if (self.vodItem.vodYear.length > 0) [metaParts addObject:self.vodItem.vodYear];
    if (self.vodItem.vodArea.length > 0) [metaParts addObject:self.vodItem.vodArea];
    if (self.vodItem.typeName.length > 0) [metaParts addObject:self.vodItem.typeName];
    self.metaLabel.stringValue = [metaParts componentsJoinedByString:@"  ·  "];

    NSString *director = self.vodItem.vodDirector;
    self.directorLabel.hidden = director.length == 0;
    self.directorLabel.stringValue = director.length ? [@"导演：" stringByAppendingString:director] : @"";
    self.directorLabel.toolTip = self.directorLabel.stringValue;
    NSString *actors = self.vodItem.vodActor;
    self.castLabel.hidden = actors.length == 0;
    self.castLabel.stringValue = actors.length ? [@"主演：" stringByAppendingString:actors] : @"";
    self.castLabel.toolTip = self.castLabel.stringValue;
    self.synopsisLabel.stringValue = self.vodItem.vodContent.length > 0 ? self.vodItem.vodContent : @"暂无简介";

    __weak typeof(self) weakSelf = self;
    [[MRTVBoxSourceManager sharedManager] loadImageWithURLString:self.vodItem.vodPic completion:^(NSImage * _Nullable image) {
        if (image) weakSelf.posterView.image = image;
    }];

    NSArray<MRTVBoxPlaySource *> *sources = self.vodItem.playSources;
    self.playFirstBtn.enabled = (sources.count > 0 && sources.firstObject.episodes.count > 0);
    if (sources.count > 0) {
        self.sourceSegmented.hidden = NO;
        self.sourceSegmented.segmentCount = sources.count;
        for (NSUInteger i = 0; i < sources.count; i++) {
            [self.sourceSegmented setLabel:sources[i].sourceName forSegment:i];
        }
        self.selectedSourceIndex = MIN(self.selectedSourceIndex, (NSInteger)sources.count - 1);
        self.sourceSegmented.selectedSegment = self.selectedSourceIndex;
    } else {
        self.sourceSegmented.hidden = YES;
    }

    [self rebuildEpisodeButtons];
}

- (void)viewDidLayout
{
    [super viewDidLayout];
    CGFloat width = NSWidth(self.episodesScrollView.contentView.bounds);
    if (width > 0 && self.episodeLayoutWidth != width) {
        [self rebuildEpisodeButtons];
    }
}

- (void)rebuildEpisodeButtons
{
    for (NSView *sub in [self.episodesContainer.subviews copy]) {
        [sub removeFromSuperview];
    }

    CGFloat containerWidth = NSWidth(self.episodesScrollView.contentView.bounds);
    self.episodeLayoutWidth = containerWidth;
    if (containerWidth <= 0) return;

    if (self.selectedSourceIndex < 0 || self.selectedSourceIndex >= (NSInteger)self.vodItem.playSources.count) {
        NSTextField *emptyLbl = [NSTextField labelWithString:@"暂无可播放剧集"];
        emptyLbl.textColor = [NSColor colorWithWhite:1.0 alpha:0.45];
        self.episodesContainer.frame = NSMakeRect(0, 0, containerWidth, 48);
        emptyLbl.frame = NSMakeRect(0, 12, containerWidth, 24);
        [self.episodesContainer addSubview:emptyLbl];
        return;
    }

    MRTVBoxPlaySource *src = self.vodItem.playSources[self.selectedSourceIndex];
    CGFloat btnW = 104.0;
    CGFloat btnH = 34.0;
    CGFloat spacing = 10.0;
    NSInteger cols = MAX(1, (NSInteger)((containerWidth + spacing) / (btnW + spacing)));

    for (NSUInteger i = 0; i < src.episodes.count; i++) {
        MRTVBoxPlayEpisode *ep = src.episodes[i];
        NSInteger row = i / cols;
        NSInteger col = i % cols;
        NSRect frame = NSMakeRect(col * (btnW + spacing), row * (btnH + spacing), btnW, btnH);

        NSButton *btn = [NSButton buttonWithTitle:ep.title target:self action:@selector(onEpisodeClicked:)];
        btn.focusRingType = NSFocusRingTypeNone;
        btn.frame = frame;
        btn.tag = (NSInteger)i;
        btn.bordered = NO;
        btn.wantsLayer = YES;
        btn.layer.cornerRadius = 7.0;
        btn.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.08].CGColor;
        btn.layer.borderWidth = 0.5;
        btn.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.14].CGColor;
        btn.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
        btn.contentTintColor = [NSColor colorWithWhite:1.0 alpha:0.92];
        [self.episodesContainer addSubview:btn];
    }

    NSInteger totalRows = (src.episodes.count + cols - 1) / cols;
    CGFloat totalH = MAX(140.0, totalRows * (btnH + spacing) + 8.0);
    self.episodesContainer.frame = NSMakeRect(0, 0, containerWidth, totalH);
}

- (void)onSourceChanged:(NSSegmentedControl *)sender
{
    self.selectedSourceIndex = sender.selectedSegment;
    [self rebuildEpisodeButtons];
}

- (void)onEpisodeClicked:(NSButton *)sender
{
    if (self.selectedSourceIndex < 0 || self.selectedSourceIndex >= (NSInteger)self.vodItem.playSources.count) return;
    MRTVBoxPlaySource *src = self.vodItem.playSources[self.selectedSourceIndex];
    if (sender.tag >= 0 && sender.tag < (NSInteger)src.episodes.count) {
        if (self.onPlayEpisode) {
            self.onPlayEpisode(self.vodItem, src, sender.tag);
        }
    }
}

- (void)onPlayFirstClicked:(id)sender
{
    if (self.selectedSourceIndex < 0 || self.selectedSourceIndex >= (NSInteger)self.vodItem.playSources.count) return;
    MRTVBoxPlaySource *src = self.vodItem.playSources[self.selectedSourceIndex];
    if (src.episodes.count > 0 && self.onPlayEpisode) {
        self.onPlayEpisode(self.vodItem, src, 0);
    }
}

- (void)onCloseClicked:(id)sender
{
    if (self.onClose) {
        self.onClose();
    } else {
        [self dismissController:nil];
    }
}

@end
