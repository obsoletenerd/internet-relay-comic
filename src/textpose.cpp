// textpose.cpp — ported from v2.5-beta-1-modern/textpose.cpp.
// Rule strings hardcoded from chat.rc's ID_RULE_* string table (the original
// loaded them from resources). Parser and matchers are verbatim.
#include "shim.h"
#include "bbox.h"
#include "vector2d.h"
#include "pe.h"
#include "avatar.h"
#include <ctype.h>

// chat.rc string table (unescaped)
static const struct { float em; const char *rule; } g_rules[] = {
    { EM_SHOUT,      "AllCaps(\"\");9\nFindString(\"!!!\");9" },
    { EM_LAUGH,      "CheckWord*(\"ROTFL\");11\nCheckWord*(\"LOL\");11\nFindString*(\"HEHE\");11" },
    { EM_HAPPY,      "FindString(\":)\");10\nFindString(\":-)\");10" },
    { EM_SAD,        "FindString(\":(\");10\nFindString(\":-(\");10" },
    { EM_POINTOTHER, "CheckStart*(\"You\");4\nCheckWord*(\"are you\");8\nCheckWord*(\"will you\");8\nCheckWord*(\"did you\");8\nCheckWord*(\"aren't you\");8\nCheckWord*(\"don't you\");8" },
    { EM_POINTSELF,  "CheckStart*(\"I\");3\nCheckWord*(\"i'm\");7\nCheckWord*(\"i will\");7\nCheckWord*(\"i'll\");7\nCheckWord*(\"i am\");7" },
    { EM_WAVE,       "CheckStart*(\"Hi\");2\nCheckStart*(\"Bye\");3\nCheckStart*(\"Hello\");5\nCheckStart*(\"Welcome\");5\nCheckStart*(\"Howdy\");5" },
    { EM_COY,        "FindString(\";-)\");10\nFindString(\";)\");10" },
};

BOOL CheckForUppers(const char *buff) {
    int nUppers = 0;
    while (*buff != '\0') {
        if (islower((unsigned char)*buff)) return FALSE;
        if (isupper((unsigned char)*buff++)) nUppers++;
    }
    return nUppers > 1;
}

int CheckWord(const char *buff, const char *substr) {
    const char *loc = buff;
    while ((loc = strstr(loc, substr))) {
        if ((loc == buff) || isspace((unsigned char)*(loc - 1))) {
            int len = (int)strlen(substr);
            char after = loc[len];
            if (!after || isspace((unsigned char)after) || ispunct((unsigned char)after))
                return TRUE;
        }
        loc++;
    }
    return FALSE;
}

static const char *sentenceTerminator = ".!?";

const char *GetNextSentenceStart(const char *buff) {
    buff = strpbrk(buff, sentenceTerminator);
    if (!buff) return NULL;
    while (ispunct((unsigned char)*buff) || isspace((unsigned char)*buff)) buff++;
    return buff;
}

char *ToLower(const char *buff) {
    char *newStr = strdup(buff);
    char *sptr = newStr;
    while (*sptr) {
        if (isupper((unsigned char)*sptr)) *sptr = (char)tolower((unsigned char)*sptr);
        sptr++;
    }
    return newStr;
}

// --- rule registry ---
typedef struct {
    char *arg;
    int length;
    int strength;
    float emotion;
    BOOL caseSensitive;
} STRINGUNIT;

static CPtrList generalRules;
static CPtrList wordRules;
static CPtrList sentenceRules;
static int capsStrength = 0;
static float capsEmotion;

static STRINGUNIT *StringUnit(float emotion, const char *arg, int strength, BOOL caseSensitive) {
    STRINGUNIT *unit = (STRINGUNIT *)malloc(sizeof(STRINGUNIT));
    unit->emotion = emotion;
    unit->arg = caseSensitive ? strdup(arg) : ToLower(arg);
    unit->length = (int)strlen(arg);
    unit->strength = strength;
    unit->caseSensitive = caseSensitive;
    return unit;
}

static void RegisterRule(float emotion, const char *function, const char *arg, int strength) {
    if (!stricmp(function, "AllCaps")) {
        capsStrength = strength;
        capsEmotion = emotion;
    }
    else if (!stricmp(function, "FindString"))
        generalRules.AddTail(StringUnit(emotion, arg, strength, TRUE));
    else if (!stricmp(function, "FindString*"))
        generalRules.AddTail(StringUnit(emotion, arg, strength, FALSE));
    else if (!stricmp(function, "CheckWord"))
        wordRules.AddTail(StringUnit(emotion, arg, strength, TRUE));
    else if (!stricmp(function, "CheckWord*"))
        wordRules.AddTail(StringUnit(emotion, arg, strength, FALSE));
    else if (!stricmp(function, "CheckStart"))
        sentenceRules.AddTail(StringUnit(emotion, arg, strength, TRUE));
    else if (!stricmp(function, "CheckStart*"))
        sentenceRules.AddTail(StringUnit(emotion, arg, strength, FALSE));
}

static const char *ReadRuleString(const char *string, char *buff) {
    const char *firstQuote = strchr(string, '"');
    if (!firstQuote) { *buff = '\0'; return string; }
    const char *secondQuote = strchr(firstQuote + 1, '"');
    if (!secondQuote) { *buff = '\0'; return string; }
    int len = (int)(secondQuote - firstQuote - 1);
    strncpy(buff, firstQuote + 1, len);
    buff[len] = '\0';
    return (secondQuote + 1);
}

static BOOL LoadSingleRule(float emotion, const char *start, const char **end) {
    char function[20], arg[200], *fptr = function, strengthStr[100];
    const char *sptr = start;

    while (!isprint((unsigned char)*sptr) && *sptr) sptr++;

    if (!*sptr) return FALSE;
    while (*sptr != '(' && *sptr)
        *fptr++ = *sptr++;
    *fptr = '\0';
    if (!*sptr) return FALSE;

    sptr++;
    sptr = ReadRuleString(sptr, arg);
    while (*sptr != ';' && *sptr) sptr++;
    if (!*sptr) return FALSE;

    sptr++;
    char *strPtr = strengthStr;
    while (*sptr != '\n' && *sptr)
        if (isdigit((unsigned char)*sptr)) *strPtr++ = *sptr++;
    *strPtr = '\0';
    int strength = atoi(strengthStr);
    while (*sptr == '\n') sptr++;
    *end = sptr;

    RegisterRule(emotion, function, arg, strength);

    return (*sptr != '\0');
}

static void LoadCompositeRule(float emotion, const char *rule) {
    const char *rptr = rule;
    while (TRUE) {
        if (!LoadSingleRule(emotion, rptr, &rptr)) break;
    }
}

void InitializeEmotionRules() {
    for (size_t i = 0; i < sizeof(g_rules) / sizeof(g_rules[0]); i++)
        LoadCompositeRule(g_rules[i].em, g_rules[i].rule);
}

static int StartCompare2(const char *sent, const char *substring, int len) {
    return (strncmp(sent, substring, len) == 0 && !isalnum((unsigned char)sent[len]));
}

void GetEmotionsFromString(const char *buff, CEmotionOpts &emOpts) {
    char *lower = ToLower(buff);
    emOpts.m_nOpts = 0;

    if (capsStrength && CheckForUppers(buff)) {
        emOpts.Add(capsEmotion, 1.0, capsStrength);
    }

    POSITION pos = generalRules.GetHeadPosition();
    while (pos) {
        STRINGUNIT *unit = (STRINGUNIT *)generalRules.GetNext(pos);
        if (unit->caseSensitive) {
            if (strstr(buff, unit->arg)) emOpts.Add(unit->emotion, 1.0, unit->strength);
        } else if (strstr(lower, unit->arg)) emOpts.Add(unit->emotion, 1.0, unit->strength);
    }

    pos = wordRules.GetHeadPosition();
    while (pos) {
        STRINGUNIT *unit = (STRINGUNIT *)wordRules.GetNext(pos);
        if (unit->caseSensitive) {
            if (CheckWord(buff, unit->arg)) emOpts.Add(unit->emotion, 1.0, unit->strength);
        } else if (CheckWord(lower, unit->arg)) emOpts.Add(unit->emotion, 1.0, unit->strength);
    }

    const char *bptr = buff;
    while (isspace((unsigned char)*bptr)) bptr++;
    while (bptr && *bptr) {
        pos = sentenceRules.GetHeadPosition();
        while (pos) {
            STRINGUNIT *unit = (STRINGUNIT *)sentenceRules.GetNext(pos);
            if (unit->caseSensitive) {
                if (StartCompare2(buff + (bptr - buff), unit->arg, unit->length))
                    emOpts.Add(unit->emotion, 1.0, unit->strength);
            } else if (StartCompare2(lower + (bptr - buff), unit->arg, unit->length))
                emOpts.Add(unit->emotion, 1.0, unit->strength);
        }
        bptr = GetNextSentenceStart(bptr);
    }

    free(lower);
}
