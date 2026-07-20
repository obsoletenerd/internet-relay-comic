// panel.h — ported from v2.5-beta-1-modern/panel.h + backdrop.h (layout parts).
// CPage virtuals for printing/title/info dropped; doc/view plumbing replaced
// by the tiny engine context in engine.h.
#pragma once
#include "shim.h"
#include "bbox.h"
#include "pe.h"
#include "avatar.h"
#include "balloon.h"

#define BF_NOZOOM 1

class CBackDrop : public CPanelElement {
public:
    CBackDrop() { m_backID = 0; m_mode = 0; m_bbox.Left = 0; m_bbox.Top = 0; m_bbox.Right = 4860; m_bbox.Bottom = -4860; }
    unsigned short m_backID;
    UCHAR m_mode;
};

class CPanel {
public:
    CPtrList m_elements;
    CPtrList m_bodies;
    unsigned int m_seed;
    BOOL m_hasBorder;
    CBackDrop m_backDrop;

    CPanel();
    CPanel(const CPanel &);
    virtual ~CPanel();

    virtual void LayoutAvatars() = 0;
    virtual BOOL LayoutBalloons(char **, CDWordArray **, char **) = 0;
    virtual BOOL LayoutBalloon(CBalloon *[], int nb, int index, RECT &) = 0;
    virtual RECT GetBalloonRect() = 0;
    CBody *FetchSpeaker(UINT uID);
    BOOL ReplaceBody(UINT);
    virtual BOOL AvatarInPanel(UINT avID);
    virtual CPanel *Clone() = 0;
};

class CUnitPanel : public CPanel {
public:
    static int m_borderWidth;

    CUnitPanel() {}
    CUnitPanel(const CUnitPanel &p) : CPanel(p) {}

    void LayoutAvatars();
    virtual BOOL LayoutBalloons(char **, CDWordArray **, char **);
    virtual BOOL LayoutBalloon(CBalloon *[], int nb, int index, RECT &);
    RECT GetBalloonRect();
    virtual CPanel *Clone() { return (new CUnitPanel(*this)); }
    void GetCloudEstimate(CBalloon *balloons[], int nb, int index, RECT &freeRect, RECT &brect);
    BOOL IsSpeaker(CBody *);
    void AdjustArtToCoord(int fixedY, double zoomFactor);
};

class CPage {
public:
    CPtrList m_panels;
    BOOL m_newPanel;

    CPage() { m_newPanel = TRUE; }
    virtual ~CPage();

    CPanel *RemoveLastPanel();
    virtual BOOL AddPanel(CPanel *) = 0;
    virtual BOOL AddLine(UINT, const char *, USHORT, CDWordArray *, const char *szURLStart = NULL) = 0;
    virtual void StartNewPanel() { m_newPanel = TRUE; }
};

class CUnitPanelPage : public CPage {
public:
    static int m_panelsPerRow;
    static int m_unitWidth;
    static int m_unitHeight;
    static int m_hInterstice;
    static int m_vInterstice;
    static CFont *m_fontBalloon;
    static CFont *m_fontWhisper;
    static CFontInfo *m_fiWNormal;
    static CFontInfo *m_fiWWhisper;

    CUnitPanelPage() {}

    virtual BOOL AddPanel(CPanel *);
    virtual BOOL AddLine(UINT, const char *, USHORT, CDWordArray *, const char *szURLStart = NULL);
    BOOL AddReaction(UINT uID);
    CBalloon *MakeBalloon(const char *szMesg, USHORT uModes, CDWordArray *prgdwFormatting = NULL, const char *szURLStart = NULL);
    static BOOL SetFonts(int pointSize, COLORREF crTextColor);
};

#define MINUNITPANELWIDTH 2300
#define MINUNITPANELHEIGHT MINUNITPANELWIDTH
