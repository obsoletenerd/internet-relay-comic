// pe.h — ported from v2.5-beta-1-modern/pe.h (Draw removed; layout only)
#pragma once
#include "shim.h"
#include "bbox.h"

#define PE_UNKNOWN 0
#define PE_BALLOON 1
#define PE_BOX     2

class CPanelElement {
public:
    SRECT m_bbox;

    CPanelElement() { m_bbox.Left = m_bbox.Right = -1; }
    CPanelElement(const CPanelElement &p) { m_bbox = p.m_bbox; }
    virtual ~CPanelElement() {}
    virtual BOOL SetBBox(int left, int bottom, int right, int top);
    virtual void GetBBox(RECT *);
    virtual int GetType() { return PE_UNKNOWN; }
};
