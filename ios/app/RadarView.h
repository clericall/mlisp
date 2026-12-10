// ios/app/RadarView.h

#import <UIKit/UIKit.h>

#import "DaemonClient.h"

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, RadarMode) {
    RadarModeOffline = 0,
    RadarModeWaiting,
    RadarModeScanning,
    RadarModeLive,
};

@interface RadarView : UIView

@property (nonatomic, assign) RadarMode mode;
@property (nonatomic, copy) NSArray<MLESPDot *> *dots;
@property (nonatomic, assign) BOOL teamRotate;

@end

NS_ASSUME_NONNULL_END
