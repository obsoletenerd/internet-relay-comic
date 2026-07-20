// engine.h — public API of the portable ComicEngine.
// Replaces the CChatDoc/CChatApp coupling with one tiny context object.
#pragma once
#include "shim.h"
#include "avatar.h"
#include "balloon.h"
#include "panel.h"

class ComicEngine {
public:
    CUnitPanelPage *m_page = nullptr;
    unsigned short m_backdropID = 0;

    // Set up fonts, rules, avatar registry, and an empty page.
    void Start(int balloonPointSize = 12);
    // Load an avatar from a .avb file and register it; returns its ID (0 = fail).
    UINT AddAvatar(const char *avbPath);
    // Feed one utterance: infers emotion from text (like ChatPreSendText),
    // updates the speaker's body, and composes it into the comic.
    // link: optional URL the resulting balloon points at (see CBalloon::m_link)
    BOOL Say(UINT avatarID, const char *text, USHORT mode /*BM_*/, const char *link = NULL);
};

ComicEngine *GetEngine();

void InitializeEmotionRules();
void GetEmotionsFromString(const char *buff, CEmotionOpts &emOpts);
