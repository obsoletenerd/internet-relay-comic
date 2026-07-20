// avb.cpp — .avb/.bgb reader, ported from v2.5-beta-1-modern/avbfile.cpp.
// Same record/tag structure, ditto-compression, EmotionToFloat mapping, and
// masked-mono handling as the original; the CAvatarStream class hierarchy is
// collapsed into a flat buffer parser (validated against the Phase-0 tool).
// ponytail: poses decode eagerly at load (1.5MB of art total); the original's
// lazy per-pose stream loads matter only for 1996 memory budgets.
#include "shim.h"
#include "avatar.h"
#include <zlib.h>

// --- constants from avbfile.h ---
#define AF_MAGICNUM      0x81
#define AF_MAGICNUM_NEW  0x8181
#define AT_SIMPLE   1
#define AT_COMPLEX  2
#define AT_BACKDROP 3
enum { AIF_DIB = 0, AIF_LZDEFLATE = 1 };
enum { AIP_NOPALETTE = 0, AIP_GLOBALPALETTE, AIP_LOCALPALETTE,
       AIP_MONOCHROME, AIP_MASKEDMONO, AIP_DUALMASK };
enum {
    AK_NAME = 1, AK_FLAGS = 2, AK_ICON = 3, AK_NFACES = 4, AK_NTORSOS = 5,
    AK_STARTDATA = 6, AK_ENDDATA = 7, AK_STYLE = 8, AK_NBODIES = 9,
    AK_NFACES2 = 10, AK_NTORSOS2 = 11, AK_NBODIES2 = 12,
    AK_ICON_NEW = 256, AK_COLORPALETTE = 257, AK_BACKDROP = 258,
    AK_COPYRIGHT = 259, AK_ORIGINAL_URL = 260, AK_OVERRIDE_URL = 261,
    AK_USAGE_FLAGS = 262, AK_OFFSET_ADJUSTMENT = 263,
};

static const COLORREF MonochromePalette[] = { RGB(255,255,255), RGB(0,0,0) };
static const COLORREF MaskedMonoPalette[] = { RGB(255,255,255), RGB(0,0,0), RGB(128,0,0), RGB(0,0,128) };

// avatario.cpp emFloats[]
static const float emFloats[] = {
    0.0f, EM_HAPPY, EM_COY, EM_BORED, EM_SCARED, EM_SAD, EM_ANGRY, EM_SHOUT,
    EM_LAUGH, EM_NEUTRAL, EM_WAVE, EM_POINTOTHER, EM_POINTSELF, EM_DOUBLEPOINT,
    EM_SHRUG, EM_3QRWALK, EM_SIDEWALK, EM_3QFWALK,
};

float EmotionToFloat(int index) {
    if (index < 0 || index >= (int)(sizeof(emFloats) / sizeof(emFloats[0])))
        return 0.0;
    return emFloats[index];
}

// dib.cpp DIBStorageWidth
static UINT DIBStorageWidth(UINT nWidth, UINT nBitCount) {
    if (nBitCount < 8)
        nWidth += (8 / nBitCount) - 1;
    return (((nWidth * nBitCount) / 8) + 3) & ~3u;
}

// --- flat-buffer reader ---
struct Reader {
    const BYTE *d;
    size_t n, p = 0;
    bool ok = true;
    Reader(const BYTE *data, size_t len) : d(data), n(len) {}
    bool need(size_t k) { if (p + k > n) { ok = false; return false; } return true; }
    BYTE u8()   { if (!need(1)) return 0; return d[p++]; }
    USHORT u16(){ if (!need(2)) return 0; USHORT v; memcpy(&v, d + p, 2); p += 2; return v; }
    DWORD u32() { if (!need(4)) return 0; DWORD v; memcpy(&v, d + p, 4); p += 4; return v; }
    int32_t i32(){ return (int32_t)u32(); }
    std::string cstr(size_t maxLen) {
        std::string s;
        while (ok && s.size() < maxLen) { char c = (char)u8(); if (!c) break; s += c; }
        return s;
    }
    void skip(size_t k) { if (need(k)) p += k; }
};

static bool ReadPalette(Reader &r, std::vector<COLORREF> &pal) {
    USHORT nEntries = r.u16();
    if (nEntries > 2048) return false;
    pal.clear();
    for (int i = 0; i < nEntries; i++) {
        BYTE rr = r.u8(), gg = r.u8(), bb = r.u8();   // stored as 3-byte COLORREF (R,G,B)
        pal.push_back(RGB(rr, gg, bb));
    }
    return r.ok;
}

// Parse a whole embedded BMP file at current position (AIF_DIB path).
static CImage *DecodeBmp(Reader &r) {
    size_t start = r.p;
    if (r.u16() != 0x4D42) return nullptr;          // 'BM'
    r.skip(8);
    DWORD bitsOff = r.u32();
    DWORD hdrSize = r.u32();
    auto img = new CImage;
    if (hdrSize == 12) {                            // BITMAPCOREHEADER
        img->w = r.u16(); img->h = r.u16();
        r.u16(); img->bpp = r.u16();
        int ncolors = img->bpp <= 8 ? (1 << img->bpp) : 0;
        for (int i = 0; i < ncolors; i++) {
            BYTE b = r.u8(), g = r.u8(), rr = r.u8();
            img->pal.push_back(RGB(rr, g, b));
        }
    } else {
        img->w = r.i32(); img->h = r.i32();
        r.u16(); img->bpp = r.u16();
        DWORD comp = r.u32();
        r.skip(12);
        DWORD clrUsed = r.u32();
        r.skip(4);
        r.skip(hdrSize - 40);
        if (comp != 0) { delete img; return nullptr; }
        int ncolors = clrUsed ? clrUsed : (img->bpp <= 8 ? (1 << img->bpp) : 0);
        for (int i = 0; i < ncolors; i++) {
            BYTE b = r.u8(), g = r.u8(), rr = r.u8(); r.u8();
            img->pal.push_back(RGB(rr, g, b));
        }
    }
    bool topdown = img->h < 0;
    img->h = abs(img->h);
    size_t sz = (size_t)DIBStorageWidth(img->w, img->bpp) * img->h;
    r.p = start + bitsOff;
    if (!r.need(sz)) { delete img; return nullptr; }
    img->bits.assign(r.d + r.p, r.d + r.p + sz);
    r.p += sz;
    if (topdown) {   // normalize to bottom-up like the rest of the code expects
        size_t stride = DIBStorageWidth(img->w, img->bpp);
        for (int y = 0; y < img->h / 2; y++)
            std::swap_ranges(img->bits.begin() + y * stride,
                             img->bits.begin() + (y + 1) * stride,
                             img->bits.begin() + (img->h - 1 - y) * stride);
    }
    return img;
}

// AIF_LZDEFLATE image at current position (CAvatarFileZlibImage::Read).
static CImage *DecodeZlibImage(Reader &r, BYTE palType, const std::vector<COLORREF> &globalPal) {
    std::vector<COLORREF> pal;
    switch (palType) {
        case AIP_LOCALPALETTE: {
            if (r.u16() != AK_COLORPALETTE) return nullptr;
            r.u16();   // record size
            if (!ReadPalette(r, pal)) return nullptr;
            break;
        }
        case AIP_GLOBALPALETTE: pal = globalPal; break;
        case AIP_MONOCHROME: pal.assign(MonochromePalette, MonochromePalette + 2); break;
        case AIP_MASKEDMONO:
        case AIP_DUALMASK: pal.assign(MaskedMonoPalette, MaskedMonoPalette + 4); break;
        default: break;
    }
    DWORD hdrSize = r.u32();
    if (hdrSize < 40 || hdrSize > 40 * 6) return nullptr;
    auto img = new CImage;
    img->pal = pal;
    img->w = r.i32(); img->h = r.i32();
    r.u16(); img->bpp = r.u16();
    r.skip(hdrSize - 16);   // rest of BITMAPINFOHEADER (biSize was not stored)
    DWORD unc = r.u32(), comp = r.u32();
    if (unc > 2048u * 1024u || comp > 2048u * 1024u || !r.need(comp)) { delete img; return nullptr; }
    img->bits.resize(unc);
    uLongf outLen = unc;
    if (unc && uncompress(img->bits.data(), &outLen, r.d + r.p, comp) != Z_OK) { delete img; return nullptr; }
    r.p += comp;
    if (outLen != (uLongf)(DIBStorageWidth(img->w, img->bpp) * img->h)) { delete img; return nullptr; }
    return img;
}

static CImage *LoadImageAt(Reader &r, DWORD off, BYTE fmt, BYTE palType,
                           const std::vector<COLORREF> &globalPal) {
    if (off == 0 || off >= r.n) return nullptr;
    Reader sub(r.d, r.n);
    sub.p = off;
    switch (fmt) {
        case AIF_DIB:       return DecodeBmp(sub);
        case AIF_LZDEFLATE: return DecodeZlibImage(sub, palType, globalPal);
        default:            return nullptr;
    }
}

// Pose bookkeeping during load (offsets/formats gathered per record; images
// resolved after the record loop, with ditto-compression by image offset).
struct PoseRef { DWORD off[3]; BYTE fmt[3]; BYTE pt[3]; };

struct LoadCtx {
    std::vector<PoseRef> poses;   // poseID = index+1
    long adj = 0;
    DWORD prevImageOffset = 0;

    USHORT CreatePoseWithMask(DWORD *offs, BYTE *fmts, BYTE *pts) {
        PoseRef pr;
        memcpy(pr.off, offs, sizeof(pr.off));
        memcpy(pr.fmt, fmts, 3);
        memcpy(pr.pt, pts, 3);
        // CPose constructor: masked-mono poses carry no separate mask/aura
        if (pr.pt[0] == AIP_MASKEDMONO) pr.off[1] = pr.off[2] = 0;
        else if (pr.pt[1] == AIP_DUALMASK && pr.off[1] != 0) pr.off[2] = 0;
        poses.push_back(pr);
        return (USHORT)poses.size();
    }
};

#define ADJUST_OFFSET(dwOffset, lBy) if (dwOffset) dwOffset = (DWORD)(((long)(dwOffset)) + (lBy))

// Read one body/face/torso record array. kind: 0=body(RBODYREC) 1=face 2=torso
template <class REC>
static bool LoadRecs(Reader &r, LoadCtx &ctx, bool oldTag, int kind, REC **outRecs, short *outCount) {
    USHORT nCount = r.u16();
    if (!r.ok) return false;
    REC *recs = (REC *)calloc(nCount, sizeof(REC));
    USHORT prevPose = 0;
    ctx.prevImageOffset = 0;   // per record array, as in the original LoadXxxRecs
    for (int i = 0; i < nCount; i++) {
        DWORD offs[3];
        offs[0] = r.u32(); offs[1] = r.u32(); offs[2] = r.u32();
        USHORT emotion = r.u16();
        BYTE intensity = r.u8();
        USHORT cx = 0, cy = 0, cxDelta = 0, cyDelta = 0, x = 0, y = 0;
        if (kind == 1) { cx = r.u16(); cy = r.u16(); cxDelta = r.u16(); cyDelta = r.u16(); }
        if (kind == 2) { cx = r.u16(); cy = r.u16(); }
        if (kind != 2) { x = r.u16(); y = r.u16(); }
        BYTE fmts[3] = {AIF_DIB, AIF_DIB, AIF_DIB};
        BYTE pts[3] = {AIP_NOPALETTE, AIP_MONOCHROME, AIP_MONOCHROME};
        if (oldTag) r.skip(16);
        else { for (int k = 0; k < 3; k++) fmts[k] = r.u8(); for (int k = 0; k < 3; k++) pts[k] = r.u8(); }
        if (!r.ok) { free(recs); return false; }

        USHORT poseID;
        if (offs[0] != ctx.prevImageOffset) {
            ADJUST_OFFSET(offs[0], ctx.adj);
            ADJUST_OFFSET(offs[1], ctx.adj);
            ADJUST_OFFSET(offs[2], ctx.adj);
            poseID = ctx.CreatePoseWithMask(offs, fmts, pts);
            ctx.prevImageOffset = offs[0];
        } else {
            poseID = prevPose;   // ditto case
        }
        prevPose = poseID;

        recs[i].poseID = poseID;
        recs[i].emotion = EmotionToFloat(emotion);
        recs[i].intensity = intensity / (float)255;
        if (kind == 0) { ((RBODYREC *)&recs[i])->faceX = (UCHAR)x; ((RBODYREC *)&recs[i])->faceY = (UCHAR)y; }
        if (kind == 1) {
            FACEREC *f = (FACEREC *)&recs[i];
            f->xCX = cx; f->yCX = cy; f->delta_xCX = cxDelta; f->delta_yCX = cyDelta;
            f->faceX = (UCHAR)x; f->faceY = (UCHAR)y;
        }
        if (kind == 2) { BODYREC *b = (BODYREC *)&recs[i]; b->xCX = cx; b->yCX = cy; }
    }
    *outRecs = recs;
    *outCount = nCount;
    return true;
}

CAvatarX *LoadAvatarFile(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<BYTE> buf(len);
    if (fread(buf.data(), 1, len, f) != (size_t)len) { fclose(f); return nullptr; }
    fclose(f);

    Reader r(buf.data(), buf.size());
    USHORT magic = r.u16(), type = r.u16(), version = r.u16();
    (void)version;
    if (magic != AF_MAGICNUM && magic != AF_MAGICNUM_NEW) return nullptr;

    CAvatarX *av;
    CAvatarSimple *avS = nullptr;
    CAvatarComplex *avC = nullptr;
    switch (type) {
        case AT_SIMPLE:  av = avS = new CAvatarSimple; break;
        case AT_COMPLEX: av = avC = new CAvatarComplex; break;
        default: return nullptr;
    }

    LoadCtx ctx;
    std::vector<COLORREF> globalPal;
    USHORT iconPose = 0;
    bool bOk = true;

    while (bOk && r.ok) {
        USHORT tag = r.u16();
        USHORT size = (tag >= AK_ICON_NEW) ? r.u16() : 0;
        if (!r.ok) { bOk = false; break; }
        if (tag == AK_STARTDATA) break;
        switch (tag) {
            case AK_NAME:      av->m_name = strdup(r.cstr(60).c_str()); break;
            case AK_COPYRIGHT: av->m_pszCopyright = strdup(r.cstr(256).c_str()); break;
            case AK_ORIGINAL_URL:
            case AK_OVERRIDE_URL: r.cstr(512); break;
            case AK_STYLE:     av->m_style = (UCHAR)r.u16(); break;
            case AK_FLAGS:     av->m_flags = (UCHAR)r.u16(); break;
            case AK_USAGE_FLAGS: r.u8(); break;
            case AK_COLORPALETTE: bOk = ReadPalette(r, globalPal); break;
            case AK_OFFSET_ADJUSTMENT: ctx.adj += r.i32(); break;
            case AK_ICON:
            case AK_ICON_NEW: {
                DWORD offs[3] = {0, 0, 0};
                BYTE fmts[3] = {AIF_DIB, 0, 0};
                BYTE pts[3] = {AIP_NOPALETTE, 0, 0};
                offs[0] = r.u32();
                if (tag == AK_ICON_NEW) { fmts[0] = r.u8(); pts[0] = r.u8(); }
                ADJUST_OFFSET(offs[0], ctx.adj);
                iconPose = ctx.CreatePoseWithMask(offs, fmts, pts);
                break;
            }
            case AK_NBODIES:
            case AK_NBODIES2:
                bOk = avS && LoadRecs(r, ctx, tag == AK_NBODIES, 0, &avS->bRec, &avS->m_nBodies);
                break;
            case AK_NFACES:
            case AK_NFACES2:
                bOk = avC && LoadRecs(r, ctx, tag == AK_NFACES, 1, &avC->fRec, &avC->nFaces);
                break;
            case AK_NTORSOS:
            case AK_NTORSOS2:
                bOk = avC && LoadRecs(r, ctx, tag == AK_NTORSOS, 2, &avC->bRec, &avC->nTorsos);
                break;
            default:
                if (tag >= AK_ICON_NEW) r.skip(size);
                else bOk = false;   // unskippable old tag
                break;
        }
    }

    if (!bOk || !r.ok) { delete av; return nullptr; }
    av->m_icon = iconPose;

    // resolve pose images
    for (auto &pr : ctx.poses) {
        auto pose = new CPose;
        for (int k = 0; k < 3; k++)
            pose->m_pdibs[k] = LoadImageAt(r, pr.off[k], pr.fmt[k], pr.pt[k], globalPal);
        av->m_arrPoses.push_back(pose);
    }
    return av;
}

CImage *LoadBackdropFile(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<BYTE> buf(len);
    if (fread(buf.data(), 1, len, f) != (size_t)len) { fclose(f); return nullptr; }
    fclose(f);

    Reader r(buf.data(), buf.size());
    USHORT magic = r.u16();
    if (magic == 0x4D42) { r.p = 0; return DecodeBmp(r); }   // plain BMP
    if (magic != AF_MAGICNUM_NEW) return nullptr;
    if (r.u16() != AT_BACKDROP) return nullptr;
    r.u16();   // version

    long adj = 0;
    while (r.ok) {
        USHORT tag = r.u16();
        if (tag == AK_STARTDATA || tag < AK_ICON_NEW) return nullptr;
        USHORT size = r.u16();
        if (tag == AK_BACKDROP) {
            DWORD off = r.u32();
            BYTE fmt = r.u8(), pt = r.u8();
            if (pt != AIP_LOCALPALETTE && pt != AIP_NOPALETTE) return nullptr;
            ADJUST_OFFSET(off, adj);
            std::vector<COLORREF> noPal;
            return LoadImageAt(r, off, fmt, pt, noPal);
        }
        if (tag == AK_OFFSET_ADJUSTMENT) { adj += r.i32(); continue; }
        if (tag == AK_ORIGINAL_URL || tag == AK_OVERRIDE_URL) { r.cstr(512); continue; }
        if (tag == AK_COPYRIGHT) { r.cstr(256); continue; }
        r.skip(size);
    }
    return nullptr;
}
