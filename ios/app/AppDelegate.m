// ios/app/AppDelegate.m

#import "AppDelegate.h"

#import "RadarViewController.h"
#import "Theme.h"

@implementation AppDelegate

- (BOOL)application:(UIApplication *)application
didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
    self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
    self.window.backgroundColor = [Theme ink];
    self.window.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
    self.window.rootViewController = [[RadarViewController alloc] init];
    [self.window makeKeyAndVisible];
    return YES;
}

@end
