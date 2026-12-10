// ios/app/Theme.m

#import "Theme.h"

const CGFloat MLSpace1  = 4;
const CGFloat MLSpace2  = 8;
const CGFloat MLSpace3  = 12;
const CGFloat MLSpace4  = 16;
const CGFloat MLSpace5  = 20;
const CGFloat MLSpace6  = 24;
const CGFloat MLSpace8  = 32;
const CGFloat MLSpace12 = 48;
const CGFloat MLSpace16 = 64;
const CGFloat MLGutter  = 18;

static UIColor *RGB(unsigned rgb) {
    return [UIColor colorWithRed:((rgb >> 16) & 0xFF) / 255.0
                           green:((rgb >> 8) & 0xFF) / 255.0
                            blue:(rgb & 0xFF) / 255.0
                           alpha:1.0];
}

@implementation Theme

+ (UIColor *)ink       { return RGB(0x070A08); }
+ (UIColor *)panel     { return RGB(0x0E1310); }
+ (UIColor *)panel2    { return RGB(0x131B16); }
+ (UIColor *)line      { return RGB(0x26322B); }
+ (UIColor *)text      { return RGB(0xE9EFE6); }
+ (UIColor *)dim       { return RGB(0x96A298); }
+ (UIColor *)faint     { return RGB(0x7C897E); }
+ (UIColor *)signal    { return RGB(0xC9F75A); }
+ (UIColor *)signalDim { return RGB(0x7E9C3C); }
+ (UIColor *)ally      { return RGB(0x63B8FF); }
+ (UIColor *)threat    { return RGB(0xFF5D5D); }
+ (UIColor *)neutral   { return RGB(0xF3C94F); }

+ (UIFont *)display:(CGFloat)size {
    UIFont *f = [UIFont fontWithName:@"AvenirNextCondensed-DemiBold" size:size];
    return f ?: [UIFont systemFontOfSize:size weight:UIFontWeightHeavy];
}

+ (UIFont *)label:(CGFloat)size {
    UIFont *f = [UIFont fontWithName:@"AvenirNext-Medium" size:size];
    return f ?: [UIFont systemFontOfSize:size weight:UIFontWeightMedium];
}

+ (UIFont *)body:(CGFloat)size {
    UIFont *f = [UIFont fontWithName:@"AvenirNext-Regular" size:size];
    return f ?: [UIFont systemFontOfSize:size];
}

+ (UIFont *)mono:(CGFloat)size {
    return [UIFont monospacedSystemFontOfSize:size weight:UIFontWeightRegular];
}

+ (UIFont *)monoMedium:(CGFloat)size {
    return [UIFont monospacedSystemFontOfSize:size weight:UIFontWeightMedium];
}

+ (NSAttributedString *)tracked:(NSString *)text
                           font:(UIFont *)font
                          color:(UIColor *)color
                       tracking:(CGFloat)tracking {
    return [[NSAttributedString alloc] initWithString:text
                                           attributes:@{
        NSFontAttributeName: font,
        NSForegroundColorAttributeName: color,
        NSKernAttributeName: @(tracking),
    }];
}

@end
