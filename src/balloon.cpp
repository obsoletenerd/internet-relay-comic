// balloon.cpp — ported from v2.5-beta-1-modern/balloon.cpp (layout half).
// Text measurement goes through the shim CDC; the ASCII line-break path is
// kept verbatim (the MIME/international path needs the FE support library and
// waits for phase 2+). Drawing, tails (AddArrow/BreakSpline), thought-bubble
// dots and URL handling are renderer concerns and are not ported yet.
#include "shim.h"
#include "vector2d.h"
#include "bbox.h"
#include "pe.h"
#include "avatar.h"
#include "balloon.h"
#include "panel.h"
#include <ctype.h>

#define XBOXDELTA     90
#define YBOXDELTA     50
#define MINROUTEWIDTH 300
#define VWAVEHEIGHT   70
#define VWAVEINTERVAL 300
#define HWAVEHEIGHT   70
#define HWAVEINTERVAL 300
#define MAXPTS        150
#define THRESH1       (-70)
#define THRESH2       70
#define XBORDER       100
#define YBORDER       40
#define TOPBORDER     (-20)
#define MAXLEFTSHIFT  0
#define MAXCENTERSHIFT 0
#define BORDERFUDGE   400

#define FAREAST_TOPOFFSET 50

typedef struct {
    int start;
    int end;
    int x;
    int y;
} RANGE;

static const char *szContinuationStr1 = "...";
static const char *szContinuationStr2 = "...";

static CClientDC g_dc;
CClientDC *GetClientDC() { return &g_dc; }

double randfloat() {
    return (((double)rand()) / RAND_MAX);
}

// formatting-run stubs (rich text dropped for the engine port)
CSize GetFormattedTextExtent(CDC *pdc, const char *szInput, DWORD cbLen, CDWordArray *) {
    return pdc->GetTextExtent(szInput, cbLen ? cbLen : (DWORD)strlen(szInput));
}
void FreeAndNullFormatting(CDWordArray **pp) { if (pp) *pp = NULL; }

static void Capitalize(char *str) {
    for (; *str; str++) *str = (char)toupper((unsigned char)*str);
}

// return the first non-whitespace character after the run of white space
static char *GetNextStart(char *szString) {
    while (my_isspace(*szString))
        szString = CharNext(szString);
    return szString;
}

// return the first whitespace char after any initial run of whitespace
static char *GetNextEnd(char *szString) {
    while (*szString && my_isspace(*szString))
        szString = CharNext(szString);
    while (*szString && !my_isspace(*szString))
        szString = CharNext(szString);
    return szString;
}

static BOOL UpcomingReturn(char *szString) {
    while (*szString && my_isspace(*szString))
        if (*szString == '\n')
            return TRUE;
        else
            szString = CharNext(szString);
    return FALSE;
}

static void ForceLineBreak(CDC *pdc, char *szString, CDWordArray *prgdwFormatting, int iMaxWidth, int &iLength, int &iWidth, int &iHeight) {
    CSize sizeExtent;
    iWidth = iHeight = iLength = 0;

    while (TRUE) {
        iLength += 1;
        sizeExtent = GetFormattedTextExtent(pdc, szString, iLength, prgdwFormatting);
        if (szString[iLength] && (sizeExtent.cx <= iMaxWidth)) {
            iWidth = sizeExtent.cx;
            iHeight = max(iHeight, (int)sizeExtent.cy);
        } else {
            ASSERT(iLength != 0);
            iLength -= 1;
            return;
        }
    }
}

static char *FindFurthestLineBreak(CDC *pdc, int iMaxWidth, char *szString, CDWordArray *prgdwFormatting, int &iWidth, int &iHeight) {
    char *szLastEnd, *szLineEnd = szString;

    while (TRUE) {
        szLastEnd = szLineEnd;
        szLineEnd = GetNextEnd(szLineEnd);

        int iThisLength = (int)(szLineEnd - szString);
        CSize sizeExtent = GetFormattedTextExtent(pdc, szString, iThisLength, prgdwFormatting);

        if (sizeExtent.cx <= iMaxWidth) {
            iWidth = sizeExtent.cx;
            iHeight = sizeExtent.cy;
            if (!(*szLineEnd))
                return szLineEnd;
            continue;
        } else {
            if (szLastEnd == szString) {
                ForceLineBreak(pdc, szString, prgdwFormatting, iMaxWidth, iThisLength, iWidth, iHeight);
                szLastEnd = szString + iThisLength;
            }
            return szLastEnd;
        }
    }
}

static int BreakIntoLines(CDC *pdc, int iMaxWidth, char *szString, CDWordArray *prgdwFormatting, char *rgszStarts[], int rgiLengths[], int rgiWidths[]) {
    int nRet = 0, nLines = 0, iThisLength = 0, iLastLength = 0, iLastWidth = 0, iLastHeight = 0;
    char *szLineEnd = szString;
    char *szStart = szString;
    CDWordArray *prgdwPulledFormatting = NULL;
    (void)szStart;

    while (TRUE) {
        szLineEnd = GetNextEnd(szLineEnd);
        iLastLength = iThisLength;
        iThisLength = (int)(szLineEnd - szString);
        CSize sizeExtent = GetFormattedTextExtent(pdc, szString, iThisLength, prgdwPulledFormatting);
        BOOL bFoundReturn = UpcomingReturn(szLineEnd);
        if (sizeExtent.cx <= iMaxWidth && !bFoundReturn) {
            if (!(*szLineEnd)) {   // ran over end
                rgszStarts[nLines] = szString;
                rgiLengths[nLines] = iThisLength;
                rgiWidths[nLines++] = sizeExtent.cx;
                nRet = nLines;
                goto exit;
            }
            iLastWidth = sizeExtent.cx;
            iLastHeight = sizeExtent.cy;
            continue;
        } else {
            if (iLastLength == 0 && sizeExtent.cx > iMaxWidth) {   // a word can't fit: break it (no hyphen)
                ForceLineBreak(pdc, szString, prgdwPulledFormatting, iMaxWidth, iLastLength, iLastWidth, iLastHeight);
            } else if (bFoundReturn && sizeExtent.cx <= iMaxWidth) {
                iLastLength = iThisLength;
                iLastWidth = sizeExtent.cx;
                iLastHeight = sizeExtent.cy;
            }

            rgszStarts[nLines] = szString;
            rgiLengths[nLines] = iLastLength;
            rgiWidths[nLines++] = iLastWidth;
            szString = szLineEnd = GetNextStart(szString + iLastLength);
            if (!(*szString)) {
                nRet = nLines;
                goto exit;
            }
            if (nLines >= MAXLINES) {
                nRet = MAXLINES;
                goto exit;
            }
        }
        iThisLength = 0;
    }

exit:
    return nRet;
}

static void GetFilters(CFormatInfo &fInfo, RANGE l[], RANGE r[], int &nL, int &nR) {
    nL = 0;
    nR = 0;
    l[nL].x = fInfo.m_rgiLeftX[0];
    r[nR].x = fInfo.m_rgiLeftX[0] + fInfo.m_rgiWidths[0];
    l[nL].start = r[nR].start = 0;

    for (int i = 1; i < fInfo.m_nLines; i++) {
        int thisLeft = fInfo.m_rgiLeftX[i];
        int thisRight = fInfo.m_rgiLeftX[i] + fInfo.m_rgiWidths[i];
        int leftDelta = thisLeft - l[nL].x;
        int rightDelta = thisRight - r[nR].x;
        if (leftDelta <= THRESH1) {
            l[nL].end = i - 1;
            l[++nL].start = i;
            l[nL].x = thisLeft;
        } else if (leftDelta <= 0) {
            l[nL].x = thisLeft;
        } else if (leftDelta >= THRESH2) {
            int nextLeft = (i + 1 < fInfo.m_nLines) ? fInfo.m_rgiLeftX[i + 1] : thisLeft;
            if (nextLeft - l[nL].x >= THRESH2) {
                l[nL].end = i - 1;
                l[++nL].start = i;
                l[nL].x = min(thisLeft, nextLeft);
            }
        }

        if (rightDelta >= -THRESH1) {
            r[nR].end = i - 1;
            r[++nR].start = i;
            r[nR].x = thisRight;
        } else if (rightDelta >= 0) {
            r[nR].x = thisRight;
        } else if (rightDelta <= -THRESH2) {
            int nextRight = (i + 1 < fInfo.m_nLines) ? fInfo.m_rgiLeftX[i + 1] + fInfo.m_rgiWidths[i + 1] : thisRight;
            if (nextRight - r[nR].x <= -THRESH2) {
                r[nR].end = i - 1;
                r[++nR].start = i;
                r[nR].x = max(thisRight, nextRight);
            }
        }
    }

    l[nL++].end = r[nR++].end = fInfo.m_nLines - 1;
}

static int PermuteFilters(CFontInfo &fontI, RANGE lFilters[], RANGE rFilters[], int nLFilters, int nRFilters) {
    int baseY = 0;
    int lastX = LARGEINTEGER;
    for (int i = 0; i < nLFilters; i++) {
        lFilters[i].x -= XBORDER;
        if (i == 0)
            lFilters[i].y = baseY + TOPBORDER + YBORDER + fontI.m_topOffset;
        else if (lFilters[i].x < lastX)
            lFilters[i].y = baseY + YBORDER;
        else lFilters[i].y = baseY - YBORDER - fontI.m_baseAdd;
        baseY -= (lFilters[i].end - lFilters[i].start + 1) * fontI.m_lineHeight;
        lastX = lFilters[i].x;
    }

    baseY = 0;
    lastX = -LARGEINTEGER;
    for (int i = 0; i < nRFilters; i++) {
        rFilters[i].x += XBORDER;
        if (i == 0)
            rFilters[i].y = baseY + TOPBORDER + YBORDER + fontI.m_topOffset;
        else if (rFilters[i].x > lastX)
            rFilters[i].y = baseY + YBORDER;
        else rFilters[i].y = baseY - YBORDER - fontI.m_baseAdd;
        baseY -= (rFilters[i].end - rFilters[i].start + 1) * fontI.m_lineHeight;
        lastX = rFilters[i].x;
    }
    return baseY - TOPBORDER - YBORDER - fontI.m_baseAdd;
}

static void AddWavies(POINT &pt1, POINT &pt2, POINT *pts, int &nPts, int waveDiam, int interval) {
    double dist = point_dist(pt1, pt2);
    double nWaves = dist / interval;
    if (nWaves < 2) return;
    int iWaves = (int)nWaves;
    double waveLen = dist / iWaves;
    DPOINT unitVec = point_scalmult(1.0 / dist, point_sub(point_to_dpoint(pt2), point_to_dpoint(pt1)));
    POINT incVec = dpoint_to_point(point_scalmult(waveLen, unitVec));
    DPOINT normalVec;
    normalVec.x = unitVec.y;
    normalVec.y = -unitVec.x;
    POINT extraVec = dpoint_to_point(point_scalmult((double)waveDiam, normalVec));
    POINT thisBase = pt1;
    for (int i = 0; i < iWaves - 1; i++) {
        thisBase = point_add(thisBase, incVec);
        if (!(i & 0x1)) pts[nPts++] = point_add(thisBase, extraVec);
        else pts[nPts++] = thisBase;
    }
}

void Dock(RECT &rect) {
    int delta = TOPBORDER + YBORDER + HWAVEHEIGHT;
    rect.top += delta;
    rect.bottom += delta;
}

void Dock(SRECT &rect) {
    int delta = TOPBORDER + YBORDER + HWAVEHEIGHT;
    rect.Top += delta;
    rect.Bottom += delta;
}

CFontInfo::CFontInfo(CFont *pFont, COLORREF crDefaultForeColor, short nLeading, short nBaseAdd) {
    TEXTMETRIC tm;
    CDC *pdc = GetClientDC();
    CFont *pOldFont = pdc->SelectObject(pFont);
    VERIFY(pdc->GetTextMetrics(&tm));

    m_font = pFont;
    m_crDefaultForeColor = crDefaultForeColor;
    m_leading = nLeading;
    m_baseAdd = nBaseAdd;
    m_leading += (short)tm.tmExternalLeading;
    m_baseAdd -= (short)tm.tmExternalLeading;

    if (nLeading)
        m_topOffset = 0;
    else
        m_topOffset = FAREAST_TOPOFFSET;

    m_lineHeight = (short)(tm.tmHeight + m_leading);

    CSize sizeExtent = pdc->GetTextExtent(szContinuationStr1, (int)strlen(szContinuationStr1));
    m_continuationWidth = (short)sizeExtent.cx;
    pdc->SelectObject(pOldFont);
}

// CLabel members
int CLabel::BreakIntoLines(CFormatInfo &fInfo) {
    CDC *pdc = GetClientDC();
    CFont *pOldFont = pdc->SelectObject(m_fontI->m_font);
    int iDesiredWidth = m_bbox.Right - m_bbox.Left;

    fInfo.m_nLines = ::BreakIntoLines(pdc, iDesiredWidth, m_str, m_prgdwFormatting, fInfo.m_rgszStarts,
                                      fInfo.m_rgiLengths, fInfo.m_rgiWidths);

    fInfo.m_iMaxWidth = 0;
    for (int i = 0; i < fInfo.m_nLines; i++)
        if (fInfo.m_iMaxWidth < fInfo.m_rgiWidths[i])
            fInfo.m_iMaxWidth = fInfo.m_rgiWidths[i];

    fInfo.m_bbox.Top = m_bbox.Top;
    if (m_format & FT_LEFT_JUSTIFY) {
        fInfo.m_bbox.Left = m_bbox.Left;
        fInfo.m_bbox.Right = m_bbox.Left + fInfo.m_iMaxWidth;
    } else {   // CENTER
        fInfo.m_bbox.Left = (iDesiredWidth - fInfo.m_iMaxWidth) / 2 + m_bbox.Left;
        fInfo.m_bbox.Right = fInfo.m_bbox.Left + fInfo.m_iMaxWidth;
    }

    fInfo.m_bbox.Bottom = (short)(fInfo.m_bbox.Top - fInfo.m_nLines * m_fontI->m_lineHeight - m_fontI->m_baseAdd);

    pdc->SelectObject(pOldFont);
    return fInfo.m_nLines;
}

int CLabel::AreaEstimate(int *piLen, int *piLineHeight) {
    CDC *pdc = GetClientDC();
    CFont *pOldFont = pdc->SelectObject(m_fontI->m_font);
    CSize sizeExtent = GetFormattedTextExtent(pdc, m_str, (DWORD)strlen(m_str), m_prgdwFormatting);

    pdc->SelectObject(pOldFont);
    *piLen = sizeExtent.cx;
    *piLineHeight = m_fontI->m_lineHeight;

    return ((int)(1.3 * sizeExtent.cx * (sizeExtent.cy + *piLineHeight)));
}

int CLabel::WidestWord() {
    CDC *pdc = GetClientDC();
    CFont *pOldFont = pdc->SelectObject(m_fontI->m_font);
    CSize sizeExtent;
    int iMaxWidth = 0;
    char *szEnd, *szStart = m_str;

    while (TRUE) {
        while (*szStart && !isprint((unsigned char)*szStart))
            szStart = CharNext(szStart);
        if (!*szStart)
            break;
        szEnd = szStart;
        while (isprint((unsigned char)*szEnd))
            szEnd = CharNext(szEnd);
        sizeExtent = GetFormattedTextExtent(pdc, szStart, (DWORD)(szEnd - szStart + 1), NULL);
        iMaxWidth = max(iMaxWidth, (int)sizeExtent.cx);
        if (!*szEnd)
            break;
        szStart = szEnd + 1;
    }

    pdc->SelectObject(pOldFont);
    return iMaxWidth;
}

void CLabel::ShiftLines(CFormatInfo &fInfo) {
    int i, iShiftLimit, iShift;

    if (m_format & FT_LEFT_JUSTIFY) {
        for (i = 0; i < fInfo.m_nLines; i++) {
            iShiftLimit = fInfo.m_iMaxWidth - fInfo.m_rgiWidths[i];
            fInfo.m_rgiLeftX[i] = (int)(randfloat() * min(MAXLEFTSHIFT, iShiftLimit));
        }
    } else {
        for (i = 0; i < fInfo.m_nLines; i++) {
            iShiftLimit = (fInfo.m_iMaxWidth - fInfo.m_rgiWidths[i]) / 2;
            iShift = (int)((randfloat() * 2.0 - 1.0) * min(MAXCENTERSHIFT, iShiftLimit));
            fInfo.m_rgiLeftX[i] = (((fInfo.m_bbox.Right - fInfo.m_bbox.Left)
                                    - fInfo.m_rgiWidths[i]) / 2) + iShift;
        }
    }
}

char *CLabel::SplitHeight(int iHeight, CDWordArray **pprgdwRestFormatting, char **pszURLStartInRest) {
    ASSERT(pprgdwRestFormatting);

    int rgiLengths[MAXLINES], rgiWidths[MAXLINES], iWidthD = 0, iHeightD = 0;
    char *rgszStarts[MAXLINES];
    CClientDC *pdc = GetClientDC();

    CFont *pOldFont = pdc->SelectObject(m_fontI->m_font);

    int iDesiredWidth = m_bbox.Right - m_bbox.Left;
    int iMaxLines, nLines = ::BreakIntoLines(pdc, iDesiredWidth, m_str, m_prgdwFormatting, rgszStarts, rgiLengths, rgiWidths);

    *pprgdwRestFormatting = NULL;
    if (pszURLStartInRest)
        *pszURLStartInRest = NULL;

    iMaxLines = iHeight / m_fontI->m_lineHeight;

    if (nLines < iMaxLines) {
        pdc->SelectObject(pOldFont);
        return NULL;
    }

    char *szEnd = FindFurthestLineBreak(pdc, m_bbox.Right - m_bbox.Left - m_fontI->m_continuationWidth,
                                        rgszStarts[iMaxLines - 1], NULL, iWidthD, iHeightD);
    int nToCopy = (int)(szEnd - m_str);
    char *szNewStr = (char *)malloc(nToCopy + strlen(szContinuationStr1) + 1);

    strncpy(szNewStr, m_str, nToCopy);
    strcpy(szNewStr + nToCopy, szContinuationStr1);
    char *szRestStart = m_str + nToCopy;
    char *szRest = (char *)malloc(strlen(szRestStart) + strlen(szContinuationStr2) + 1);
    strcpy(szRest, szContinuationStr2);
    strcat(szRest, szRestStart);

    free(m_str);
    m_str = szNewStr;

    pdc->SelectObject(pOldFont);
    return szRest;
}

void CLabel::GetBBox(RECT *r) {
    CFormatInfo fInfo;
    BreakIntoLines(fInfo);

    r->left = fInfo.m_bbox.Left;
    r->top = fInfo.m_bbox.Top;
    r->right = fInfo.m_bbox.Right;
    r->bottom = fInfo.m_bbox.Bottom;
}

// CPanelElement members
BOOL CPanelElement::SetBBox(int left, int bottom, int right, int top) {
    m_bbox.Top = (short)top;
    m_bbox.Left = (short)left;
    m_bbox.Bottom = (short)bottom;
    m_bbox.Right = (short)right;
    return TRUE;
}

void CPanelElement::GetBBox(RECT *r) {
    r->left = m_bbox.Left;
    r->top = m_bbox.Top;
    r->right = m_bbox.Right;
    r->bottom = m_bbox.Bottom;
}

// Open a gap in the balloon's closed spline where the tail attaches (x, y in
// balloon space). Ported verbatim from the original BreakSpline.
void BreakSpline(CBalloon *balloon, CSpline *spline, int x, int y, double oFactor) {
    POINT left, leftNearest, rightNearest;
    int leftKnotIndex, rightKnotIndex;
    int nCps = spline->nCps;

    int gapwidth = (int)(80 * oFactor);
    left.x = x - gapwidth;
    left.y = y;

    leftNearest = spline->ClosestPoint(left, &leftKnotIndex);
    rightNearest = spline->WalkHorizontalDistance(leftNearest, leftKnotIndex,
                                                  leftNearest.x + 2 * gapwidth, rightKnotIndex);

    POINT *newCps = (POINT *)malloc((nCps + 2) * sizeof(POINT));
    newCps[0] = rightNearest;
    for (int i = 1; i <= nCps; i++)
        newCps[i] = spline->cps[(rightKnotIndex + i - 2 + nCps) % nCps];
    int nCpsNew = nCps + 2 - (rightKnotIndex - leftKnotIndex + nCps) % nCps;
    newCps[nCpsNew - 1] = leftNearest;

    free(spline->cps);
    spline->cps = newCps;
    spline->nCps = nCpsNew;
    free(spline->bezpts);
    spline->bezpts = NULL;
    spline->closed = FALSE;
    spline->ComputeBezpts();
}

// CBalloon members
CBalloon::CBalloon(const char *szText, CFontInfo *pFontInfo, CDWordArray *prgdwFormatting, const char *szURLStart)
: CLabel(szText, pFontInfo, prgdwFormatting) {
    m_fInfo = NULL;
    m_spline = NULL;
    m_speaker = NULL;
    m_link = szURLStart ? strdup(szURLStart) : NULL;
    m_trueBox.Left = m_trueBox.Right = m_trueBox.Top = m_trueBox.Bottom = -1;
}

CBalloon::CBalloon(const CBalloon &b) : CLabel(b) {
    if (b.m_fInfo) {
        m_fInfo = new CFormatInfo;
        *m_fInfo = *b.m_fInfo;
        // fix line-start pointers to point into this balloon's copy of the string
        for (int i = 0; i < m_fInfo->m_nLines; i++)
            m_fInfo->m_rgszStarts[i] = m_str + (b.m_fInfo->m_rgszStarts[i] - b.m_str);
    } else m_fInfo = NULL;

    m_speaker = NULL;   // don't clone the speaker
    m_spline = b.m_spline ? b.m_spline->Clone() : NULL;
    m_link = b.m_link ? strdup(b.m_link) : NULL;
    m_trueBox = b.m_trueBox;
    m_routeRgn = b.m_routeRgn;
}

CBalloon::~CBalloon() {
    if (m_fInfo) delete m_fInfo;
    if (m_spline) delete m_spline;
    free(m_link);
}

void CBalloon::GetBBox(RECT *r) {
    // this isn't exactly right -- fix (original comment)
    GetCloudBBox(r);
    r->bottom = min(r->bottom, (LONG)(m_speaker->m_bbox.Top + 200));   // include tail pt. (hack)
}

void CBalloon::DockAtTop(int height) {
    int oldBBoxHeight = m_bbox.Top - m_bbox.Bottom;
    m_bbox.Top = height + TOPBORDER;
    m_bbox.Bottom = m_bbox.Top - oldBBoxHeight;
}

void CBalloon::QueryRouteRgn(int OtherToX, int &leftAllowance, int &rightAllowance) {
    int toX = m_speaker->m_arrowX;

    if (OtherToX > toX) {
        leftAllowance = max(toX, m_routeRgn.Left + MINROUTEWIDTH);
        rightAllowance = LARGEINTEGER;
    } else {
        leftAllowance = -LARGEINTEGER;
        rightAllowance = min(toX, m_routeRgn.Right - MINROUTEWIDTH);
    }
}

void CBalloon::SetRouteRgn(int OtherToX, int left, int right) {
    int toX = m_speaker->m_arrowX;

    if (OtherToX > toX)
        m_routeRgn.Right = min(m_routeRgn.Right, (SHORT)left);
    else
        m_routeRgn.Left = max(m_routeRgn.Left, (SHORT)right);
}

BOOL CBalloon::Overlap(CBalloon *b2) {
    RECT cb1, cb2;
    GetCloudBBox(&cb1);
    b2->GetCloudBBox(&cb2);
    return (bbox_overlap(&cb1, &cb2));
}

BOOL CBalloon::SetBBox(int left, int bottom, int right, int top) {
    if (m_bbox.Right - m_bbox.Left != right - left ||
        m_bbox.Top - m_bbox.Bottom != top - bottom) {
        m_bbox.Left = 0;
        m_bbox.Right = (right - left) - 2 * XBORDER;   // estimate
        m_bbox.Top = 0;

        if (!ComputeInternals())
            return FALSE;

        bottom = top + m_trueBox.Bottom - m_trueBox.Top;
    }

    m_bbox.Left = left - m_trueBox.Left;
    m_bbox.Right = right - m_trueBox.Left;
    m_bbox.Top = top - m_trueBox.Top;
    m_bbox.Bottom = bottom - m_trueBox.Top;
    return TRUE;
}

void CBalloon::InMyCoords(SRECT *bbox) {
    bbox->Left -= m_bbox.Left;
    bbox->Right -= m_bbox.Left;
    bbox->Top -= m_bbox.Top;
    bbox->Bottom -= m_bbox.Top;
}

void CBalloon::ComputeCloudBBox() {
    make_empty(&m_trueBox);
    for (int i = 0; i < m_spline->nCps; i++)
        include_pt_in_bbox(&m_spline->cps[i], &m_trueBox);
}

void CBalloon::GetCloudBBox(RECT *r) {
    r->left = m_trueBox.Left + m_bbox.Left;
    r->top = m_trueBox.Top + m_bbox.Top;
    r->right = m_trueBox.Right + m_bbox.Left;
    r->bottom = m_trueBox.Bottom + m_bbox.Top;
}

void CBalloon::GetCloudBBox(SRECT *r) {
    r->Left = m_trueBox.Left + m_bbox.Left;
    r->Top = m_trueBox.Top + m_bbox.Top;
    r->Right = m_trueBox.Right + m_bbox.Left;
    r->Bottom = m_trueBox.Bottom + m_bbox.Top;
}

// CBWoodringNormal members
CBWoodringNormal::CBWoodringNormal(const char *szText, CDWordArray *prgdwFormatting, const char *szURLStart, BYTE byteDashed)
: CBalloon(szText, CUnitPanelPage::m_fiWNormal, prgdwFormatting, szURLStart) {
    m_byteDashed = byteDashed;
    Capitalize(m_str);
}

char *CBWoodringNormal::SplitHeight(int iHeight, CDWordArray **pprgdwRestFormatting, char **pszURLStartInRest) {
    ASSERT(pprgdwRestFormatting);
    ASSERT(pszURLStartInRest);

    CClientDC *pdc = GetClientDC();
    CFont *pOldFont = NULL;
    int iMaxLines, iWidthD = 0, iHeightD = 0;

    *pprgdwRestFormatting = NULL;
    *pszURLStartInRest = NULL;

    iMaxLines = (iHeight - BORDERFUDGE) / m_fontI->m_lineHeight;

    if (iMaxLines >= m_fInfo->m_nLines)
        return NULL;

    m_fInfo->m_nLines = iMaxLines;

    pOldFont = pdc->SelectObject(m_fontI->m_font);

    char *szEnd = FindFurthestLineBreak(pdc, m_fInfo->m_bbox.Right - m_fInfo->m_bbox.Left - m_fontI->m_continuationWidth,
                                        m_fInfo->m_rgszStarts[iMaxLines - 1], NULL, iWidthD, iHeightD);

    int nToCopy = (int)(szEnd - m_str);
    int contStr1Len = (int)strlen(szContinuationStr1);

    // ensure that a line contains more than just continuation characters
    if (nToCopy <= contStr1Len && strncmp(m_str, szContinuationStr1, contStr1Len) == 0 && m_str[contStr1Len]) {
        nToCopy = contStr1Len + 1;
        szEnd = m_str + nToCopy;
    }

    char *szNewStr = (char *)malloc(nToCopy + contStr1Len + 1);
    strncpy(szNewStr, m_str, nToCopy);
    strcpy(szNewStr + nToCopy, szContinuationStr1);
    char *szRestStart = GetNextStart(m_str + nToCopy);
    char *szRest = (char *)malloc(strlen(szRestStart) + strlen(szContinuationStr2) + 1);
    strcpy(szRest, szContinuationStr2);
    strcat(szRest, szRestStart);

    free(m_str);
    m_str = szNewStr;

    // recompute m_fInfo... (original hack preserved: nudge bbox so SetBBox
    // recomputes internals for the shortened string)
    m_bbox.Left--;
    SetBBox(m_bbox.Left + m_trueBox.Left + 1, m_bbox.Bottom + m_trueBox.Top,
            m_bbox.Right + m_trueBox.Left, m_bbox.Top + m_trueBox.Top);

    pdc->SelectObject(pOldFont);
    return szRest;
}

CSpline *CBWoodringNormal::CreateBalloonSpline(CFormatInfo &fInfo) {
    RANGE lFilters[20], rFilters[20];
    POINT pts[MAXPTS], nextPoint, thisPoint;
    int nLFilters, nRFilters, nPts = 0, finalY, lastY;

    GetFilters(fInfo, lFilters, rFilters, nLFilters, nRFilters);
    lastY = finalY = PermuteFilters(*m_fontI, lFilters, rFilters, nLFilters, nRFilters);

    for (int i = 0; i < nLFilters; i++) {
        thisPoint.x = nextPoint.x = lFilters[i].x;
        thisPoint.y = lFilters[i].y;
        if (i > 0) AddWavies(pts[nPts - 1], thisPoint, pts, nPts, HWAVEHEIGHT, HWAVEINTERVAL);
        pts[nPts++] = thisPoint;
        nextPoint.y = (i == nLFilters - 1) ? finalY : lFilters[i + 1].y;
        AddWavies(pts[nPts - 1], nextPoint, pts, nPts, VWAVEHEIGHT, VWAVEINTERVAL);
        pts[nPts++] = nextPoint;
    }

    for (int i = nRFilters - 1; i >= 0; i--) {
        thisPoint.x = nextPoint.x = rFilters[i].x;
        thisPoint.y = lastY;
        AddWavies(pts[nPts - 1], thisPoint, pts, nPts, HWAVEHEIGHT, HWAVEINTERVAL);
        pts[nPts++] = thisPoint;
        nextPoint.x = thisPoint.x;
        lastY = nextPoint.y = rFilters[i].y;
        AddWavies(pts[nPts - 1], nextPoint, pts, nPts, VWAVEHEIGHT, VWAVEINTERVAL);
        pts[nPts++] = nextPoint;
    }

    AddWavies(pts[nPts - 1], pts[0], pts, nPts, HWAVEHEIGHT, HWAVEINTERVAL);

    ASSERT(nPts <= MAXPTS);
    CBeta *spline = new CBeta(pts, nPts, TRUE);
    return spline;
}

BOOL CBWoodringNormal::ComputeInternals() {
    if (!m_fInfo)
        m_fInfo = new CFormatInfo;
    if (!BreakIntoLines(*m_fInfo))
        return FALSE;
    ShiftLines(*m_fInfo);
    if (m_spline)
        delete m_spline;
    m_spline = CreateBalloonSpline(*m_fInfo);
    ComputeCloudBBox();
    return TRUE;
}

// CBWoodringWhisper members
CBWoodringWhisper::CBWoodringWhisper(const char *szText, CDWordArray *prgdwFormatting, const char *szURLStart)
: CBWoodringNormal(szText, prgdwFormatting, szURLStart, 1 /*byteDashed*/) {
    m_fontI = CUnitPanelPage::m_fiWWhisper;
}

// CBWoodringThink members
CBWoodringThink::CBWoodringThink(const char *szText, CDWordArray *prgdwFormatting, const char *szURLStart)
: CBWoodringNormal(szText, prgdwFormatting, szURLStart, 0) {
}

// CBWoodringBox members
CBWoodringBox::CBWoodringBox(const char *szText, CDWordArray *prgdwFormatting, const char *szURLStart, BYTE byteDashed)
: CBWoodringNormal(szText, prgdwFormatting, szURLStart, byteDashed) {
    m_format |= FT_LEFT_JUSTIFY;
}

void CBWoodringBox::GetBBox(RECT *r) {
    GetCloudBBox(r);
}

void CBWoodringBox::ComputeCloudBBox() {
    m_trueBox.Left = m_fInfo->m_bbox.Left - XBOXDELTA;
    m_trueBox.Right = m_fInfo->m_bbox.Right + XBOXDELTA;
    m_trueBox.Bottom = m_fInfo->m_bbox.Bottom - YBOXDELTA;
    m_trueBox.Top = m_fInfo->m_bbox.Top + YBOXDELTA;
}

void CBWoodringBox::QueryRouteRgn(int OtherToX, int &leftAllowance, int &rightAllowance) {
    rightAllowance = LARGEINTEGER;
    leftAllowance = -LARGEINTEGER;
}
