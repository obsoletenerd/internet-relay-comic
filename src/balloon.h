// balloon.h — ported from v2.5-beta-1-modern/balloon.h (layout parts).
// Dropped: drawing, URL/hotlink arrays, rich-text formatting runs (all
// CDWordArray* formatting params remain in signatures but are always NULL).
#pragma once
#include "shim.h"
#include "bbox.h"
#include "pe.h"
#include "spline.h"

#define FT_LEFT_JUSTIFY 1
#define MAXLINES 10

class CFormatInfo {
public:
    UCHAR m_nLines;
    int m_rgiLengths[MAXLINES];
    int m_rgiWidths[MAXLINES];
    int m_iMaxWidth;
    char *m_rgszStarts[MAXLINES];
    SRECT m_bbox;
    int m_rgiLeftX[MAXLINES];

    CFormatInfo() {}
};

class CFontInfo {
public:
    CFont *m_font;
    COLORREF m_crDefaultForeColor;
    short m_leading;
    short m_lineHeight;
    short m_baseAdd;
    short m_continuationWidth;
    short m_topOffset;

    CFontInfo(CFont *pFont, COLORREF crDefaultForeColor, short nLeading, short nBaseAdd);
};

class CBody;
class CTraj;
class CBalloon;
void BreakSpline(CBalloon *balloon, CSpline *spline, int x, int y, double oFactor);

class CLabel : public CPanelElement {
public:
    CFontInfo *m_fontI;
    char *m_str;
    UCHAR m_format;
    CDWordArray *m_prgdwFormatting;

    CLabel(const CLabel &c) : CPanelElement(c) {
        m_str = c.m_str ? strdup(c.m_str) : NULL;
        m_fontI = c.m_fontI;
        m_format = c.m_format;
        m_prgdwFormatting = NULL;
    }
    CLabel(const char *szText, CFontInfo *pFontInfo, CDWordArray *prgdwFormatting = NULL) {
        m_str = strdup(szText);
        m_fontI = pFontInfo;
        m_prgdwFormatting = NULL;
        m_format = (char)0;
    }
    virtual ~CLabel() { free(m_str); }

    int BreakIntoLines(CFormatInfo &);
    void ShiftLines(CFormatInfo &);
    virtual void GetBBox(RECT *);
    virtual int AreaEstimate(int *, int *);
    virtual int WidestWord();
    virtual int GetLeading() { return m_fontI->m_leading; }
    virtual char *SplitHeight(int iHeight, CDWordArray **pprgdwRestFormatting, char **pszURLStartInRest = NULL);
};

class CBalloon : public CLabel {
public:
    CBody *m_speaker;
    CSpline *m_spline;
    CFormatInfo *m_fInfo;
    SRECT m_trueBox;    // balloon's true bbox, relative to balloon's origin
    SRECT m_routeRgn;
    // Repurposed szURLStart: an independent URL this balloon links to (the
    // original kept hotlink offsets into the text; we carry one URL string).
    char *m_link;

    CBalloon(const char *szText, CFontInfo *pFontInfo, CDWordArray *prgdwFormatting, const char *szURLStart);
    CBalloon(const CBalloon &);
    virtual ~CBalloon();
    virtual void DockAtTop(int height);
    BOOL Overlap(CBalloon *);
    void GetCloudBBox(RECT *);
    void GetCloudBBox(SRECT *);
    virtual BOOL ComputeInternals() = 0;
    virtual void ComputeCloudBBox();
    virtual BOOL SetBBox(int left, int bottom, int right, int top);
    virtual void GetBBox(RECT *);
    virtual void InMyCoords(SRECT *);
    virtual void QueryRouteRgn(int OtherToX, int &leftAllowance, int &rightAllowance);
    virtual void SetRouteRgn(int OtherToX, int left, int right);
    virtual int GetType() { return PE_BALLOON; }
    virtual char *SplitHeight(int iHeight, CDWordArray **pprgdwRestFormatting, char **pszURLStartInRest = NULL) = 0;
    virtual CBalloon *Clone() = 0;
};

class CBWoodringNormal : public CBalloon {
public:
    BYTE m_byteDashed;

    CBWoodringNormal(const char *szText, CDWordArray *prgdwFormatting, const char *szURLStart, BYTE byteDashed = 0);
    virtual CSpline *CreateBalloonSpline(CFormatInfo &fInfo);
    BOOL ComputeInternals();
    virtual CBalloon *Clone() { return (new CBWoodringNormal(*this)); }
    virtual char *SplitHeight(int iHeight, CDWordArray **pprgdwRestFormatting, char **pszURLStartInRest = NULL);
};

class CBWoodringWhisper : public CBWoodringNormal {
public:
    CBWoodringWhisper(const char *szText, CDWordArray *prgdwFormatting, const char *szURLStart);
    virtual CBalloon *Clone() { return (new CBWoodringWhisper(*this)); }
};

class CBWoodringThink : public CBWoodringNormal {
public:
    CBWoodringThink(const char *szText, CDWordArray *prgdwFormatting, const char *szURLStart);
    virtual CBalloon *Clone() { return (new CBWoodringThink(*this)); }
};

class CBWoodringBox : public CBWoodringNormal {
public:
    CBWoodringBox(const char *szText, CDWordArray *prgdwFormatting, const char *szURLStart, BYTE byteDashed = 0);
    virtual CSpline *CreateBalloonSpline(CFormatInfo &fInfo) { return NULL; }
    virtual void ComputeCloudBBox();
    virtual CBalloon *Clone() { return (new CBWoodringBox(*this)); }
    virtual void GetBBox(RECT *);
    virtual void QueryRouteRgn(int OtherToX, int &leftAllowance, int &rightAllowance);
    virtual void SetRouteRgn(int OtherToX, int left, int right) {}
    virtual int GetType() { return (PE_BALLOON | PE_BOX); }
};

// balloon modes (from ui.h / chat protocol)
#define BM_SAY     1
#define BM_THINK   2
#define BM_WHISPER 4
#define BM_ACTION  8

double randfloat();
void Dock(RECT &);
void Dock(SRECT &);
CSize GetFormattedTextExtent(CDC *pdc, const char *szInput, DWORD cbLen, CDWordArray *prgdwFormatting);
void FreeAndNullFormatting(CDWordArray **pp);
