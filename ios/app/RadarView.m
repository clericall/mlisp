// ios/app/RadarView.m
//
// Top-down 112 × 112 world-unit grid, same bounds and red-team 180° flip as
// the PC radar. No map artwork: the daemon only speaks world coordinates, so
// the panel stays honest about what it knows.

#import "RadarView.h"
#import "Theme.h"

static const CGFloat kWorldHalf = 56.0f;   // map is -56..56 on both axes
static const CGFloat kWorldSpan = kWorldHalf * 2.0f;

@implementation RadarView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.backgroundColor = [Theme panel];
        self.opaque = YES;
        self.contentMode = UIViewContentModeRedraw;
        _dots = @[];
        _teamRotate = YES;
        _mode = RadarModeOffline;
        self.isAccessibilityElement = YES;
        self.accessibilityLabel = @"Radar. No link to the daemon.";
    }
    return self;
}

- (void)setDots:(NSArray<MLESPDot *> *)dots {
    _dots = [dots copy];
    [self updateAccessibility];
    [self setNeedsDisplay];
}

- (void)setMode:(RadarMode)mode {
    _mode = mode;
    [self updateAccessibility];
    [self setNeedsDisplay];
}

- (void)updateAccessibility {
    if (self.mode == RadarModeOffline) {
        self.accessibilityLabel = @"Radar. Daemon offline.";
        return;
    }

    NSUInteger allies = 0, enemies = 0;
    for (MLESPDot *d in self.dots) {
        if (d.flags & 1u) continue;
        if (d.camp == 1) allies++;
        else if (d.camp == 2) enemies++;
    }

    if (self.dots.count == 0) {
        if (self.mode == RadarModeScanning) {
            self.accessibilityLabel = @"Radar. Discovering offsets, no contacts yet.";
        } else if (self.mode == RadarModeWaiting) {
            self.accessibilityLabel = @"Radar. Waiting for Mobile Legends to start.";
        } else {
            self.accessibilityLabel = @"Radar. No contacts in the current frame.";
        }
    } else {
        self.accessibilityLabel = [NSString stringWithFormat:
            @"Radar. %lu contacts. %lu allies, %lu enemies.",
            (unsigned long)self.dots.count,
            (unsigned long)allies, (unsigned long)enemies];
    }
}

// ---------------------------------------------------------------------------

- (void)drawRect:(CGRect)rect {
    CGContextRef ctx = UIGraphicsGetCurrentContext();
    if (!ctx) return;

    const CGFloat w = CGRectGetWidth(self.bounds);
    const CGFloat h = CGRectGetHeight(self.bounds);

    [self drawBackground:ctx width:w height:h];

    const CGFloat side = MIN(w - 28.0f, h - 44.0f);
    const CGRect map = CGRectMake((w - side) * 0.5f, 30.0f, side, side);

    [self drawHeaderForWidth:w];
    [self drawGrid:ctx map:map];
    [self drawContacts:ctx map:map];
    [self drawEmptyState:ctx map:map];

    CGContextSetStrokeColorWithColor(ctx, [Theme line].CGColor);
    CGContextSetLineWidth(ctx, 1.0f / UIScreen.mainScreen.scale);
    CGContextStrokeRect(ctx, map);
}

- (void)drawBackground:(CGContextRef)ctx width:(CGFloat)w height:(CGFloat)h {
    CGContextSetFillColorWithColor(ctx, [Theme panel].CGColor);
    CGContextFillRect(ctx, self.bounds);

    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGFloat comps[] = {
        0.075f, 0.106f, 0.086f, 1.0f,
        0.027f, 0.039f, 0.031f, 1.0f,
    };
    CGGradientRef gradient = CGGradientCreateWithColorComponents(space, comps, NULL, 2);
    if (gradient) {
        CGPoint center = CGPointMake(w * 0.5f, h * 0.46f);
        CGContextDrawRadialGradient(ctx, gradient, center, 0,
                                    center, MAX(w, h) * 0.72f,
                                    kCGGradientDrawsAfterEndLocation);
        CGGradientRelease(gradient);
    }
    CGColorSpaceRelease(space);
}

- (void)drawHeaderForWidth:(CGFloat)w {
    NSDictionary *meta = @{
        NSFontAttributeName: [Theme mono:8.5],
        NSForegroundColorAttributeName: [Theme faint],
        NSKernAttributeName: @(1.1),
    };
    [@"TACTICAL GRID" drawAtPoint:CGPointMake(14, 11) withAttributes:meta];

    NSDictionary *size = @{
        NSFontAttributeName: [Theme mono:8.5],
        NSForegroundColorAttributeName: [Theme faint],
        NSKernAttributeName: @(0.8),
    };
    NSString *span = @"112 × 112";
    CGSize ss = [span sizeWithAttributes:size];
    [span drawAtPoint:CGPointMake(w - 14 - ss.width, 11) withAttributes:size];

    // compass mark at the top edge: letter above a short tick
    [@"N" drawAtPoint:CGPointMake(w * 0.5f - 2.5f, 1)
       withAttributes:@{
           NSFontAttributeName: [Theme monoMedium:8],
           NSForegroundColorAttributeName: [[Theme faint] colorWithAlphaComponent:0.9f],
       }];

    CGContextRef ctx = UIGraphicsGetCurrentContext();
    CGContextSetStrokeColorWithColor(ctx, [[Theme dim] colorWithAlphaComponent:0.7f].CGColor);
    CGContextSetLineWidth(ctx, 1.0f);
    CGContextMoveToPoint(ctx, w * 0.5f, 24);
    CGContextAddLineToPoint(ctx, w * 0.5f, 28);
    CGContextStrokePath(ctx);
}

- (void)drawGrid:(CGContextRef)ctx map:(CGRect)map {
    const CGFloat step = map.size.width / 8.0f;
    CGContextSaveGState(ctx);
    CGContextClipToRect(ctx, map);

    CGContextSetLineWidth(ctx, 1.0f / UIScreen.mainScreen.scale);
    CGContextSetStrokeColorWithColor(ctx, [[Theme line] colorWithAlphaComponent:0.85f].CGColor);

    for (int i = 1; i < 8; ++i) {
        CGFloat x = map.origin.x + step * i;
        CGFloat y = map.origin.y + step * i;
        CGContextMoveToPoint(ctx, x, map.origin.y);
        CGContextAddLineToPoint(ctx, x, CGRectGetMaxY(map));
        CGContextMoveToPoint(ctx, map.origin.x, y);
        CGContextAddLineToPoint(ctx, CGRectGetMaxX(map), y);
    }
    CGContextStrokePath(ctx);

    // centre axes, a touch brighter than the rest
    CGContextSetStrokeColorWithColor(ctx, [[Theme line] colorWithAlphaComponent:1.0f].CGColor);
    CGContextMoveToPoint(ctx, CGRectGetMidX(map), map.origin.y);
    CGContextAddLineToPoint(ctx, CGRectGetMidX(map), CGRectGetMaxY(map));
    CGContextMoveToPoint(ctx, map.origin.x, CGRectGetMidY(map));
    CGContextAddLineToPoint(ctx, CGRectGetMaxX(map), CGRectGetMidY(map));
    CGContextStrokePath(ctx);

    // two dashed range rings
    CGContextSetStrokeColorWithColor(ctx, [[Theme dim] colorWithAlphaComponent:0.22f].CGColor);
    CGFloat dash[] = { 2, 4 };
    CGContextSetLineDash(ctx, 0, dash, 2);
    for (int i = 1; i <= 2; ++i) {
        CGFloat r = map.size.width * (i == 1 ? 0.24f : 0.42f);
        CGContextAddEllipseInRect(ctx, CGRectMake(CGRectGetMidX(map) - r,
                                                 CGRectGetMidY(map) - r, r * 2, r * 2));
        CGContextStrokePath(ctx);
    }
    CGContextSetLineDash(ctx, 0, NULL, 0);

    // crosshair
    CGFloat cx = CGRectGetMidX(map), cy = CGRectGetMidY(map);
    CGContextSetStrokeColorWithColor(ctx, [[Theme signal] colorWithAlphaComponent:0.32f].CGColor);
    CGContextMoveToPoint(ctx, cx - 9, cy);
    CGContextAddLineToPoint(ctx, cx - 3, cy);
    CGContextMoveToPoint(ctx, cx + 3, cy);
    CGContextAddLineToPoint(ctx, cx + 9, cy);
    CGContextMoveToPoint(ctx, cx, cy - 9);
    CGContextAddLineToPoint(ctx, cx, cy - 3);
    CGContextMoveToPoint(ctx, cx, cy + 3);
    CGContextAddLineToPoint(ctx, cx, cy + 9);
    CGContextStrokePath(ctx);

    CGContextRestoreGState(ctx);

    NSDictionary *scale = @{
        NSFontAttributeName: [Theme mono:8],
        NSForegroundColorAttributeName: [[Theme faint]],
        NSKernAttributeName: @(0.6),
    };
    [@"GRID 14 M" drawAtPoint:CGPointMake(14, CGRectGetMaxY(map) + 3)
              withAttributes:scale];
}

- (void)drawContacts:(CGContextRef)ctx map:(CGRect)map {
    if (self.dots.count == 0) return;

    uint32_t selfCamp = 0;
    BOOL haveSelf = NO;
    for (MLESPDot *d in self.dots) {
        if (d.flags & 1u) {
            selfCamp = d.camp;
            haveSelf = YES;
            break;
        }
    }
    BOOL flip = self.teamRotate && haveSelf && selfCamp == 2;

    NSMutableArray<MLESPDot *> *ordered = [NSMutableArray arrayWithCapacity:self.dots.count];
    for (MLESPDot *d in self.dots) if (!(d.flags & 1u)) [ordered addObject:d];
    for (MLESPDot *d in self.dots) if (d.flags & 1u) [ordered addObject:d];

    CGContextSaveGState(ctx);
    CGContextClipToRect(ctx, map);

    for (MLESPDot *d in ordered) {
        if (d.x == 0.0f && d.z == 0.0f) continue;
        if (d.hpMax > 0 && d.hp == 0) continue;
        if (d.x < -kWorldHalf * 1.5f || d.x > kWorldHalf * 1.5f) continue;
        if (d.z < -kWorldHalf * 1.5f || d.z > kWorldHalf * 1.5f) continue;

        CGFloat fx = (d.x + kWorldHalf) / kWorldSpan;
        CGFloat fz = (d.z + kWorldHalf) / kWorldSpan;
        CGFloat px = map.origin.x + fx * map.size.width;
        CGFloat py = CGRectGetMaxY(map) - fz * map.size.height;

        if (flip) {
            px = 2.0f * CGRectGetMidX(map) - px;
            py = 2.0f * CGRectGetMidY(map) - py;
        }
        if (!CGRectContainsPoint(CGRectInset(map, -8, -8), CGPointMake(px, py))) continue;

        BOOL local = (d.flags & 1u) != 0;
        UIColor *fill = d.camp == 1 ? [Theme ally]
                       : d.camp == 2 ? [Theme threat]
                                     : [Theme neutral];
        CGFloat radius = local ? 7.0f : 4.5f;

        CGContextSetFillColorWithColor(ctx, fill.CGColor);
        CGContextFillEllipseInRect(ctx, CGRectMake(px - radius, py - radius,
                                                   radius * 2, radius * 2));

        CGContextSetLineWidth(ctx, local ? 2.0f : 1.0f);
        CGContextSetStrokeColorWithColor(ctx,
            (local ? [UIColor whiteColor] : [[Theme ink] colorWithAlphaComponent:0.9f]).CGColor);
        CGContextStrokeEllipseInRect(ctx, CGRectMake(px - radius, py - radius,
                                                     radius * 2, radius * 2));

        if (d.heroId != 0) {
            NSString *hid = [NSString stringWithFormat:@"%u", d.heroId];
            NSDictionary *attrs = @{
                NSFontAttributeName: [Theme mono:8],
                NSForegroundColorAttributeName: [[Theme dim] colorWithAlphaComponent:0.95f],
            };
            CGSize hs = [hid sizeWithAttributes:attrs];
            [hid drawAtPoint:CGPointMake(px - hs.width * 0.5f, py + radius + 3)
              withAttributes:attrs];
        }
    }

    CGContextRestoreGState(ctx);
}

- (void)drawEmptyState:(CGContextRef)ctx map:(CGRect)map {
    if (self.dots.count > 0) return;

    NSString *title = @"NO CONTACTS";
    NSString *line  = @"daemon returned an empty frame";
    UIColor *tint   = [Theme faint];

    if (self.mode == RadarModeOffline) {
        title = @"NO LINK";
        line  = @"mlespd is not answering on :28960";
        tint  = [Theme threat];
    } else if (self.mode == RadarModeWaiting) {
        title = @"NO TARGET";
        line  = @"start Mobile Legends to attach";
        tint  = [Theme ally];
    } else if (self.mode == RadarModeScanning) {
        title = @"DISCOVERING";
        line  = @"offset scan running on the daemon";
        tint  = [Theme signal];
    }

    NSMutableParagraphStyle *ps = [NSMutableParagraphStyle new];
    ps.alignment = NSTextAlignmentCenter;

    CGRect titleRect = CGRectMake(map.origin.x, CGRectGetMidY(map) - 22,
                                  map.size.width, 18);
    [title drawInRect:titleRect withAttributes:@{
        NSFontAttributeName: [Theme monoMedium:10],
        NSForegroundColorAttributeName: [tint colorWithAlphaComponent:0.9f],
        NSKernAttributeName: @(1.6),
        NSParagraphStyleAttributeName: ps,
    }];

    CGRect lineRect = CGRectMake(map.origin.x, CGRectGetMidY(map) + 2,
                                 map.size.width, 16);
    [line drawInRect:lineRect withAttributes:@{
        NSFontAttributeName: [Theme mono:8.5],
        NSForegroundColorAttributeName: [[Theme faint] colorWithAlphaComponent:0.9f],
        NSParagraphStyleAttributeName: ps,
    }];
}

@end
