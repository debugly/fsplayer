//
//  AppDelegate.m
//  AuraPlayer
//
//  Created by debugly on 2019/6/25.
//  Copyright © 2019 FSPlayer Mac. All rights reserved.
//

#import "AppDelegate.h"
#import "WindowController.h"
#import "MRRootViewController.h"
#import <FSPlayer/FSPlayer.h>
#import "MRGlobalNotification.h"
#import "MRUtil+SystemPanel.h"
#import "MRActionKit.h"
#import "MRTextInfoViewController.h"
#import <IOKit/pwr_mgt/IOPMLib.h>
#import "MRCocoaBindingUserDefault.h"
#import "MRInputURLViewController.h"
#import "MRTVBoxSourceManager.h"

@interface AppDelegate ()

@property (strong) NSWindowController *windowCtrl;
@property (strong) NSArray *waitHandleArr;

@end

@implementation AppDelegate

- (void)prepareActionProcessor
{
    char *color = "ACBD1C2F";

    char a[3] = { 0 };
    char b[3] = { 0 };
    char g[3] = { 0 };
    char r[3] = { 0 };
    
    memcpy(a, color + 0, 2);
    memcpy(b, color + 2, 2);
    memcpy(g, color + 4, 2);
    memcpy(r, color + 6, 2);
    
    int _r = (int)strtol(r, NULL, 16);
    int _g = (int)strtol(g, NULL, 16);
    int _b = (int)strtol(b, NULL, 16);
    int _a = (int)strtol(a, NULL, 16);
    
    uint32_t value = _r + (_g << 8) + (_b << 16) + (_a << 24);
    //uint32_t value2 = (uint32_t)strtol(color, NULL, 16);
    
    char aColor[9] = {0};
    snprintf(aColor, sizeof(aColor), "%08X", value);
    
    printf("%s\n",aColor);
    
    MRActionProcessor *processor = [[MRActionProcessor alloc] initWithScheme:@"ijkplayer"];
    
    __weakSelf__
    [processor registerHandler:^(MRActionItem *item) {
        __strongSelf__
        NSDictionary *params = [item queryMap];
        NSString *link = params[@"links"];
        if (link) {
            link = [link stringByRemovingPercentEncoding];
        }
        NSArray *links = [link componentsSeparatedByString:@"|"];
        NSMutableDictionary *dic = [NSMutableDictionary new];
        [dic setObject:links forKey:@"links"];
        POST_NOTIFICATION(kPlayNetMovieNotificationName_G, self, dic);
        [NSApp activateIgnoringOtherApps:YES];
    } forPath:@"/play"];
    
    [MRCocoaBindingUserDefault initUserDefaults];
    [MRActionManager registerProcessor:processor];
}

- (void)applicationWillFinishLaunching:(NSNotification *)notification
{
    [[NSUserDefaults standardUserDefaults] registerDefaults:@{
        @"NSTreatUnknownArgumentsAsOpen": @"NO"
    }];

    int a = 0x11223344;
    char *c = (char *)&a;
    printf("%02X,%02X,%02X,%02X\n",c[0],c[1],c[2],c[3]);
    int *b = (int *)c;
    printf("%d:%d\n",a,*b);
    if (*c == 0x44) {
        printf("little endian\n");
    } else {
        printf("big endian\n");
    }
    
    [self prepareActionProcessor];
}

- (void)applicationDidFinishLaunching:(NSNotification *)aNotification
{
#if DEBUG
    [[NSUserDefaults standardUserDefaults] setBool:YES forKey:@"NSConstraintBasedLayoutVisualizeMutuallyExclusiveConstraints"];
#endif
    
    // Insert code here to initialize your application
    NSWindowStyleMask mask = NSWindowStyleMaskBorderless | NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView;
    
    NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1120, 600) styleMask:mask backing:NSBackingStoreBuffered defer:YES];
    window.releasedWhenClosed = NO;
    
    MRRootViewController *rootVC = [[MRRootViewController alloc] init];
    window.contentViewController = rootVC;
    if (window.contentViewController.title) {
        window.title = window.contentViewController.title;
    }
    window.movableByWindowBackground = YES;
    
    self.windowCtrl = [[WindowController alloc] init];
    self.windowCtrl.window = window;
    [window center];
    
    BOOL hasConfiguredSourceHub = ([MRTVBoxSourceManager sharedManager].activeSubscriptionURL.length > 0);
    if ([self.waitHandleArr count] > 0) {
        [self.windowCtrl showWindow:nil];
        [self application:NSApp openURLs:self.waitHandleArr];
        self.waitHandleArr = nil;
    } else {
        if (hasConfiguredSourceHub) {
            [window orderOut:nil];
            [rootVC openSourceHubWindow:nil];
        } else {
            [self.windowCtrl showWindow:nil];
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            NSArray *args = [[NSProcessInfo processInfo] arguments];
            NSLog(@"AppDelegate process args: %@", args);
            NSMutableArray *urls = [NSMutableArray array];
            if (args.count > 1) {
                for (NSUInteger i = 1; i < args.count; i++) {
                    NSString *arg = args[i];
                    if ([arg hasPrefix:@"-"]) {
                        // Skip the value of Apple/Xcode launch flags such as "-NSDocumentRevisionsDebugMode YES"
                        if (i + 1 < args.count && ![args[i + 1] hasPrefix:@"-"]) {
                            i++;
                        }
                        continue;
                    }
                    NSURL *url = [NSURL URLWithString:arg];
                    if (url && url.scheme.length > 1) {
                        [urls addObject:url];
                    } else if ([[NSFileManager defaultManager] fileExistsAtPath:arg]) {
                        [urls addObject:[NSURL fileURLWithPath:arg]];
                    }
                }
            }
            if (urls.count > 0) {
                NSLog(@"AppDelegate playOpenedURL: %@", urls);
                [self.windowCtrl showWindow:nil];
                [self playOpenedURL:urls];
            } else if (hasConfiguredSourceHub) {
                [window orderOut:nil];
                [rootVC openSourceHubWindow:nil];
            }
        });
    }
}

- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)flag
{
    if (!self.windowCtrl.window.isVisible && [MRTVBoxSourceManager sharedManager].activeSubscriptionURL.length > 0) {
        NSViewController *vc = self.windowCtrl.window.contentViewController;
        if ([vc isKindOfClass:[MRRootViewController class]]) {
            [(MRRootViewController *)vc openSourceHubWindow:sender];
            return YES;
        }
    }
    if ([self.windowCtrl.window isMiniaturized]) {
        [self.windowCtrl.window deminiaturize:sender];
    } else {
        [self.windowCtrl.window makeKeyAndOrderFront:sender];
    }
    [NSApp activateIgnoringOtherApps:YES];
    return YES;
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender
{
    return YES;
}

- (void)playOpenedURL:(NSArray<NSURL *> * _Nonnull)urls
{
    if ([urls count] == 0) {
        return;
    }
    
    NSMutableArray *bookmarkArr = [NSMutableArray array];
    for (NSURL *url in urls) {
        NSDictionary *dic = [MRUtil makeBookmarkWithURL:url];
        if (dic) {
            [bookmarkArr addObject:dic];
        }
    }
    if ([bookmarkArr count] > 0) {
        NSMutableDictionary *dic = [NSMutableDictionary new];
        [dic setObject:bookmarkArr forKey:@"obj"];
        POST_NOTIFICATION(kPlayExplorerMovieNotificationName_G, self, dic);
    }
}

- (void)openDocument:(id)sender
{
    NSArray<NSDictionary *> * bookmarkArr = [MRUtil showSystemChooseVideoPanelAutoScan];
    if ([bookmarkArr count] > 0) {
        NSMutableDictionary *dic = [NSMutableDictionary new];
        [dic setObject:bookmarkArr forKey:@"obj"];
        POST_NOTIFICATION(kPlayExplorerMovieNotificationName_G, self, dic);
    }
}

- (IBAction)openInputURLViewController:(id)sender
{
    MRInputURLViewController *inputVC = [[MRInputURLViewController alloc]init];
    [self.windowCtrl.window.contentViewController presentViewControllerAsModalWindow:inputVC];
}

- (IBAction)openSourceHub:(id)sender
{
    NSViewController *vc = self.windowCtrl.window.contentViewController;
    if ([vc isKindOfClass:[MRRootViewController class]]) {
        [(MRRootViewController *)vc openSourceHubWindow:sender];
    }
}

- (IBAction)showPreferencesPanel:(id)sender
{
    
}

- (IBAction)showSupportedDecoder:(id)sender
{
    NSString *text = [[FSPlayer supportedDecoders] description];
    MRTextInfoViewController *vc = [[MRTextInfoViewController alloc] initWithText:text];
    vc.title = @"Supported Decoder";
    [self.windowCtrl.window.contentViewController presentViewControllerAsModalWindow:vc];
}

- (NSArray<NSURL *> *)filterValidMediaURLs:(NSArray<NSURL *> *)urlArr
{
    NSMutableArray<NSURL *> *valid = [NSMutableArray array];
    for (NSURL *url in urlArr) {
        if (![url isKindOfClass:[NSURL class]]) continue;
        if (url.isFileURL) {
            if (url.path.length > 0 && [[NSFileManager defaultManager] fileExistsAtPath:url.path]) {
                [valid addObject:url];
            }
        } else if (url.scheme.length > 1) {
            [valid addObject:url];
        } else if (url.absoluteString.length > 0 && [[NSFileManager defaultManager] fileExistsAtPath:url.absoluteString]) {
            [valid addObject:[NSURL fileURLWithPath:url.absoluteString]];
        }
    }
    return valid;
}

- (BOOL)application:(NSApplication *)sender openFile:(nonnull NSString *)filename
{
    [self application:sender openFiles:@[filename]];
    return YES;
}

- (void)application:(NSApplication *)sender openFiles:(NSArray<NSString *> *)filenames
{
    NSMutableArray *urlArr = [NSMutableArray array];
    for (NSString *file in filenames) {
        if ([file hasPrefix:@"-"]) continue;
        if ([file hasPrefix:@"/"]) {
            if ([[NSFileManager defaultManager] fileExistsAtPath:file]) {
                [urlArr addObject:[NSURL fileURLWithPath:file]];
            }
        } else if ([file containsString:@"://"]) {
            NSURL *u = [NSURL URLWithString:file];
            if (u && u.scheme.length > 1) {
                [urlArr addObject:u];
            }
        } else if ([[NSFileManager defaultManager] fileExistsAtPath:file]) {
            [urlArr addObject:[NSURL fileURLWithPath:file]];
        }
    }
    
    if (urlArr.count > 0) {
        [self application:sender openURLs:urlArr];
    }
}

- (void)application:(NSApplication *)application openURLs:(NSArray<NSURL *> *)urlArr
{
    NSArray<NSURL *> *validURLs = [self filterValidMediaURLs:urlArr];
    if ([validURLs count] > 0) {
        if (!self.windowCtrl) {
            self.waitHandleArr = validURLs;
        } else {
            if ([validURLs count] == 1) {
                NSURL *url = [validURLs firstObject];
                NSError *err = nil;
                if ([MRActionManager handleActionWithURL:[url absoluteString] error:&err]) {
                    return;
                }
            }
            
            [self.windowCtrl showWindow:nil];
            [self playOpenedURL:validURLs];
            [NSApp activateIgnoringOtherApps:YES];
        }
    }
}

static IOPMAssertionID g_displaySleepAssertionID;

- (void)enableComputerSleep:(BOOL)enable
{
    if (!g_displaySleepAssertionID && !enable)
    {
        NSLog(@"enableComputerSleep:NO");
        IOPMAssertionCreateWithName(kIOPMAssertionTypeNoDisplaySleep, kIOPMAssertionLevelOn,
                                    (__bridge CFStringRef)[[NSBundle mainBundle] bundleIdentifier],&g_displaySleepAssertionID);
    }
    else if (g_displaySleepAssertionID && enable)
    {
        NSLog(@"enableComputerSleep:YES");
        IOPMAssertionRelease(g_displaySleepAssertionID);
        g_displaySleepAssertionID = 0;
    }
}

@end
