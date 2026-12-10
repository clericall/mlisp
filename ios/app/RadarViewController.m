// ios/app/RadarViewController.m

#import "RadarViewController.h"

#import "DaemonClient.h"
#import "RadarView.h"
#import "Theme.h"

#import <QuartzCore/QuartzCore.h>
#import <math.h>

// ---------------------------------------------------------------------------
// status pill
// ---------------------------------------------------------------------------

@interface StatusPill : UIView
@property (nonatomic, strong) UILabel *label;
@property (nonatomic, strong) UIView *dot;
- (void)setText:(NSString *)text color:(UIColor *)color pulsing:(BOOL)pulsing;
@end

@implementation StatusPill

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.backgroundColor = [Theme panel2];
        self.layer.borderColor = [Theme line].CGColor;
        self.layer.borderWidth = 1.0f / UIScreen.mainScreen.scale;
        self.layer.cornerRadius = 12.0f;
        self.isAccessibilityElement = YES;

        _dot = [[UIView alloc] initWithFrame:CGRectMake(10, 9, 6, 6)];
        _dot.layer.cornerRadius = 3.0f;
        _dot.backgroundColor = [Theme faint];
        [self addSubview:_dot];

        _label = [[UILabel alloc] initWithFrame:CGRectZero];
        _label.font = [Theme monoMedium:9];
        _label.textColor = [Theme text];
        _label.text = @"OFFLINE";
        [self addSubview:_label];
    }
    return self;
}

- (void)setText:(NSString *)text color:(UIColor *)color pulsing:(BOOL)pulsing {
    self.label.text = text;
    self.dot.backgroundColor = color;
    self.accessibilityLabel = [NSString stringWithFormat:@"Daemon status: %@", text];
    [self setNeedsLayout];

    [self.dot.layer removeAnimationForKey:@"mlesp.pulse"];
    if (pulsing && !UIAccessibilityIsReduceMotionEnabled()) {
        CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"opacity"];
        a.fromValue = @1.0;
        a.toValue = @0.25;
        a.duration = 0.8;
        a.autoreverses = YES;
        a.repeatCount = HUGE_VALF;
        a.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
        [self.dot.layer addAnimation:a forKey:@"mlesp.pulse"];
    }
}

- (void)layoutSubviews {
    [super layoutSubviews];
    CGSize text = [self.label sizeThatFits:CGSizeMake(CGFLOAT_MAX, 20)];
    self.label.frame = CGRectMake(22, 0, text.width, CGRectGetHeight(self.bounds));
    self.dot.center = CGPointMake(13, CGRectGetMidY(self.bounds));
}

- (CGSize)sizeThatFits:(CGSize)size {
    CGSize text = [self.label sizeThatFits:CGSizeMake(CGFLOAT_MAX, 20)];
    return CGSizeMake(text.width + 32, 24);
}

@end

// ---------------------------------------------------------------------------
// telemetry cells
// ---------------------------------------------------------------------------

@interface MetricView : UIView
@property (nonatomic, strong) UILabel *caption;
@property (nonatomic, strong) UILabel *value;
- (void)setValueText:(NSString *)text color:(UIColor *)color;
@end

@implementation MetricView

- (instancetype)initWithCaption:(NSString *)caption {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        _caption = [[UILabel alloc] initWithFrame:CGRectZero];
        _caption.attributedText = [Theme tracked:caption
                                            font:[Theme mono:8.5]
                                           color:[Theme faint]
                                        tracking:1.2];
        [self addSubview:_caption];

        _value = [[UILabel alloc] initWithFrame:CGRectZero];
        _value.font = [Theme monoMedium:17];
        _value.textColor = [Theme faint];
        _value.text = @"—";
        [self addSubview:_value];

        self.isAccessibilityElement = YES;
        [self setValueText:@"—" color:[Theme faint]];
    }
    return self;
}

- (void)setValueText:(NSString *)text color:(UIColor *)color {
    self.value.text = text;
    self.value.textColor = color;
    self.accessibilityLabel = [NSString stringWithFormat:@"%@: %@",
                               self.caption.text ?: @"", text];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    CGFloat w = CGRectGetWidth(self.bounds);
    self.caption.frame = CGRectMake(12, 8, w - 24, 12);
    self.value.frame = CGRectMake(12, 23, w - 24, 24);
}

@end

@interface TelemetryView : UIView
@property (nonatomic, copy) NSArray<MetricView *> *metrics;
- (instancetype)initWithCaptions:(NSArray<NSString *> *)captions;
@end

@implementation TelemetryView

- (instancetype)initWithCaptions:(NSArray<NSString *> *)captions {
    self = [super initWithFrame:CGRectZero];
    if (self) {
        self.backgroundColor = [UIColor clearColor];
        self.opaque = NO;
        NSMutableArray *made = [NSMutableArray array];
        for (NSString *c in captions) {
            MetricView *m = [[MetricView alloc] initWithCaption:c];
            [self addSubview:m];
            [made addObject:m];
        }
        _metrics = made;
    }
    return self;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    CGFloat w = CGRectGetWidth(self.bounds) / 2.0f;
    CGFloat h = CGRectGetHeight(self.bounds) / 2.0f;
    for (NSUInteger i = 0; i < self.metrics.count; ++i) {
        CGFloat x = (i % 2) * w;
        CGFloat y = (i / 2) * h;
        self.metrics[i].frame = CGRectMake(x, y, w, h);
    }
}

- (void)drawRect:(CGRect)rect {
    CGContextRef ctx = UIGraphicsGetCurrentContext();
    if (!ctx) return;
    CGContextSetStrokeColorWithColor(ctx, [Theme line].CGColor);
    CGFloat hair = 1.0f / UIScreen.mainScreen.scale;
    CGContextSetLineWidth(ctx, hair);
    CGFloat w = CGRectGetWidth(self.bounds);
    CGFloat h = CGRectGetHeight(self.bounds);
    CGContextMoveToPoint(ctx, 0, 0);
    CGContextAddLineToPoint(ctx, w, 0);
    CGContextMoveToPoint(ctx, 0, h * 0.5f);
    CGContextAddLineToPoint(ctx, w, h * 0.5f);
    CGContextMoveToPoint(ctx, 0, h);
    CGContextAddLineToPoint(ctx, w, h);
    CGContextMoveToPoint(ctx, w * 0.5f, 0);
    CGContextAddLineToPoint(ctx, w * 0.5f, h);
    CGContextStrokePath(ctx);
}

@end

// ---------------------------------------------------------------------------
// controller
// ---------------------------------------------------------------------------

@interface RadarViewController ()

@property (nonatomic, strong) DaemonClient *client;
@property (nonatomic, strong) RadarView *radar;
@property (nonatomic, strong) StatusPill *pill;
@property (nonatomic, strong) UILabel *wordmark;
@property (nonatomic, strong) UILabel *strap;
@property (nonatomic, strong) UIView *headerRule;
@property (nonatomic, strong) UIScrollView *scroll;
@property (nonatomic, strong) UIView *content;
@property (nonatomic, strong) TelemetryView *telemetry;
@property (nonatomic, strong) MetricView *mLink;
@property (nonatomic, strong) MetricView *mTarget;
@property (nonatomic, strong) MetricView *mContacts;
@property (nonatomic, strong) MetricView *mMode;
@property (nonatomic, strong) UILabel *logCaption;
@property (nonatomic, strong) UILabel *logLabel;
@property (nonatomic, strong) UIButton *retry;
@property (nonatomic, strong) UILabel *footer;
@property (nonatomic, strong) NSMutableArray<NSString *> *logLines;
@property (nonatomic, strong) NSDateFormatter *clock;
@property (nonatomic, copy) NSString *lastDetail;
@property (nonatomic, assign) MLESPLinkState linkState;
@property (nonatomic, assign) NSUInteger lastFrameCount;
@property (nonatomic, assign) BOOL started;

@end

@implementation RadarViewController

- (void)viewDidLoad {
    [super viewDidLoad];

    self.view.backgroundColor = [Theme ink];
    self.view.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;

    self.logLines = [NSMutableArray array];
    self.clock = [[NSDateFormatter alloc] init];
    self.clock.dateFormat = @"HH:mm:ss";
    self.linkState = MLESPLinkStateOffline;

    [self buildHeader];
    [self buildBody];
    [self buildClient];

    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    [nc addObserver:self
           selector:@selector(appDidBecomeActive:)
               name:UIApplicationDidBecomeActiveNotification
             object:nil];
    [nc addObserver:self
           selector:@selector(appWillResignActive:)
               name:UIApplicationWillResignActiveNotification
             object:nil];
}

- (void)dealloc {
    [[NSNotificationCenter defaultCenter] removeObserver:self];
}

- (UIStatusBarStyle)preferredStatusBarStyle {
    return UIStatusBarStyleLightContent;
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    if (!self.started) {
        self.started = YES;
        [self.client start];
    }
}

- (void)viewWillDisappear:(BOOL)animated {
    [super viewWillDisappear:animated];
    [self.client stop];
}

- (void)appDidBecomeActive:(NSNotification *)note {
    if (self.isViewLoaded && self.view.window) [self.client start];
}

- (void)appWillResignActive:(NSNotification *)note {
    [self.client stop];
}

// ---------------------------------------------------------------------------

- (void)buildHeader {
    self.wordmark = [[UILabel alloc] initWithFrame:CGRectZero];
    self.wordmark.attributedText = [Theme tracked:@"MLESP"
                                             font:[Theme display:34]
                                            color:[Theme text]
                                         tracking:2.0];
    [self.view addSubview:self.wordmark];

    self.strap = [[UILabel alloc] initWithFrame:CGRectZero];
    self.strap.attributedText = [Theme tracked:@"iOS FIELD RADAR"
                                          font:[Theme mono:8.5]
                                         color:[Theme signal]
                                      tracking:2.2];
    [self.view addSubview:self.strap];

    self.pill = [[StatusPill alloc] initWithFrame:CGRectZero];
    [self.view addSubview:self.pill];

    self.headerRule = [[UIView alloc] initWithFrame:CGRectZero];
    self.headerRule.backgroundColor = [Theme line];
    [self.view addSubview:self.headerRule];
}

- (void)buildBody {
    self.scroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
    self.scroll.backgroundColor = [UIColor clearColor];
    self.scroll.showsVerticalScrollIndicator = NO;
    self.scroll.alwaysBounceVertical = NO;
    self.scroll.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    [self.view addSubview:self.scroll];

    self.content = [[UIView alloc] initWithFrame:CGRectZero];
    [self.scroll addSubview:self.content];

    self.radar = [[RadarView alloc] initWithFrame:CGRectZero];
    self.radar.mode = RadarModeOffline;
    [self.content addSubview:self.radar];

    self.telemetry = [[TelemetryView alloc] initWithCaptions:@[
        @"LINK", @"TARGET PID", @"ENTITIES", @"MODE"
    ]];
    [self.content addSubview:self.telemetry];
    self.mLink     = self.telemetry.metrics[0];
    self.mTarget   = self.telemetry.metrics[1];
    self.mContacts = self.telemetry.metrics[2];
    self.mMode     = self.telemetry.metrics[3];

    self.logCaption = [[UILabel alloc] initWithFrame:CGRectZero];
    self.logCaption.attributedText = [Theme tracked:@"EVENT LOG"
                                               font:[Theme mono:8.5]
                                              color:[Theme faint]
                                           tracking:1.4];
    [self.content addSubview:self.logCaption];

    self.logLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.logLabel.numberOfLines = 4;
    self.logLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.content addSubview:self.logLabel];

    self.retry = [UIButton buttonWithType:UIButtonTypeCustom];
    self.retry.backgroundColor = [Theme signal];
    self.retry.layer.cornerRadius = 2.0f;
    self.retry.accessibilityLabel = @"Reconnect to the MLESP daemon";
    [self.retry setAttributedTitle:[Theme tracked:@"RECONNECT LINK"
                                             font:[Theme label:13]
                                            color:[Theme ink]
                                         tracking:1.8]
                          forState:UIControlStateNormal];
    [self.retry addTarget:self action:@selector(retryDown)
         forControlEvents:UIControlEventTouchDown];
    [self.retry addTarget:self action:@selector(retryUp)
         forControlEvents:UIControlEventTouchUpOutside | UIControlEventTouchCancel];
    [self.retry addTarget:self action:@selector(retryPressed)
         forControlEvents:UIControlEventTouchUpInside];
    [self.content addSubview:self.retry];

    self.footer = [[UILabel alloc] initWithFrame:CGRectZero];
    NSString *version = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    if (!version) version = @"0.0";
    self.footer.attributedText = [Theme tracked:
        [NSString stringWithFormat:@"com.mlesp.ios v%@  ·  LOOPBACK 28960", version]
                                            font:[Theme mono:8]
                                           color:[Theme faint]
                                        tracking:0.6];
    [self.content addSubview:self.footer];

    [self renderLog];
}

- (void)buildClient {
    self.client = [[DaemonClient alloc] init];

    __weak typeof(self) weakSelf = self;
    self.client.statusHandler = ^(MLESPLinkState state, NSString *status, NSString *detail) {
        [weakSelf applyState:state status:status detail:detail];
    };
    self.client.frameHandler = ^(NSArray<MLESPDot *> *dots, BOOL discovering, uint64_t pid) {
        [weakSelf applyFrame:dots discovering:discovering pid:pid];
    };
}

// ---------------------------------------------------------------------------

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];

    UIEdgeInsets safe = self.view.safeAreaInsets;
    CGFloat w = CGRectGetWidth(self.view.bounds);
    CGFloat h = CGRectGetHeight(self.view.bounds);

    CGFloat headerTop = safe.top + 6;
    self.wordmark.frame = CGRectMake(MLGutter, headerTop, 210, 40);
    self.strap.frame = CGRectMake(MLGutter + 1, headerTop + 37, 240, 12);

    CGSize pillSize = [self.pill sizeThatFits:CGSizeZero];
    CGFloat pillW = MIN(pillSize.width, 128);
    self.pill.frame = CGRectMake(w - MLGutter - pillW, headerTop + 13, pillW, 24);

    CGFloat headerBottom = safe.top + 62;
    self.headerRule.frame = CGRectMake(0, headerBottom, w, 1.0f / UIScreen.mainScreen.scale);

    CGFloat scrollTop = headerBottom + 1;
    self.scroll.frame = CGRectMake(0, scrollTop, w, h - scrollTop);
    self.scroll.contentInset = UIEdgeInsetsMake(0, 0, safe.bottom + MLSpace3, 0);
    self.scroll.scrollIndicatorInsets = self.scroll.contentInset;

    CGFloat cw = w - MLGutter * 2;
    CGFloat y = MLSpace4;

    self.radar.frame = CGRectMake(MLGutter, y, cw, cw);
    y += cw + MLSpace4;

    self.telemetry.frame = CGRectMake(MLGutter, y, cw, 112);
    y += 112 + MLSpace5;

    self.logCaption.frame = CGRectMake(MLGutter, y, cw, 12);
    y += 16;

    self.logLabel.frame = CGRectMake(MLGutter, y, cw, 64);
    y += 64 + MLSpace5;

    self.retry.frame = CGRectMake(MLGutter, y, cw, 50);
    y += 50 + MLSpace4;

    self.footer.frame = CGRectMake(MLGutter, y, cw, 12);
    y += 12 + MLSpace5;

    self.content.frame = CGRectMake(0, 0, w, y);
    self.scroll.contentSize = CGSizeMake(w, y);
}

// ---------------------------------------------------------------------------

- (void)applyState:(MLESPLinkState)state
            status:(NSString *)status
            detail:(NSString *)detail {
    self.linkState = state;

    UIColor *color = [Theme faint];
    BOOL pulse = NO;
    switch (state) {
        case MLESPLinkStateOffline:
            color = [Theme threat];
            break;
        case MLESPLinkStateConnecting:
            color = [Theme neutral];
            pulse = YES;
            break;
        case MLESPLinkStateLinked:
            color = [Theme ally];
            break;
        case MLESPLinkStateAttached:
            color = [Theme signal];
            pulse = YES;
            break;
        case MLESPLinkStateStreaming:
            color = [Theme signal];
            break;
    }
    [self.pill setText:status color:color pulsing:pulse];

    switch (state) {
        case MLESPLinkStateOffline:
            self.radar.mode = RadarModeOffline;
            self.radar.dots = @[];
            [self.mLink setValueText:@"DOWN" color:[Theme threat]];
            [self.mTarget setValueText:@"—" color:[Theme faint]];
            [self.mContacts setValueText:@"0" color:[Theme faint]];
            [self.mMode setValueText:@"OFF" color:[Theme faint]];
            self.lastFrameCount = 0;
            break;

        case MLESPLinkStateConnecting:
            self.radar.mode = RadarModeOffline;
            self.radar.dots = @[];
            [self.mLink setValueText:@"DIAL" color:[Theme neutral]];
            [self.mTarget setValueText:@"—" color:[Theme faint]];
            [self.mMode setValueText:@"WAIT" color:[Theme neutral]];
            break;

        case MLESPLinkStateLinked:
            self.radar.mode = RadarModeWaiting;
            self.radar.dots = @[];
            [self.mLink setValueText:@"UP" color:[Theme ally]];
            [self.mTarget setValueText:@"—" color:[Theme faint]];
            [self.mContacts setValueText:@"0" color:[Theme faint]];
            [self.mMode setValueText:@"IDLE" color:[Theme ally]];
            self.lastFrameCount = 0;
            break;

        case MLESPLinkStateAttached:
            self.radar.mode = RadarModeScanning;
            [self.mLink setValueText:@"UP" color:[Theme ally]];
            [self.mMode setValueText:@"SCAN" color:[Theme signal]];
            break;

        case MLESPLinkStateStreaming:
            self.radar.mode = RadarModeLive;
            [self.mLink setValueText:@"UP" color:[Theme ally]];
            [self.mMode setValueText:@"LIVE" color:[Theme signal]];
            break;
    }

    [self appendLog:[NSString stringWithFormat:@"%@  %@", status, detail]];
}

- (void)applyFrame:(NSArray<MLESPDot *> *)dots
       discovering:(BOOL)discovering
               pid:(uint64_t)pid {
    if (self.linkState == MLESPLinkStateOffline ||
        self.linkState == MLESPLinkStateLinked ||
        self.linkState == MLESPLinkStateConnecting) return;

    self.radar.dots = dots;

    NSUInteger count = dots.count;
    [self.mContacts setValueText:[NSString stringWithFormat:@"%lu", (unsigned long)count]
                           color:count ? [Theme signal] : [Theme faint]];

    if (pid != 0) {
        [self.mTarget setValueText:[NSString stringWithFormat:@"%llu",
                                    (unsigned long long)pid]
                             color:[Theme text]];
    }

    BOOL pillChanged = NO;
    if (discovering) {
        pillChanged = (self.linkState != MLESPLinkStateAttached ||
                       self.radar.mode != RadarModeScanning);
        self.linkState = MLESPLinkStateAttached;
        self.radar.mode = RadarModeScanning;
        [self.mMode setValueText:@"SCAN" color:[Theme signal]];
        if (pillChanged)
            [self.pill setText:@"SCANNING" color:[Theme signal] pulsing:YES];
    } else if (count > 0) {
        pillChanged = (self.linkState != MLESPLinkStateStreaming);
        self.linkState = MLESPLinkStateStreaming;
        self.radar.mode = RadarModeLive;
        [self.mMode setValueText:@"LIVE" color:[Theme signal]];
        if (pillChanged)
            [self.pill setText:@"LIVE" color:[Theme signal] pulsing:NO];
    } else {
        pillChanged = (self.linkState != MLESPLinkStateAttached);
        self.linkState = MLESPLinkStateAttached;
        self.radar.mode = RadarModeLive;
        [self.mMode setValueText:@"LIVE" color:[Theme dim]];
        if (pillChanged)
            [self.pill setText:@"ATTACHED" color:[Theme signal] pulsing:NO];
    }

    if (self.lastFrameCount == 0 && count > 0) {
        [self appendLog:[NSString stringWithFormat:@"first frame · %lu entities",
                         (unsigned long)count]];
    } else if (self.lastFrameCount > 0 && count == 0) {
        [self appendLog:@"frame cleared"];
    }
    self.lastFrameCount = count;
}

// ---------------------------------------------------------------------------

- (void)appendLog:(NSString *)detail {
    if (detail.length == 0) return;
    if (self.lastDetail && [detail isEqualToString:self.lastDetail]) return;
    self.lastDetail = detail;

    NSString *line = [NSString stringWithFormat:@"%@  %@",
                      [self.clock stringFromDate:[NSDate date]], detail];
    [self.logLines insertObject:line atIndex:0];
    while (self.logLines.count > 4) [self.logLines removeLastObject];
    [self renderLog];
}

- (void)renderLog {
    NSMutableParagraphStyle *ps = [NSMutableParagraphStyle new];
    ps.lineSpacing = 3.0;

    NSString *joined = self.logLines.count
        ? [self.logLines componentsJoinedByString:@"\n"]
        : @"--:--:--  waiting for link";

    self.logLabel.attributedText = [[NSAttributedString alloc] initWithString:joined
        attributes:@{
            NSFontAttributeName: [Theme mono:9.5],
            NSForegroundColorAttributeName: [Theme dim],
            NSParagraphStyleAttributeName: ps,
        }];
}

// ---------------------------------------------------------------------------

- (void)retryDown {
    [self animateRetryPressed:YES];
}

- (void)retryUp {
    [self animateRetryPressed:NO];
}

- (void)animateRetryPressed:(BOOL)pressed {
    if (UIAccessibilityIsReduceMotionEnabled()) {
        self.retry.backgroundColor = pressed ? [Theme signalDim] : [Theme signal];
        return;
    }
    [UIView animateWithDuration:0.12
                          delay:0
                        options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionCurveEaseOut
                     animations:^{
        self.retry.transform = pressed ? CGAffineTransformMakeScale(0.985f, 0.985f)
                                       : CGAffineTransformIdentity;
        self.retry.backgroundColor = pressed ? [Theme signalDim] : [Theme signal];
    } completion:nil];
}

- (void)retryPressed {
    [self retryUp];
    [self appendLog:@"manual reconnect"];
    [self.client stop];
    [self.client start];
}

@end
