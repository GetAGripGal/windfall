/* SPDX-License-Identifier: MIT */
/* For test_old_displays.sh.
 *   make display VENDOR                   makes a virtual display as `desktop` does, prints its ID, holds it until it is stopped
 *   make register ID VENDOR PROFILE       as root: puts a display with this ID into ColorSync's list, with a new profile in the file PROFILE
 * The old displays go straight into the list, so that the test doesn't wait for macOS to add each virtual display and drop it again. */
#import <ApplicationServices/ApplicationServices.h>
#import <Foundation/Foundation.h>

@interface CGVirtualDisplayDescriptor : NSObject
@property(retain) dispatch_queue_t queue;
@property(retain) NSString *name;
@property unsigned int maxPixelsHigh, maxPixelsWide, serialNum, productID, vendorID;
@property CGSize sizeInMillimeters;
@end
@interface CGVirtualDisplayMode : NSObject
- (instancetype)initWithWidth:(NSUInteger)width height:(NSUInteger)height refreshRate:(CGFloat)rate;
@end
@interface CGVirtualDisplaySettings : NSObject
@property unsigned int hiDPI;
@property(retain) NSArray *modes;
@end
@interface CGVirtualDisplay : NSObject
@property(readonly) CGDirectDisplayID displayID;
- (instancetype)initWithDescriptor:(CGVirtualDisplayDescriptor *)descriptor;
- (BOOL)applySettings:(CGVirtualDisplaySettings *)settings;
@end

static int hold(unsigned vendor) {
    CGVirtualDisplayDescriptor *d = [[NSClassFromString(@"CGVirtualDisplayDescriptor") alloc] init];
    d.queue = dispatch_get_main_queue();
    d.name = @"Test";
    d.maxPixelsWide = 1280, d.maxPixelsHigh = 720, d.sizeInMillimeters = CGSizeMake(339, 191);
    d.vendorID = vendor, d.productID = 0x2571, d.serialNum = 0x9001;
    CGVirtualDisplaySettings *s = [[NSClassFromString(@"CGVirtualDisplaySettings") alloc] init];
    s.modes = @[ [[NSClassFromString(@"CGVirtualDisplayMode") alloc] initWithWidth:1280 height:720 refreshRate:60] ];
    CGVirtualDisplay *display = [[NSClassFromString(@"CGVirtualDisplay") alloc] initWithDescriptor:d];
    if (!display || ![display applySettings:s]) return fprintf(stderr, "no virtual display\n"), 1;
    CFUUIDRef u = CGDisplayCreateUUIDFromDisplayID(display.displayID);
    if (!u) return fprintf(stderr, "the display has no ID\n"), 1;
    printf("%s\n", [CFBridgingRelease(CFUUIDCreateString(NULL, u)) UTF8String]);
    fflush(stdout);
    dispatch_main();
}

static int put(const char *uuid, unsigned vendor, const char *file) {
    NSURL *url = [NSURL fileURLWithPath:@(file)];
    ColorSyncProfileRef srgb = ColorSyncProfileCreateWithName(kColorSyncSRGBProfile);
    ColorSyncMutableProfileRef profile = ColorSyncProfileCreateMutableCopy(srgb);
    uint32_t mmod[10] = {CFSwapInt32HostToBig('mmod'), 0, CFSwapInt32HostToBig(vendor), CFSwapInt32HostToBig(0x2571), 0, 0, 0, 0, 0, 0};
    ColorSyncProfileSetTag(profile, CFSTR("mmod"), (__bridge CFDataRef)[NSData dataWithBytes:mmod length:sizeof mmod]);
    CFErrorRef error = NULL;
    NSData *data = CFBridgingRelease(ColorSyncProfileCopyData(profile, &error));
    if (![data writeToURL:url atomically:YES]) return fprintf(stderr, "no profile\n"), 1;
    CFUUIDRef u = CFUUIDCreateFromString(NULL, (__bridge CFStringRef)@(uuid));
    NSDictionary *names = @{@"en_US" : [NSString stringWithFormat:@"Test %x", vendor]};
    NSDictionary *info = @{
        (__bridge id)kColorSyncDeviceDescriptions : names,
        (__bridge id)kColorSyncDeviceUserScope : (__bridge id)kCFPreferencesAnyUser, /* or it is root's own */
        (__bridge id)kColorSyncDeviceHostScope : (__bridge id)kCFPreferencesCurrentHost,
        (__bridge id)kColorSyncFactoryProfiles : @{
            (__bridge id)kColorSyncDeviceDefaultProfileID : @"1",
            @"1" : @{(__bridge id)kColorSyncDeviceProfileURL : url, (__bridge id)kColorSyncDeviceModeDescriptions : names},
        },
    };
    const bool ok = ColorSyncRegisterDevice(kColorSyncDisplayDeviceClass, u, (__bridge CFDictionaryRef)info);
    return ok ? 0 : (fprintf(stderr, "not registered\n"), 1);
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc == 3 && !strcmp(argv[1], "display")) return hold((unsigned)strtoul(argv[2], NULL, 16));
        if (argc == 5 && !strcmp(argv[1], "register")) return put(argv[2], (unsigned)strtoul(argv[3], NULL, 16), argv[4]);
        return 2;
    }
}
