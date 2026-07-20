// render.cpp — Phase 2: CoreGraphics renderer + CoreText metric hooks.
// Pure C++ against the C CoreGraphics/CoreText/ImageIO APIs so it can include
// the engine headers (the AppKit shell lives in app.mm behind render.h).
//
// Body compositing geometry is ported verbatim from bodycam.cpp GetBodyBox/
// DrawBody; balloon clouds come from the engine's beta-spline bezier points.
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <ImageIO/ImageIO.h>
#include <dirent.h>
#include "shim.h"
#include "engine.h"
#include "render.h"
#include <map>
#include <set>
#include <vector>

static const double kS = 0.15;      // twips → view points (panel 2430tw ≈ 364pt)
static const int kMargin = 144;     // page margin, twips

// ---------------------------------------------------------------- CoreText metrics

static CTFontRef FontFor(const CFont *f) {
    static std::map<int, CTFontRef> cache;
    int key = f->m_pointSize * 2 + (f->m_italic ? 1 : 0);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    CGFloat size = f->m_pointSize * 20.0;   // font sized in twips → metrics in twips
    CTFontRef font = CTFontCreateWithName(CFSTR("Comic Sans MS"), size, NULL);
    if (!font) font = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, size, NULL);
    if (f->m_italic) {
        CTFontRef it2 = CTFontCreateCopyWithSymbolicTraits(font, size, NULL,
                            kCTFontTraitItalic, kCTFontTraitItalic);
        if (it2) { CFRelease(font); font = it2; }
    }
    cache[key] = font;
    return font;
}

static CTLineRef MakeLine(CTFontRef font, const char *s, int len) {
    static CGColorRef black = CGColorCreateGenericRGB(0, 0, 0, 1);
    CFStringRef str = CFStringCreateWithBytes(NULL, (const UInt8 *)s, len,
                          kCFStringEncodingUTF8, false);
    if (!str)   // invalid UTF-8: legacy client → treat as Latin-1
        str = CFStringCreateWithBytes(NULL, (const UInt8 *)s, len,
                  kCFStringEncodingWindowsLatin1, false);
    if (!str) str = CFStringCreateWithCString(NULL, "?", kCFStringEncodingASCII);
    CFStringRef keys[] = { kCTFontAttributeName, kCTForegroundColorAttributeName };
    CFTypeRef vals[] = { font, black };
    CFDictionaryRef attrs = CFDictionaryCreate(NULL, (const void **)keys, (const void **)vals,
        2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef as = CFAttributedStringCreate(NULL, str, attrs);
    CTLineRef line = CTLineCreateWithAttributedString(as);
    CFRelease(as); CFRelease(attrs); CFRelease(str);
    return line;
}

static CSize HookExtent(const CFont *f, const char *s, int len) {
    CTFontRef font = FontFor(f);
    CTLineRef line = MakeLine(font, s, len);
    double w = CTLineGetTypographicBounds(line, NULL, NULL, NULL);
    CFRelease(line);
    return CSize((LONG)ceil(w), (LONG)ceil(CTFontGetAscent(font) + CTFontGetDescent(font)));
}

static BOOL HookMetrics(const CFont *f, TEXTMETRIC *tm) {
    CTFontRef font = FontFor(f);
    tm->tmHeight = (int)ceil(CTFontGetAscent(font) + CTFontGetDescent(font));
    tm->tmExternalLeading = (int)ceil(CTFontGetLeading(font));
    tm->tmDescent = (int)ceil(CTFontGetDescent(font));
    return TRUE;
}

// ---------------------------------------------------------------- CImage → CGImage

static unsigned DibStride(int w, int bpp) {
    unsigned nw = w;
    if (bpp < 8) nw += (8 / bpp) - 1;
    return ((nw * bpp) / 8 + 3) & ~3u;
}

// palette index (or gray bit) at top-down row y; bits are bottom-up DIB rows
static int PixAt(const CImage *im, int x, int y) {
    const BYTE *row = im->bits.data() + (size_t)(im->h - 1 - y) * DibStride(im->w, im->bpp);
    switch (im->bpp) {
        case 8:  return row[x];
        case 4:  return (row[x >> 1] >> ((x & 1) ? 0 : 4)) & 0xF;
        case 2:  return (row[x >> 2] >> (6 - 2 * (x & 3))) & 3;
        case 1:  return (row[x >> 3] >> (7 - (x & 7))) & 1;
        default: return 0;
    }
}

// Same transparency rules as tools/avbdump.py (per avbfile.cpp ConvertMasksCommon):
// 2bpp masked-mono pairs (bit0 image, 1=black; bit1 mask, 1=opaque);
// separate masks use bit0 only (dual-mask bit1 is the aura, not opacity).
static CGImageRef CreateComposedImage(const CImage *img, const CImage *mask) {
    int w = img->w, h = img->h;
    if (w <= 0 || h <= 0) return NULL;
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef bm = CGBitmapContextCreate(NULL, w, h, 8, 0, cs, kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    if (!bm) return NULL;
    BYTE *out = (BYTE *)CGBitmapContextGetData(bm);
    size_t stride = CGBitmapContextGetBytesPerRow(bm);
    for (int y = 0; y < h; y++) {
        BYTE *o = out + (size_t)y * stride;   // CGImage rows are top-down
        for (int x = 0; x < w; x++, o += 4) {
            BYTE r, g, b, a = 255;
            if (img->bpp == 2) {
                int v = PixAt(img, x, y);
                r = g = b = (v & 1) ? 0 : 255;
                a = (v & 2) ? 255 : 0;
            } else if (img->bpp == 24) {
                const BYTE *row = img->bits.data() + (size_t)(h - 1 - y) * DibStride(w, 24);
                b = row[x * 3]; g = row[x * 3 + 1]; r = row[x * 3 + 2];
            } else {
                int v = PixAt(img, x, y);
                COLORREF c = v < (int)img->pal.size() ? img->pal[v] : RGB(255, 0, 255);
                r = c & 255; g = (c >> 8) & 255; b = (c >> 16) & 255;
            }
            if (img->bpp != 2 && mask)
                a = (x < mask->w && y < mask->h && (PixAt(mask, x, y) & 1)) ? 255 : 0;
            if (!a) r = g = b = 0;   // premultiplied
            o[0] = r; o[1] = g; o[2] = b; o[3] = a;
        }
    }
    CGImageRef im = CGBitmapContextCreateImage(bm);
    CGContextRelease(bm);
    return im;
}

static CGImageRef PoseCG(CPose *pose) {
    static std::map<CPose *, CGImageRef> cache;
    auto it = cache.find(pose);
    if (it != cache.end()) return it->second;
    CGImageRef im = pose->GetDrawing()
        ? CreateComposedImage(pose->GetDrawing(), pose->GetMask()) : NULL;
    cache[pose] = im;
    return im;
}

// ---------------------------------------------------------------- renderer
// The drawing context is y-down ("flipped"): the NSView is flipped, and the
// offscreen dump pre-applies the same flip, so one code path serves both.

// engine rect (y-up twips, top > bottom) → view rect, given the panel origin
static CGRect VRect(CGPoint po, double l, double b, double r, double t) {
    return CGRectMake(po.x + l * kS, po.y - t * kS, (r - l) * kS, (t - b) * kS);
}

static void DrawImg(CGContextRef ctx, CGImageRef im, CGRect r, bool mirror) {
    if (!im) return;
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, r.origin.x + r.size.width / 2, r.origin.y + r.size.height / 2);
    CGContextScaleCTM(ctx, mirror ? -1 : 1, -1);   // -1 y: undo the flipped context
    CGContextSetInterpolationQuality(ctx, kCGInterpolationNone);
    CGContextDrawImage(ctx, CGRectMake(-r.size.width / 2, -r.size.height / 2,
                                       r.size.width, r.size.height), im);
    CGContextRestoreGState(ctx);
}

#define ROUNDI(x) ((int)lround(x))

// bodycam.cpp CBodyDouble/CBodySingle::GetBodyBox, verbatim (heightSign = -1 here:
// engine rects are y-up twips). Rects come out y-up (top > bottom).
static bool BodyGeom(CBody *body, RECT &fullRect, RECT &headRect, RECT &torsoRect,
                     CPose *&headPose, CPose *&torsoPose, bool &dbl) {
    CAvatarX *avx = GetAvatar((USHORT)body->m_avatarID);
    if (!avx) return false;
    RECT clientRect = { body->m_bbox.Left, body->m_bbox.Top, body->m_bbox.Right, body->m_bbox.Bottom };
    int heightSign = (clientRect.bottom > clientRect.top) ? 1 : -1;
    int clientWidth = clientRect.right - clientRect.left;
    int clientHeight = heightSign * (clientRect.bottom - clientRect.top);

    if (body->GetClass() == BC_BODYDOUBLE) {
        dbl = true;
        CBodyDouble *bd = (CBodyDouble *)body;
        CAvatarComplex *av = (CAvatarComplex *)avx;
        if (!av->GetPosesFromIDs(bd->m_faceRec->poseID, bd->m_torsoRec->poseID, &headPose, &torsoPose)
            || !headPose || !torsoPose || !headPose->GetDrawing() || !torsoPose->GetDrawing())
            return false;
        int xOffset = bd->m_torsoRec->xCX + bd->m_faceRec->delta_xCX - bd->m_faceRec->xCX;
        int yOffset = bd->m_torsoRec->yCX + bd->m_faceRec->delta_yCX - bd->m_faceRec->yCX;
        RECT bitRect;
        bitRect.left = min(0, xOffset);
        bitRect.right = max(torsoPose->GetDrawing()->GetWidth(), xOffset + headPose->GetDrawing()->GetWidth());
        bitRect.top = min(0, yOffset);
        bitRect.bottom = max(torsoPose->GetDrawing()->GetHeight(), yOffset + headPose->GetDrawing()->GetHeight());
        int bitWidth = bitRect.right - bitRect.left;
        int bitHeight = bitRect.bottom - bitRect.top;
        double scale = min((double)clientWidth / bitWidth, (double)clientHeight / bitHeight);
        int fullHeight = ROUNDI(scale * bitHeight);
        int fullWidth = ROUNDI(scale * bitWidth);
        fullRect.left = clientRect.left + (clientWidth - fullWidth) / 2;
        fullRect.top = clientRect.top + (clientHeight - fullHeight);
        fullRect.bottom = fullRect.top + heightSign * fullHeight;
        fullRect.right = fullRect.left + fullWidth;
        headRect.left = ROUNDI((xOffset - bitRect.left) * scale) + fullRect.left;
        headRect.right = headRect.left + ROUNDI(headPose->GetDrawing()->GetWidth() * scale) + 1;
        headRect.top = ROUNDI((yOffset - bitRect.top) * scale) + fullRect.top;
        headRect.bottom = headRect.top + heightSign * (ROUNDI(headPose->GetDrawing()->GetHeight() * scale) + 1);
        torsoRect.left = ROUNDI((0 - bitRect.left) * scale) + fullRect.left;
        torsoRect.right = torsoRect.left + ROUNDI(torsoPose->GetDrawing()->GetWidth() * scale) + 1;
        torsoRect.top = ROUNDI((0 - bitRect.top) * scale) * heightSign + fullRect.top;
        torsoRect.bottom = torsoRect.top + heightSign * (ROUNDI(torsoPose->GetDrawing()->GetHeight() * scale) + 1);
    } else {
        dbl = false;
        CBodySingle *bs = (CBodySingle *)body;
        CAvatarSimple *av = (CAvatarSimple *)avx;
        if (!av->GetPoseFromID(bs->GetPoseID(), &headPose) || !headPose || !headPose->GetDrawing())
            return false;
        int bitWidth = headPose->GetDrawing()->GetWidth();
        int bitHeight = headPose->GetDrawing()->GetHeight();
        double widthScale = (double)clientWidth / bitWidth;
        double heightScale = (double)clientHeight / bitHeight;
        int fullWidth, fullHeight;
        if (widthScale <= heightScale) { fullWidth = clientWidth; fullHeight = (int)(widthScale * bitHeight); }
        else                          { fullHeight = clientHeight; fullWidth = (int)(heightScale * bitWidth); }
        fullRect.left = clientRect.left + (clientWidth - fullWidth) / 2;
        fullRect.top = clientRect.top + (clientHeight - fullHeight);
        fullRect.bottom = fullRect.top + heightSign * fullHeight;
        fullRect.right = fullRect.left + fullWidth;
    }
    return true;
}

static void DrawBody(CGContextRef ctx, CBody *body, CGPoint po) {
    RECT full, head, torso;
    CPose *headPose = NULL, *torsoPose = NULL;
    bool dbl;
    if (!BodyGeom(body, full, head, torso, headPose, torsoPose, dbl)) return;
    bool flip = body->m_flip != 0;
    // ponytail: auras (the white "nimbus" halo) skipped — only visible over
    // backdrops, which the hot-seat app doesn't have yet.
    auto part = [&](CPose *pose, RECT r) {
        if (flip) {   // mirror within fullRect (bodycam FlipBodyBox, normalized)
            LONG L = full.left + (full.right - r.right);
            r.right = L + (r.right - r.left);
            r.left = L;
        }
        DrawImg(ctx, PoseCG(pose), VRect(po, r.left, r.bottom, r.right, r.top), flip);
    };
    if (!dbl) { part(headPose, full); return; }
    int flags = GetAvatar((USHORT)body->m_avatarID)->m_flags;
    if (flags & TORSOFIRST) part(torsoPose, torso);
    part(headPose, head);
    if (!(flags & TORSOFIRST)) part(torsoPose, torso);
}

static CGImageRef BackdropCG(int id);   // defined with the backdrop registry below

// --- links & embedded images ---------------------------------------------
static std::map<std::string, CGImageRef> g_linkImages;
static std::vector<std::pair<CGRect, std::string>> g_links;   // rebuilt per render

void CCSetLinkImage(const char *url, CGImageRef img) {
    if (!url || !img) return;
    CGImageRef &slot = g_linkImages[url];
    if (slot) CGImageRelease(slot);
    slot = CGImageRetain(img);
}
int CCLinkCount(void) { return (int)g_links.size(); }
CGRect CCLinkRect(int i) { return g_links[i].first; }
const char *CCLinkURL(int i) { return g_links[i].second.c_str(); }

// Aspect-fill img into r (cropped, never letterboxed); caller sets the clip.
static void DrawImgFill(CGContextRef ctx, CGImageRef im, CGRect r) {
    double iw = CGImageGetWidth(im), ih = CGImageGetHeight(im);
    double s = fmax(r.size.width / iw, r.size.height / ih);
    CGRect big = CGRectMake(r.origin.x + (r.size.width - iw * s) / 2,
                            r.origin.y + (r.size.height - ih * s) / 2, iw * s, ih * s);
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, CGRectGetMidX(big), CGRectGetMidY(big));
    CGContextScaleCTM(ctx, 1, -1);   // undo the flipped context
    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    CGContextDrawImage(ctx, CGRectMake(-big.size.width / 2, -big.size.height / 2,
                                       big.size.width, big.size.height), im);
    CGContextRestoreGState(ctx);
}

static void StrokeFill(CGContextRef ctx, bool dashed) {
    CGContextSetRGBFillColor(ctx, 1, 1, 1, 1);
    CGContextSetRGBStrokeColor(ctx, 0, 0, 0, 1);
    CGContextSetLineWidth(ctx, 1.5);
    if (dashed) { CGFloat d[] = {5, 3}; CGContextSetLineDash(ctx, 0, d, 2); }
    else CGContextSetLineDash(ctx, 0, NULL, 0);
}

// Balloon outline incl. the tail, ported from CBWoodringNormal::AddArrow +
// SetBalloonTraj: clone the closed spline, break a gap at the tail root, run
// the open spline's beziers, then two shallow arcs (quad approximation of
// CArc, sagitta = 5% of tail length) down to the tip and back.
#define LARGEDELTA    350
#define SMALLDELTA    150
#define MINTAILHEIGHT 100

static CGPathRef CreateBalloonOutline(CBalloon *bal, CGPoint po, bool think) {
    double ox = bal->m_bbox.Left, oy = bal->m_bbox.Top;
    auto V = [&](POINT p) { return CGPointMake(po.x + (ox + p.x) * kS, po.y - (oy + p.y) * kS); };
    CGMutablePathRef path = CGPathCreateMutable();
    CSpline *spline = bal->m_spline;
    CSpline *broken = NULL;
    POINT tip = {0, 0};
    CFormatInfo *fi = bal->m_fInfo;

    if (!think && bal->m_speaker && bal->m_speaker->m_arrowX > 150 && fi && fi->m_nLines > 0) {
        POINT bottom2, top2;
        bottom2.x = bal->m_speaker->m_arrowX;
        bottom2.y = bal->m_speaker->m_bbox.Top + 200;
        SRECT cbbox;
        bal->GetCloudBBox(&cbbox);
        SRECT *routeRgn = &bal->m_routeRgn;
        int xbreak = ((routeRgn->Left + routeRgn->Right) / 2) - (int)ox;
        int bottomStart = fi->m_rgiLeftX[fi->m_nLines - 1];
        int bottomEnd = bottomStart + fi->m_rgiWidths[fi->m_nLines - 1];
        if (xbreak < bottomStart && bottomStart + ox < routeRgn->Right - LARGEDELTA)
            xbreak = bottomStart + SMALLDELTA;
        else if (xbreak > bottomEnd && bottomEnd + ox > routeRgn->Left + LARGEDELTA)
            xbreak = bottomEnd - SMALLDELTA;
        top2.x = xbreak + (int)ox;
        top2.y = cbbox.Bottom;
        if (top2.y - bottom2.y < MINTAILHEIGHT)   // ensure tail is minimum height
            bottom2.y = top2.y - MINTAILHEIGHT;
        double ang = atan2((double)(top2.y - bottom2.y), (double)(top2.x - bottom2.x));
        if (fabs(ang) - PI / 2.0 > PI / 4.0) {    // limit tail slant to 45 degrees
            ang = ang > 3 * PI / 4.0 ? 3 * PI / 4.0 : PI / 4.0;
            xbreak = (int)(cos(ang) * (top2.y - bottom2.y) + bottom2.x - ox);
        }
        broken = bal->m_spline->Clone();
        BreakSpline(bal, broken, xbreak, fi->m_bbox.Bottom, 1.0);
        spline = broken;
        tip.x = bottom2.x - (int)ox;
        tip.y = bottom2.y - (int)oy;
    }

    if (!spline->bezpts) spline->ComputeBezpts();
    POINT *bz = spline->bezpts;
    int nb = spline->BezierCount();
    CGPoint p0 = V(bz[0]);
    CGPathMoveToPoint(path, NULL, p0.x, p0.y);
    for (int i = 1; i + 2 < nb; i += 3) {
        CGPoint c1 = V(bz[i]), c2 = V(bz[i + 1]), e = V(bz[i + 2]);
        CGPathAddCurveToPoint(path, NULL, c1.x, c1.y, c2.x, c2.y, e.x, e.y);
    }
    if (broken) {
        auto arcTo = [&](POINT A, POINT B, double alt) {   // DrawArc2's geometry
            double mx = (A.x + B.x) / 2.0, my = (A.y + B.y) / 2.0;
            double ex = mx - B.x, ey = my - B.y;
            double len = hypot(ex, ey);
            CGPoint bb = V(B);
            if (len < 1 || fabs(alt) < 1) { CGPathAddLineToPoint(path, NULL, bb.x, bb.y); return; }
            POINT c;   // quad control: apex offset alt ⇒ control at 2·alt
            c.x = (int)lround(mx + 2 * alt * (-ey / len));
            c.y = (int)lround(my + 2 * alt * (ex / len));
            CGPoint cc = V(c);
            CGPathAddQuadCurveToPoint(path, NULL, cc.x, cc.y, bb.x, bb.y);
        };
        POINT left = spline->cps[spline->nCps - 1], right = spline->cps[0];
        double tailLen = hypot((left.x + right.x) / 2.0 - tip.x, (left.y + right.y) / 2.0 - tip.y);
        double alt = 0.05 * tailLen;
        int sign = tip.x > left.x ? 1 : -1;
        arcTo(left, tip, sign * alt);
        arcTo(tip, right, -sign * alt);
        delete broken;
    }
    CGPathCloseSubpath(path);
    return path;
}

static void DrawBalloon(CGContextRef ctx, CBalloon *bal, CGPoint po) {
    CFormatInfo *fi = bal->m_fInfo;
    if (!fi) return;
    bool box = (bal->GetType() & PE_BOX) != 0;
    bool dashed = ((CBWoodringNormal *)bal)->m_byteDashed != 0;
    bool think = dynamic_cast<CBWoodringThink *>(bal) != NULL;
    RECT cloud;
    bal->GetCloudBBox(&cloud);   // panel coords, y-up
    CGRect cloudV = VRect(po, cloud.left, cloud.bottom, cloud.right, cloud.top);
    CGImageRef img = NULL;
    if (bal->m_link) {
        g_links.push_back({cloudV, bal->m_link});   // whole bubble is clickable
        auto it = g_linkImages.find(bal->m_link);
        if (it != g_linkImages.end()) img = it->second;
    }

    StrokeFill(ctx, dashed);
    if (box) {
        CGRect r = cloudV;
        CGContextFillRect(ctx, r);
        if (img) {
            CGContextSaveGState(ctx);
            CGContextClipToRect(ctx, r);
            DrawImgFill(ctx, img, r);
            CGContextRestoreGState(ctx);
            StrokeFill(ctx, dashed);
        }
        CGContextStrokeRect(ctx, r);
    } else if (bal->m_spline) {
        CGPathRef path = CreateBalloonOutline(bal, po, think);
        CGContextAddPath(ctx, path);
        CGContextDrawPath(ctx, kCGPathFillStroke);
        if (img) {   // image bubble: fill the outline (incl. the tail)
            CGContextSaveGState(ctx);
            CGContextAddPath(ctx, path);
            CGContextClip(ctx);
            DrawImgFill(ctx, img, CGPathGetBoundingBox(path));
            CGContextRestoreGState(ctx);
            StrokeFill(ctx, dashed);
            CGContextAddPath(ctx, path);
            CGContextStrokePath(ctx);   // re-ink the outline over the image
        }
        CGPathRelease(path);
    }

    // thought bubbles trail down to the thinker (speech tails are part of the
    // outline path above)
    if (!box && bal->m_speaker && think) {
        int tipX = bal->m_speaker->m_arrowX;
        int tipY = bal->m_speaker->m_bbox.Top + 200;
        {
            // thought bubbles, ported from CBWoodringThink::Draw (entry x uses
            // the speaker's arrowX clamped into the cloud instead of routeRgn)
            double ex = max(cloud.left + 250, min(cloud.right - 250, tipX));
            double ey = fi->m_bbox.Bottom + bal->m_bbox.Top;
            double dx = ex - tipX, dy = ey - tipY;
            if (dy >= 0) {
                int nBubbles = (int)((dy + 100) / (150 + 100));
                double len = sqrt(dx * dx + dy * dy);
                if (nBubbles > 0 && len > 1) {
                    double ux = dx / len, uy = dy / len;
                    double spacing = (nBubbles > 1) ? (dy - 150.0 * nBubbles) / (nBubbles - 1) : 0;
                    double sx = tipX + ux * 75, sy = tipY + uy * 75;
                    double widthDelta = (nBubbles > 1) ? (400.0 - 150.0) / (2 * (nBubbles - 1)) : 0;
                    double wAdj = 0;
                    StrokeFill(ctx, false);
                    for (int i = 0; i < nBubbles; i++) {
                        CGRect r = VRect(po, sx - 75 - wAdj, sy - 75, sx + 75 + wAdj, sy + 75);
                        CGContextFillEllipseInRect(ctx, r);
                        CGContextStrokeEllipseInRect(ctx, r);
                        sx += ux * (150 + spacing); sy += uy * (150 + spacing);
                        wAdj += widthDelta;
                    }
                }
            }
        }
    }

    if (img) return;   // image bubble: no placeholder text over the picture

    // text: CBalloon::DrawText — line i top is bbox.Top - i*lineHeight, TA_TOP.
    // Drawn with a view-scaled font (twips × kS) so glyph advances are in view
    // points; the measurement font stays twips-sized for the layout hooks.
    CTFontRef mfont = FontFor(bal->m_fontI->m_font);
    CTFontRef dfont = CTFontCreateCopyWithAttributes(mfont, CTFontGetSize(mfont) * kS, NULL, NULL);
    double ascentV = CTFontGetAscent(mfont) * kS;
    CGContextSetTextMatrix(ctx, CGAffineTransformMakeScale(1, -1));
    for (int i = 0; i < fi->m_nLines; i++) {
        double xV = po.x + (bal->m_bbox.Left + fi->m_rgiLeftX[i]) * kS;
        double topV = po.y - (bal->m_bbox.Top - i * bal->m_fontI->m_lineHeight) * kS;
        CTLineRef line = MakeLine(dfont, fi->m_rgszStarts[i], fi->m_rgiLengths[i]);
        CGContextSetTextPosition(ctx, xV, topV + ascentV);
        CTLineDraw(line, ctx);
        CFRelease(line);
    }
    CFRelease(dfont);
}

// Reflow: panels stay a fixed size; the view tells us its width and we fit as
// many per row as that allows (min 1), centering the grid. viewW == 0 keeps the
// legacy fixed m_panelsPerRow layout (selftest path).
static double gViewW = 0;
void CCSetViewWidth(double w) { gViewW = w; }

// Which part of the page the view is showing; panels outside skip compositing.
// Exports reset it to infinite so the whole page renders.
static CGRect gVisible = { {-1e9, -1e9}, {2e9, 2e9} };
void CCSetVisibleRect(CGRect r) { gVisible = r; }

static int PanelsPerRow(void) {
    if (gViewW <= 0) return CUnitPanelPage::m_panelsPerRow;
    double avail = gViewW / kS - 2 * kMargin + CUnitPanelPage::m_hInterstice;
    return max(1, (int)(avail / (CUnitPanelPage::m_unitWidth + CUnitPanelPage::m_hInterstice)));
}

void *CCNewPage(void) {
    CUnitPanelPage *p = new CUnitPanelPage;
    p->m_panels.AddTail(new CUnitPanel);   // establishing panel slot, as in Start()
    return p;
}

void CCUsePage(void *page) {
    if (page) GetEngine()->m_page = (CUnitPanelPage *)page;
}

void *CCCurrentPage(void) { return GetEngine()->m_page; }

// Free a page and everything it owns. Panels can share body/element pointers
// after re-layout, so dedupe before deleting. Refuses to free the current page.
void CCFreePage(void *page) {
    CUnitPanelPage *p = (CUnitPanelPage *)page;
    if (!p || GetEngine()->m_page == p) return;
    std::set<void *> seen;
    POSITION pos = p->m_panels.GetHeadPosition();
    while (pos) {
        CUnitPanel *pan = (CUnitPanel *)p->m_panels.GetNext(pos);
        if (!seen.insert(pan).second) continue;
        POSITION bp = pan->m_bodies.GetHeadPosition();
        while (bp) {
            CBody *b = (CBody *)pan->m_bodies.GetNext(bp);
            if (seen.insert(b).second) delete b;
        }
        POSITION ep = pan->m_elements.GetHeadPosition();
        while (ep) {
            CLabel *e = (CLabel *)pan->m_elements.GetNext(ep);
            if (seen.insert(e).second) delete e;
        }
        delete pan;
    }
    delete p;
}

CGSize CCPageSize(void) {
    CUnitPanelPage *page = GetEngine()->m_page;
    int n = 0;
    if (page) {
        POSITION pos = page->m_panels.GetHeadPosition();
        while (pos) {
            CUnitPanel *p = (CUnitPanel *)page->m_panels.GetNext(pos);
            if (p->m_bodies.GetCount() || p->m_elements.GetCount()) n++;
        }
    }
    int ppr = PanelsPerRow();
    int rows = max(1, (n + ppr - 1) / ppr);
    double w = 2 * kMargin + ppr * CUnitPanelPage::m_unitWidth + (ppr - 1) * CUnitPanelPage::m_hInterstice;
    double h = 2 * kMargin + rows * CUnitPanelPage::m_unitHeight + (rows - 1) * CUnitPanelPage::m_vInterstice;
    return CGSizeMake(gViewW > 0 ? max(gViewW, w * kS) : w * kS, h * kS);
}

void CCRenderPage(CGContextRef ctx) {
    CUnitPanelPage *page = GetEngine()->m_page;
    g_links.clear();
    if (!page) return;
    int ppr = PanelsPerRow();
    int uw = CUnitPanelPage::m_unitWidth, uh = CUnitPanelPage::m_unitHeight;
    double xoff = kMargin * kS;   // left-aligned grid
    int idx = 0;
    POSITION pos = page->m_panels.GetHeadPosition();
    while (pos) {
        CUnitPanel *panel = (CUnitPanel *)page->m_panels.GetNext(pos);
        if (!panel->m_bodies.GetCount() && !panel->m_elements.GetCount())
            continue;   // the page's empty seed panel — nothing to show
        int col = idx % ppr, row = idx / ppr;
        idx++;
        CGPoint po = CGPointMake(xoff + col * (uw + CUnitPanelPage::m_hInterstice) * kS,
                                 (kMargin + row * (uh + CUnitPanelPage::m_vInterstice)) * kS);
        CGRect prect = CGRectMake(po.x, po.y, uw * kS, uh * kS);
        // scrollback stays cheap: only panels near the visible region composite
        // (and only they get link regions). ponytail: panel count itself is
        // uncapped — trim m_panels if a week-long session makes memory matter.
        if (!CGRectIntersectsRect(CGRectInset(prect, -8, -8), gVisible))
            continue;
        CGContextSaveGState(ctx);
        CGContextClipToRect(ctx, prect);
        CGContextSetRGBFillColor(ctx, 1, 1, 1, 1);
        CGContextFillRect(ctx, prect);
        if (CGImageRef bg = BackdropCG(panel->m_backDrop.m_backID))
            DrawImgFill(ctx, bg, prect);   // aspect-fill, clipped to the panel
        POSITION bp = panel->m_bodies.GetHeadPosition();
        while (bp) DrawBody(ctx, (CBody *)panel->m_bodies.GetNext(bp), po);
        POSITION ep = panel->m_elements.GetHeadPosition();
        while (ep) DrawBalloon(ctx, (CBalloon *)panel->m_elements.GetNext(ep), po);
        CGContextRestoreGState(ctx);
        CGContextSetRGBStrokeColor(ctx, 0, 0, 0, 1);
        CGContextSetLineDash(ctx, 0, NULL, 0);
        CGContextSetLineWidth(ctx, 2);
        CGContextStrokeRect(ctx, prect);
    }
}

// ---------------------------------------------------------------- C API

static std::vector<UINT> g_cast;

struct Backdrop { std::string name; CImage *img; CGImageRef cg; };
static std::vector<Backdrop> g_backdrops;

int CCBackdropCount(void) { return (int)g_backdrops.size(); }
const char *CCBackdropName(int i) { return g_backdrops[i].name.c_str(); }
void CCSetBackdrop(int id) { GetEngine()->m_backdropID = (unsigned short)id; }

static CGImageRef BackdropCG(int id) {   // id: 1..count (panel m_backID)
    if (id < 1 || id > (int)g_backdrops.size()) return NULL;
    Backdrop &b = g_backdrops[id - 1];
    if (!b.cg) b.cg = CreateComposedImage(b.img, NULL);
    return b.cg;
}

static void LoadBackdrops(const char *artDir) {
    DIR *d = opendir(artDir);
    if (!d) return;
    std::vector<std::string> files;
    while (struct dirent *e = readdir(d)) {
        const char *dot = strrchr(e->d_name, '.');
        if (dot && !strcasecmp(dot, ".bgb")) files.push_back(e->d_name);
    }
    closedir(d);
    std::sort(files.begin(), files.end());
    char path[1024];
    for (auto &f : files) {
        snprintf(path, sizeof(path), "%s/%s", artDir, f.c_str());
        if (CImage *im = LoadBackdropFile(path))
            g_backdrops.push_back({f.substr(0, f.rfind('.')), im, NULL});
    }
}

int CCStart(const char *artDir) {
    srand(12345);
    g_pfnTextExtent = HookExtent;
    g_pfnTextMetrics = HookMetrics;
    ComicEngine *eng = GetEngine();
    eng->Start(12);
    DIR *d = opendir(artDir);
    if (!d) return 0;
    std::vector<std::string> files;
    while (struct dirent *e = readdir(d)) {
        const char *dot = strrchr(e->d_name, '.');
        if (dot && !strcasecmp(dot, ".avb")) files.push_back(e->d_name);
    }
    closedir(d);
    std::sort(files.begin(), files.end());
    char path[1024];
    for (auto &f : files) {
        snprintf(path, sizeof(path), "%s/%s", artDir, f.c_str());
        UINT id = eng->AddAvatar(path);
        if (id) g_cast.push_back(id);
    }
    LoadBackdrops(artDir);
    return (int)g_cast.size();
}

void CCSetEmotion(int castIndex, double emotion, double intensity) {
    CAvatarX *av = GetAvatar((USHORT)g_cast[castIndex]);
    if (!av) return;
    if (intensity <= 0) {   // wheel center: neutral pose, inference back on
        av->SetNeutral();
        av->m_freeze = AF_UNFROZEN;
        return;
    }
    CEmotionOpts emo;
    emo.Add(emotion, intensity > 1 ? 1.0 : intensity, 15);
    if (CBody *b = av->GetBodyFromEmotion(emo)) av->UpdateBody(b);
    av->m_freeze = AF_TEMPFROZEN;   // holds for the next send, then unfreezes
}

const char *CCCastName(int i) {
    return GetAvatar((USHORT)g_cast[i])->m_name;
}

// The avatar's icon pose (the .avb's designated head shot) for pickers.
CGImageRef CCCastIcon(int i) {
    CAvatarX *av = GetAvatar((USHORT)g_cast[i]);
    if (!av) return NULL;
    int pose = av->m_icon ? av->m_icon - 1 : 0;
    if (pose >= (int)av->m_arrPoses.size()) pose = 0;
    return av->m_arrPoses.empty() ? NULL : PoseCG(av->m_arrPoses[pose]);
}

void CCSayLink(int castIndex, const char *text, int mode, const char *url) {
    static const USHORT modes[] = { BM_SAY, BM_THINK, BM_WHISPER, BM_ACTION };
    GetEngine()->Say(g_cast[castIndex], text, modes[mode & 3], url);
}

void CCSay(int castIndex, const char *text, int mode) {
    CCSayLink(castIndex, text, mode, NULL);
}

static bool DumpPagePNG(const char *path, double pixelScale) {
    CCSetVisibleRect(CGRectMake(-1e9, -1e9, 2e9, 2e9));   // export = everything
    CGSize sz = CCPageSize();
    size_t W = (size_t)ceil(sz.width * pixelScale), H = (size_t)ceil(sz.height * pixelScale);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(NULL, W, H, 8, 0, cs, kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    if (!ctx) return false;
    CGContextScaleCTM(ctx, pixelScale, pixelScale);
    CGContextTranslateCTM(ctx, 0, sz.height);   // flip to y-down like the view
    CGContextScaleCTM(ctx, 1, -1);
    CGContextSetRGBFillColor(ctx, 0.93, 0.93, 0.93, 1);
    CGContextFillRect(ctx, CGRectMake(0, 0, sz.width, sz.height));
    CCRenderPage(ctx);
    CGImageRef im = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, strlen(path), false);
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, NULL);
    bool ok = false;
    if (dst) {
        CGImageDestinationAddImage(dst, im, NULL);
        ok = CGImageDestinationFinalize(dst);
        CFRelease(dst);
    }
    CFRelease(url);
    CGImageRelease(im);
    return ok;
}

int CCExportPNG(const char *path) { return DumpPagePNG(path, 2.0) ? 1 : 0; }

int CCExportPDF(const char *path) {
    CCSetVisibleRect(CGRectMake(-1e9, -1e9, 2e9, 2e9));   // export = everything
    CGSize sz = CCPageSize();
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path,
                                                           strlen(path), false);
    CGRect media = CGRectMake(0, 0, sz.width, sz.height);
    CGContextRef ctx = CGPDFContextCreateWithURL(url, &media, NULL);
    CFRelease(url);
    if (!ctx) return 0;
    CGPDFContextBeginPage(ctx, NULL);
    CGContextTranslateCTM(ctx, 0, sz.height);   // flip to y-down like the view
    CGContextScaleCTM(ctx, 1, -1);
    CGContextSetRGBFillColor(ctx, 0.93, 0.93, 0.93, 1);
    CGContextFillRect(ctx, media);
    CCRenderPage(ctx);
    CGPDFContextEndPage(ctx);
    CGPDFContextClose(ctx);
    CGContextRelease(ctx);
    return 1;
}

int CCSelftest(const char *artDir, const char *outPath) {
    srand(12345);
    g_pfnTextExtent = HookExtent;
    g_pfnTextMetrics = HookMetrics;
    ComicEngine *eng = GetEngine();
    eng->Start(12);
    char path[1024];
    const char *files[] = { "anna.avb", "buck.avb", "susan.avb" };
    UINT ids[3];
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof(path), "%s/%s", artDir, files[i]);
        ids[i] = eng->AddAvatar(path);
        if (!ids[i]) { fprintf(stderr, "FAIL: could not load %s\n", path); return 1; }
    }
    // exercise the backdrop path: panels compose over room.bgb
    LoadBackdrops(artDir);
    if (CCBackdropCount()) CCSetBackdrop(CCBackdropCount() >= 5 ? 5 : 1);   // "room" in comicart
    // same script as the phase-1 CLI self-check
    struct { int who; const char *text; USHORT mode; } script[] = {
        {0, "Hi everyone!", BM_SAY},
        {1, "Welcome back Anna. How was the trip?", BM_SAY},
        {0, "AMAZING!!!", BM_SAY},
        {2, "I'm so jealous :(", BM_SAY},
        {1, "hehe you should have come with us", BM_SAY},
        {2, "hmm what shall I do", BM_THINK},
        {0, "looks around the room nervously", BM_ACTION},
        {1, "psst... meet me later ;)", BM_WHISPER},
        {2, "This is a much longer message that should wrap over several lines "
            "inside the balloon and maybe even overflow into a second panel if it "
            "gets long enough, which is exactly the behavior we want to exercise "
            "here with the split-height machinery doing its thing.", BM_SAY},
        {0, "Bye all! :)", BM_SAY},
    };
    for (auto &s : script)
        if (!eng->Say(ids[s.who], s.text, s.mode)) { fprintf(stderr, "FAIL: Say\n"); return 1; }
    if (!DumpPagePNG(outPath, 2.0)) { fprintf(stderr, "FAIL: PNG write\n"); return 1; }
    char pdfPath[1080];
    snprintf(pdfPath, sizeof(pdfPath), "%s.pdf", outPath);
    if (!CCExportPDF(pdfPath)) { fprintf(stderr, "FAIL: PDF write\n"); return 1; }
    printf("RENDER SELF-CHECK PASSED: %d panels -> %s\n",
           eng->m_page->m_panels.GetCount(), outPath);
    return 0;
}
