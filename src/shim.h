// shim.h — minimal Win32/MFC compatibility layer so the Comic Chat
// composition engine (ported from v2.5-beta-1-modern) builds with clang on macOS.
// Only what the ported files actually use.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <cassert>
#include <cmath>
#include <list>
#include <vector>
#include <string>
#include <algorithm>

// --- basic Win types ---
typedef int            BOOL;
typedef uint8_t        BYTE, UCHAR;
typedef uint16_t       WORD, USHORT;
typedef int16_t        SHORT;
typedef uint32_t       DWORD, UINT, ULONG;
typedef int32_t        LONG;
typedef char           CHAR;
typedef const char    *LPCSTR, *LPCTSTR;
typedef char          *LPSTR, *LPTSTR;
typedef uint32_t       COLORREF;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define RGB(r,g,b) ((COLORREF)(((BYTE)(r))|(((WORD)(g))<<8)|(((DWORD)(b))<<16)))

struct POINT { LONG x, y; };
struct SIZE  { LONG cx, cy; };
struct RECT  { LONG left, top, right, bottom; };

struct CPoint : POINT {
    CPoint() { x = y = 0; }
    CPoint(LONG px, LONG py) { x = px; y = py; }
};
struct CSize : SIZE {
    CSize() { cx = cy = 0; }
    CSize(LONG w, LONG h) { cx = w; cy = h; }
};

#define ASSERT(e)  assert(e)
#define VERIFY(e)  do { bool _ok = !!(e); assert(_ok); (void)_ok; } while (0)
#define TRACE(...) ((void)0)

// Windows min/max accept mixed integer types; std::min does not.
template <class A, class B> constexpr auto min(A a, B b) { return a < b ? a : b; }
template <class A, class B> constexpr auto max(A a, B b) { return a > b ? a : b; }
inline int stricmp(const char *a, const char *b) { return strcasecmp(a, b); }

// --- MFC-ish containers (POSITION iteration semantics preserved) ---
typedef void *POSITION;   // encodes 1-based index into the list snapshot

class CPtrList {
public:
    std::vector<void *> v;
    POSITION GetHeadPosition() const { return v.empty() ? nullptr : (POSITION)(intptr_t)1; }
    POSITION GetTailPosition() const { return v.empty() ? nullptr : (POSITION)(intptr_t)v.size(); }
    void *GetNext(POSITION &p) const {
        intptr_t i = (intptr_t)p; void *r = v[i - 1];
        p = (i >= (intptr_t)v.size()) ? nullptr : (POSITION)(i + 1);
        return r;
    }
    void *GetPrev(POSITION &p) const {
        intptr_t i = (intptr_t)p; void *r = v[i - 1];
        p = (i <= 1) ? nullptr : (POSITION)(i - 1);
        return r;
    }
    void *GetAt(POSITION p) const { return v[(intptr_t)p - 1]; }
    void SetAt(POSITION p, void *x) { v[(intptr_t)p - 1] = x; }
    POSITION FindIndex(int i) const { return (i < 0 || i >= (int)v.size()) ? nullptr : (POSITION)(intptr_t)(i + 1); }
    void AddTail(void *x) { v.push_back(x); }
    void AddHead(void *x) { v.insert(v.begin(), x); }
    void *RemoveTail() { void *r = v.back(); v.pop_back(); return r; }
    void *GetTail() const { return v.back(); }
    void *GetHead() const { return v.front(); }
    int GetCount() const { return (int)v.size(); }
    void RemoveAll() { v.clear(); }
};

class CPtrArray {
public:
    std::vector<void *> v;
    void SetSize(int n, int /*grow*/ = 0) { v.resize(n); }
    int Add(void *x) { v.push_back(x); return (int)v.size() - 1; }
    void InsertAt(int i, void *x) { v.insert(v.begin() + i, x); }
    void RemoveAt(int i) { v.erase(v.begin() + i); }
    int GetUpperBound() const { return (int)v.size() - 1; }
    int GetSize() const { return (int)v.size(); }
    void *&operator[](int i) { return v[i]; }
    void *operator[](int i) const { return v[i]; }
    void FreeExtra() {}
};

template <class BASE, class T>
class CTypedPtrArray : public CPtrArray {
public:
    T operator[](int i) const { return (T)v[i]; }
    T &operator[](int i) { return (T &)v[i]; }
};

class CDWordArray {
public:
    std::vector<DWORD> v;
    int GetSize() const { return (int)v.size(); }
    int GetUpperBound() const { return (int)v.size() - 1; }
    DWORD GetAt(int i) const { return v[i]; }
    void Add(DWORD d) { v.push_back(d); }
    const DWORD *GetData() const { return v.data(); }
};

// --- text measurement: replaces CDC/CFont/GetTextExtent ---
// ponytail: fixed synthetic metrics (per-char width table for a "comic" face);
// swap in CoreText measurement in the Mac app for real fidelity.
class CFont {
public:
    int m_pointSize;   // e.g. 12
    bool m_italic;
    CFont(int pts = 12, bool italic = false) : m_pointSize(pts), m_italic(italic) {}
    int Height() const { return m_pointSize * 20; }            // twips
    int CharWidth(unsigned char c) const {                     // crude proportional widths
        if (c == ' ') return m_pointSize * 20 * 5 / 12;
        if (strchr("iljI.,'!:;|", c)) return m_pointSize * 20 * 4 / 12;
        if (strchr("mwMW@", c)) return m_pointSize * 20 * 12 / 12;
        if (c >= 'A' && c <= 'Z') return m_pointSize * 20 * 9 / 12;
        return m_pointSize * 20 * 7 / 12;
    }
};

struct TEXTMETRIC { int tmHeight, tmExternalLeading, tmDescent; };

// Phase-2 hooks: the Mac app installs CoreText-backed measurement here
// (results in twips); when unset, the synthetic table above is used (CLI build).
inline CSize (*g_pfnTextExtent)(const CFont *, const char *, int) = nullptr;
inline BOOL (*g_pfnTextMetrics)(const CFont *, TEXTMETRIC *) = nullptr;

class CDC {
public:
    CFont *m_font = nullptr;
    CFont *SelectObject(CFont *f) { CFont *o = m_font; m_font = f; return o; }
    CSize GetTextExtent(const char *s, int len) const {
        ASSERT(m_font);
        if (g_pfnTextExtent) return g_pfnTextExtent(m_font, s, len);
        int w = 0;
        for (int i = 0; i < len; i++) w += m_font->CharWidth((unsigned char)s[i]);
        return CSize(w, m_font->Height());
    }
    BOOL GetTextMetrics(TEXTMETRIC *tm) const {
        ASSERT(m_font);
        if (g_pfnTextMetrics) return g_pfnTextMetrics(m_font, tm);
        tm->tmHeight = m_font->Height();
        tm->tmExternalLeading = 0;
        tm->tmDescent = m_font->Height() / 5;
        return TRUE;
    }
};
typedef CDC CClientDC;
CClientDC *GetClientDC();

inline char *CharNext(char *p) { return p + 1; }              // ASCII build
inline const char *CharNext(const char *p) { return p + 1; }
#define my_isspace(c) ((c) == ' ' || (c) == '\t' || (c) == '\r' || (c) == '\n')
