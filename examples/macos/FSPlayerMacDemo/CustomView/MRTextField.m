//
//  MRTextField.m
//  FSPlayerMacDemo
//
//  Created by Reach Matt on 2025/4/15.
//  Copyright © 2025 FSPlayer. All rights reserved.
//

#import "MRTextField.h"

@implementation MRTextField

- (BOOL)becomeFirstResponder
{
    BOOL success = [super becomeFirstResponder];
    if (success) {
        NSTextView * textView = (NSTextView *)[self currentEditor];
        //光标放到末尾
        [textView moveToEndOfLine:nil];
    }
    return success;
}

- (BOOL)performKeyEquivalent:(NSEvent *)event
{
    NSEventModifierFlags flags = [event modifierFlags] & (NSEventModifierFlagCommand | NSEventModifierFlagOption | NSEventModifierFlagControl | NSEventModifierFlagShift);
    NSString *character = [[event charactersIgnoringModifiers] lowercaseString];
    SEL action = NULL;
    if (flags == NSEventModifierFlagCommand) {
        if ([character isEqualToString:@"x"]) {
            action = @selector(cut:);
        } else if ([character isEqualToString:@"c"]) {
            action = @selector(copy:);
        } else if ([character isEqualToString:@"v"]) {
            action = @selector(paste:);
        } else if ([character isEqualToString:@"a"]) {
            action = @selector(selectAll:);
        } else if ([character isEqualToString:@"z"]) {
            action = @selector(undo:);
        }
    } else if (flags == (NSEventModifierFlagCommand | NSEventModifierFlagShift) && [character isEqualToString:@"z"]) {
        action = @selector(redo:);
    }

    if (action != NULL) {
        id target = [[self window] firstResponder];
        if ([target respondsToSelector:action]) {
            return [NSApp sendAction:action to:target from:self];
        }
    }

    return [super performKeyEquivalent:event];
}
@end
