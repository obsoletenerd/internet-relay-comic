// spline.cpp — ported from v2.5-beta-1-modern/spline.cpp.
// Matrix values and bezier conversion are verbatim; the CMap-based matrix
// caches are replaced by a leaked per-parameter static (same lifetime).
#include "shim.h"
#include "vector2d.h"
#include "spline.h"

CSpline::CSpline(POINT cpArray[], int n, BOOL isClosed) {
    ASSERT(n >= 2);
    nCps = n;
    cps = (POINT *)malloc(nCps * sizeof(POINT));
    for (int i = 0; i < nCps; i++)
        cps[i] = cpArray[i];
    bezpts = NULL;
    closed = isClosed;
}

CSpline::CSpline(const CSpline &s) {
    closed = s.closed;
    matrix = s.matrix;
    nCps = s.nCps;
    if (s.cps) {
        cps = (POINT *)malloc(nCps * sizeof(POINT));
        for (int i = 0; i < nCps; i++)
            cps[i] = s.cps[i];
    }
    bezpts = NULL;
}

CSpline::~CSpline() {
    if (nCps > 0) free(cps);
    if (bezpts) free(bezpts);
}

double CBeta::defaultTension = 5.0;
double CBeta::defaultBias = 1.0;

CBeta::CBeta(POINT cpArray[], int n, BOOL isClosed)
: CSpline(cpArray, n, isClosed) {
    tension = defaultTension;
    bias = defaultBias;
    SetMatrix(tension, bias);
    ComputeBezpts();
}

CBeta::CBeta(const CBeta &b) : CSpline(b) {
    tension = b.tension;
    bias = b.bias;
    if (b.bezpts) {
        int nBezpts = BezierCount();
        bezpts = (POINT *)malloc(nBezpts * sizeof(POINT));
        for (int i = 0; i < nBezpts; i++)
            bezpts[i] = b.bezpts[i];
    }
}

void CBeta::SetMatrix(double tension, double bias) {
    // ponytail: engine only ever uses the default (tension,bias) pair, so a
    // single static cache replaces the string-keyed CMap.
    static MATRIX *cached = NULL;
    static double cachedT = -1, cachedB = -1;
    if (cached && cachedT == tension && cachedB == bias) { matrix = cached; return; }

    matrix = (MATRIX *)malloc(sizeof(MATRIX));
    double b2 = bias * bias;
    double b3 = bias * b2;
    double d = 1.0 / (tension + (2.0 * b3) + (4.0 * (b2 + bias)) + 2.0);

    (*matrix)[0][0] = -2.0 * b3;
    (*matrix)[0][1] = 2.0 * (tension + b3 + b2 + bias);
    (*matrix)[0][2] = -2.0 * (tension + b2 + bias + 1.0);
    (*matrix)[1][0] = 6.0 * b3;
    (*matrix)[1][1] = -3.0 * (tension + (2.0 * (b3 + b2)));
    (*matrix)[1][2] = 3.0 * (tension + 2.0 * b2);
    (*matrix)[2][0] = -6.0 * b3;
    (*matrix)[2][1] = 6.0 * (b3 - bias);
    (*matrix)[2][2] = 6.0 * bias;
    (*matrix)[3][0] = 2.0 * b3;
    (*matrix)[3][1] = tension + (4.0 * (b2 + bias));
    (*matrix)[0][3] = (*matrix)[3][2] = 2.0;
    (*matrix)[1][3] = (*matrix)[2][3] = (*matrix)[3][3] = 0.0;

    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            (*matrix)[i][j] *= d;

    cached = matrix; cachedT = tension; cachedB = bias;
}

void CSpline::ComputeBezpts() {
    int nKnots = KnotCount();
    ASSERT(nKnots >= 4);

    if (!bezpts)
        bezpts = (POINT *)malloc(BezierCount() * sizeof(POINT));

    int bezIndex = 1;
    POINT knot0 = GetKnot(0);
    POINT knot1 = GetKnot(1);
    POINT knot2 = GetKnot(2);
    POINT knot3 = GetKnot(3);
    POINT c0, c1, c2, c3;
    POINT b0, b1, b2, b3;
    for (int i = 0; 1; i++) {
        CvertsToCubic(knot0, knot1, knot2, knot3, c0, c1, c2, c3);
        CubicToBezier(c0, c1, c2, c3, b0, b1, b2, b3);
        if (i == 0)
            bezpts[0] = b0;
        bezpts[bezIndex] = b1;
        bezpts[bezIndex + 1] = b2;
        bezpts[bezIndex + 2] = b3;
        if (i + 4 == nKnots) return;
        bezIndex += 3;
        knot0 = knot1;
        knot1 = knot2;
        knot2 = knot3;
        knot3 = GetKnot(i + 4);
    }
}

void CSpline::CvertsToCubic(POINT &k0, POINT &k1, POINT &k2, POINT &k3,
                            POINT &c0, POINT &c1, POINT &c2, POINT &c3) {
    c3.x = ROUND((*matrix)[0][0] * k0.x + (*matrix)[0][1] * k1.x + (*matrix)[0][2] * k2.x + (*matrix)[0][3] * k3.x);
    c3.y = ROUND((*matrix)[0][0] * k0.y + (*matrix)[0][1] * k1.y + (*matrix)[0][2] * k2.y + (*matrix)[0][3] * k3.y);
    c2.x = ROUND((*matrix)[1][0] * k0.x + (*matrix)[1][1] * k1.x + (*matrix)[1][2] * k2.x + (*matrix)[1][3] * k3.x);
    c2.y = ROUND((*matrix)[1][0] * k0.y + (*matrix)[1][1] * k1.y + (*matrix)[1][2] * k2.y + (*matrix)[1][3] * k3.y);
    c1.x = ROUND((*matrix)[2][0] * k0.x + (*matrix)[2][1] * k1.x + (*matrix)[2][2] * k2.x + (*matrix)[2][3] * k3.x);
    c1.y = ROUND((*matrix)[2][0] * k0.y + (*matrix)[2][1] * k1.y + (*matrix)[2][2] * k2.y + (*matrix)[2][3] * k3.y);
    c0.x = ROUND((*matrix)[3][0] * k0.x + (*matrix)[3][1] * k1.x + (*matrix)[3][2] * k2.x + (*matrix)[3][3] * k3.x);
    c0.y = ROUND((*matrix)[3][0] * k0.y + (*matrix)[3][1] * k1.y + (*matrix)[3][2] * k2.y + (*matrix)[3][3] * k3.y);
}

void CSpline::CubicToBezier(POINT &c0, POINT &c1, POINT &c2, POINT &c3,
                            POINT &b0, POINT &b1, POINT &b2, POINT &b3) {
    b0.x = c0.x;
    b0.y = c0.y;
    b1.x = c0.x + ROUND((1.0 / 3.0) * c1.x);
    b1.y = c0.y + ROUND((1.0 / 3.0) * c1.y);
    b2.x = b1.x + ROUND((1.0 / 3.0) * (c1.x + c2.x));
    b2.y = b1.y + ROUND((1.0 / 3.0) * (c1.y + c2.y));
    b3.x = c0.x + c1.x + c2.x + c3.x;
    b3.y = c0.y + c1.y + c2.y + c3.y;
}

POINT CSpline::GetKnot(int index) {
    if (closed) {
        if (index == 0)
            return cps[nCps - 1];
        else if (index == nCps + 1)
            return cps[0];
        else if (index == nCps + 2)
            return cps[1];
        else return cps[index - 1];
    } else {
        int dups = GetDups();
        if (index < dups)
            return cps[0];
        else if (index >= nCps + dups - 2)
            return cps[nCps - 1];
        else return cps[index - dups + 1];
    }
}

// --- tail support: spline queries over sampled beziers ----------------------
// The original routed these through splinutl's adaptive flattening; uniform
// sampling of each cubic is equivalent for tail placement (results agree to
// about a twip on balloon-sized curves).

static POINT BezAt(const POINT *b, double t) {
    double u = 1 - t;
    double x = u*u*u*b[0].x + 3*u*u*t*b[1].x + 3*u*t*t*b[2].x + t*t*t*b[3].x;
    double y = u*u*u*b[0].y + 3*u*u*t*b[1].y + 3*u*t*t*b[2].y + t*t*t*b[3].y;
    POINT p; p.x = (int)lround(x); p.y = (int)lround(y);
    return p;
}

#define TAILSAMPLES 24

POINT CSpline::ClosestPoint(POINT &toPt, int *knotIndex) {
    int bezCount = BezierCount();
    long minDist = 0x7fffffff;
    POINT minPos = cps[0];
    *knotIndex = 2;
    for (int i = 0; i + 3 < bezCount; i += 3) {
        for (int s = 0; s <= TAILSAMPLES; s++) {
            POINT p = BezAt(bezpts + i, (double)s / TAILSAMPLES);
            long d = labs(p.x - toPt.x) + labs(p.y - toPt.y);   // manhattan, like cb_nearest
            if (d < minDist) {
                minDist = d;
                minPos = p;
                *knotIndex = i / 3 + 2;
            }
        }
    }
    return minPos;
}

POINT CSpline::WalkHorizontalDistance(POINT &fromPt, int fromKnotIndex, int goalX, int &foundKnotIndex) {
    int bezCount = BezierCount();
    int index = (fromKnotIndex - 2) * 3;
    POINT lastFurthest; lastFurthest.x = -100000; lastFurthest.y = 0;
    foundKnotIndex = fromKnotIndex;
    for (int seg = 0; seg * 3 + 3 < bezCount + 3; seg++) {
        if (index + 3 > bezCount - 1) index = 0;
        POINT furthest; furthest.x = -1000000; furthest.y = 0;
        for (int s = 0; s <= TAILSAMPLES; s++) {
            POINT p = BezAt(bezpts + index, (double)s / TAILSAMPLES);
            if (p.x > furthest.x) furthest = p;
            if (p.x >= goalX) {                     // cb_beyond_deltaX: got the point
                foundKnotIndex = index / 3 + 2;
                return p;
            }
        }
        if (furthest.x > lastFurthest.x) {          // remember rightmost fallback
            foundKnotIndex = index / 3 + 2;
            lastFurthest = furthest;
        }
        index += 3;
    }
    return lastFurthest;
}
