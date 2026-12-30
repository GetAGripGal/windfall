/* SPDX-License-Identifier: MIT */
/* Lists the Mac's displays and the Metal device that macOS names for each of them (issue 319). Changes nothing. */
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

int main(void) {
    @autoreleasepool {
        for (id<MTLDevice> dev in MTLCopyAllDevices()) printf("Metal device: %s, id 0x%llx\n", dev.name.UTF8String, dev.registryID);
        CGDirectDisplayID ids[16];
        uint32_t count = 0;
        const CGError err = CGGetOnlineDisplayList(16, ids, &count);
        if (err) {
            fprintf(stderr, "no list of displays: error %d\n", err);
            return 1;
        }
        for (uint32_t i = 0; i < count; i++) {
            id<MTLDevice> dev = CGDirectDisplayCopyCurrentMetalDevice(ids[i]);
            printf("display %u: %zux%zu, vendor 0x%x, model 0x%x%s: drawn by %s, id 0x%llx\n", ids[i], CGDisplayPixelsWide(ids[i]),
                   CGDisplayPixelsHigh(ids[i]), CGDisplayVendorNumber(ids[i]), CGDisplayModelNumber(ids[i]),
                   CGDisplayIsMain(ids[i]) ? ", main" : "", dev ? dev.name.UTF8String : "no device", dev ? dev.registryID : 0);
        }
        if (!count) printf("no displays\n");
    }
    return 0;
}
