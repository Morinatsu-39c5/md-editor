/* glyphpath — outline text into an SVG <path> with CoreText, so icon SVGs do
 * not depend on installed fonts.
 *
 *   glyphpath FONT SIZE CX CY TEXT [ATTRS]
 *
 * Prints one <path> whose visual bounding box is centred on (CX, CY) in SVG
 * coordinates (y down). ATTRS is copied verbatim into the element. */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    double dx, dy; /* translation applied while printing */
} Ctx;

static void emit(void *info, const CGPathElement *e) {
    Ctx *c = info;
    const CGPoint *p = e->points;
#define X(i) (p[i].x + c->dx)
#define Y(i) (c->dy - p[i].y)
    switch (e->type) {
    case kCGPathElementMoveToPoint: printf("M%.2f %.2f", X(0), Y(0)); break;
    case kCGPathElementAddLineToPoint: printf("L%.2f %.2f", X(0), Y(0)); break;
    case kCGPathElementAddQuadCurveToPoint: printf("Q%.2f %.2f %.2f %.2f", X(0), Y(0), X(1), Y(1)); break;
    case kCGPathElementAddCurveToPoint:
        printf("C%.2f %.2f %.2f %.2f %.2f %.2f", X(0), Y(0), X(1), Y(1), X(2), Y(2));
        break;
    case kCGPathElementCloseSubpath: printf("Z"); break;
    }
#undef X
#undef Y
}

int main(int argc, char **argv) {
    if (argc < 6) {
        fprintf(stderr, "usage: glyphpath FONT SIZE CX CY TEXT [ATTRS]\n");
        return 2;
    }
    CFStringRef fname = CFStringCreateWithCString(NULL, argv[1], kCFStringEncodingUTF8);
    CTFontRef font = CTFontCreateWithName(fname, atof(argv[2]), NULL);
    CFStringRef text = CFStringCreateWithCString(NULL, argv[5], kCFStringEncodingUTF8);
    const void *keys[] = {kCTFontAttributeName};
    const void *vals[] = {font};
    CFDictionaryRef attrs = CFDictionaryCreate(NULL, keys, vals, 1, &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef as = CFAttributedStringCreate(NULL, text, attrs);
    CTLineRef line = CTLineCreateWithAttributedString(as);

    /* collect all glyph outlines into one path (font units, y up) */
    CGMutablePathRef all = CGPathCreateMutable();
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    for (CFIndex r = 0; r < CFArrayGetCount(runs); r++) {
        CTRunRef run = CFArrayGetValueAtIndex(runs, r);
        CTFontRef rf = CFDictionaryGetValue(CTRunGetAttributes(run), kCTFontAttributeName);
        CFIndex n = CTRunGetGlyphCount(run);
        CGGlyph *g = malloc(sizeof *g * (size_t)n);
        CGPoint *pos = malloc(sizeof *pos * (size_t)n);
        CTRunGetGlyphs(run, CFRangeMake(0, 0), g);
        CTRunGetPositions(run, CFRangeMake(0, 0), pos);
        for (CFIndex i = 0; i < n; i++) {
            CGAffineTransform t = CGAffineTransformMakeTranslation(pos[i].x, pos[i].y);
            CGPathRef gp = CTFontCreatePathForGlyph(rf, g[i], &t);
            if (gp) {
                CGPathAddPath(all, NULL, gp);
                CGPathRelease(gp);
            }
        }
        free(g);
        free(pos);
    }
    CGRect bb = CGPathGetPathBoundingBox(all);
    Ctx c = {atof(argv[3]) - CGRectGetMidX(bb), atof(argv[4]) + CGRectGetMidY(bb)};
    printf("<path %s d=\"", argc > 6 ? argv[6] : "");
    CGPathApply(all, &c, emit);
    printf("\"/>\n");
    fprintf(stderr, "bounds %.1f x %.1f\n", bb.size.width, bb.size.height);
    return 0;
}
