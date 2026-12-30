/* SPDX-License-Identifier: MIT */
/* The displays that ColorSync remembers, and which of them are old ones of `desktop`. macOS remembers every virtual display for good,
 * and with about a hundred of them all displays stall every 5 seconds: slow lookups of their color profiles repeat (issue 319).
 *   windfall-old-displays                          lists them, changes nothing. --ids: only the old ones that Windfall made
 *   windfall-old-displays --forget BACKUP ID...    as root: copies ColorSync's list to BACKUP, then forgets these. colorsyncd
 *                                                  refuses anyone else, but the call says it worked, so list again afterwards
 * `windfall-mac old-displays` calls it. No profile file is touched. */
#import <ApplicationServices/ApplicationServices.h>
#import <Foundation/Foundation.h>
#include <unistd.h>

static NSString *const kList = @"/Library/Caches/ColorSync/com.apple.colorsync.devices";

/* A real monitor's vendor is three letters of 5 bits each. AMD's and Nvidia's PCI numbers, which `desktop` uses, aren't such letters */
static BOOL windfalls(NSURL *url, uint32_t *vendor, uint32_t *product) {
    *vendor = *product = 0;
    ColorSyncProfileRef profile = url ? ColorSyncProfileCreateWithURL((__bridge CFURLRef)url, NULL) : NULL;
    if (!profile) return NO;
    NSData *tag = CFBridgingRelease(ColorSyncProfileCopyTag(profile, CFSTR("mmod")));
    CFRelease(profile);
    if (tag.length < 16) return NO;
    uint32_t word[4]; /* 'mmod', 0, vendor, product: big endian */
    memcpy(word, tag.bytes, sizeof word);
    *vendor = CFSwapInt32BigToHost(word[2]), *product = CFSwapInt32BigToHost(word[3]);
    return *vendor == 0x1002 || *vendor == 0x10de;
}

static bool add(CFDictionaryRef info, void *all) {
    if ([((__bridge NSDictionary *)info)[(__bridge id)kColorSyncDeviceClass] isEqual:(__bridge id)kColorSyncDisplayDeviceClass])
        [(__bridge NSMutableArray *)all addObject:[NSDictionary dictionaryWithDictionary:(__bridge NSDictionary *)info]]; /* ColorSync reuses its own */
    return true;
}

static NSString *uuid(id value) {
    return value && CFGetTypeID((__bridge CFTypeRef)value) == CFUUIDGetTypeID()
               ? CFBridgingRelease(CFUUIDCreateString(NULL, (__bridge CFUUIDRef)value)) : nil;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        const BOOL forget = argc >= 4 && !strcmp(argv[1], "--forget"), ids = argc == 2 && !strcmp(argv[1], "--ids");
        if (argc != 1 && !forget && !ids) {
            fprintf(stderr, "usage: %s [--ids | --forget BACKUP ID...]\n", argv[0]);
            return 2;
        }
        NSMutableSet *online = [NSMutableSet set];
        CGDirectDisplayID list[64];
        uint32_t count = 0;
        const CGError err = CGGetOnlineDisplayList(64, list, &count);
        for (uint32_t i = 0; !err && i < count; i++) {
            NSString *one = uuid(CFBridgingRelease(CGDisplayCreateUUIDFromDisplayID(list[i])));
            if (one) [online addObject:one];
        }
        if (!forget && (!online.count || online.count != count)) {
            fprintf(stderr, "macOS doesn't say which displays are connected: run this as the user who is logged in on the Mac\n");
            return 1;
        }

        NSMutableArray<NSDictionary *> *rows = [NSMutableArray array];
        const CFAbsoluteTime start = CFAbsoluteTimeGetCurrent();
        ColorSyncIterateDeviceProfiles(add, (__bridge void *)rows);
        const double ms = (CFAbsoluteTimeGetCurrent() - start) * 1e3;
        NSMutableDictionary<NSString *, id> *known = [NSMutableDictionary dictionary]; /* the old ones that Windfall made */
        NSMutableSet *seen = [NSMutableSet set];
        for (NSDictionary *row in rows) {
            NSString *one = uuid(row[(__bridge id)kColorSyncDeviceID]);
            if (!one || [seen containsObject:one]) continue; /* a display has a row for each of its profiles */
            [seen addObject:one];
            id url = row[(__bridge id)kColorSyncDeviceProfileURL], name = row[(__bridge id)kColorSyncDeviceDescription];
            if ([name isKindOfClass:NSDictionary.class]) name = [name allValues].firstObject;
            uint32_t vendor, product;
            const BOOL ours = windfalls([url isKindOfClass:NSURL.class] ? url : nil, &vendor, &product), here = [online containsObject:one];
            if (ours && !here) known[one] = row[(__bridge id)kColorSyncDeviceID];
            if (argc == 1)
                printf("%-13s %s  vendor 0x%x, product 0x%x  %s\n", here ? "connected" : ours ? "old, Windfall" : "old", one.UTF8String,
                       vendor, product, [name description].UTF8String ?: "?");
            else if (ids && ours && !here) printf("%s\n", one.UTF8String);
        }
        if (argc == 1)
            printf("macOS remembers %lu displays. %lu are old ones that Windfall made. Reading the list took %.0f ms\n",
                   (unsigned long)seen.count, (unsigned long)known.count, ms);
        if (!forget) return 0;

        if (geteuid()) {
            fprintf(stderr, "macOS changes this list only for root\n");
            return 1;
        }
        for (int i = 3; i < argc; i++)
            if (!known[@(argv[i])]) { /* all or nothing */
                fprintf(stderr, "%s is not an old display that Windfall made. Nothing was changed\n", argv[i]);
                return 1;
            }
        NSError *error = nil;
        if (![NSFileManager.defaultManager copyItemAtPath:kList toPath:@(argv[2]) error:&error]) {
            fprintf(stderr, "no copy of macOS's list, so nothing was changed: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        int refused = 0;
        for (int i = 3; i < argc; i++)
            refused += !ColorSyncUnregisterDevice(kColorSyncDisplayDeviceClass, (__bridge CFUUIDRef)known[@(argv[i])]);
        if (refused) fprintf(stderr, "macOS refused %d of %d\n", refused, argc - 3);
        return refused != 0;
    }
}
