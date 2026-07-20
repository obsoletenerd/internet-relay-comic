// avatar.h — ported from v2.5-beta-1-modern/avatar.h + avbfile.h.
// The stream/CDIB machinery is replaced by a compact AVB loader (avb.cpp) that
// decodes everything eagerly; pose records, emotion constants, and the
// CBody/CAvatarX hierarchy keep the original structure and semantics.
#pragma once
#include "shim.h"
#include "bbox.h"
#include "vector2d.h"
#include "pe.h"

// Decoded image (was CAvatarDIB). Pixels retained for the phase-2 renderer.
struct CImage {
    int w = 0, h = 0, bpp = 0;
    std::vector<COLORREF> pal;      // 0xBBGGRR entries
    std::vector<BYTE> bits;         // bottom-up DIB rows, DWORD-aligned stride
    int GetWidth() const { return w; }
    int GetHeight() const { return h; }
};

class CPose {
public:
    CImage *m_pdibs[3] = {nullptr, nullptr, nullptr};   // image, mask, aura
    ~CPose() { for (auto *p : m_pdibs) delete p; }
    CImage *GetDrawing() { return m_pdibs[0]; }
    CImage *GetMask()    { return m_pdibs[1]; }
    CImage *GetAura()    { return m_pdibs[2]; }
};

class CEmotion {
public:
    CEmotion() {}
    CEmotion(double intensity, double emotion) { m_intensity = (float)intensity; m_emotion = (float)emotion; }
    void Set(double intensity, double emotion) { m_intensity = (float)intensity; m_emotion = (float)emotion; }
    float m_intensity;
    float m_emotion;
};

#define MAXEMOPTS 10
#define OVERRIDEBYPRIORITY 1
#define ADDPRIORITY 2

class CEmotionOpts {
public:
    UCHAR m_nOpts;
    CEmotion m_emotions[MAXEMOPTS];
    UCHAR m_priorities[MAXEMOPTS];

    CEmotionOpts() { m_nOpts = (UCHAR)0; }
    void Add(int emotion, double intensity, int priority, int flags = OVERRIDEBYPRIORITY) { Add((double)emotion, intensity, priority, flags); }
    void Add(double emotion, double intensity, int priority, int flags = OVERRIDEBYPRIORITY);
};

class CBody : public CPanelElement {
public:
    UINT m_avatarID;
    UCHAR m_flip;
    UCHAR m_requested;
    short m_arrowX;
    CBody() {}
    CBody(unsigned int avID) { m_avatarID = avID; m_flip = FALSE; m_requested = TRUE; }
    CBody(const CBody &b) : CPanelElement(b) { m_avatarID = b.m_avatarID; m_flip = b.m_flip; m_requested = b.m_requested; }
    virtual BOOL IsSame(CBody *other) = 0;
    virtual UCHAR GetClass() = 0;
    virtual CBody *Clone() = 0;
    virtual void GetDimInfo(short &xdim, short &ydim, short &normHeight, short &headHeight, short &faceX) = 0;
};

#define BC_BODYDOUBLE 1
#define BC_BODYSINGLE 2

typedef struct {
    unsigned short poseID;
    float emotion;
    float intensity;
    short xCX;
    short yCX;
    short delta_xCX;
    short delta_yCX;
    UCHAR faceX;
    UCHAR faceY;
} FACEREC;

typedef struct {
    unsigned short poseID;
    float emotion;
    float intensity;
    short xCX;
    short yCX;
} BODYREC;

typedef struct {
    unsigned short poseID;
    float emotion;
    float intensity;
    UCHAR faceX;
    UCHAR faceY;
} RBODYREC;

class CBodyDouble : public CBody {
public:
    FACEREC *m_faceRec;
    BODYREC *m_torsoRec;

    CBodyDouble() {}
    CBodyDouble(unsigned int avID) : CBody(avID) {}
    CBodyDouble(const CBodyDouble &b) : CBody(b) { m_faceRec = b.m_faceRec; m_torsoRec = b.m_torsoRec; }
    virtual BOOL IsSame(CBody *other);
    virtual UCHAR GetClass() { return (UCHAR)BC_BODYDOUBLE; }
    virtual CBody *Clone() { return (new CBodyDouble(*this)); }
    virtual void GetDimInfo(short &xdim, short &ydim, short &normHeight, short &headHeight, short &faceX);
};

class CBodySingle : public CBody {
public:
    RBODYREC *m_bodyRec;

    CBodySingle() {}
    CBodySingle(unsigned int avID) : CBody(avID) {}
    CBodySingle(const CBodySingle &b) : CBody(b) { m_bodyRec = b.m_bodyRec; }
    virtual BOOL IsSame(CBody *other);
    virtual UCHAR GetClass() { return (UCHAR)BC_BODYSINGLE; }
    virtual CBody *Clone() { return (new CBodySingle(*this)); }
    virtual void GetDimInfo(short &xdim, short &ydim, short &normHeight, short &headHeight, short &faceX);
    virtual short GetPoseID() { return (m_bodyRec->poseID); }
};

#define AF_UNFROZEN   1
#define AF_TEMPFROZEN 2
#define AF_FROZEN     3

#define HEADMASK   1
#define TORSOMASK  2
#define TORSOFIRST 4
#define OTHERMAPPED 8

class CAvatarX {
public:
    USHORT m_avatarID;
    USHORT m_origID;
    char *m_name;
    UCHAR m_style;
    UCHAR m_freeze;
    UCHAR m_flags;
    UCHAR m_lastDir;
    CBody *m_body;
    USHORT m_icon;
    USHORT m_lastRight;
    USHORT m_lastLeft;
    USHORT m_nSends;
    char *m_pszCopyright;

    std::vector<CPose *> m_arrPoses;   // was CTypedPtrArray; 0-based, poseID is index+1

    CAvatarX() { Initialize(); }
    void Initialize();
    virtual ~CAvatarX();
    virtual CBody *GetBodyFromEmotion(CEmotion &) = 0;
    virtual CBody *GetBodyFromEmotion(CEmotionOpts &) = 0;
    virtual void SetNeutral() = 0;
    virtual void RecordBody(CBody *) = 0;
    virtual void UpdateBody(CBody *);
    CPose *GetPoseFromID(USHORT nID);
};

class CAvatarSimple : public CAvatarX {
public:
    RBODYREC *bRec;
    short m_nBodies;
    short m_lastBody;

    CAvatarSimple() { m_lastBody = -1; bRec = nullptr; m_nBodies = 0; }
    virtual ~CAvatarSimple() { free(bRec); }
    void SetBody(CBodySingle *body, int tIndex) { body->m_bodyRec = bRec + tIndex; }
    virtual CBody *GetBodyFromEmotion(CEmotion &);
    virtual CBody *GetBodyFromEmotion(CEmotionOpts &);
    void GetBodyIndexFromEmotion(CEmotion &emotion, int &bIndex);
    virtual void SetNeutral();
    virtual void RecordBody(CBody *);
    void SetBodyNeutral(CBodySingle *body);
    BOOL GetPoseFromID(USHORT nID, CPose **pPose);
};

class CAvatarComplex : public CAvatarX {
public:
    FACEREC *fRec;
    BODYREC *bRec;
    short nFaces;
    short nTorsos;
    short m_lastFace;
    short m_lastTorso;

    CAvatarComplex() { m_lastFace = m_lastTorso = -1; fRec = nullptr; bRec = nullptr; nFaces = nTorsos = 0; }
    virtual ~CAvatarComplex() { free(fRec); free(bRec); }
    virtual CBody *GetBodyFromEmotion(CEmotion &);
    virtual CBody *GetBodyFromEmotion(CEmotionOpts &);
    void GetHeadAndBodyFromEmotion(CEmotion &emotion, int &fIndex, int &tIndex);
    void SetFace(CBodyDouble *body, int fIndex) { body->m_faceRec = fRec + fIndex; }
    void SetTorso(CBodyDouble *body, int tIndex) { body->m_torsoRec = bRec + tIndex; }
    void SetFaceNeutral(CBodyDouble *body);
    void SetTorsoNeutral(CBodyDouble *body);
    virtual void SetNeutral();
    virtual void RecordBody(CBody *);
    BOOL GetPosesFromIDs(USHORT nHeadID, USHORT nTorsoID, CPose **pHeadPose, CPose **pTorsoPose);
};

#define NEMOTIONS 8

#define EM_HAPPY   ((float)(0 * 2 * PI / 8))
#define EM_COY     ((float)(1 * 2 * PI / 8))
#define EM_BORED   ((float)(2 * 2 * PI / 8))
#define EM_SCARED  ((float)(3 * 2 * PI / 8))
#define EM_SAD     ((float)(4 * 2 * PI / 8))
#define EM_ANGRY   ((float)(5 * 2 * PI / 8))
#define EM_SHOUT   ((float)(6 * 2 * PI / 8))
#define EM_LAUGH   ((float)(7 * 2 * PI / 8))
#define EM_NEUTRAL ((float)0.0)

#define EM_WAVE        ((float)1001.0)
#define EM_POINTOTHER  ((float)1002.0)
#define EM_POINTSELF   ((float)1003.0)
#define EM_DOUBLEPOINT ((float)1004.0)
#define EM_SHRUG       ((float)1005.0)
#define EM_3QRWALK     ((float)1006.0)
#define EM_SIDEWALK    ((float)1007.0)
#define EM_3QFWALK     ((float)1008.0)

// registry
void InitializeAvatars();
void DestroyAvatars();
CAvatarX *GetAvatar(USHORT avatarID);
CAvatarX *GetAvatar(const char *name);
CAvatarX *IndexAvatar(CAvatarX *av);   // registers + SetNeutral, returns av
void ResetAvatar(int avID);

// avb.cpp: load a .avb file into an avatar (not yet indexed), NULL on failure
CAvatarX *LoadAvatarFile(const char *path);
// load a .bgb/.bmp backdrop image, NULL on failure
CImage *LoadBackdropFile(const char *path);

float EmotionToFloat(int index);
