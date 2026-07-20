#!/usr/bin/env python3
"""Phase 0 spike: decode Comic Chat .avb (avatar) / .bgb (backdrop) files.

Dumps every pose as a transparent PNG plus a metadata.json per file.
Pure stdlib (zlib + struct); format ported from v2.5-beta-1-modern/avbfile.cpp.

Usage:  python3 avbdump.py <file.avb|file.bgb|dir> [outdir]
"""
import json, os, struct, sys, zlib

# --- constants from avbfile.h ---
AF_MAGIC, AF_MAGIC_NEW = 0x81, 0x8181
AT_SIMPLE, AT_COMPLEX, AT_BACKDROP = 1, 2, 3
AIF_DIB, AIF_LZDEFLATE = 0, 1
AIP_NOPALETTE, AIP_GLOBAL, AIP_LOCAL, AIP_MONO, AIP_MASKEDMONO, AIP_DUALMASK = range(6)
(AK_NAME, AK_FLAGS, AK_ICON, AK_NFACES, AK_NTORSOS, AK_STARTDATA, AK_ENDDATA,
 AK_STYLE, AK_NBODIES, AK_NFACES2, AK_NTORSOS2, AK_NBODIES2) = range(1, 13)
AK_ICON_NEW, AK_COLORPALETTE, AK_BACKDROP, AK_COPYRIGHT = 256, 257, 258, 259
AK_ORIGINAL_URL, AK_OVERRIDE_URL, AK_USAGE_FLAGS, AK_OFFSET_ADJ = 260, 261, 262, 263
MONO_PAL = [(255, 255, 255), (0, 0, 0)]
MASKEDMONO_PAL = [(255, 255, 255), (0, 0, 0), (128, 0, 0), (0, 0, 128)]
EMOTIONS = ["neutral0", "happy", "coy", "bored", "scared", "sad", "angry", "shout",
            "laugh", "neutral", "wave", "pointother", "pointself", "doublepoint",
            "shrug", "3qrwalk", "sidewalk", "3qfwalk"]


class Stream:
    def __init__(self, data): self.d, self.p = data, 0

    def read(self, n):
        b = self.d[self.p:self.p + n]
        if len(b) != n: raise EOFError(f"wanted {n} bytes at {self.p}")
        self.p += n
        return b

    def u8(self): return self.read(1)[0]
    def u16(self): return struct.unpack("<H", self.read(2))[0]
    def u32(self): return struct.unpack("<I", self.read(4))[0]
    def i32(self): return struct.unpack("<i", self.read(4))[0]

    def cstr(self):
        end = self.d.index(0, self.p)
        s = self.d[self.p:end].decode("cp1252", "replace")
        self.p = end + 1
        return s


def dib_stride(width, bpp):
    if bpp < 8: width += (8 // bpp) - 1  # avbfile.cpp DIBStorageWidth
    return ((width * bpp // 8) + 3) & ~3


def read_palette(s):
    n = s.u16()
    return [tuple(s.read(3)) for _ in range(n)]  # stored R,G,B


def decode_bmp(s):
    """Full BMP file (fileheader+infoheader+colors+bits) at current position."""
    start = s.p
    if s.read(2) != b"BM": raise ValueError("not a BMP")
    s.read(8)
    bits_off = s.u32()
    hdr_size = s.u32()
    if hdr_size == 12:  # BITMAPCOREHEADER
        w, h, _, bpp = struct.unpack("<HHHH", s.read(8))
        ncolors = 2 ** bpp if bpp <= 8 else 0
        pal = [tuple(reversed(s.read(3))) for _ in range(ncolors)]  # BGR triples
    else:
        w, h, _, bpp, comp, _, _, _, clrused, _ = struct.unpack("<iiHHIIiiII", s.read(36))
        s.read(hdr_size - 40)
        if comp: raise ValueError(f"compressed BMP (biCompression={comp})")
        ncolors = clrused or (2 ** bpp if bpp <= 8 else 0)
        pal = [tuple(reversed(s.read(4)[:3])) for _ in range(ncolors)]  # BGRX
    s.p = start + bits_off
    bits = s.read(dib_stride(w, bpp) * abs(h))
    return dict(w=w, h=abs(h), bpp=bpp, pal=pal, bits=bits, topdown=h < 0)


def decode_zlib_image(s, pal_type, global_pal):
    """AIF_LZDEFLATE image at current position (avbfile.cpp CAvatarFileZlibImage)."""
    if pal_type == AIP_LOCAL:
        if s.u16() != AK_COLORPALETTE: raise ValueError("no inline palette")
        s.u16()  # record size
        pal = read_palette(s)
    elif pal_type == AIP_GLOBAL: pal = global_pal
    elif pal_type == AIP_MONO: pal = MONO_PAL
    elif pal_type in (AIP_MASKEDMONO, AIP_DUALMASK): pal = MASKEDMONO_PAL
    else: pal = []
    hdr_size = s.u32()
    hdr = struct.pack("<I", hdr_size) + s.read(hdr_size - 4)
    w, h, _, bpp = struct.unpack("<iiHH", hdr[4:16])
    unc, comp = s.u32(), s.u32()
    bits = zlib.decompress(s.read(comp)) if unc else b""
    if len(bits) != dib_stride(w, bpp) * abs(h): raise ValueError("size mismatch")
    return dict(w=w, h=abs(h), bpp=bpp, pal=pal, bits=bits, topdown=h < 0)


def load_image(s, off, fmt, pal_type, global_pal):
    s.p = off
    if fmt == AIF_DIB: return decode_bmp(s)
    if fmt == AIF_LZDEFLATE: return decode_zlib_image(s, pal_type, global_pal)
    raise ValueError(f"unknown image format {fmt}")


def pixels(img):
    """Rows of palette indices (or (r,g,b) for 24bpp), top-down."""
    w, bpp, stride = img["w"], img["bpp"], dib_stride(img["w"], img["bpp"])
    rows = []
    for y in range(img["h"]):
        raw = img["bits"][y * stride:(y + 1) * stride]
        if bpp == 8: row = list(raw[:w])
        elif bpp == 24: row = [(raw[x * 3 + 2], raw[x * 3 + 1], raw[x * 3]) for x in range(w)]
        elif bpp == 4: row = [(raw[x >> 1] >> (0 if x & 1 else 4)) & 0xF for x in range(w)]
        elif bpp == 2: row = [(raw[x >> 2] >> (6 - 2 * (x & 3))) & 3 for x in range(w)]
        elif bpp == 1: row = [(raw[x >> 3] >> (7 - (x & 7))) & 1 for x in range(w)]
        else: raise ValueError(f"bpp {bpp}")
        rows.append(row)
    if not img["topdown"]: rows.reverse()
    return rows


def write_png(path, w, h, rgba_rows):
    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c))
    raw = b"".join(b"\0" + bytes(r) for r in rgba_rows)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def compose_png(path, img, mask):
    """Palette image + optional 1bpp mask -> RGBA PNG.
    Mask palette: bit0=white, bit1=black; white ANDs to 'keep background',
    so mask pixel 0 (white) = transparent, 1 (black) = opaque."""
    px, pal = pixels(img), img["pal"]
    mrows = pixels(mask) if mask else None
    rows = []
    for y, row in enumerate(px):
        out = []
        for x, v in enumerate(row):
            if img["bpp"] == 2:  # masked-mono pairs: bit0=image (1=black), bit1=mask (1=opaque)
                (r, g, b), a = ((0, 0, 0) if v & 1 else (255, 255, 255)), (255 if v & 2 else 0)
                out += [r, g, b, a]
                continue
            r, g, b = v if img["bpp"] == 24 else (pal[v] if v < len(pal) else (255, 0, 255))
            a = 255
            if mrows is not None:
                # dual-mask 2bpp: bit0=mask (opaque), bit1=aura; 1bpp mono masks unaffected
                a = 255 if (y < len(mrows) and x < len(mrows[y]) and mrows[y][x] & 1) else 0
            out += [r, g, b, a]
        rows.append(out)
    write_png(path, img["w"], img["h"], rows)


def read_recs(s, kind, old, adj, count_key):
    """Body/face/torso record arrays (avbfile.cpp LoadBodyRecs/LoadFaceRecs/LoadTorsoRecs)."""
    n = s.u16()
    recs, prev_img = [], None
    for _ in range(n):
        img, msk, aura = s.u32(), s.u32(), s.u32()
        emotion, intensity = s.u16(), s.u8()
        r = dict(emotion=EMOTIONS[emotion] if emotion < len(EMOTIONS) else emotion,
                 intensity=round(intensity / 255, 3))
        if kind == "face":
            r["cx"], r["cy"] = s.u16(), s.u16()
            r["cxDelta"], r["cyDelta"] = s.u16(), s.u16()
        elif kind == "torso":
            r["cx"], r["cy"] = s.u16(), s.u16()
        if kind != "torso":
            r["x"], r["y"] = s.u16(), s.u16()
        if old:
            s.read(16)
            fmts, pals = (AIF_DIB,) * 3, (AIP_NOPALETTE, AIP_MONO, AIP_MONO)
        else:
            fmts, pals = tuple(s.read(3)), tuple(s.read(3))
        if img != prev_img:  # ditto-compression: same offset reuses previous pose
            r["pose"] = dict(offsets=[(o + adj[0]) if o else 0 for o in (img, msk, aura)],
                             formats=fmts, palettes=pals)
            prev_img = img
        else:
            r["pose"] = recs[-1]["pose"]
        recs.append(r)
    return recs


def parse_avatar(s, meta):
    adj = [0]
    recs = {"body": [], "face": [], "torso": []}
    icon = None
    global_pal = []
    while True:
        tag = s.u16()
        size = s.u16() if tag >= AK_ICON_NEW else 0
        if tag == AK_STARTDATA: break
        if tag == AK_NAME: meta["name"] = s.cstr()
        elif tag == AK_COPYRIGHT: meta["copyright"] = s.cstr()
        elif tag in (AK_ORIGINAL_URL, AK_OVERRIDE_URL): meta.setdefault("urls", []).append(s.cstr())
        elif tag == AK_STYLE: meta["style"] = s.u16()
        elif tag == AK_FLAGS: meta["flags"] = s.u16()
        elif tag == AK_USAGE_FLAGS: meta["usage_flags"] = s.u8()
        elif tag == AK_COLORPALETTE: global_pal += read_palette(s)
        elif tag == AK_OFFSET_ADJ: adj[0] += s.i32()
        elif tag in (AK_ICON, AK_ICON_NEW):
            off = s.u32()
            fmt, pal = (s.u8(), s.u8()) if tag == AK_ICON_NEW else (AIF_DIB, AIP_NOPALETTE)
            icon = dict(offsets=[off + adj[0], 0, 0], formats=(fmt, 0, 0), palettes=(pal, 0, 0))
        elif tag in (AK_NBODIES, AK_NBODIES2): recs["body"] = read_recs(s, "body", tag == AK_NBODIES, adj, "")
        elif tag in (AK_NFACES, AK_NFACES2): recs["face"] = read_recs(s, "face", tag == AK_NFACES, adj, "")
        elif tag in (AK_NTORSOS, AK_NTORSOS2): recs["torso"] = read_recs(s, "torso", tag == AK_NTORSOS, adj, "")
        elif tag >= AK_ICON_NEW: s.read(size)
        else: raise ValueError(f"unskippable old tag {tag}")
    return recs, icon, global_pal


def parse_backdrop(s, meta):
    adj = 0
    while True:
        tag = s.u16()
        if tag == AK_STARTDATA: raise ValueError("no AK_BACKDROP record found")
        if tag < AK_ICON_NEW: raise ValueError(f"old tag {tag} in backdrop")
        size = s.u16()
        if tag == AK_BACKDROP:
            off, fmt, pt = s.u32(), s.u8(), s.u8()
            return load_image(s, off + adj, fmt, pt, [])
        if tag in (AK_ORIGINAL_URL, AK_OVERRIDE_URL): meta.setdefault("urls", []).append(s.cstr())
        elif tag == AK_COPYRIGHT: meta["copyright"] = s.cstr()
        elif tag == AK_OFFSET_ADJ: adj += s.i32()
        else: s.read(size)


def dump_file(path, outroot):
    name = os.path.splitext(os.path.basename(path))[0]
    outdir = os.path.join(outroot, name)
    os.makedirs(outdir, exist_ok=True)
    s = Stream(open(path, "rb").read())
    meta = {"file": os.path.basename(path)}
    npng = 0

    if s.d[:2] == b"BM":  # some .bgb are plain BMP files
        compose_png(os.path.join(outdir, "backdrop.png"), decode_bmp(s), None)
        meta["type"] = "backdrop (plain bmp)"
        npng = 1
    else:
        magic, ftype, ver = s.u16(), s.u16(), s.u16()
        if magic not in (AF_MAGIC, AF_MAGIC_NEW): raise ValueError("bad magic")
        meta["version"] = ver
        if ftype == AT_BACKDROP:
            meta["type"] = "backdrop"
            compose_png(os.path.join(outdir, "backdrop.png"), parse_backdrop(s, meta), None)
            npng = 1
        else:
            meta["type"] = {AT_SIMPLE: "simple avatar", AT_COMPLEX: "complex avatar"}[ftype]
            recs, icon, gpal = parse_avatar(s, meta)
            seen = {}
            for kind in ("body", "face", "torso"):
                for i, r in enumerate(recs[kind]):
                    key = tuple(r["pose"]["offsets"])
                    if key not in seen:
                        p = r["pose"]
                        img = load_image(s, p["offsets"][0], p["formats"][0], p["palettes"][0], gpal)
                        mask = None
                        if p["offsets"][1]:
                            mask = load_image(s, p["offsets"][1], p["formats"][1], p["palettes"][1], gpal)
                        fn = f"{kind}_{i:02d}_{recs[kind][i]['emotion']}.png"
                        compose_png(os.path.join(outdir, fn), img, mask)
                        seen[key] = fn
                        npng += 1
                    r["png"] = seen[key]
                    del r["pose"]
            if icon:
                img = load_image(s, icon["offsets"][0], icon["formats"][0], icon["palettes"][0], gpal)
                compose_png(os.path.join(outdir, "icon.png"), img, None)
                npng += 1
            meta["records"] = recs
    json.dump(meta, open(os.path.join(outdir, "metadata.json"), "w"), indent=1)
    return npng


def main():
    target = sys.argv[1] if len(sys.argv) > 1 else "."
    outroot = sys.argv[2] if len(sys.argv) > 2 else "out"
    files = ([os.path.join(target, f) for f in sorted(os.listdir(target))
              if f.lower().endswith((".avb", ".bgb"))]
             if os.path.isdir(target) else [target])
    ok = 0
    for f in files:
        try:
            n = dump_file(f, outroot)
            print(f"OK   {os.path.basename(f):16s} {n:3d} images")
            ok += 1
        except Exception as e:
            print(f"FAIL {os.path.basename(f):16s} {e}")
    print(f"\n{ok}/{len(files)} files decoded -> {outroot}/")
    return 0 if ok == len(files) else 1


if __name__ == "__main__":
    sys.exit(main())
