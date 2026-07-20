// engine.cpp — glue that replaces CChatDoc / CChatApp / ChatPreSendText.
#include "shim.h"
#include "engine.h"

static ComicEngine g_engine;
ComicEngine *GetEngine() { return &g_engine; }

void ComicEngine::Start(int balloonPointSize) {
    InitializeAvatars();
    InitializeEmotionRules();
    CUnitPanelPage::SetFonts(balloonPointSize, RGB(0, 0, 0));
    // panel size: original default before first resize
    CUnitPanelPage::m_unitWidth = 4860 / 2;
    CUnitPanelPage::m_unitHeight = 4860 / 2;
    m_page = new CUnitPanelPage;
    // pages always start with one (empty) establishing panel slot: the original
    // doc seeds the page with a panel via StartHistoryEntry; a fresh CUnitPanel
    // serves the same role here.
    m_page->m_panels.AddTail(new CUnitPanel);
}

UINT ComicEngine::AddAvatar(const char *avbPath) {
    CAvatarX *av = LoadAvatarFile(avbPath);
    if (!av) return 0;
    IndexAvatar(av);
    return av->m_avatarID;
}

// textpose.cpp ChatPreSendText + chatdoc SayEntry::Execute, minus doc/UI
BOOL ComicEngine::Say(UINT avatarID, const char *text, USHORT mode, const char *link) {
    CAvatarX *av = GetAvatar((USHORT)avatarID);
    if (!av) return FALSE;

    if (av->m_freeze == AF_UNFROZEN) {
        CEmotionOpts emo;
        GetEmotionsFromString(text, emo);
        CBody *newBody = av->GetBodyFromEmotion(emo);
        av->UpdateBody(newBody);
    }
    av->m_nSends++;

    return m_page->AddLine(avatarID, text, mode, NULL, link);
}
