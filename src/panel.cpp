// panel.cpp — ported from v2.5-beta-1-modern/panel.cpp (composition core).
// Dropped: drawing, damage/refresh (view), printing, titles/stars/info labels,
// hotlinks. EvalPair keeps only the "talking to the world" branch — the
// whisper-target (talkTos) data lives in the IRC user layer, which arrives in
// phase 3; AddTalkTos is a no-op until then.
#include "shim.h"
#include "vector2d.h"
#include "bbox.h"
#include "pe.h"
#include "avatar.h"
#include "balloon.h"
#include "panel.h"
#include "engine.h"
#include <stdlib.h>
#include <math.h>

BOOL g_bNewedPanel = FALSE;

#define BR_SPEAKER     0
#define BR_IMPORTANT   1
#define BR_GOODIDEA    2
#define BR_OK          3
#define MAXBDYPERFRAME 20
#define ONELINETHRESHOLD 500
#define MINHOOKHEIGHT  100
#define bZoomIn        TRUE

int CUnitPanelPage::m_panelsPerRow = 2;
int CUnitPanelPage::m_unitWidth = MINUNITPANELWIDTH - 1;
int CUnitPanelPage::m_unitHeight = MINUNITPANELHEIGHT - 1;
int CUnitPanelPage::m_hInterstice = 144;
int CUnitPanelPage::m_vInterstice = 144;
int CUnitPanel::m_borderWidth = 60;

CFont *CUnitPanelPage::m_fontBalloon = NULL;
CFont *CUnitPanelPage::m_fontWhisper = NULL;
CFontInfo *CUnitPanelPage::m_fiWNormal = NULL;
CFontInfo *CUnitPanelPage::m_fiWWhisper = NULL;

class CBodyRecord {
public:
    CBody *m_body;
    UCHAR m_priority;
};

int GetIndex(const CPtrList &list, void *member) {
    int index = 0;
    POSITION pos = list.GetHeadPosition();
    while (pos) {
        const void *foo = list.GetNext(pos);
        if (member == foo)
            return index;
        index++;
    }
    return -1;
}

void ForceFitBalloon(CBalloon *pBalloon, RECT &rcFreeRect, char **pszRest, CDWordArray **pprgdwRestFormatting, char **pszURLStartInRest) {
    ASSERT(pBalloon);

    pBalloon->SetBBox(rcFreeRect.left, rcFreeRect.bottom, rcFreeRect.right, rcFreeRect.top);
    *pszRest = pBalloon->SplitHeight(rcFreeRect.top - rcFreeRect.bottom, pprgdwRestFormatting, pszURLStartInRest);
    if (pBalloon->m_bbox.Top > -250)
        pBalloon->DockAtTop(rcFreeRect.top);
}

BOOL GetInterveningBBox(CBalloon *balloons[], int index, RECT &freeRect, RECT &irect) {
    RECT cloudbox;
    int mostLeft, mostRight, leftAllowance, rightAllowance, delta;

    int toPtX = balloons[index]->m_speaker->m_arrowX;
    mostLeft = freeRect.left;
    mostRight = freeRect.right;
    for (int i = 0; i < index; i++) {
        balloons[i]->QueryRouteRgn(toPtX, leftAllowance, rightAllowance);
        mostLeft = max(leftAllowance, mostLeft);
        mostRight = min(rightAllowance, mostRight);
    }
    if (mostLeft > irect.left || mostRight < irect.right) {
        int potentialClearance = mostRight - mostLeft;
        if (potentialClearance >= (irect.right - irect.left)) {
            if (mostLeft > irect.left)
                delta = mostLeft - irect.left;
            else delta = mostRight - irect.right;
            irect.left += delta;
            irect.right += delta;
        } else {
            irect.left = mostLeft;
            irect.right = mostRight;
        }
    }

    irect.top = freeRect.top;
    for (int i = 0; i < index; i++) {
        balloons[i]->GetCloudBBox(&cloudbox);
        if (cloudbox.right < irect.left) {
            irect.top = min(irect.top, cloudbox.top);
        } else {
            Dock(cloudbox);
            irect.top = min(irect.top, cloudbox.bottom);
        }
    }

    return TRUE;
}

int LowestPreviousBottom(CBalloon *balloons[], int index, int lowY) {
    for (int i = 0; i < index; i++)
        lowY = min(lowY, (int)balloons[i]->m_bbox.Bottom);
    return lowY;
}

void AdjustRouteRgns(CBalloon *balloons[], int index) {
    int left = balloons[index]->m_routeRgn.Left;
    int right = balloons[index]->m_routeRgn.Right;
    int toX = balloons[index]->m_speaker->m_arrowX;

    for (int i = 0; i < index; i++)
        balloons[i]->SetRouteRgn(toX, left, right);
}

int ComputeDisplacementPenalty(CPtrArray &bdyArray, int nEntries) {
    int penalty = 0;

    for (int i = 0; i < nEntries; i++) {
        CBodyRecord *r = (CBodyRecord *)bdyArray[i];
        CAvatarX *av = GetAvatar(r->m_body->m_avatarID);
        if (i > 0) {
            if (av->m_lastRight != ((CBodyRecord *)bdyArray[i - 1])->m_body->m_avatarID)
                penalty++;
        }
        if (i < nEntries - 1) {
            if (av->m_lastLeft != ((CBodyRecord *)bdyArray[i + 1])->m_body->m_avatarID)
                penalty++;
        }
    }
    return penalty;
}

int EvalPair(CBodyRecord &b1, CBodyRecord &b2, int deltaPlacement) {
    int rating = 0, desiredDir;
    if (deltaPlacement > 0)
        desiredDir = FALSE;
    else {
        desiredDir = TRUE;
        deltaPlacement = -deltaPlacement;
    }

    // ponytail: whisper-target (talkTos) data comes with the IRC layer in
    // phase 3; until then everyone is "talking to the world" (original branch
    // for nTalkTos == 0, kept verbatim).
    if (b1.m_body->m_flip != desiredDir)
        rating += 4;
    if (b2.m_body->m_flip == desiredDir)
        rating += 2;
    return rating;
}

void AddTalkTos(CBodyRecord bdys[], int &recCount) {
    // no-op until the user/whisper layer exists (phase 3)
    (void)bdys; (void)recCount;
}

int EvalPlacement(CPtrArray &bdyArray, int nPlaced, CBodyRecord &bdy, int index, int &dir) {
    bdyArray.InsertAt(index, &bdy);

    int penalty = ComputeDisplacementPenalty(bdyArray, nPlaced + 1);
    int ratingR = penalty, ratingL = penalty;

    bdy.m_body->m_flip = FALSE;

    for (int i = 0; i <= nPlaced; i++) {
        CBodyRecord *rec1 = (CBodyRecord *)(bdyArray[i]);
        for (int j = i + 1; j <= nPlaced; j++) {
            CBodyRecord *rec2 = (CBodyRecord *)bdyArray[j];
            ratingR += EvalPair(*rec1, *rec2, j - i) + EvalPair(*rec2, *rec1, i - j);
        }
    }

    bdy.m_body->m_flip = TRUE;

    for (int i = 0; i <= nPlaced; i++) {
        CBodyRecord *rec1 = (CBodyRecord *)(bdyArray[i]);
        for (int j = i + 1; j <= nPlaced; j++) {
            CBodyRecord *rec2 = (CBodyRecord *)bdyArray[j];
            ratingL += EvalPair(*rec1, *rec2, j - i) + EvalPair(*rec2, *rec1, i - j);
        }
    }

    bdyArray.RemoveAt(index);

    if (ratingR < ratingL) {
        dir = FALSE;
        return ratingR;
    } else if (ratingR > ratingL) {
        dir = TRUE;
        return ratingL;
    } else {
        dir = GetAvatar(bdy.m_body->m_avatarID)->m_lastDir;
        return ratingR;
    }
}

void DoGreedyOrdering(CBodyRecord bdys[], int recCount, CPtrArray &bdyArray) {
    int nPlaced = 0, dir, bestRating, bestPosition = 0, bestDir = FALSE;
    for (int i = 0; i < recCount; i++) {
        bestRating = 1000;
        for (int j = 0; j <= nPlaced; j++) {
            int rating = EvalPlacement(bdyArray, nPlaced, bdys[i], j, dir);
            if (rating < bestRating) {
                bestRating = rating;
                bestPosition = j;
                bestDir = dir;
            }
        }
        bdys[i].m_body->m_flip = bestDir;
        bdyArray.InsertAt(bestPosition, bdys + i);
        nPlaced++;
    }
}

BOOL OrderAvatars(CBodyRecord bdys[], int &recCount, CPtrArray &placed) {
    placed.SetSize(0);
    if (recCount < 5)
        AddTalkTos(bdys, recCount);
    DoGreedyOrdering(bdys, recCount, placed);
    return TRUE;
}

void UpdateHistoresis(CPtrArray &placed, int nPlaced) {
    for (int i = 0; i < nPlaced; i++) {
        CBodyRecord *r = (CBodyRecord *)(placed[i]);
        CAvatarX *av = GetAvatar(r->m_body->m_avatarID);
        av->m_lastDir = r->m_body->m_flip;

        if (i > 0)
            av->m_lastRight = (USHORT)((CBodyRecord *)(placed[i - 1]))->m_body->m_avatarID;

        if (i < nPlaced - 1)
            av->m_lastLeft = (USHORT)((CBodyRecord *)(placed[i + 1]))->m_body->m_avatarID;
    }
}

// pageview.cpp: Establishing() — first panels of a conversation zoom out
static BOOL Establishing() {
    CPage *page1 = GetEngine()->m_page;
    int count = page1->m_panels.GetCount();
    if (count <= 1 || (!g_bNewedPanel && count <= 2)) return TRUE;
    else return FALSE;
}

// --- CPanel ---
CPanel::CPanel() {
    m_seed = rand();
    m_hasBorder = TRUE;
    m_backDrop.m_backID = GetEngine()->m_backdropID;
}

CPanel::CPanel(const CPanel &p) {
    m_seed = p.m_seed;
    m_hasBorder = p.m_hasBorder;
    m_backDrop.m_backID = p.m_backDrop.m_backID;

    POSITION pos = p.m_bodies.GetHeadPosition();
    while (pos) {
        CBody *b = (CBody *)p.m_bodies.GetNext(pos);
        m_bodies.AddTail(b->Clone());
    }

    pos = p.m_elements.GetHeadPosition();
    while (pos) {
        CBalloon *oldB = (CBalloon *)p.m_elements.GetNext(pos);
        CBalloon *newB = oldB->Clone();
        int index = GetIndex(p.m_bodies, oldB->m_speaker);   // trick: must sub in new avatar
        POSITION bdyPos = m_bodies.FindIndex(index);
        CBody *matchingBody = (CBody *)m_bodies.GetAt(bdyPos);
        newB->m_speaker = matchingBody;
        m_elements.AddTail(newB);
    }
}

CPanel::~CPanel() {
    POSITION pos = m_elements.GetHeadPosition();
    while (pos != NULL) {
        CPanelElement *pe = (CPanelElement *)m_elements.GetNext(pos);
        delete pe;
    }

    pos = m_bodies.GetHeadPosition();
    while (pos != NULL) {
        CBody *bdy = (CBody *)m_bodies.GetNext(pos);
        delete bdy;
    }
}

CBody *CPanel::FetchSpeaker(UINT uID) {
    POSITION pos = m_bodies.GetHeadPosition();

    while (pos != NULL) {
        CBody *bdy = (CBody *)m_bodies.GetNext(pos);
        if (bdy->m_avatarID == uID)
            return bdy;
    }

    CAvatarX *av = GetAvatar(uID);
    CBody *bdy = av->m_body->Clone();
    av->RecordBody(bdy);

    m_bodies.AddTail(bdy);
    return bdy;
}

BOOL CPanel::ReplaceBody(UINT id) {
    POSITION pos = m_bodies.GetHeadPosition();
    while (pos) {
        CBody *oldBdy = (CBody *)m_bodies.GetAt(pos);
        if (oldBdy->m_avatarID == id) {
            CAvatarX *av = GetAvatar(id);
            CBody *newBdy = av->m_body->Clone();
            newBdy->m_requested = TRUE;
            m_bodies.SetAt(pos, newBdy);
            av->RecordBody(newBdy);

            POSITION p2 = m_elements.GetHeadPosition();
            while (p2) {
                CBalloon *b = (CBalloon *)m_elements.GetNext(p2);
                if (b->m_speaker->m_avatarID == id)
                    b->m_speaker = newBdy;
            }
            delete oldBdy;
            return TRUE;
        }
        m_bodies.GetNext(pos);
    }
    return FALSE;
}

BOOL CPanel::AvatarInPanel(UINT avID) {
    POSITION pos = m_bodies.GetHeadPosition();
    while (pos) {
        CBody *b = (CBody *)m_bodies.GetNext(pos);
        if (b->m_avatarID == avID) return TRUE;
    }
    return FALSE;
}

// --- CUnitPanel ---
void CUnitPanel::LayoutAvatars() {
    CBodyRecord bRecs[MAXBDYPERFRAME];
    CPtrArray placed;
    short width[MAXBDYPERFRAME], height[MAXBDYPERFRAME], normHeight[MAXBDYPERFRAME], top[MAXBDYPERFRAME], headHeight[MAXBDYPERFRAME], maxHeadHeight = 0;
    double arrowX[MAXBDYPERFRAME];
    short bitArrowX;
    int bdyCount = 0, bdyWidth = 0, sumWidth = 0, maxNorm = 0;
    int nBodies = m_bodies.GetCount();

    ASSERT(nBodies > 0 && nBodies < MAXBDYPERFRAME);
    int maxBodyHeight = (int)(CUnitPanelPage::m_unitHeight / 1.9);
    int minMargin = 0;
    POSITION pos = m_bodies.GetHeadPosition();
    while (pos) {
        CBody *b = (CBody *)m_bodies.GetNext(pos);
        if (IsSpeaker(b)) {   // Only grab the speakers
            bRecs[bdyCount].m_body = b;
            bRecs[bdyCount].m_priority = BR_SPEAKER;
            bdyCount++;
        } else
            delete b;   // Other bodies get reclaimed
    }

    m_bodies.RemoveAll();

    OrderAvatars(bRecs, bdyCount, placed);
    ASSERT(bdyCount > 0);

    for (int i = 0; i < bdyCount; i++) {
        CBody *b = ((CBodyRecord *)(placed[i]))->m_body;
        b->GetDimInfo(width[i], height[i], normHeight[i], headHeight[i], bitArrowX);
        arrowX[i] = ((double)bitArrowX) / width[i];
        maxNorm = max(maxNorm, (int)normHeight[i]);
    }

    for (int i = 0; i < bdyCount; i++) {
        int newHeight = ROUND(maxBodyHeight * ((float)normHeight[i] / maxNorm));
        float scaleRatio = (float)newHeight / height[i];
        height[i] = newHeight;
        width[i] = ROUND(scaleRatio * width[i]);
        top[i] = -CUnitPanelPage::m_unitHeight + height[i];
        headHeight[i] = ROUND(scaleRatio * headHeight[i]);
        bdyWidth += width[i];
    }

    sumWidth = bdyWidth + (bdyCount + 1) * minMargin;

    double zoomFactor = 1.0;
    if (sumWidth > CUnitPanelPage::m_unitWidth) {
        float reduction = (float)CUnitPanelPage::m_unitWidth / sumWidth;
        bdyWidth = 0;
        for (int i = 0; i < bdyCount; i++) {
            height[i] = ROUND(height[i] * reduction);
            width[i] = ROUND(width[i] * reduction);
            top[i] = -CUnitPanelPage::m_unitHeight + height[i];
            bdyWidth += width[i];
        }
        AdjustArtToCoord(0, 1.0);
    } else if (bZoomIn && !Establishing()) {
        zoomFactor = (double)CUnitPanelPage::m_unitWidth / sumWidth;

        for (int i = 0; i < bdyCount; i++)
            maxHeadHeight = max(maxHeadHeight, headHeight[i]);
        double headFactor = (double)maxBodyHeight / (maxHeadHeight * 1.2);   // don't cut at neck
        zoomFactor = min(zoomFactor, headFactor);
        if (zoomFactor < 1.1) zoomFactor = 1.0;

        bdyWidth = 0;
        for (int i = 0; i < bdyCount; i++) {
            height[i] = ROUND(height[i] * zoomFactor);
            width[i] = ROUND(width[i] * zoomFactor);
            bdyWidth += width[i];
        }
    }
    AdjustArtToCoord(-CUnitPanelPage::m_unitHeight + maxBodyHeight, zoomFactor);

    int margin = (CUnitPanelPage::m_unitWidth - bdyWidth) / (bdyCount + 1);
    int xOffset = margin;
    for (int i = 0; i < bdyCount; i++) {
        CBodyRecord *r = (CBodyRecord *)placed[i];
        CBody *b = r->m_body;
        m_bodies.AddTail(b);
        b->SetBBox(xOffset, top[i] - height[i], xOffset + width[i], top[i]);
        b->m_arrowX = b->m_bbox.Left + ROUND(arrowX[i] * (b->m_bbox.Right - b->m_bbox.Left));
        xOffset += width[i] + margin;
    }

    UpdateHistoresis(placed, bdyCount);
}

BOOL CUnitPanel::IsSpeaker(CBody *bdy) {
    if (bdy->m_requested) return TRUE;   // sort of makes them a speaker

    UINT avID = bdy->m_avatarID;
    POSITION pos = m_elements.GetHeadPosition();
    while (pos) {
        CPanelElement *e = (CPanelElement *)m_elements.GetNext(pos);
        if (e->GetType() & PE_BALLOON) {
            CBalloon *b = (CBalloon *)e;
            if (b->m_speaker->m_avatarID == avID) return TRUE;
        }
    }
    return FALSE;
}

RECT CUnitPanel::GetBalloonRect() {
    RECT brect;
    brect.left = brect.top = 0;
    brect.right = CUnitPanelPage::m_unitWidth;
    brect.bottom = -CUnitPanelPage::m_unitHeight / 2;
    if (m_hasBorder) {
        int penWidth = m_borderWidth;
        brect.left += penWidth;
        brect.right -= penWidth;
        brect.top -= penWidth;
    }

    return brect;
}

BOOL CUnitPanel::LayoutBalloons(char **pszRest, CDWordArray **pprgdwRestFormatting, char **pszURLStartInRest) {
    int nb = 0;
    CBalloon *balloons[10];

    *pszRest = NULL;
    *pszURLStartInRest = NULL;
    *pprgdwRestFormatting = NULL;

    RECT rcFreeRect = GetBalloonRect();
    POSITION pos = m_elements.GetHeadPosition();

    srand(m_seed);   // always layout panel the same random way

    while (pos) {
        CBalloon *nextBalloon = (CBalloon *)m_elements.GetNext(pos);
        balloons[nb++] = nextBalloon;
    }

    for (int i = 0; i < nb; i++)
        if (!LayoutBalloon(balloons, nb, i, rcFreeRect)) {
            if (i == 0 && nb == 1) {
                ForceFitBalloon(balloons[i], rcFreeRect, pszRest, pprgdwRestFormatting, pszURLStartInRest);
                return TRUE;
            } else return FALSE;
        }

    return TRUE;
}

void CUnitPanel::GetCloudEstimate(CBalloon *balloons[], int nb, int index, RECT &freeRect, RECT &brect) {
    int len, lineHeight, goalWidth;

    CBalloon *balloon = balloons[index];
    int area = balloon->AreaEstimate(&len, &lineHeight);
    int maxWidth = freeRect.right - freeRect.left;

    BOOL canBeTall = TRUE;
    if (len <= ONELINETHRESHOLD) {
        goalWidth = len;
    } else if (canBeTall) {
        int potentialHeight = LowestPreviousBottom(balloons, index, freeRect.top) - freeRect.bottom + MINHOOKHEIGHT;
        int minWidth = area / potentialHeight;
        minWidth = max(minWidth, balloon->WidestWord());
        goalWidth = minWidth + (int)(randfloat() * (maxWidth - minWidth));
    } else {
        int goalLines = 1 + (int)(randfloat() * 3.0);
        goalLines = min(3, goalLines);
        goalWidth = area / (goalLines * lineHeight);
    }

    goalWidth = min(goalWidth + 200, maxWidth);   // the + N is a fudge factor.  FIX!!! (original)
    goalWidth = min(goalWidth, len + 200);
    if (balloon->GetType() & PE_BOX) brect.left = freeRect.left;
    else {
        int toPtX = balloon->m_speaker->m_arrowX;
        int leftLimit = toPtX - goalWidth;
        int rightLimit = toPtX;
        int startX = leftLimit + (int)(randfloat() * (rightLimit - leftLimit));
        if (startX < freeRect.left) startX = freeRect.left;
        if (startX + goalWidth > freeRect.right) startX = freeRect.right - goalWidth;
        brect.left = startX;
    }
    brect.right = brect.left + goalWidth;
}

BOOL CUnitPanel::LayoutBalloon(CBalloon *balloons[], int nb, int index, RECT &freeRect) {
    BOOL itFit;
    RECT brect;

    GetCloudEstimate(balloons, nb, index, freeRect, brect);
    itFit = GetInterveningBBox(balloons, index, freeRect, brect);
    if (!itFit)
        return FALSE;

    CBalloon *balloon = balloons[index];
    if (!balloon->SetBBox(brect.left, brect.bottom, brect.right, brect.top))
        return FALSE;
    if (balloon->m_bbox.Top > -250)
        balloon->DockAtTop(freeRect.top);
    balloon->GetCloudBBox(&balloon->m_routeRgn);
    if (balloon->m_routeRgn.Bottom < freeRect.bottom + MINHOOKHEIGHT)
        return FALSE;
    AdjustRouteRgns(balloons, index);
    return TRUE;
}

void CUnitPanel::AdjustArtToCoord(int fixedY, double zoomFactor) {
    if (m_backDrop.m_mode == BF_NOZOOM) zoomFactor = 1.0;

    int logHeight = ROUND(CUnitPanelPage::m_unitHeight / zoomFactor);
    int logWidth = ROUND(CUnitPanelPage::m_unitWidth / zoomFactor);
    int newFixedY = ROUND(fixedY / zoomFactor);
    int delta = fixedY - newFixedY;
    m_backDrop.SetBBox(0, -logHeight + delta, logWidth, delta);
}

// --- CPage / CUnitPanelPage ---
CPage::~CPage() {
    POSITION pos = m_panels.GetHeadPosition();
    while (pos != NULL) {
        CPanel *panel = (CPanel *)m_panels.GetNext(pos);
        delete panel;
    }
}

CPanel *CPage::RemoveLastPanel() {
    return ((CPanel *)m_panels.RemoveTail());
}

BOOL CUnitPanelPage::AddPanel(CPanel *newPanel) {
    m_panels.AddTail(newPanel);
    return TRUE;
}

CBalloon *CUnitPanelPage::MakeBalloon(const char *szMesg, USHORT uModes, CDWordArray *prgdwFormatting, const char *szURLStart) {
    switch (uModes) {
    case BM_SAY:
        return (new CBWoodringNormal(szMesg, prgdwFormatting, szURLStart));
    case BM_WHISPER:
        return (new CBWoodringWhisper(szMesg, prgdwFormatting, szURLStart));
    case BM_THINK:
        return (new CBWoodringThink(szMesg, prgdwFormatting, szURLStart));
    case BM_ACTION:
    case BM_ACTION | BM_SAY:
    case BM_ACTION | BM_THINK:
    case BM_ACTION | BM_WHISPER:
        return (new CBWoodringBox(szMesg, prgdwFormatting, szURLStart, uModes & BM_WHISPER));
    default:
        ASSERT(0);
        return (new CBWoodringNormal(szMesg, prgdwFormatting, szURLStart));
    }
}

BOOL CUnitPanelPage::AddLine(UINT uID, const char *szWords, USHORT uModes, CDWordArray *prgdwFormatting, const char *szURLStart) {
    BOOL bReplaceLast;
    CPanel *pNewP, *pOldP;

    if (uModes == BM_ACTION)
        StartNewPanel();   // start new panel for boxes

    if (strcmp(szWords, "<Brk>") == 0) {
        StartNewPanel();
        return TRUE;
    }

    if (strcmp(szWords, "<Chr>") == 0)
        return AddReaction(uID);

    g_bNewedPanel = FALSE;

    pOldP = (CUnitPanel *)m_panels.GetTail();
    if (m_newPanel || pOldP->m_elements.GetCount() >= 5 || m_panels.GetCount() < 2 || pOldP->AvatarInPanel(uID)) {
        pNewP = new CUnitPanel;
        m_newPanel = FALSE;
        bReplaceLast = FALSE;
        g_bNewedPanel = TRUE;
    } else {
        pNewP = pOldP->Clone();
        bReplaceLast = TRUE;
    }

    CBalloon *newBalloon = MakeBalloon(szWords, uModes, prgdwFormatting, szURLStart);
    if (!newBalloon)
        return FALSE;
    newBalloon->m_speaker = pNewP->FetchSpeaker(uID);

    pNewP->m_elements.AddTail(newBalloon);

    // if char was in panel, for now, sub body
    pNewP->ReplaceBody(uID);

    pNewP->LayoutAvatars();   // make a best guess as to avatars & positioning

    char *szLeftOverString = NULL, *szURLStartInLeftOver = NULL;
    CDWordArray *prgdwLeftOverFormatting = NULL;

    if (!pNewP->LayoutBalloons(&szLeftOverString, &prgdwLeftOverFormatting, &szURLStartInLeftOver)) {
        delete pNewP;
        StartNewPanel();
        AddLine(uID, szWords, uModes, prgdwFormatting, szURLStart);
    } else {
        if (bReplaceLast) {
            RemoveLastPanel();
            delete pOldP;
        }
        AddPanel(pNewP);
        ResetAvatar(uID);   // Set the avatar to a new neutral position
        if (szLeftOverString) {
            AddLine(uID, szLeftOverString, uModes, prgdwLeftOverFormatting, szURLStartInLeftOver);
            free(szLeftOverString);
        }
    }

    return TRUE;
}

BOOL CUnitPanelPage::AddReaction(UINT uID) {
    BOOL bReplaceLast;
    CPanel *pNewP, *pOldP;

    pOldP = (CUnitPanel *)m_panels.GetTail();
    if (m_newPanel || pOldP->m_bodies.GetCount() >= 5 || m_panels.GetCount() < 2) {
        pNewP = new CUnitPanel;
        m_newPanel = FALSE;
        bReplaceLast = FALSE;
    } else {
        pNewP = pOldP->Clone();
        bReplaceLast = TRUE;
    }

    if (!pNewP->ReplaceBody(uID))
        pNewP->FetchSpeaker(uID);

    pNewP->LayoutAvatars();

    char *szLeftOverString = NULL, *szURLStartInLeftOver = NULL;
    CDWordArray *prgdwLeftOverFormatting = NULL;

    if (!pNewP->LayoutBalloons(&szLeftOverString, &prgdwLeftOverFormatting, &szURLStartInLeftOver)) {
        delete pNewP;
        StartNewPanel();
        AddReaction(uID);
    } else {
        if (bReplaceLast) {
            RemoveLastPanel();
            delete pOldP;
        }
        AddPanel(pNewP);
        ResetAvatar(uID);
    }

    return TRUE;
}

// fonts.cpp SetFonts, reduced to the shim font model.
// Original: leading/baseAdd = (-40/+30) * |lfHeight|/180 for Comic Sans.
BOOL CUnitPanelPage::SetFonts(int pointSize, COLORREF crTextColor) {
    m_fontBalloon = new CFont(pointSize, false);
    m_fontWhisper = new CFont(pointSize, true);

    double reduction = (pointSize * 20) / 180.0;
    m_fiWNormal = new CFontInfo(m_fontBalloon, crTextColor, (short)(-40 * reduction), (short)(30 * reduction));
    m_fiWWhisper = new CFontInfo(m_fontWhisper, crTextColor, (short)(-40 * reduction), (short)(30 * reduction));
    return TRUE;
}
