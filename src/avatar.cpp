// avatar.cpp — ported from v2.5-beta-1-modern/avatar.cpp (engine parts).
// Dropped: bodycam refresh hooks, CUserInfo plumbing, avatar duplication for
// name clashes, file-scan avatar cycling. Emotion matching is verbatim.
#include "shim.h"
#include "bbox.h"
#include "vector2d.h"
#include "pe.h"
#include "avatar.h"

CAvatarX::~CAvatarX() {
    free(m_name);
    if (m_body) delete m_body;
    for (auto *p : m_arrPoses) delete p;
    free(m_pszCopyright);
}

void CAvatarX::Initialize() {
    m_freeze = AF_UNFROZEN;
    m_name = NULL;
    m_style = 0;
    m_body = NULL;
    m_avatarID = 0;
    m_origID = 0;
    m_flags = 0;
    m_nSends = 0;
    m_lastDir = FALSE;
    m_lastLeft = 0;
    m_lastRight = 0;
    m_icon = 0;
    m_pszCopyright = NULL;
}

CPose *CAvatarX::GetPoseFromID(USHORT nID) {
    if (nID == 0 || nID > (USHORT)m_arrPoses.size())
        return NULL;
    return m_arrPoses[nID - 1]->m_pdibs[0] != NULL ? m_arrPoses[nID - 1] : NULL;
}

BOOL CAvatarSimple::GetPoseFromID(USHORT nID, CPose **pPose) {
    *pPose = CAvatarX::GetPoseFromID(nID);
    if (*pPose == NULL) {
        // Substitute: first pass prefers a neutral pose, second takes anything.
        for (int iPass = 0; iPass < 2; iPass++)
            for (int i = 0; i < m_nBodies; i++)
                if (iPass != 0 || (bRec[i].emotion == EM_NEUTRAL && bRec[i].intensity == 0.0))
                    if ((*pPose = CAvatarX::GetPoseFromID(bRec[i].poseID)) != NULL)
                        return TRUE;
        return FALSE;
    }
    return TRUE;
}

BOOL CAvatarComplex::GetPosesFromIDs(USHORT nHeadID, USHORT nTorsoID, CPose **pHeadPose, CPose **pTorsoPose) {
    BOOL bRet = TRUE;
    *pHeadPose = CAvatarX::GetPoseFromID(nHeadID);
    if (*pHeadPose == NULL) {
        for (int iPass = 0; iPass < 2; iPass++)
            for (int i = 0; i < nFaces; i++)
                if (iPass != 0 || (fRec[i].emotion == EM_NEUTRAL && fRec[i].intensity == 0.0))
                    if ((*pHeadPose = CAvatarX::GetPoseFromID(fRec[i].poseID)) != NULL)
                        goto LoadTorso;
        bRet = FALSE;
    }
LoadTorso:
    *pTorsoPose = CAvatarX::GetPoseFromID(nTorsoID);
    if (*pTorsoPose == NULL) {
        for (int iPass = 0; iPass < 2; iPass++)
            for (int i = 0; i < nTorsos; i++)
                if (iPass != 0 || (bRec[i].emotion == EM_NEUTRAL && bRec[i].intensity == 0.0))
                    if ((*pTorsoPose = CAvatarX::GetPoseFromID(bRec[i].poseID)) != NULL)
                        return bRet;
        return FALSE;
    }
    return bRet;
}

// this assumes that m_poseID is also the avRec index
void CBodySingle::GetDimInfo(short &xdim, short &ydim, short &normHeight, short &headHeight, short &faceX) {
    CAvatarSimple *av = (CAvatarSimple *)GetAvatar(m_avatarID);

    CPose *pose;
    if (av->GetPoseFromID(GetPoseID(), &pose)) {
        xdim = pose->GetDrawing()->GetWidth();
        ydim = pose->GetDrawing()->GetHeight();
        headHeight = ydim / 2;   // for now, be conservative -- head = half body!
        normHeight = 100;
    } else {
        xdim = ydim = 100;
        headHeight = 50;
        normHeight = 100;
    }

    faceX = m_bodyRec->faceX;
    if (m_flip) faceX = xdim - faceX;
}

void CBodyDouble::GetDimInfo(short &xdim, short &ydim, short &normHeight, short &headHeight, short &faceX) {
    CAvatarComplex *av = (CAvatarComplex *)GetAvatar(m_avatarID);

    CPose *head;
    CPose *torso;
    SIZE sizeHead, sizeTorso;
    if (av->GetPosesFromIDs(m_faceRec->poseID, m_torsoRec->poseID, &head, &torso)) {
        sizeHead.cx = head->GetDrawing()->GetWidth();
        sizeHead.cy = head->GetDrawing()->GetHeight();
        sizeTorso.cx = torso->GetDrawing()->GetWidth();
        sizeTorso.cy = torso->GetDrawing()->GetHeight();
    } else {
        sizeHead.cx = sizeHead.cy = 50;
        sizeTorso.cx = sizeTorso.cy = 50;
    }

    int xOffset = m_torsoRec->xCX + m_faceRec->delta_xCX - m_faceRec->xCX;
    int yOffset = m_torsoRec->yCX + m_faceRec->delta_yCX - m_faceRec->yCX;

    RECT bitRect;
    bitRect.left = min(0, xOffset);
    bitRect.right = max(sizeTorso.cx, xOffset + sizeHead.cx);
    bitRect.top = min(0, yOffset);
    headHeight = yOffset + sizeHead.cy;
    bitRect.bottom = max(sizeTorso.cy, (LONG)headHeight);

    xdim = (short)(bitRect.right - bitRect.left);
    ydim = (short)(bitRect.bottom - bitRect.top);
    headHeight -= (short)bitRect.top;
    normHeight = 100;

    faceX = (short)(m_faceRec->faceX + xOffset - bitRect.left);
    if (m_flip) faceX = xdim - faceX;
}

CBody *CAvatarSimple::GetBodyFromEmotion(CEmotion &emotion) {
    CBodySingle *body = new CBodySingle(m_avatarID);

    double intensityOfNearest = 2.0;
    int nearestI = -1;

    for (int i = 0; i < m_nBodies; i++) {
        int index = (m_lastBody + 1 + i) % m_nBodies;
        if (bRec[index].emotion > 7) continue;
        double thisAngle = fabs(subtract_angles(bRec[index].emotion, emotion.m_emotion));
        BOOL isFirstNeutral = bRec[index].emotion == EM_NEUTRAL && bRec[index].intensity == 0.0 && nearestI == -1;
        if (thisAngle < PI / NEMOTIONS || isFirstNeutral) {
            double delta_i;
            if (isFirstNeutral && emotion.m_intensity > 0.0) delta_i = 1.5;
            else delta_i = fabs(emotion.m_intensity - bRec[index].intensity);
            if (delta_i < intensityOfNearest) {
                intensityOfNearest = delta_i;
                nearestI = index;
            }
        }
    }

    SetBody(body, nearestI);
    return body;
}

CBody *CAvatarComplex::GetBodyFromEmotion(CEmotion &emotion) {
    CBodyDouble *body = new CBodyDouble(m_avatarID);

    double nearestAngle = 3 * PI;
    double intensityOfNearest = 2.0;
    int nearestI = 0;

    for (int i = 0; i < nFaces; i++) {
        double thisAngle = fabs(subtract_angles(fRec[i].emotion, emotion.m_emotion));
        if (thisAngle <= nearestAngle) {
            double delta_i = fabs(emotion.m_intensity - fRec[i].intensity);
            if (thisAngle == nearestAngle && delta_i >= intensityOfNearest)
                continue;
            nearestAngle = thisAngle;
            intensityOfNearest = delta_i;
            nearestI = i;
        }
    }

    SetFace(body, nearestI);

    intensityOfNearest = 2.0;
    for (int i = 0; i < nTorsos; i++) {
        int index = (m_lastTorso + 1 + i) % nTorsos;
        if (bRec[index].emotion > 7) continue;
        double thisAngle = fabs(subtract_angles(bRec[index].emotion, emotion.m_emotion));
        if (thisAngle < PI / NEMOTIONS ||
            (bRec[index].emotion == EM_NEUTRAL && bRec[index].intensity == 0)) {
            double delta_i = fabs(emotion.m_intensity - bRec[index].intensity);
            if (delta_i < intensityOfNearest) {
                intensityOfNearest = delta_i;
                nearestI = index;
            }
        }
    }
    SetTorso(body, nearestI);

    return body;
}

void CAvatarComplex::GetHeadAndBodyFromEmotion(CEmotion &emotion, int &fIndex, int &tIndex) {
    double nearestAngle = 3 * PI;
    double intensityOfNearest = 2.0;
    fIndex = tIndex = -1;

    if (emotion.m_emotion <= 2 * PI) {
        for (int i = 0; i < nFaces; i++) {
            double thisAngle = fabs(subtract_angles(fRec[i].emotion, emotion.m_emotion));
            if (thisAngle <= nearestAngle) {
                double delta_i = fabs(emotion.m_intensity - fRec[i].intensity);
                if (thisAngle == nearestAngle && delta_i >= intensityOfNearest)
                    continue;
                nearestAngle = thisAngle;
                intensityOfNearest = delta_i;
                fIndex = i;
            }
        }
    } else {
        for (int i = 0; i < nTorsos; i++) {
            if (emotion.m_emotion == bRec[i].emotion) {
                tIndex = i;
                break;
            }
        }
    }
}

void CAvatarSimple::GetBodyIndexFromEmotion(CEmotion &emotion, int &bIndex) {
    double nearestAngle = 3 * PI;
    double intensityOfNearest = 2.0;
    bIndex = -1;

    if (emotion.m_emotion <= 2 * PI) {
        for (int i = 0; i < m_nBodies; i++) {
            double thisAngle = fabs(subtract_angles(bRec[i].emotion, emotion.m_emotion));
            if (thisAngle <= nearestAngle) {
                double delta_i = fabs(emotion.m_intensity - bRec[i].intensity);
                if (thisAngle == nearestAngle && delta_i >= intensityOfNearest)
                    continue;
                nearestAngle = thisAngle;
                intensityOfNearest = delta_i;
                bIndex = i;
            }
        }
    } else {
        for (int i = 0; i < m_nBodies; i++) {
            if (emotion.m_emotion == bRec[i].emotion) {
                bIndex = i;
                break;
            }
        }
    }
}

CBody *CAvatarComplex::GetBodyFromEmotion(CEmotionOpts &emOpts) {
    int bestIndex = 0, fIndex, tIndex, foundF = -1, foundT = -1;
    UCHAR minPriority;
    CBodyDouble *body = new CBodyDouble(m_avatarID);

    while (TRUE) {
        minPriority = 0;
        for (int i = 0; i < emOpts.m_nOpts; i++) {
            if (emOpts.m_priorities[i] > minPriority) {
                bestIndex = i;
                minPriority = emOpts.m_priorities[i];
            }
        }
        if (!minPriority) break;
        GetHeadAndBodyFromEmotion(emOpts.m_emotions[bestIndex], fIndex, tIndex);
        emOpts.m_priorities[bestIndex] = 0;
        if (fIndex >= 0 && foundF < 0) {
            SetFace(body, fIndex);
            foundF = fIndex;
        }
        if (tIndex >= 0 && foundT < 0) {
            SetTorso(body, tIndex);
            foundT = tIndex;
        }
        if (foundF >= 0 && foundT >= 0) break;
    }
    if (foundF < 0) SetFaceNeutral(body);
    if (foundT < 0) SetTorsoNeutral(body);
    return body;
}

CBody *CAvatarSimple::GetBodyFromEmotion(CEmotionOpts &emOpts) {
    int bestIndex = 0, bIndex, foundB = -1;
    UCHAR minPriority;
    CBodySingle *body = new CBodySingle(m_avatarID);

    while (TRUE) {
        minPriority = 0;
        for (int i = 0; i < emOpts.m_nOpts; i++) {
            if (emOpts.m_priorities[i] > minPriority) {
                bestIndex = i;
                minPriority = emOpts.m_priorities[i];
            }
        }
        if (!minPriority) break;
        GetBodyIndexFromEmotion(emOpts.m_emotions[bestIndex], bIndex);
        emOpts.m_priorities[bestIndex] = 0;
        if (bIndex >= 0 && foundB < 0) {
            SetBody(body, bIndex);
            foundB = bIndex;
            break;
        }
    }
    if (foundB < 0) SetBodyNeutral(body);
    return body;
}

void CAvatarComplex::SetTorsoNeutral(CBodyDouble *body) {
    int c = m_lastTorso;
    for (int i = 0; i < nTorsos; i++) {
        c = (c + 1) % nTorsos;
        if (bRec[c].emotion == EM_NEUTRAL && bRec[c].intensity == 0.0) {
            SetTorso(body, c);
            return;
        }
    }
    SetTorso(body, 0);
}

void CAvatarComplex::SetFaceNeutral(CBodyDouble *body) {
    int c = m_lastFace;
    for (int i = 0; i < nFaces; i++) {
        c = (c + 1) % nFaces;
        if (fRec[c].emotion == EM_NEUTRAL && fRec[c].intensity == 0.0) {
            SetFace(body, c);
            return;
        }
    }
    SetFace(body, 0);
}

void CAvatarSimple::SetBodyNeutral(CBodySingle *body) {
    int c = m_lastBody;
    for (int i = 0; i < m_nBodies; i++) {
        c = (c + 1) % m_nBodies;
        if (bRec[c].emotion == EM_NEUTRAL && bRec[c].intensity == 0.0) {
            SetBody(body, c);
            return;
        }
    }
    SetBody(body, 0);
}

void ResetAvatar(int avID) {
    CAvatarX *av = GetAvatar(avID);
    if (av->m_freeze == AF_TEMPFROZEN)
        av->m_freeze = AF_UNFROZEN;
    if (av->m_freeze == AF_UNFROZEN)
        av->SetNeutral();
}

void CAvatarComplex::SetNeutral() {
    CBodyDouble *body = new CBodyDouble(m_avatarID);
    SetTorsoNeutral(body);
    SetFaceNeutral(body);
    UpdateBody(body);
}

void CAvatarSimple::SetNeutral() {
    CEmotion neutral(0.0, 0.0);
    CBody *body = GetBodyFromEmotion(neutral);
    UpdateBody(body);
}

void CAvatarX::UpdateBody(CBody *newBody) {
    if (newBody->IsSame(m_body))
        delete newBody;
    else {
        if (m_body) delete m_body;
        m_body = newBody;
        // (bodycam preview refresh dropped — UI concern)
    }
}

BOOL CBodyDouble::IsSame(CBody *other) {
    if (!other || GetClass() != other->GetClass()) return FALSE;
    CBodyDouble *b = (CBodyDouble *)other;
    return (m_faceRec == b->m_faceRec && m_torsoRec == b->m_torsoRec);
}

BOOL CBodySingle::IsSame(CBody *other) {
    if (!other || GetClass() != other->GetClass()) return FALSE;
    CBodySingle *b = (CBodySingle *)other;
    return (GetPoseID() == b->GetPoseID());
}

void CAvatarComplex::RecordBody(CBody *bdy) {
    if (bdy->GetClass() == BC_BODYDOUBLE) {
        CBodyDouble *d = (CBodyDouble *)bdy;
        m_lastFace = (short)(d->m_faceRec - fRec);
        m_lastTorso = (short)(d->m_torsoRec - bRec);
    }
}

void CAvatarSimple::RecordBody(CBody *bdy) {
    if (bdy->GetClass() == BC_BODYSINGLE) {
        CBodySingle *d = (CBodySingle *)bdy;
        m_lastBody = (short)(d->m_bodyRec - bRec);
    }
}

void CEmotionOpts::Add(double emotion, double intensity, int priority, int flags) {
    for (int i = 0; i < m_nOpts; i++) {
        if (m_emotions[i].m_emotion == emotion) {
            if (flags & OVERRIDEBYPRIORITY) {
                if (m_priorities[i] < priority) {
                    m_priorities[i] = priority;
                    m_emotions[i].m_intensity = (float)intensity;
                }
                return;
            } else if (flags & ADDPRIORITY) {
                m_priorities[i] = (UCHAR)max(m_priorities[i] + priority, 255);
                m_emotions[i].m_intensity = (float)max((double)m_emotions[i].m_intensity, intensity);
                return;
            }
        }
    }

    if (m_nOpts >= MAXEMOPTS) return;

    m_emotions[m_nOpts].m_emotion = (float)emotion;
    m_emotions[m_nOpts].m_intensity = (float)intensity;
    m_priorities[m_nOpts++] = (UCHAR)priority;
}

// --- avatar registry (avatars[0] == NULL, IDs are indices) ---
static CPtrArray avatars;

void InitializeAvatars() {
    avatars.SetSize(0);
    avatars.Add(NULL);
}

void DestroyAvatars() {
    for (int i = avatars.GetUpperBound(); i >= 1; i--) {
        CAvatarX *av = (CAvatarX *)avatars[i];
        if (av) delete av;
    }
    avatars.SetSize(1);
}

CAvatarX *IndexAvatar(CAvatarX *av) {
    av->m_avatarID = (USHORT)avatars.Add(av);
    av->SetNeutral();
    return av;
}

CAvatarX *GetAvatar(USHORT avatarID) {
    return ((CAvatarX *)avatars[avatarID]);
}

CAvatarX *GetAvatar(const char *name) {
    int upperBound = avatars.GetUpperBound();
    for (int i = 1; i <= upperBound; i++) {
        if (!stricmp(((CAvatarX *)avatars[i])->m_name, name))
            return ((CAvatarX *)avatars[i]);
    }
    return NULL;
}
