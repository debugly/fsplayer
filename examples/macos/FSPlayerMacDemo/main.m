//
//  main.m
//  FSPlayerMacDemo
//
//  Created by debugly on 2019/6/25.
//  Copyright © 2019 FSPlayer Mac. All rights reserved.
//

#import <Cocoa/Cocoa.h>
#include <stdlib.h>
#include <unistd.h>

__attribute__((constructor))
static void MRAuraDisableIncompatibleMetalDebugWrapper(void) {
    // On macOS systems with MetalOld.dylib (e.g. OCLP), Xcode's Metal API Validation
    // wrapper (MTLDebugDevice) forces shader reflection deserialization inside
    // MetalOld.dylib, which crashes on modern Xcode metallib reflection data.
    if (access("/System/Library/Frameworks/Metal.framework/Versions/A/MetalOld.dylib", F_OK) == 0) {
        setenv("METAL_DEVICE_WRAPPER_TYPE", "0", 1);
        unsetenv("METAL_DEBUG_ERROR_MODE");
    }
}

int main(int argc, const char * argv[]) {
    return NSApplicationMain(argc, argv);
}
