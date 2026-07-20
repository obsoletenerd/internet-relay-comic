// render.h — C interface between the renderer/engine side (render.cpp, C++)
// and the AppKit shell (app.mm). Kept C-only so app.mm never sees the shim's
// Win32 typedefs (ObjC's BOOL collides with the shim's).
#pragma once
#include <CoreGraphics/CoreGraphics.h>

#ifdef __cplusplus
extern "C" {
#endif

// Init engine, install CoreText metrics, load every .avb in artDir.
// Returns the cast size (0 = failure).
int CCStart(const char *artDir);
const char *CCCastName(int i);
// Head-shot icon pose for character pickers (cached; do not release).
CGImageRef CCCastIcon(int i);
// mode: 0=Say 1=Think 2=Whisper 3=Action
void CCSay(int castIndex, const char *text, int mode);
// Same, but the resulting balloon links to url (clickable; see CCLink*).
void CCSayLink(int castIndex, const char *text, int mode, const char *url);
// Register a fetched image for a link URL; balloons linking to it render the
// image aspect-fill-cropped inside the bubble. img is retained.
void CCSetLinkImage(const char *url, CGImageRef img);
// Clickable regions of the current page, rebuilt by each CCRenderPage.
int CCLinkCount(void);
CGRect CCLinkRect(int i);          // view coords (y-down)
const char *CCLinkURL(int i);
// One comic page per channel/query: create a fresh page, make one current.
// CCSay/CCPageSize/CCRenderPage all act on the current page.
void *CCNewPage(void);
void CCUsePage(void *page);
void *CCCurrentPage(void);
void CCFreePage(void *page);   // no-op on the current page
// Backdrops (.bgb loaded alongside the avatars): count/names for a picker.
// CCSetBackdrop(0) = plain white; 1..count = that backdrop, stamped onto
// panels created from then on (existing panels keep theirs).
int CCBackdropCount(void);
const char *CCBackdropName(int i);   // i in [0, count)
void CCSetBackdrop(int id);
// Explicit pose for the emotion wheel: emotion is an EM_* angle (k * pi/4,
// k = 0:happy 1:coy 2:bored 3:scared 4:sad 5:angry 6:shout 7:laugh),
// intensity 0..1. Holds for the next message, then text inference resumes.
// intensity <= 0: back to neutral + automatic inference.
void CCSetEmotion(int castIndex, double emotion, double intensity);
// Tell the renderer the view width (points): panels stay fixed-size, as many
// per row as fit, grid centered. 0 = legacy fixed panels-per-row layout.
void CCSetViewWidth(double w);
// Portion of the page on screen; panels outside it skip compositing.
void CCSetVisibleRect(CGRect r);
CGSize CCPageSize(void);
void CCRenderPage(CGContextRef ctx);   // ctx must be y-down (flipped)
// Export the current page. Return 1 on success.
int CCExportPNG(const char *path);
int CCExportPDF(const char *path);
// Scripted conversation → PNG; returns 0 on success (prints failures).
int CCSelftest(const char *artDir, const char *outPath);

#ifdef __cplusplus
}
#endif
