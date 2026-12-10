// ios/app/DaemonClient.h
//
// The app's only dependency: a loopback client for mlespd's 28-byte framing.
// It owns reconnecting, target attach and the ESP frame poll loop on a private
// serial queue; every callback is delivered on the main queue.

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MLESPLinkState) {
    MLESPLinkStateOffline = 0,   // no socket
    MLESPLinkStateConnecting,    // dialing loopback
    MLESPLinkStateLinked,        // daemon answered PING, target not attached
    MLESPLinkStateAttached,      // target task port open, waiting for frames
    MLESPLinkStateStreaming,     // frames carry entities
};

@interface MLESPDot : NSObject
@property (nonatomic, assign) uint32_t tag;
@property (nonatomic, assign) uint32_t index;
@property (nonatomic, assign) uint64_t showEntity;
@property (nonatomic, assign) float x;
@property (nonatomic, assign) float y;
@property (nonatomic, assign) float z;
@property (nonatomic, assign) uint32_t camp;
@property (nonatomic, assign) uint32_t hp;
@property (nonatomic, assign) uint32_t hpMax;
@property (nonatomic, assign) uint32_t flags;
@property (nonatomic, assign) uint32_t actorId;
@property (nonatomic, assign) uint32_t heroId;
@end

typedef void (^MLESPStatusHandler)(MLESPLinkState state,
                                   NSString *status,
                                   NSString *detail);
typedef void (^MLESPFrameHandler)(NSArray<MLESPDot *> *dots,
                                 BOOL discovering,
                                 uint64_t pid);

@interface DaemonClient : NSObject

@property (nonatomic, copy, nullable) MLESPStatusHandler statusHandler;
@property (nonatomic, copy, nullable) MLESPFrameHandler frameHandler;
@property (nonatomic, assign, readonly) BOOL running;

- (void)start;
- (void)stop;

@end

NS_ASSUME_NONNULL_END
