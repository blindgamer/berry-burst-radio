// Berry Burst Radio — draws the app icon (a raspberry wearing headphones, with music notes around
// it) and writes the Mac iconset, the Windows .ico and a large preview PNG.
//   make_icon OUTDIR   ->  OUTDIR/BerryBurstRadio.iconset/*, OUTDIR/BerryBurstRadio.ico, OUTDIR/BerryBurstRadio-1024.png
#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

static CGColorRef rgb(int hex, CGFloat a = 1.0) {
  return (CGColorRef)CFAutorelease(
      CGColorCreateSRGB(((hex >> 16) & 255) / 255.0, ((hex >> 8) & 255) / 255.0, (hex & 255) / 255.0, a));
}

static CGGradientRef grad(NSArray* colors, const CGFloat* locs) {
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGGradientRef g = CGGradientCreateWithColors(cs, (__bridge CFArrayRef)colors, locs);
  CGColorSpaceRelease(cs);
  return (CGGradientRef)CFAutorelease(g);
}

#define C(hex) ((__bridge id)rgb(hex))
#define CA(hex, a) ((__bridge id)rgb(hex, a))

static CGPathRef autoPath(CGPathRef p) { return (CGPathRef)CFAutorelease(p); }

// ---- pieces -------------------------------------------------------------------------------------

static void drupelet(CGContextRef ctx, CGFloat x, CGFloat y, CGFloat r) {
  CGContextSaveGState(ctx);
  CGContextAddEllipseInRect(ctx, CGRectMake(x - r, y - r, 2 * r, 2 * r));
  CGContextClip(ctx);
  CGFloat locs[] = {0, 0.5, 1};
  CGContextDrawRadialGradient(ctx, grad(@[ C(0xFFA3C0), C(0xE8295F), C(0x9A0E3C) ], locs), CGPointMake(x - r * 0.32, y - r * 0.38), 0,
                              CGPointMake(x, y), r * 1.05, kCGGradientDrawsAfterEndLocation);
  CGContextRestoreGState(ctx);
  CGContextSetFillColorWithColor(ctx, rgb(0xFFFFFF, 0.72));
  CGContextFillEllipseInRect(ctx, CGRectMake(x - r * 0.55, y - r * 0.62, r * 0.38, r * 0.25));
  CGContextSetStrokeColorWithColor(ctx, rgb(0x6A0828, 0.45));
  CGContextSetLineWidth(ctx, 2.4);
  CGContextStrokeEllipseInRect(ctx, CGRectMake(x - r, y - r, 2 * r, 2 * r));
}

static void leaf(CGContextRef ctx, CGFloat cx, CGFloat cy, CGFloat angleDeg, CGFloat len, CGFloat width) {
  CGFloat a = angleDeg * M_PI / 180.0, dx = std::cos(a), dy = std::sin(a), px = -dy, py = dx;
  CGPoint tip = CGPointMake(cx + dx * len, cy + dy * len);
  CGMutablePathRef p = CGPathCreateMutable();
  CGPathMoveToPoint(p, NULL, cx, cy);
  CGPathAddQuadCurveToPoint(p, NULL, cx + dx * len * 0.45 + px * width, cy + dy * len * 0.45 + py * width, tip.x, tip.y);
  CGPathAddQuadCurveToPoint(p, NULL, cx + dx * len * 0.45 - px * width, cy + dy * len * 0.45 - py * width, cx, cy);
  CGPathCloseSubpath(p);
  CGContextSaveGState(ctx);
  CGContextAddPath(ctx, p);
  CGContextClip(ctx);
  CGFloat locs[] = {0, 1};
  CGContextDrawLinearGradient(ctx, grad(@[ C(0x23843B), C(0x86E37F) ], locs), CGPointMake(cx, cy), tip,
                              kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation);
  CGContextRestoreGState(ctx);
  CGContextSetStrokeColorWithColor(ctx, rgb(0x17602A, 0.55));
  CGContextSetLineWidth(ctx, 3);
  CGContextMoveToPoint(ctx, cx, cy);
  CGContextAddLineToPoint(ctx, cx + dx * len * 0.78, cy + dy * len * 0.78);
  CGContextStrokePath(ctx);
  CGPathRelease(p);
}

static void roundRect(CGContextRef ctx, CGRect r, CGFloat radius) {
  CGContextAddPath(ctx, autoPath(CGPathCreateWithRoundedRect(r, radius, radius, NULL)));
}

static void earCup(CGContextRef ctx, CGFloat cx, bool left, CGFloat s) {
  CGRect shell = CGRectMake(cx - 62, 476, 124, 230);
  // cushion against the berry
  CGRect cushion = left ? CGRectMake(cx + 40, 498, 38, 186) : CGRectMake(cx - 78, 498, 38, 186);
  CGContextSetFillColorWithColor(ctx, rgb(0x4A4D66));
  roundRect(ctx, cushion, 19);
  CGContextFillPath(ctx);
  // shell
  CGContextSaveGState(ctx);
  CGContextSetShadowWithColor(ctx, CGSizeMake(0, -5 * s), 10 * s, rgb(0x000000, 0.35));
  CGContextSetFillColorWithColor(ctx, rgb(0x2A2B3A));
  roundRect(ctx, shell, 58);
  CGContextFillPath(ctx);
  CGContextRestoreGState(ctx);
  // golden face
  CGRect face = CGRectInset(shell, 17, 24);
  face.origin.x += left ? -5 : 5;
  CGContextSaveGState(ctx);
  roundRect(ctx, face, 42);
  CGContextClip(ctx);
  CGFloat locs[] = {0, 1};
  CGContextDrawLinearGradient(ctx, grad(@[ C(0xFFE27D), C(0xFF9A1F) ], locs), CGPointMake(0, CGRectGetMinY(face)),
                              CGPointMake(0, CGRectGetMaxY(face)), 0);
  CGContextRestoreGState(ctx);
  // shine on the shell
  CGContextSetStrokeColorWithColor(ctx, rgb(0xFFFFFF, 0.18));
  CGContextSetLineWidth(ctx, 5);
  roundRect(ctx, CGRectInset(shell, 4, 4), 54);
  CGContextStrokePath(ctx);
}

// One eighth note (or two beamed ones); the first note head sits at (x, y).
static void note(CGContextRef ctx, CGFloat x, CGFloat y, CGFloat k, CGFloat rotDeg, bool beamed, int color, CGFloat s) {
  CGContextSaveGState(ctx);
  CGContextTranslateCTM(ctx, x, y);
  CGContextRotateCTM(ctx, rotDeg * M_PI / 180.0);
  CGContextScaleCTM(ctx, k, k);
  CGContextSetShadowWithColor(ctx, CGSizeMake(0, -4 * s), 9 * s, rgb(0x14082E, 0.45));
  CGContextBeginTransparencyLayer(ctx, NULL);
  CGContextSetFillColorWithColor(ctx, rgb(color));
  auto head = [&](CGFloat hx, CGFloat hy) {
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, hx, hy);
    CGContextRotateCTM(ctx, -24 * M_PI / 180.0);
    CGContextFillEllipseInRect(ctx, CGRectMake(-31, -22, 62, 44));
    CGContextRestoreGState(ctx);
  };
  head(0, 0);
  CGContextFillRect(ctx, CGRectMake(20, -152, 11, 150));
  if (beamed) {
    head(92, -22);
    CGContextFillRect(ctx, CGRectMake(112, -174, 11, 150));
    CGContextMoveToPoint(ctx, 20, -152);
    CGContextAddLineToPoint(ctx, 123, -174);
    CGContextAddLineToPoint(ctx, 123, -142);
    CGContextAddLineToPoint(ctx, 20, -120);
    CGContextClosePath(ctx);
    CGContextFillPath(ctx);
  } else {
    CGContextMoveToPoint(ctx, 26, -152);
    CGContextAddCurveToPoint(ctx, 36, -116, 86, -106, 74, -64);
    CGContextAddCurveToPoint(ctx, 70, -88, 46, -100, 28, -104);
    CGContextClosePath(ctx);
    CGContextFillPath(ctx);
  }
  CGContextEndTransparencyLayer(ctx);
  CGContextRestoreGState(ctx);
}

// ---- the icon -----------------------------------------------------------------------------------

static void drawIcon(CGContextRef ctx, int N) {
  CGFloat s = N / 1024.0;
  CGContextSaveGState(ctx);
  CGContextTranslateCTM(ctx, 0, N);
  CGContextScaleCTM(ctx, s, -s);  // a 1024 grid with y pointing down
  CGContextSetLineCap(ctx, kCGLineCapRound);
  CGContextSetLineJoin(ctx, kCGLineJoinRound);

  CGPathRef tile = autoPath(CGPathCreateWithRoundedRect(CGRectMake(100, 100, 824, 824), 185, 185, NULL));
  CGContextSaveGState(ctx);
  CGContextSetShadowWithColor(ctx, CGSizeMake(0, -10 * s), 24 * s, rgb(0x000000, 0.32));
  CGContextAddPath(ctx, tile);
  CGContextSetFillColorWithColor(ctx, rgb(0x2A1262));
  CGContextFillPath(ctx);
  CGContextRestoreGState(ctx);

  CGContextSaveGState(ctx);
  CGContextAddPath(ctx, tile);
  CGContextClip(ctx);
  CGFloat l2[] = {0, 1};
  CGContextDrawRadialGradient(ctx, grad(@[ C(0x9A57F2), C(0x2A1262) ], l2), CGPointMake(512, 440), 0, CGPointMake(512, 520), 660,
                              kCGGradientDrawsAfterEndLocation);
  // burst rays
  CGPoint o = CGPointMake(512, 560);
  const int rays = 24;
  CGContextSetFillColorWithColor(ctx, rgb(0xFFFFFF, 0.065));
  for (int i = 0; i < rays; i += 2) {
    CGFloat a0 = i * 2 * M_PI / rays, a1 = (i + 1) * 2 * M_PI / rays;
    CGContextMoveToPoint(ctx, o.x, o.y);
    CGContextAddLineToPoint(ctx, o.x + 900 * std::cos(a0), o.y + 900 * std::sin(a0));
    CGContextAddLineToPoint(ctx, o.x + 900 * std::cos(a1), o.y + 900 * std::sin(a1));
    CGContextClosePath(ctx);
  }
  CGContextFillPath(ctx);
  // pink glow behind the berry
  CGContextDrawRadialGradient(ctx, grad(@[ CA(0xFF5FA2, 0.5), CA(0xFF5FA2, 0.0) ], l2), CGPointMake(512, 590), 0, CGPointMake(512, 590), 380, 0);
  // shadow under the berry
  CGContextSaveGState(ctx);
  CGContextTranslateCTM(ctx, 512, 872);
  CGContextScaleCTM(ctx, 1, 0.16);
  CGContextDrawRadialGradient(ctx, grad(@[ CA(0x12062B, 0.55), CA(0x12062B, 0.0) ], l2), CGPointZero, 0, CGPointZero, 240, 0);
  CGContextRestoreGState(ctx);

  // Raspberry body
  CGMutablePathRef body = CGPathCreateMutable();
  CGPathMoveToPoint(body, NULL, 512, 368);
  CGPathAddCurveToPoint(body, NULL, 690, 352, 792, 452, 774, 572);
  CGPathAddCurveToPoint(body, NULL, 758, 700, 616, 836, 512, 866);
  CGPathAddCurveToPoint(body, NULL, 408, 836, 266, 700, 250, 572);
  CGPathAddCurveToPoint(body, NULL, 232, 452, 334, 352, 512, 368);
  CGPathCloseSubpath(body);
  // drupelets cover the whole body, so its edge is all bumps; the dark fill only shows between them
  CGAffineTransform shrink = CGAffineTransformMakeTranslation(512, 600);
  shrink = CGAffineTransformScale(shrink, 0.95, 0.96);
  shrink = CGAffineTransformTranslate(shrink, -512, -600);
  CGPathRef inner = CGPathCreateCopyByTransformingPath(body, &shrink);
  CGAffineTransform fillShrink = CGAffineTransformMakeTranslation(512, 600);
  fillShrink = CGAffineTransformScale(fillShrink, 0.88, 0.9);
  fillShrink = CGAffineTransformTranslate(fillShrink, -512, -600);
  CGPathRef fill = CGPathCreateCopyByTransformingPath(body, &fillShrink);
  CGContextAddPath(ctx, fill);
  CGContextSetFillColorWithColor(ctx, rgb(0x7A0D34));
  CGContextFillPath(ctx);
  CGPathRelease(fill);
  const CGFloat r = 34, dx = 60, dy = 52;
  int row = 0;
  for (CGFloat y = 392; y <= 860; y += dy, ++row) {
    for (CGFloat x = 512 - 6 * dx + ((row & 1) ? dx / 2 : 0); x <= 512 + 6 * dx; x += dx) {
      if (CGPathContainsPoint(inner, NULL, CGPointMake(x, y), false)) drupelet(ctx, x, y, r);
    }
  }
  CGPathRelease(inner);
  CGPathRelease(body);

  // Hull and stem
  CGContextSetStrokeColorWithColor(ctx, rgb(0x2A8A40));
  CGContextSetLineWidth(ctx, 22);
  CGContextMoveToPoint(ctx, 512, 372);
  CGContextAddLineToPoint(ctx, 526, 300);
  CGContextStrokePath(ctx);
  const CGFloat leaves[][2] = {{160, 108}, {20, 108}, {200, 128}, {340, 128}, {236, 112}, {304, 112}, {270, 88}};
  for (auto& lf : leaves) leaf(ctx, 512, 376, lf[0], lf[1], 30);

  // Headphones: band, then the ear cups on the sides of the berry
  CGMutablePathRef band = CGPathCreateMutable();
  CGPathMoveToPoint(band, NULL, 232, 512);
  CGPathAddCurveToPoint(band, NULL, 205, 160, 819, 160, 792, 512);
  CGContextSaveGState(ctx);
  CGContextSetShadowWithColor(ctx, CGSizeMake(0, -6 * s), 12 * s, rgb(0x000000, 0.35));
  CGContextAddPath(ctx, band);
  CGContextSetStrokeColorWithColor(ctx, rgb(0x2A2B3A));
  CGContextSetLineWidth(ctx, 46);
  CGContextStrokePath(ctx);
  CGContextRestoreGState(ctx);
  CGContextSaveGState(ctx);
  CGContextTranslateCTM(ctx, 0, -11);
  CGContextAddPath(ctx, band);
  CGContextSetStrokeColorWithColor(ctx, rgb(0xFFFFFF, 0.16));
  CGContextSetLineWidth(ctx, 10);
  CGContextStrokePath(ctx);
  CGContextRestoreGState(ctx);
  CGPathRelease(band);
  earCup(ctx, 232, true, s);
  earCup(ctx, 792, false, s);

  // Music notes
  note(ctx, 152, 318, 0.86, -14, true, 0xFFFFFF, s);
  note(ctx, 818, 346, 0.9, 12, false, 0xFFD45E, s);
  note(ctx, 176, 850, 0.78, -10, false, 0xFFD45E, s);
  note(ctx, 788, 862, 0.78, 10, true, 0xFFFFFF, s);

  CGContextRestoreGState(ctx);  // tile clip
  CGContextRestoreGState(ctx);
}

static NSData* renderPNG(int N) {
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(NULL, N, N, 8, 0, cs, kCGImageAlphaPremultipliedLast);
  CGColorSpaceRelease(cs);
  CGContextSetShouldAntialias(ctx, true);
  CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
  drawIcon(ctx, N);
  CGImageRef img = CGBitmapContextCreateImage(ctx);
  NSMutableData* data = [NSMutableData data];
  CGImageDestinationRef dest = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)data, CFSTR("public.png"), 1, NULL);
  CGImageDestinationAddImage(dest, img, NULL);
  CGImageDestinationFinalize(dest);
  CFRelease(dest);
  CGImageRelease(img);
  CGContextRelease(ctx);
  return data;
}

int main(int argc, char** argv) {
  @autoreleasepool {
    if (argc < 2) {
      fprintf(stderr, "usage: make_icon OUTDIR\n");
      return 2;
    }
    NSString* out = @(argv[1]);
    NSString* iconset = [out stringByAppendingPathComponent:@"BerryBurstRadio.iconset"];
    [[NSFileManager defaultManager] createDirectoryAtPath:iconset withIntermediateDirectories:YES attributes:nil error:nil];
    struct Item {
      int size;
      const char* name;
    } items[] = {{16, "icon_16x16"},      {32, "icon_16x16@2x"},   {32, "icon_32x32"},   {64, "icon_32x32@2x"},
                 {128, "icon_128x128"},   {256, "icon_128x128@2x"}, {256, "icon_256x256"}, {512, "icon_256x256@2x"},
                 {512, "icon_512x512"},   {1024, "icon_512x512@2x"}};
    for (auto& it : items) {
      NSString* path = [iconset stringByAppendingPathComponent:[NSString stringWithFormat:@"%s.png", it.name]];
      if (![renderPNG(it.size) writeToFile:path atomically:YES]) {
        fprintf(stderr, "can't write %s\n", path.UTF8String);
        return 1;
      }
    }
    [renderPNG(1024) writeToFile:[out stringByAppendingPathComponent:@"BerryBurstRadio-1024.png"] atomically:YES];

    // Windows .ico with PNG images (Windows Vista and later read these)
    std::vector<int> sizes = {16, 24, 32, 48, 64, 128, 256};
    std::vector<NSData*> pngs;
    for (int sz : sizes) pngs.push_back(renderPNG(sz));
    NSMutableData* ico = [NSMutableData data];
    auto u16 = [&](uint16_t v) { [ico appendBytes:&v length:2]; };
    auto u32 = [&](uint32_t v) { [ico appendBytes:&v length:4]; };
    u16(0);
    u16(1);
    u16((uint16_t)sizes.size());
    uint32_t offset = 6 + 16 * (uint32_t)sizes.size();
    for (size_t i = 0; i < sizes.size(); ++i) {
      uint8_t wh = sizes[i] >= 256 ? 0 : (uint8_t)sizes[i];
      uint8_t hdr[4] = {wh, wh, 0, 0};
      [ico appendBytes:hdr length:4];
      u16(1);
      u16(32);
      u32((uint32_t)pngs[i].length);
      u32(offset);
      offset += (uint32_t)pngs[i].length;
    }
    for (NSData* d : pngs) [ico appendData:d];
    if (![ico writeToFile:[out stringByAppendingPathComponent:@"BerryBurstRadio.ico"] atomically:YES]) {
      fprintf(stderr, "can't write the .ico\n");
      return 1;
    }
    printf("icons written to %s\n", argv[1]);
  }
  return 0;
}
