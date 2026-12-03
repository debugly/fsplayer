#import "FSDemoPictureInPicture.h"
#import <FSPlayer/FSPlayer.h>

static NSString *const FSBackgroundPiPKey = @"FSDemoBackgroundPictureInPicture";
static NSNotificationName const FSBackgroundPiPDidChange = @"FSDemoBackgroundPictureInPictureDidChange";

@implementation FSDemoPictureInPicture {
    __weak FSPlayer *_player;
    BOOL _hasVideoFrame;
}

+ (BOOL)enabledInBackground
{
    return [NSUserDefaults.standardUserDefaults boolForKey:FSBackgroundPiPKey];
}

+ (void)setEnabledInBackground:(BOOL)enabled
{
    [NSUserDefaults.standardUserDefaults setBool:enabled forKey:FSBackgroundPiPKey];
    [NSNotificationCenter.defaultCenter postNotificationName:FSBackgroundPiPDidChange object:nil];
}

- (instancetype)initWithPlayer:(FSPlayer *)player
{
    self = [super init];
    if (self) {
        _player = player;
        NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
        [center addObserver:self selector:@selector(firstVideoFrame:) name:FSPlayerFirstVideoFrameRenderedNotification object:player];
        [center addObserver:self selector:@selector(preferenceChanged:) name:FSBackgroundPiPDidChange object:nil];
    }
    return self;
}

- (void)firstVideoFrame:(NSNotification *)notification
{
    _hasVideoFrame = YES;
    if (FSDemoPictureInPicture.enabledInBackground) {
        [_player preparePictureInPictureController];
    }
}

- (void)preferenceChanged:(NSNotification *)notification
{
    if (!FSDemoPictureInPicture.enabledInBackground) {
        [_player destroyPictureInPictureController];
    } else if (_hasVideoFrame) {
        [_player preparePictureInPictureController];
    }
}

- (void)dealloc
{
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

@end
