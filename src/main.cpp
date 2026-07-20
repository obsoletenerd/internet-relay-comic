// main.cpp — phase-1 CLI driver + self-check for the ported composition engine.
// Loads real .avb characters, runs a scripted conversation through AddLine,
// prints the composed panels, and asserts structural invariants.
#include "shim.h"
#include "engine.h"
#include <vector>

static const char *EmotionName(float em) {
    struct { float v; const char *n; } names[] = {
        {EM_NEUTRAL, "neutral"}, {EM_HAPPY, "happy"}, {EM_COY, "coy"}, {EM_BORED, "bored"},
        {EM_SCARED, "scared"}, {EM_SAD, "sad"}, {EM_ANGRY, "angry"}, {EM_SHOUT, "shout"},
        {EM_LAUGH, "laugh"}, {EM_WAVE, "wave"}, {EM_POINTOTHER, "pointother"},
        {EM_POINTSELF, "pointself"}, {EM_DOUBLEPOINT, "doublepoint"}, {EM_SHRUG, "shrug"},
    };
    for (auto &e : names) if (e.v == em) return e.n;
    return "?";
}

static void DescribeBody(CBody *b) {
    CAvatarX *av = GetAvatar(b->m_avatarID);
    float em = 0, in = 0;
    if (b->GetClass() == BC_BODYDOUBLE) {
        CBodyDouble *d = (CBodyDouble *)b;
        em = d->m_faceRec->emotion;
        in = d->m_faceRec->intensity;
    } else {
        CBodySingle *s = (CBodySingle *)b;
        em = s->m_bodyRec->emotion;
        in = s->m_bodyRec->intensity;
    }
    printf("    body %-10s face=%s(%.1f) %s bbox=[%d,%d %d,%d] arrowX=%d\n",
           av->m_name, EmotionName(em), in, b->m_flip ? "faces-left " : "faces-right",
           b->m_bbox.Left, b->m_bbox.Bottom, b->m_bbox.Right, b->m_bbox.Top, b->m_arrowX);
}

int main(int argc, char **argv) {
    const char *artDir = argc > 1 ? argv[1] : "../comic-chat-main/v2.5-beta-1-modern/comicart";
    srand(12345);   // deterministic run

    ComicEngine *eng = GetEngine();
    eng->Start(12);

    char path[1024];
    struct { const char *file; UINT id; } cast[] = {
        {"anna.avb", 0}, {"buck.avb", 0}, {"susan.avb", 0},
    };
    for (auto &c : cast) {
        snprintf(path, sizeof(path), "%s/%s", artDir, c.file);
        c.id = eng->AddAvatar(path);
        if (!c.id) { fprintf(stderr, "FAIL: could not load %s\n", path); return 1; }
        CAvatarX *av = GetAvatar((USHORT)c.id);
        printf("loaded %-12s id=%u poses=%zu style=%d\n", av->m_name, c.id, av->m_arrPoses.size(), av->m_style);
        assert(av->m_body != NULL);   // SetNeutral gave it a body
    }

    // scripted conversation exercising emotion inference, panel breaks,
    // clone-and-extend, whisper/think/action balloons, and balloon overflow
    struct { int who; const char *text; USHORT mode; } script[] = {
        {0, "Hi everyone!", BM_SAY},                                     // wave
        {1, "Welcome back Anna. How was the trip?", BM_SAY},             // wave + pointother
        {0, "AMAZING!!!", BM_SAY},                                       // all caps -> shout
        {2, "I'm so jealous :(", BM_SAY},                                // pointself + sad
        {1, "hehe you should have come with us", BM_SAY},                // laugh
        {2, "hmm what shall I do", BM_THINK},                            // thought balloon
        {0, "looks around the room nervously", BM_ACTION},               // box
        {1, "psst... meet me later ;)", BM_WHISPER},                     // whisper + coy
        {2, "This is a much longer message that should wrap over several lines "
            "inside the balloon and maybe even overflow into a second panel if it "
            "gets long enough, which is exactly the behavior we want to exercise "
            "here with the split-height machinery doing its thing.", BM_SAY},
        {0, "Bye all! :)", BM_SAY},
    };

    for (auto &s : script) {
        BOOL ok = eng->Say(cast[s.who].id, s.text, s.mode);
        assert(ok);
    }

    // --- report + invariant checks ---
    int nPanel = 0, nBalloons = 0;
    POSITION pos = eng->m_page->m_panels.GetHeadPosition();
    while (pos) {
        CUnitPanel *p = (CUnitPanel *)eng->m_page->m_panels.GetNext(pos);
        printf("panel %d: %d bodies, %d balloons, backdrop=%d\n",
               nPanel++, p->m_bodies.GetCount(), p->m_elements.GetCount(), p->m_backDrop.m_backID);

        POSITION bp = p->m_bodies.GetHeadPosition();
        while (bp) {
            CBody *b = (CBody *)p->m_bodies.GetNext(bp);
            DescribeBody(b);
            // bodies fit horizontally; vertically they may crop below the
            // panel edge when the camera zooms in (waist-up shots)
            assert(b->m_bbox.Left >= 0 && b->m_bbox.Right <= CUnitPanelPage::m_unitWidth);
            assert(b->m_bbox.Top <= CUnitPanel::m_borderWidth);
            assert(b->m_bbox.Right > b->m_bbox.Left && b->m_bbox.Top > b->m_bbox.Bottom);
        }

        std::vector<CBalloon *> balloons;
        POSITION ep = p->m_elements.GetHeadPosition();
        while (ep) {
            CBalloon *b = (CBalloon *)p->m_elements.GetNext(ep);
            balloons.push_back(b);
            nBalloons++;
            RECT cb;
            b->GetCloudBBox(&cb);
            const char *kind = (b->GetType() & PE_BOX) ? "box" : "balloon";
            printf("    %-7s \"%.40s%s\" lines=%d cloud=[%d,%d %d,%d]\n",
                   kind, b->m_str, strlen(b->m_str) > 40 ? "..." : "",
                   b->m_fInfo ? b->m_fInfo->m_nLines : -1,
                   cb.left, cb.bottom, cb.right, cb.top);
            assert(b->m_speaker != NULL);
            assert(b->m_fInfo && b->m_fInfo->m_nLines >= 1);
            // balloon cloud lives in the upper half (above the speakers)
            assert(cb.top <= CUnitPanel::m_borderWidth + 100);
            assert(cb.bottom >= -CUnitPanelPage::m_unitHeight);
            // its speaker is one of the panel's bodies
            bool found = false;
            POSITION sp = p->m_bodies.GetHeadPosition();
            while (sp) if ((CBody *)p->m_bodies.GetNext(sp) == b->m_speaker) found = true;
            assert(found);
        }
        // panels hold at most 5 balloons (AddLine invariant)
        assert((int)balloons.size() <= 5);
        // speech balloons stack without real overlap; Dock() permits their
        // wavy borders to interpenetrate by up to 90 twips vertically
        for (size_t i = 0; i < balloons.size(); i++)
            for (size_t j = i + 1; j < balloons.size(); j++) {
                if ((balloons[i]->GetType() & PE_BOX) || (balloons[j]->GetType() & PE_BOX)) continue;
                RECT a, c;
                balloons[i]->GetCloudBBox(&a);
                balloons[j]->GetCloudBBox(&c);
                if (bbox_overlap(&a, &c)) {
                    int vOverlap = min(a.top, c.top) - max(a.bottom, c.bottom);
                    assert(vOverlap <= 90);
                }
            }
    }

    assert(nPanel >= 5);           // the script must have produced a real strip
    assert(nBalloons >= (int)(sizeof(script) / sizeof(script[0])) - 1);
    printf("\nSELF-CHECK PASSED: %d panels, %d balloons\n", nPanel, nBalloons);
    return 0;
}
