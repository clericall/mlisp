// ios/app/Theme.h
//
// Design tokens from DESIGN.md. Every colour, font and spacing value used by
// the app lives here so no view hardcodes its own.

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

extern const CGFloat MLSpace1;   //  4
extern const CGFloat MLSpace2;   //  8
extern const CGFloat MLSpace3;   // 12
extern const CGFloat MLSpace4;   // 16
extern const CGFloat MLSpace5;   // 20
extern const CGFloat MLSpace6;   // 24
extern const CGFloat MLSpace8;   // 32
extern const CGFloat MLSpace12;  // 48
extern const CGFloat MLSpace16;  // 64

extern const CGFloat MLGutter;   // 18

@interface Theme : NSObject

+ (UIColor *)ink;
+ (UIColor *)panel;
+ (UIColor *)panel2;
+ (UIColor *)line;
+ (UIColor *)text;
+ (UIColor *)dim;
+ (UIColor *)faint;
+ (UIColor *)signal;
+ (UIColor *)signalDim;
+ (UIColor *)ally;
+ (UIColor *)threat;
+ (UIColor *)neutral;

+ (UIFont *)display:(CGFloat)size;
+ (UIFont *)label:(CGFloat)size;
+ (UIFont *)body:(CGFloat)size;
+ (UIFont *)mono:(CGFloat)size;
+ (UIFont *)monoMedium:(CGFloat)size;

+ (NSAttributedString *)tracked:(NSString *)text
                           font:(UIFont *)font
                          color:(UIColor *)color
                       tracking:(CGFloat)tracking;

@end

NS_ASSUME_NONNULL_END
