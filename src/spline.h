// spline.h — ported from v2.5-beta-1-modern/spline.h (layout parts).
// Draw/Dash remain dropped (CoreGraphics renders the bezpts directly).
// ClosestPoint/WalkHorizontalDistance are reimplemented on sampled beziers
// (original used splinutl's adaptive flattening; same results to ~1 twip).
#pragma once
#include "shim.h"

typedef double MATRIX[4][4];

class CSpline {
public:
    BOOL closed;
    MATRIX *matrix;
    POINT *bezpts;
    int nCps;
    POINT *cps;

    CSpline(POINT cpArray[], int n, BOOL isClosed);
    CSpline(const CSpline &);
    virtual ~CSpline();
    virtual int GetDups() = 0;
    void ComputeBezpts();
    virtual int KnotCount() = 0;
    int BezierCount() { return ((3 * KnotCount()) - 8); }
    POINT GetKnot(int index);
    // nearest point on the spline to toPt (manhattan metric, like the original)
    POINT ClosestPoint(POINT &toPt, int *knotIndex);
    // walk forward from fromKnotIndex until x reaches goalX (or rightmost seen)
    POINT WalkHorizontalDistance(POINT &fromPt, int fromKnotIndex, int goalX, int &foundKnotIndex);
    void CvertsToCubic(POINT&, POINT&, POINT&, POINT&, POINT&, POINT&, POINT&, POINT&);
    void CubicToBezier(POINT&, POINT&, POINT&, POINT&, POINT&, POINT&, POINT&, POINT&);
    virtual CSpline *Clone() = 0;
};

class CBeta : public CSpline {
    static double defaultTension;
    static double defaultBias;
public:
    double tension;
    double bias;

    CBeta(const CBeta &);
    CBeta(POINT cpArray[], int n, BOOL isClosed);
    void SetMatrix(double tension, double bias);
    virtual int GetDups() { return 3; }
    virtual int KnotCount() { return (closed ? nCps + 3 : nCps + 4); }
    virtual CSpline *Clone() { return (new CBeta(*this)); }
};
