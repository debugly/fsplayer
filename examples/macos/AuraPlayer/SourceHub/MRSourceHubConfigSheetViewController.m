//
//  MRSourceHubConfigSheetViewController.m
//  AuraPlayer
//
//  Created by Aura on 2026.
//  Copyright © 2026 FSPlayer Mac. All rights reserved.
//

#import "MRSourceHubConfigSheetViewController.h"
#import "MRTVBoxSourceManager.h"
#import "MRTextField.h"
#import <objc/runtime.h>

@interface MRSourceHubFlippedView : NSView
@end

@implementation MRSourceHubFlippedView
- (BOOL)isFlipped
{
    return YES;
}
@end

@interface MRSourceHubDraggableBackgroundView : NSView
@end

@implementation MRSourceHubDraggableBackgroundView
- (BOOL)mouseDownCanMoveWindow
{
    return YES;
}
@end

@interface MRSourceHubConfigSheetViewController () <NSTextFieldDelegate>
@property (nonatomic, strong) MRTextField *urlField;
@property (nonatomic, strong) NSSegmentedControl *modeControl;
@property (nonatomic, strong) NSButton *loadButton;

@property (nonatomic, strong) NSTextField *activeCountBadge;
@property (nonatomic, strong) NSButton *clearActiveButton;
@property (nonatomic, strong) NSStackView *activeListStack;

@property (nonatomic, strong) NSTextField *historyCountLabel;
@property (nonatomic, strong) NSStackView *historyListStack;

@property (nonatomic, strong) NSTextField *footerHintLabel;
@property (nonatomic, assign) NSUInteger toastToken;
@end

@implementation MRSourceHubConfigSheetViewController

- (void)loadView
{
    self.view = [[MRSourceHubDraggableBackgroundView alloc] initWithFrame:NSMakeRect(0, 0, 620, 540)];
    if (@available(macOS 10.14, *)) {
        self.view.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    }
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    [self setupUI];
    [self reloadLists];
    [self updateLoadButtonState];
}

- (void)viewWillAppear
{
    [super viewWillAppear];
    NSWindow *window = self.view.window;
    if (window) {
        window.styleMask = NSWindowStyleMaskTitled | NSWindowStyleMaskFullSizeContentView;
        window.titleVisibility = NSWindowTitleHidden;
        window.titlebarAppearsTransparent = YES;
        if (@available(macOS 11.0, *)) {
            window.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
        }
        window.backgroundColor = [NSColor colorWithRed:0.08 green:0.09 blue:0.115 alpha:1.0];
        window.movable = YES;
        window.movableByWindowBackground = YES;
        [[window standardWindowButton:NSWindowCloseButton] setHidden:YES];
        [[window standardWindowButton:NSWindowMiniaturizeButton] setHidden:YES];
        [[window standardWindowButton:NSWindowZoomButton] setHidden:YES];

        NSWindow *parentWindow = self.presentingViewController.view.window;
        if (parentWindow) {
            NSRect parentFrame = parentWindow.frame;
            NSRect winFrame = window.frame;
            CGFloat x = NSMidX(parentFrame) - NSWidth(winFrame) * 0.5;
            CGFloat y = NSMidY(parentFrame) - NSHeight(winFrame) * 0.5;
            [window setFrameOrigin:NSMakePoint(round(x), round(y))];
        }
    }
}

- (void)viewDidAppear
{
    [super viewDidAppear];
    [self.view.window makeFirstResponder:self.urlField];
}

- (void)cancelOperation:(id)sender
{
    if (self.onClose) {
        self.onClose();
    }
}

#pragma mark - UI Helpers

- (NSButton *)makeSecondaryButtonWithTitle:(NSString *)title action:(SEL)action
{
    NSButton *btn = [NSButton buttonWithTitle:title target:self action:action];
    btn.translatesAutoresizingMaskIntoConstraints = NO;
    btn.focusRingType = NSFocusRingTypeNone;
    btn.bordered = NO;
    btn.wantsLayer = YES;
    btn.layer.cornerRadius = 7.0;
    btn.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.08].CGColor;
    btn.layer.borderWidth = 1.0;
    btn.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.12].CGColor;
    btn.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    btn.contentTintColor = [NSColor colorWithWhite:1.0 alpha:0.90];
    return btn;
}

- (NSButton *)makeSmallRowButtonWithTitle:(NSString *)title
                                textColor:(NSColor *)textColor
                                  bgColor:(NSColor *)bgColor
                                   action:(SEL)action
                              represented:(NSString *)url
{
    NSButton *btn = [NSButton buttonWithTitle:title target:self action:action];
    btn.translatesAutoresizingMaskIntoConstraints = NO;
    btn.focusRingType = NSFocusRingTypeNone;
    btn.bordered = NO;
    btn.wantsLayer = YES;
    btn.layer.cornerRadius = 5.5;
    btn.layer.backgroundColor = bgColor.CGColor;
    btn.font = [NSFont systemFontOfSize:11 weight:NSFontWeightMedium];
    btn.contentTintColor = textColor;
    objc_setAssociatedObject(btn, "row_url", url, OBJC_ASSOCIATION_COPY_NONATOMIC);
    [btn.heightAnchor constraintEqualToConstant:22].active = YES;
    CGFloat minWidth = (title.length <= 1) ? 24.0 : 42.0;
    [btn.widthAnchor constraintGreaterThanOrEqualToConstant:minWidth].active = YES;
    return btn;
}

- (NSView *)makeBadgeWithText:(NSString *)text color:(NSColor *)color
{
    NSView *pill = [[NSView alloc] init];
    pill.translatesAutoresizingMaskIntoConstraints = NO;
    pill.wantsLayer = YES;
    pill.layer.cornerRadius = 4.5;
    pill.layer.backgroundColor = [color colorWithAlphaComponent:0.14].CGColor;
    pill.layer.borderWidth = 0.75;
    pill.layer.borderColor = [color colorWithAlphaComponent:0.32].CGColor;

    NSTextField *lbl = [NSTextField labelWithString:text];
    lbl.translatesAutoresizingMaskIntoConstraints = NO;
    lbl.font = [NSFont systemFontOfSize:10 weight:NSFontWeightSemibold];
    lbl.textColor = color;
    lbl.alignment = NSTextAlignmentCenter;
    [pill addSubview:lbl];

    [NSLayoutConstraint activateConstraints:@[
        [lbl.leadingAnchor constraintEqualToAnchor:pill.leadingAnchor constant:6],
        [lbl.trailingAnchor constraintEqualToAnchor:pill.trailingAnchor constant:-6],
        [lbl.topAnchor constraintEqualToAnchor:pill.topAnchor constant:2],
        [lbl.bottomAnchor constraintEqualToAnchor:pill.bottomAnchor constant:-2],
    ]];
    return pill;
}

- (NSScrollView *)makeListScrollViewWithStack:(NSStackView * _Nonnull * _Nonnull)outStack
{
    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.drawsBackground = NO;
    scroll.hasVerticalScroller = YES;
    scroll.hasHorizontalScroller = NO;
    scroll.autohidesScrollers = YES;
    scroll.wantsLayer = YES;
    scroll.layer.cornerRadius = 10.0;
    scroll.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.035].CGColor;
    scroll.layer.borderWidth = 1.0;
    scroll.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.08].CGColor;

    MRSourceHubFlippedView *docView = [[MRSourceHubFlippedView alloc] init];
    docView.translatesAutoresizingMaskIntoConstraints = NO;

    NSStackView *stack = [[NSStackView alloc] init];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 0;
    [docView addSubview:stack];

    scroll.documentView = docView;

    [NSLayoutConstraint activateConstraints:@[
        [docView.leadingAnchor constraintEqualToAnchor:scroll.contentView.leadingAnchor],
        [docView.trailingAnchor constraintEqualToAnchor:scroll.contentView.trailingAnchor],
        [docView.topAnchor constraintEqualToAnchor:scroll.contentView.topAnchor],
        [docView.widthAnchor constraintEqualToAnchor:scroll.contentView.widthAnchor],

        [stack.topAnchor constraintEqualToAnchor:docView.topAnchor constant:4],
        [stack.leadingAnchor constraintEqualToAnchor:docView.leadingAnchor constant:6],
        [stack.trailingAnchor constraintEqualToAnchor:docView.trailingAnchor constant:-6],
        [stack.bottomAnchor constraintEqualToAnchor:docView.bottomAnchor constant:-4],
    ]];

    *outStack = stack;
    return scroll;
}

#pragma mark - Setup UI

- (void)setupUI
{
    self.view.wantsLayer = YES;
    self.view.layer.backgroundColor = [NSColor colorWithRed:0.08 green:0.09 blue:0.115 alpha:1.0].CGColor;

    // 1. Header (No big app icon — clean focused config header)
    NSTextField *titleLabel = [NSTextField labelWithString:@"配置影视库 JSON 源"];
    titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    titleLabel.font = [NSFont systemFontOfSize:18 weight:NSFontWeightBold];
    titleLabel.textColor = [NSColor whiteColor];
    [self.view addSubview:titleLabel];

    NSTextField *subtitleLabel = [NSTextField labelWithString:@"支持 TVBox 多仓 (urls)、单仓 (sites)、直播 (lives) 及苹果 CMS JSON 接口"];
    subtitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    subtitleLabel.font = [NSFont systemFontOfSize:12 weight:NSFontWeightRegular];
    subtitleLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.55];
    [self.view addSubview:subtitleLabel];

    NSButton *closeBtn = [self makeSecondaryButtonWithTitle:@"✕" action:@selector(onCloseClicked:)];
    closeBtn.toolTip = @"关闭 (Esc)";
    closeBtn.font = [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold];
    closeBtn.layer.cornerRadius = 13.0;
    [self.view addSubview:closeBtn];

    // 2. Add / Import Card
    NSView *importCard = [[NSView alloc] init];
    importCard.translatesAutoresizingMaskIntoConstraints = NO;
    importCard.wantsLayer = YES;
    importCard.layer.cornerRadius = 12.0;
    importCard.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.045].CGColor;
    importCard.layer.borderWidth = 1.0;
    importCard.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.09].CGColor;
    [self.view addSubview:importCard];

    NSTextField *inputTitle = [NSTextField labelWithString:@"添加远程订阅或本地 JSON"];
    inputTitle.translatesAutoresizingMaskIntoConstraints = NO;
    inputTitle.font = [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold];
    inputTitle.textColor = [NSColor colorWithWhite:1.0 alpha:0.82];
    [importCard addSubview:inputTitle];

    // Styled input wrapper
    NSView *inputBox = [[NSView alloc] init];
    inputBox.translatesAutoresizingMaskIntoConstraints = NO;
    inputBox.wantsLayer = YES;
    inputBox.layer.cornerRadius = 8.0;
    inputBox.layer.backgroundColor = [NSColor colorWithWhite:0.0 alpha:0.32].CGColor;
    inputBox.layer.borderWidth = 1.0;
    inputBox.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.15].CGColor;
    [importCard addSubview:inputBox];

    self.urlField = [[MRTextField alloc] init];
    self.urlField.translatesAutoresizingMaskIntoConstraints = NO;
    self.urlField.bordered = NO;
    self.urlField.drawsBackground = NO;
    self.urlField.focusRingType = NSFocusRingTypeNone;
    self.urlField.font = [NSFont systemFontOfSize:12.5];
    self.urlField.textColor = [NSColor whiteColor];
    self.urlField.usesSingleLineMode = YES;
    self.urlField.cell.scrollable = YES;
    self.urlField.cell.wraps = NO;
    self.urlField.placeholderString = @"输入或粘贴 https://example.com/tvbox.json";
    self.urlField.delegate = self;
    self.urlField.target = self;
    self.urlField.action = @selector(onLoadClicked:);
    [inputBox addSubview:self.urlField];

    NSButton *pasteBtn = [self makeSecondaryButtonWithTitle:@"粘贴" action:@selector(onPasteClicked:)];
    pasteBtn.toolTip = @"从剪贴板粘贴地址";
    [importCard addSubview:pasteBtn];

    NSButton *localFileBtn = [self makeSecondaryButtonWithTitle:@"本地 JSON…" action:@selector(onPickLocalFileClicked:)];
    localFileBtn.toolTip = @"从本地磁盘导入 .json 文件";
    [importCard addSubview:localFileBtn];

    // Mode & Primary Action Row
    NSTextField *modeLabel = [NSTextField labelWithString:@"导入方式"];
    modeLabel.translatesAutoresizingMaskIntoConstraints = NO;
    modeLabel.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    modeLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.65];
    [importCard addSubview:modeLabel];

    self.modeControl = [NSSegmentedControl segmentedControlWithLabels:@[@"追加（汇集多源）", @"覆盖（替换现有）"]
                                                         trackingMode:NSSegmentSwitchTrackingSelectOne
                                                               target:nil
                                                               action:NULL];
    self.modeControl.translatesAutoresizingMaskIntoConstraints = NO;
    self.modeControl.selectedSegment = 0; // 默认追加
    self.modeControl.focusRingType = NSFocusRingTypeNone;
    self.modeControl.controlSize = NSControlSizeRegular;
    [importCard addSubview:self.modeControl];

    self.loadButton = [NSButton buttonWithTitle:@"加载并应用" target:self action:@selector(onLoadClicked:)];
    self.loadButton.translatesAutoresizingMaskIntoConstraints = NO;
    self.loadButton.focusRingType = NSFocusRingTypeNone;
    self.loadButton.bordered = NO;
    self.loadButton.wantsLayer = YES;
    self.loadButton.layer.cornerRadius = 8.0;
    self.loadButton.layer.backgroundColor = [NSColor controlAccentColor].CGColor;
    self.loadButton.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightSemibold];
    self.loadButton.contentTintColor = [NSColor whiteColor];
    [importCard addSubview:self.loadButton];

    // 3. Active Aggregated Sources Section
    NSTextField *activeHeader = [NSTextField labelWithString:@"当前已启用源"];
    activeHeader.translatesAutoresizingMaskIntoConstraints = NO;
    activeHeader.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    activeHeader.textColor = [NSColor whiteColor];
    [self.view addSubview:activeHeader];

    self.activeCountBadge = [NSTextField labelWithString:@"0 个"];
    self.activeCountBadge.translatesAutoresizingMaskIntoConstraints = NO;
    self.activeCountBadge.font = [NSFont systemFontOfSize:11 weight:NSFontWeightMedium];
    self.activeCountBadge.textColor = [NSColor colorWithRed:0.45 green:0.82 blue:1.0 alpha:1.0];
    [self.view addSubview:self.activeCountBadge];

    self.clearActiveButton = [NSButton buttonWithTitle:@"全部清空" target:self action:@selector(onClearActiveClicked:)];
    self.clearActiveButton.translatesAutoresizingMaskIntoConstraints = NO;
    self.clearActiveButton.focusRingType = NSFocusRingTypeNone;
    self.clearActiveButton.bordered = NO;
    self.clearActiveButton.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
    self.clearActiveButton.contentTintColor = [NSColor colorWithRed:1.0 green:0.48 blue:0.48 alpha:0.90];
    [self.view addSubview:self.clearActiveButton];

    NSStackView *activeStack = nil;
    NSScrollView *activeScroll = [self makeListScrollViewWithStack:&activeStack];
    self.activeListStack = activeStack;
    [self.view addSubview:activeScroll];

    // 4. Saved History Section
    NSTextField *historyHeader = [NSTextField labelWithString:@"历史订阅源"];
    historyHeader.translatesAutoresizingMaskIntoConstraints = NO;
    historyHeader.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    historyHeader.textColor = [NSColor whiteColor];
    [self.view addSubview:historyHeader];

    self.historyCountLabel = [NSTextField labelWithString:@"0 条"];
    self.historyCountLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.historyCountLabel.font = [NSFont systemFontOfSize:11 weight:NSFontWeightRegular];
    self.historyCountLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.48];
    [self.view addSubview:self.historyCountLabel];

    NSStackView *historyStack = nil;
    NSScrollView *historyScroll = [self makeListScrollViewWithStack:&historyStack];
    self.historyListStack = historyStack;
    [self.view addSubview:historyScroll];

    // 5. Footer Bar
    NSView *footerDivider = [[NSView alloc] init];
    footerDivider.translatesAutoresizingMaskIntoConstraints = NO;
    footerDivider.wantsLayer = YES;
    footerDivider.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.08].CGColor;
    [self.view addSubview:footerDivider];

    self.footerHintLabel = [NSTextField labelWithString:@"快捷键：⌘V 粘贴 · 回车加载 · Esc 关闭"];
    self.footerHintLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.footerHintLabel.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular];
    self.footerHintLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.48];
    self.footerHintLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.view addSubview:self.footerHintLabel];

    NSButton *doneBtn = [self makeSecondaryButtonWithTitle:@"完成" action:@selector(onCloseClicked:)];
    [self.view addSubview:doneBtn];

    // Layout Constraints
    [NSLayoutConstraint activateConstraints:@[
        // Header
        [titleLabel.topAnchor constraintEqualToAnchor:self.view.topAnchor constant:20],
        [titleLabel.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:22],

        [subtitleLabel.topAnchor constraintEqualToAnchor:titleLabel.bottomAnchor constant:4],
        [subtitleLabel.leadingAnchor constraintEqualToAnchor:titleLabel.leadingAnchor],
        [subtitleLabel.trailingAnchor constraintLessThanOrEqualToAnchor:closeBtn.leadingAnchor constant:-12],

        [closeBtn.topAnchor constraintEqualToAnchor:self.view.topAnchor constant:20],
        [closeBtn.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-22],
        [closeBtn.widthAnchor constraintEqualToConstant:26],
        [closeBtn.heightAnchor constraintEqualToConstant:26],

        // Import Card
        [importCard.topAnchor constraintEqualToAnchor:subtitleLabel.bottomAnchor constant:16],
        [importCard.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:22],
        [importCard.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-22],

        [inputTitle.topAnchor constraintEqualToAnchor:importCard.topAnchor constant:12],
        [inputTitle.leadingAnchor constraintEqualToAnchor:importCard.leadingAnchor constant:14],

        [inputBox.topAnchor constraintEqualToAnchor:inputTitle.bottomAnchor constant:8],
        [inputBox.leadingAnchor constraintEqualToAnchor:importCard.leadingAnchor constant:14],
        [inputBox.trailingAnchor constraintEqualToAnchor:pasteBtn.leadingAnchor constant:-8],
        [inputBox.heightAnchor constraintEqualToConstant:34],

        [self.urlField.leadingAnchor constraintEqualToAnchor:inputBox.leadingAnchor constant:10],
        [self.urlField.trailingAnchor constraintEqualToAnchor:inputBox.trailingAnchor constant:-10],
        [self.urlField.centerYAnchor constraintEqualToAnchor:inputBox.centerYAnchor],

        [pasteBtn.centerYAnchor constraintEqualToAnchor:inputBox.centerYAnchor],
        [pasteBtn.trailingAnchor constraintEqualToAnchor:localFileBtn.leadingAnchor constant:-8],
        [pasteBtn.widthAnchor constraintEqualToConstant:52],
        [pasteBtn.heightAnchor constraintEqualToConstant:34],

        [localFileBtn.centerYAnchor constraintEqualToAnchor:inputBox.centerYAnchor],
        [localFileBtn.trailingAnchor constraintEqualToAnchor:importCard.trailingAnchor constant:-14],
        [localFileBtn.widthAnchor constraintEqualToConstant:92],
        [localFileBtn.heightAnchor constraintEqualToConstant:34],

        [modeLabel.topAnchor constraintEqualToAnchor:inputBox.bottomAnchor constant:14],
        [modeLabel.leadingAnchor constraintEqualToAnchor:importCard.leadingAnchor constant:14],
        [modeLabel.bottomAnchor constraintEqualToAnchor:importCard.bottomAnchor constant:-14],

        [self.modeControl.centerYAnchor constraintEqualToAnchor:modeLabel.centerYAnchor],
        [self.modeControl.leadingAnchor constraintEqualToAnchor:modeLabel.trailingAnchor constant:10],

        [self.loadButton.centerYAnchor constraintEqualToAnchor:modeLabel.centerYAnchor],
        [self.loadButton.trailingAnchor constraintEqualToAnchor:importCard.trailingAnchor constant:-14],
        [self.loadButton.widthAnchor constraintEqualToConstant:104],
        [self.loadButton.heightAnchor constraintEqualToConstant:30],

        // Active Sources Section
        [activeHeader.topAnchor constraintEqualToAnchor:importCard.bottomAnchor constant:16],
        [activeHeader.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:22],

        [self.activeCountBadge.centerYAnchor constraintEqualToAnchor:activeHeader.centerYAnchor],
        [self.activeCountBadge.leadingAnchor constraintEqualToAnchor:activeHeader.trailingAnchor constant:8],

        [self.clearActiveButton.centerYAnchor constraintEqualToAnchor:activeHeader.centerYAnchor],
        [self.clearActiveButton.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-22],

        [activeScroll.topAnchor constraintEqualToAnchor:activeHeader.bottomAnchor constant:8],
        [activeScroll.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:22],
        [activeScroll.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-22],
        [activeScroll.heightAnchor constraintEqualToConstant:118],

        // History Section
        [historyHeader.topAnchor constraintEqualToAnchor:activeScroll.bottomAnchor constant:14],
        [historyHeader.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:22],

        [self.historyCountLabel.centerYAnchor constraintEqualToAnchor:historyHeader.centerYAnchor],
        [self.historyCountLabel.leadingAnchor constraintEqualToAnchor:historyHeader.trailingAnchor constant:8],

        [historyScroll.topAnchor constraintEqualToAnchor:historyHeader.bottomAnchor constant:8],
        [historyScroll.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:22],
        [historyScroll.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-22],
        [historyScroll.bottomAnchor constraintEqualToAnchor:footerDivider.topAnchor constant:-14],

        // Footer
        [footerDivider.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [footerDivider.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [footerDivider.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor constant:-46],
        [footerDivider.heightAnchor constraintEqualToConstant:1],

        [self.footerHintLabel.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:22],
        [self.footerHintLabel.trailingAnchor constraintLessThanOrEqualToAnchor:doneBtn.leadingAnchor constant:-12],
        [self.footerHintLabel.centerYAnchor constraintEqualToAnchor:doneBtn.centerYAnchor],

        [doneBtn.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-22],
        [doneBtn.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor constant:-10],
        [doneBtn.widthAnchor constraintEqualToConstant:68],
        [doneBtn.heightAnchor constraintEqualToConstant:26],
    ]];
}

#pragma mark - List Rendering

- (NSString *)displayNameForURL:(NSString *)url savedMap:(NSDictionary<NSString *, NSString *> *)savedMap
{
    NSString *savedName = savedMap[url];
    if (savedName.length > 0) {
        return savedName;
    }
    BOOL isLocal = ([url hasPrefix:@"/"] || [url hasPrefix:@"file://"]);
    if (isLocal) {
        return [url lastPathComponent] ?: url;
    }
    NSURL *parsed = [NSURL URLWithString:url];
    if (parsed.host.length > 0) {
        return parsed.host;
    }
    return [url lastPathComponent] ?: @"自定义源";
}

- (void)clearStack:(NSStackView *)stack
{
    for (NSView *sub in [stack.arrangedSubviews copy]) {
        [stack removeArrangedSubview:sub];
        [sub removeFromSuperview];
    }
}

- (NSView *)makeEmptyRowWithText:(NSString *)text
{
    NSView *row = [[NSView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;

    NSTextField *lbl = [NSTextField labelWithString:text];
    lbl.translatesAutoresizingMaskIntoConstraints = NO;
    lbl.font = [NSFont systemFontOfSize:12];
    lbl.textColor = [NSColor colorWithWhite:1.0 alpha:0.38];
    lbl.alignment = NSTextAlignmentCenter;
    [row addSubview:lbl];

    [NSLayoutConstraint activateConstraints:@[
        [row.heightAnchor constraintEqualToConstant:76],
        [lbl.centerXAnchor constraintEqualToAnchor:row.centerXAnchor],
        [lbl.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
    ]];
    return row;
}

- (NSView *)makeSourceRowWithName:(NSString *)name
                              url:(NSString *)url
                        badgeText:(NSString *)badgeText
                       badgeColor:(NSColor *)badgeColor
                          buttons:(NSArray<NSButton *> *)buttons
                    showSeparator:(BOOL)showSeparator
{
    NSView *row = [[NSView alloc] init];
    row.translatesAutoresizingMaskIntoConstraints = NO;
    row.toolTip = url;

    NSView *badge = [self makeBadgeWithText:badgeText color:badgeColor];
    [row addSubview:badge];

    NSTextField *nameLbl = [NSTextField labelWithString:name];
    nameLbl.translatesAutoresizingMaskIntoConstraints = NO;
    nameLbl.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    nameLbl.textColor = [NSColor colorWithWhite:1.0 alpha:0.92];
    nameLbl.lineBreakMode = NSLineBreakByTruncatingTail;
    [nameLbl setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [row addSubview:nameLbl];

    NSTextField *urlLbl = [NSTextField labelWithString:url];
    urlLbl.translatesAutoresizingMaskIntoConstraints = NO;
    urlLbl.font = [NSFont systemFontOfSize:10.5 weight:NSFontWeightRegular];
    urlLbl.textColor = [NSColor colorWithWhite:1.0 alpha:0.46];
    urlLbl.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [urlLbl setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [row addSubview:urlLbl];

    NSStackView *btnStack = [NSStackView stackViewWithViews:buttons];
    btnStack.translatesAutoresizingMaskIntoConstraints = NO;
    btnStack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    btnStack.spacing = 6;
    [btnStack setContentHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    [row addSubview:btnStack];

    NSMutableArray<NSLayoutConstraint *> *constraints = [NSMutableArray arrayWithArray:@[
        [row.heightAnchor constraintEqualToConstant:44],

        [badge.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:8],
        [badge.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],

        [nameLbl.topAnchor constraintEqualToAnchor:row.topAnchor constant:6],
        [nameLbl.leadingAnchor constraintEqualToAnchor:badge.trailingAnchor constant:8],
        [nameLbl.trailingAnchor constraintLessThanOrEqualToAnchor:btnStack.leadingAnchor constant:-10],

        [urlLbl.topAnchor constraintEqualToAnchor:nameLbl.bottomAnchor constant:1],
        [urlLbl.leadingAnchor constraintEqualToAnchor:nameLbl.leadingAnchor],
        [urlLbl.trailingAnchor constraintLessThanOrEqualToAnchor:btnStack.leadingAnchor constant:-10],

        [btnStack.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:-8],
        [btnStack.centerYAnchor constraintEqualToAnchor:row.centerYAnchor],
    ]];

    if (showSeparator) {
        NSView *sep = [[NSView alloc] init];
        sep.translatesAutoresizingMaskIntoConstraints = NO;
        sep.wantsLayer = YES;
        sep.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.06].CGColor;
        [row addSubview:sep];
        [constraints addObjectsFromArray:@[
            [sep.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:8],
            [sep.trailingAnchor constraintEqualToAnchor:row.trailingAnchor constant:-8],
            [sep.bottomAnchor constraintEqualToAnchor:row.bottomAnchor],
            [sep.heightAnchor constraintEqualToConstant:1],
        ]];
    }

    [NSLayoutConstraint activateConstraints:constraints];
    return row;
}

- (void)reloadLists
{
    MRTVBoxSourceManager *mgr = [MRTVBoxSourceManager sharedManager];
    NSArray<NSString *> *activeURLs = mgr.activeSubscriptionURLs;
    NSArray<NSDictionary<NSString *, NSString *> *> *saved = mgr.savedSubscriptions;

    NSMutableDictionary<NSString *, NSString *> *savedNameMap = [NSMutableDictionary dictionary];
    for (NSDictionary *entry in saved) {
        NSString *u = entry[@"url"];
        NSString *n = entry[@"name"];
        if (u.length > 0 && n.length > 0) {
            savedNameMap[u] = n;
        }
    }

    // 1. Active list
    [self clearStack:self.activeListStack];
    self.activeCountBadge.stringValue = [NSString stringWithFormat:@"%lu 个源", (unsigned long)activeURLs.count];
    self.clearActiveButton.hidden = (activeURLs.count == 0);

    if (activeURLs.count == 0) {
        NSView *empty = [self makeEmptyRowWithText:@"暂未启用任何影视源，请在上方输入链接或导入本地 JSON"];
        [self.activeListStack addArrangedSubview:empty];
        [empty.widthAnchor constraintEqualToAnchor:self.activeListStack.widthAnchor].active = YES;
    } else {
        for (NSUInteger i = 0; i < activeURLs.count; i++) {
            NSString *url = activeURLs[i];
            BOOL isLocal = ([url hasPrefix:@"/"] || [url hasPrefix:@"file://"]);
            NSString *name = [self displayNameForURL:url savedMap:savedNameMap];
            NSColor *badgeColor = isLocal
                ? [NSColor colorWithRed:1.0 green:0.78 blue:0.35 alpha:1.0]
                : [NSColor colorWithRed:0.45 green:0.80 blue:1.0 alpha:1.0];

            NSButton *copyBtn = [self makeSmallRowButtonWithTitle:@"复制"
                                                        textColor:[NSColor colorWithWhite:1.0 alpha:0.85]
                                                          bgColor:[NSColor colorWithWhite:1.0 alpha:0.08]
                                                           action:@selector(onCopyRowURL:)
                                                      represented:url];
            NSButton *removeBtn = [self makeSmallRowButtonWithTitle:@"移除"
                                                          textColor:[NSColor colorWithRed:1.0 green:0.48 blue:0.48 alpha:1.0]
                                                            bgColor:[NSColor colorWithRed:1.0 green:0.35 blue:0.35 alpha:0.12]
                                                             action:@selector(onRemoveActiveRow:)
                                                        represented:url];

            NSView *row = [self makeSourceRowWithName:name
                                                  url:url
                                            badgeText:(isLocal ? @"本地" : @"远程")
                                           badgeColor:badgeColor
                                              buttons:@[copyBtn, removeBtn]
                                        showSeparator:(i + 1 < activeURLs.count)];
            [self.activeListStack addArrangedSubview:row];
            [row.widthAnchor constraintEqualToAnchor:self.activeListStack.widthAnchor].active = YES;
        }
    }

    // 2. History list
    [self clearStack:self.historyListStack];
    self.historyCountLabel.stringValue = [NSString stringWithFormat:@"%lu 条", (unsigned long)saved.count];

    NSSet<NSString *> *activeSet = [NSSet setWithArray:activeURLs];
    if (saved.count == 0) {
        NSView *empty = [self makeEmptyRowWithText:@"暂无历史订阅记录"];
        [self.historyListStack addArrangedSubview:empty];
        [empty.widthAnchor constraintEqualToAnchor:self.historyListStack.widthAnchor].active = YES;
    } else {
        for (NSUInteger i = 0; i < saved.count; i++) {
            NSDictionary<NSString *, NSString *> *entry = saved[i];
            NSString *url = entry[@"url"] ?: @"";
            NSString *rawName = entry[@"name"];
            NSString *name = rawName.length > 0 ? rawName : [self displayNameForURL:url savedMap:savedNameMap];
            BOOL isActive = [activeSet containsObject:url];
            BOOL isLocal = ([url hasPrefix:@"/"] || [url hasPrefix:@"file://"]);

            NSString *badgeText = isActive ? @"已启用" : (isLocal ? @"本地" : @"远程");
            NSColor *badgeColor = isActive
                ? [NSColor colorWithRed:0.35 green:0.88 blue:0.58 alpha:1.0]
                : (isLocal ? [NSColor colorWithRed:1.0 green:0.78 blue:0.35 alpha:1.0]
                           : [NSColor colorWithRed:0.45 green:0.80 blue:1.0 alpha:1.0]);

            NSButton *fillBtn = [self makeSmallRowButtonWithTitle:@"填入"
                                                        textColor:[NSColor colorWithWhite:1.0 alpha:0.85]
                                                          bgColor:[NSColor colorWithWhite:1.0 alpha:0.08]
                                                           action:@selector(onFillHistoryRow:)
                                                      represented:url];
            NSButton *useBtn = [self makeSmallRowButtonWithTitle:(isActive ? @"重载" : @"加载")
                                                       textColor:[NSColor whiteColor]
                                                         bgColor:[[NSColor controlAccentColor] colorWithAlphaComponent:0.85]
                                                          action:@selector(onLoadHistoryRow:)
                                                     represented:url];
            NSButton *delBtn = [self makeSmallRowButtonWithTitle:@"✕"
                                                       textColor:[NSColor colorWithWhite:1.0 alpha:0.55]
                                                         bgColor:[NSColor colorWithWhite:1.0 alpha:0.06]
                                                          action:@selector(onDeleteHistoryRow:)
                                                     represented:url];
            delBtn.toolTip = @"从历史记录删除";

            NSView *row = [self makeSourceRowWithName:name
                                                  url:url
                                            badgeText:badgeText
                                           badgeColor:badgeColor
                                              buttons:@[fillBtn, useBtn, delBtn]
                                        showSeparator:(i + 1 < saved.count)];
            [self.historyListStack addArrangedSubview:row];
            [row.widthAnchor constraintEqualToAnchor:self.historyListStack.widthAnchor].active = YES;
        }
    }
}

#pragma mark - Helpers & Toast

- (BOOL)shouldAppend
{
    return (self.modeControl.selectedSegment == 0);
}

- (void)updateLoadButtonState
{
    NSString *trimmed = [self.urlField.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    BOOL enabled = (trimmed.length > 0);
    self.loadButton.enabled = enabled;
    self.loadButton.alphaValue = enabled ? 1.0 : 0.45;
}

- (void)showFooterToast:(NSString *)message
{
    NSUInteger token = ++self.toastToken;
    self.footerHintLabel.stringValue = message;
    self.footerHintLabel.textColor = [NSColor colorWithRed:0.45 green:0.85 blue:1.0 alpha:1.0];
    __weak typeof(self) weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2.2 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        if (!weakSelf || weakSelf.toastToken != token) return;
        weakSelf.footerHintLabel.stringValue = @"快捷键：⌘V 粘贴 · 回车加载 · Esc 关闭";
        weakSelf.footerHintLabel.textColor = [NSColor colorWithWhite:1.0 alpha:0.48];
    });
}

#pragma mark - NSTextFieldDelegate

- (void)controlTextDidChange:(NSNotification *)obj
{
    [self updateLoadButtonState];
}

#pragma mark - Actions

- (void)onCloseClicked:(id)sender
{
    if (self.onClose) {
        self.onClose();
    }
}

- (void)onPasteClicked:(id)sender
{
    NSString *clip = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
    NSString *trimmed = [clip stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (trimmed.length > 0) {
        self.urlField.stringValue = trimmed;
        [self updateLoadButtonState];
        [self.view.window makeFirstResponder:self.urlField];
        [self showFooterToast:@"已从剪贴板粘贴地址"];
    } else {
        [self showFooterToast:@"剪贴板为空"];
    }
}

- (void)onLoadClicked:(id)sender
{
    NSString *chosenURL = [self.urlField.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (chosenURL.length == 0) {
        [self showFooterToast:@"请先输入或粘贴 JSON 源地址"];
        return;
    }
    if (self.onLoadSource) {
        self.onLoadSource(chosenURL, [self shouldAppend]);
    }
}

- (void)onPickLocalFileClicked:(id)sender
{
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    panel.message = @"选择本地 TVBox / 影视库 JSON 配置文件";
    if ([panel runModal] == NSModalResponseOK && panel.URL) {
        [[MRTVBoxSourceManager sharedManager] registerSecurityScopedBookmarkForFileURL:panel.URL];
        if (self.onLoadSource) {
            self.onLoadSource(panel.URL.path, [self shouldAppend]);
        }
    }
}

- (void)onCopyRowURL:(NSButton *)sender
{
    NSString *url = objc_getAssociatedObject(sender, "row_url");
    if (url.length == 0) return;
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:url forType:NSPasteboardTypeString];
    [self showFooterToast:@"已复制源地址到剪贴板"];
}

- (void)onRemoveActiveRow:(NSButton *)sender
{
    NSString *url = objc_getAssociatedObject(sender, "row_url");
    if (url.length == 0) return;
    [[MRTVBoxSourceManager sharedManager] removeActiveSubscriptionURL:url];
    [self reloadLists];
    [self showFooterToast:@"已移除该启用源"];
    if (self.onActiveSourcesChanged) {
        self.onActiveSourcesChanged();
    }
}

- (void)onClearActiveClicked:(id)sender
{
    [[MRTVBoxSourceManager sharedManager] clearActiveSubscriptions];
    [self reloadLists];
    [self showFooterToast:@"已清空所有启用源"];
    if (self.onActiveSourcesChanged) {
        self.onActiveSourcesChanged();
    }
}

- (void)onFillHistoryRow:(NSButton *)sender
{
    NSString *url = objc_getAssociatedObject(sender, "row_url");
    if (url.length == 0) return;
    self.urlField.stringValue = url;
    [self updateLoadButtonState];
    [self.view.window makeFirstResponder:self.urlField];
    [self showFooterToast:@"已填入地址栏，可按回车加载"];
}

- (void)onLoadHistoryRow:(NSButton *)sender
{
    NSString *url = objc_getAssociatedObject(sender, "row_url");
    if (url.length == 0) return;
    if (self.onLoadSource) {
        self.onLoadSource(url, [self shouldAppend]);
    }
}

- (void)onDeleteHistoryRow:(NSButton *)sender
{
    NSString *url = objc_getAssociatedObject(sender, "row_url");
    if (url.length == 0) return;
    [[MRTVBoxSourceManager sharedManager] removeSubscriptionWithURL:url];
    [self reloadLists];
    [self showFooterToast:@"已从历史记录中删除"];
}

@end
