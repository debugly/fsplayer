#import <Foundation/Foundation.h>

@class FSPlayer;

@interface FSDemoPictureInPicture : NSObject

@property (class, nonatomic) BOOL enabledInBackground;
- (instancetype)initWithPlayer:(FSPlayer *)player;

@end
