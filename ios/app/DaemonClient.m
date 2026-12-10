// ios/app/DaemonClient.m

#import "DaemonClient.h"

#import "Protocol.h"

#import <arpa/inet.h>
#import <errno.h>
#import <fcntl.h>
#import <math.h>
#import <netinet/in.h>
#import <netinet/tcp.h>
#import <string.h>
#import <sys/select.h>
#import <sys/socket.h>
#import <unistd.h>

static NSString *const kTargetName = @"MobileLegends";
static const uint16_t kDaemonPort = MLRD_HOST_PORT;

// ---------------------------------------------------------------------------
// socket helpers
// ---------------------------------------------------------------------------

static int connect_loopback(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family      = AF_INET;
    sa.sin_port        = htons(port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int r = connect(fd, (struct sockaddr *)&sa, sizeof sa);
    if (r < 0 && errno == EINPROGRESS) {
        fd_set w;
        FD_ZERO(&w);
        FD_SET(fd, &w);
        struct timeval tv = { 1, 500000 };
        r = select(fd + 1, NULL, &w, NULL, &tv);
        if (r > 0) {
            int err = 0;
            socklen_t len = sizeof err;
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0)
                r = -1;
            else
                r = 0;
        } else {
            r = -1;
        }
    } else if (r == 0) {
        r = 0;
    } else {
        r = -1;
    }

    fcntl(fd, F_SETFL, flags);

    if (r != 0) {
        close(fd);
        return -1;
    }

    struct timeval timeout = { 1, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    return fd;
}

static int send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len) {
        ssize_t n = send(fd, p, len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        if (n == 0) return 0;
        p += n;
        len -= (size_t)n;
    }
    return 1;
}

static int recv_all(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    while (len) {
        ssize_t n = recv(fd, p, len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        if (n == 0) return 0;
        p += n;
        len -= (size_t)n;
    }
    return 1;
}

// Sends one request and consumes exactly one response. Returns 0 on any
// protocol or socket error; the caller drops the connection rather than risk
// reading a stale reply as the next response.
static int mlrd_call(int fd, uint16_t op, uint64_t a, uint64_t b,
                     const void *payload, uint32_t plen,
                     MlrdResp *resp, void *out, uint32_t outcap) {
    MlrdReq req;
    memset(&req, 0, sizeof req);
    req.magic       = MLRD_MAGIC;
    req.op          = op;
    req.a           = a;
    req.b           = b;
    req.payload_len = plen;

    if (!send_all(fd, &req, sizeof req)) return 0;
    if (plen && !send_all(fd, payload, plen)) return 0;

    MlrdResp r;
    if (!recv_all(fd, &r, sizeof r)) return 0;
    if (r.magic != MLRD_MAGIC) return 0;
    if (r.payload_len > outcap) return 0;
    if (r.payload_len && !recv_all(fd, out, r.payload_len)) return 0;

    if (resp) *resp = r;
    return 1;
}

static NSArray<MLESPDot *> *parse_frame(const uint8_t *buf, uint32_t len) {
    const size_t rec = sizeof(MlrdEspEntry);
    NSUInteger n = len / rec;
    NSMutableArray<MLESPDot *> *dots = [NSMutableArray arrayWithCapacity:n];

    for (NSUInteger i = 0; i < n; ++i) {
        MlrdEspEntry e;
        memcpy(&e, buf + i * rec, rec);
        if (!isfinite(e.x) || !isfinite(e.y) || !isfinite(e.z)) continue;
        if (fabsf(e.x) > 10000.0f || fabsf(e.z) > 10000.0f) continue;

        MLESPDot *d = [MLESPDot new];
        d.tag        = e.tag;
        d.index      = e.index;
        d.showEntity = e.showEntity;
        d.x          = e.x;
        d.y          = e.y;
        d.z          = e.z;
        d.camp       = e.camp;
        d.hp         = e.hp;
        d.hpMax      = e.hpMax;
        d.flags      = e.flags;
        d.actorId    = e.actorId;
        d.heroId     = e.heroId;
        [dots addObject:d];
    }
    return dots;
}

// ---------------------------------------------------------------------------

@interface DaemonClient () {
    dispatch_queue_t _queue;
    volatile int     _stop;
    NSUInteger       _generation;
    int              _fd;
    BOOL             _running;
}
@end

@implementation DaemonClient

- (instancetype)init {
    self = [super init];
    if (self) {
        _queue = dispatch_queue_create("com.mlesp.app.daemon", DISPATCH_QUEUE_SERIAL);
        _fd = -1;
    }
    return self;
}

- (void)dealloc {
    [self stop];
}

- (BOOL)running {
    @synchronized (self) {
        return _running;
    }
}

- (void)start {
    @synchronized (self) {
        if (_running) return;
        _running = YES;
        _stop = 0;
        _generation += 1;
        NSUInteger gen = _generation;
        dispatch_async(_queue, ^{
            @autoreleasepool {
                [self run:gen];
            }
        });
    }
}

- (void)stop {
    int fd = -1;
    @synchronized (self) {
        if (!_running && _fd < 0) return;
        _running = NO;
        _stop = 1;
        _generation += 1;
        fd = _fd;
    }
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
}

- (BOOL)alive:(NSUInteger)gen {
    @synchronized (self) {
        return gen == _generation && !_stop;
    }
}

- (void)sleepMs:(NSUInteger)ms generation:(NSUInteger)gen {
    NSUInteger left = ms;
    while (left > 0 && [self alive:gen]) {
        NSUInteger step = left > 100 ? 100 : left;
        usleep((useconds_t)(step * 1000));
        left -= step;
    }
}

- (void)emitState:(MLESPLinkState)state
           status:(NSString *)status
           detail:(NSString *)detail {
    dispatch_async(dispatch_get_main_queue(), ^{
        MLESPStatusHandler h = self.statusHandler;
        if (h) h(state, status, detail);
    });
}

- (void)emitFrame:(NSArray<MLESPDot *> *)dots
       discovering:(BOOL)discovering
               pid:(uint64_t)pid {
    dispatch_async(dispatch_get_main_queue(), ^{
        MLESPFrameHandler h = self.frameHandler;
        if (h) h(dots, discovering, pid);
    });
}

- (BOOL)setConnectedFD:(int)fd generation:(NSUInteger)gen {
    @synchronized (self) {
        if (gen == _generation && !_stop) {
            _fd = fd;
            return YES;
        }
    }
    return NO;
}

- (void)closeFD:(int)fd {
    @synchronized (self) {
        if (_fd == fd) _fd = -1;
    }
    close(fd);
}

- (void)run:(NSUInteger)gen {
    uint8_t *frame = malloc(65536);
    if (!frame) {
        [self emitState:MLESPLinkStateOffline status:@"OFFLINE" detail:@"out of memory"];
        return;
    }

    while ([self alive:gen]) {
        @autoreleasepool {
            [self emitState:MLESPLinkStateConnecting
                     status:@"LINKING"
                     detail:@"dialing 127.0.0.1:28960"];

            int fd = connect_loopback(kDaemonPort);
            if (fd < 0) {
                [self emitState:MLESPLinkStateOffline
                         status:@"OFFLINE"
                         detail:@"mlespd unreachable — install com.mlesp.ios"];
                [self sleepMs:1500 generation:gen];
                continue;
            }
            if (![self setConnectedFD:fd generation:gen]) {
                close(fd);
                break;
            }

            MlrdResp resp;
            memset(&resp, 0, sizeof resp);
            if (!mlrd_call(fd, OP_PING, 0, 0, NULL, 0, &resp, NULL, 0) ||
                resp.status != ST_OK) {
                [self closeFD:fd];
                [self emitState:MLESPLinkStateOffline
                         status:@"OFFLINE"
                         detail:@"daemon handshake failed"];
                [self sleepMs:1200 generation:gen];
                continue;
            }

            [self emitState:MLESPLinkStateLinked
                     status:@"LINKED"
                     detail:[NSString stringWithFormat:@"daemon v%llu on loopback",
                              (unsigned long long)resp.a]];

            const char *target = [kTargetName UTF8String];
            uint32_t targetLen = (uint32_t)strlen(target);
            uint64_t pid = 0;
            BOOL attached = NO;
            BOOL announcedDiscovering = NO;
            BOOL announcedStreaming = NO;
            MLESPLinkState announced = MLESPLinkStateLinked;

            while ([self alive:gen]) {
                if (!attached) {
                    memset(&resp, 0, sizeof resp);
                    if (!mlrd_call(fd, OP_ATTACH, 0, 0, target, targetLen, &resp, NULL, 0))
                        break;

                    if (resp.status == ST_OK) {
                        attached = YES;
                        pid = resp.a;
                        announcedDiscovering = NO;
                        [self emitState:MLESPLinkStateAttached
                                 status:@"ATTACHED"
                                 detail:[NSString stringWithFormat:
                                         @"%@ attached · pid %llu", kTargetName,
                                         (unsigned long long)pid]];
                        announced = MLESPLinkStateAttached;
                    } else if (resp.status == ST_NOPROC) {
                        if (announced != MLESPLinkStateLinked) {
                            [self emitState:MLESPLinkStateLinked
                                     status:@"LINKED"
                                     detail:@"no task port — game closed or attach refused"];
                            announced = MLESPLinkStateLinked;
                        }
                        [self sleepMs:2000 generation:gen];
                        continue;
                    } else {
                        if (announced != MLESPLinkStateLinked) {
                            [self emitState:MLESPLinkStateLinked
                                     status:@"LINKED"
                                     detail:[NSString stringWithFormat:
                                             @"attach rejected (status %u)", resp.status]];
                            announced = MLESPLinkStateLinked;
                        }
                        [self sleepMs:2500 generation:gen];
                        continue;
                    }
                }

                memset(&resp, 0, sizeof resp);
                if (!mlrd_call(fd, OP_ESP_FRAME, 0, 0, NULL, 0, &resp, frame, 65536))
                    break;

                if (resp.status == ST_NOTATTACHED) {
                    attached = NO;
                    pid = 0;
                    announced = MLESPLinkStateLinked;
                    continue;
                }
                if (resp.status != ST_OK) {
                    attached = NO;
                    announced = MLESPLinkStateLinked;
                    [self sleepMs:500 generation:gen];
                    continue;
                }

                BOOL discovering = resp.b != 0;
                NSArray<MLESPDot *> *dots = parse_frame(frame, resp.payload_len);
                [self emitFrame:dots discovering:discovering pid:pid];

                if (dots.count > 0) {
                    if (!announcedStreaming) {
                        [self emitState:MLESPLinkStateStreaming
                                 status:@"LIVE"
                                 detail:[NSString stringWithFormat:@"%lu contact%@",
                                         (unsigned long)dots.count,
                                         dots.count == 1 ? @"" : @"s"]];
                        announcedStreaming = YES;
                    }
                    announcedDiscovering = NO;
                } else if (discovering) {
                    announcedStreaming = NO;
                    if (!announcedDiscovering) {
                        [self emitState:MLESPLinkStateAttached
                                 status:@"SCANNING"
                                 detail:@"daemon is discovering iOS offsets"];
                        announcedDiscovering = YES;
                    }
                } else {
                    if (announcedStreaming) {
                        [self emitState:MLESPLinkStateAttached
                                 status:@"ATTACHED"
                                 detail:@"frame is empty"];
                        announcedStreaming = NO;
                    }
                }

                [self sleepMs:100 generation:gen];
            }

            [self closeFD:fd];

            if ([self alive:gen]) {
                [self emitState:MLESPLinkStateOffline
                         status:@"OFFLINE"
                         detail:@"link lost — retrying"];
                [self sleepMs:1500 generation:gen];
            }
        }
    }

    free(frame);
}

@end

@implementation MLESPDot
@end
