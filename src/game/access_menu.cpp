// Turns what the menus do into speech.
//
// What the logging runs showed (run1..run3.log, see README.md):
// - "FeInitScreen?screen_id=MAINMENU" reaches the APT command callback when a screen opens.
// - Each label is an APT text field whose text is a string ID ("$1000", "12 $622") that the text callback turns into
//   what is shown ("PLAY NOW", "12 ROUNDS"). A screen draws all its item labels when it opens, the first one being the
//   focused item.
// - A cursor move plays "PlayFeSfx?id=updown", then redraws the row it left and the row it reached, in screen order.
//   A plain menu row is one label; a settings row is its value then its label ("EASY", "DIFFICULTY").
// - Changing a value plays "leftright" (or "bbbleftright" for sliders) and redraws the value.
// - Popups (such as "SAVE SETTINGS NOW?" with YES and NO) draw their text without a screen change or a cursor sound.
#include <cstdlib>

#include "core/input.h"
#include "game/access.h"

namespace fn2 {
bool LanRulesMode();  // lan_rules.cpp: the Settings screen is the LAN rules screen
bool KeyboardTypingOpen();  // typing.cpp: the on-screen keyboard is open
bool OwnMenuUp();     // menus.cpp: a real menu of its own is up (its rows $FN2M0..8): it says its rows itself
void OwnMenuMoved();  // menus.cpp: the cursor moved (the highlighted row is said at its next tick)
}

#define MAX_TEXT 512
#define MAX_LABELS 64
#define MAX_BATCH 64

enum { BATCH_NONE, BATCH_SCREEN, BATCH_MOVE, BATCH_CHANGE, BATCH_LOOSE };

static CRITICAL_SECTION g_lock;
static char g_title[MAX_TEXT];               // spoken name of the open screen
static char g_focus[MAX_TEXT];               // label of the row we last announced
static char g_labels[MAX_LABELS][MAX_TEXT];  // item labels the screen drew when it opened
static int g_labels_n;

// texts redrawn after one event, spoken together once they stop arriving
static int g_batch;
static char g_items[MAX_BATCH][MAX_TEXT];
static int g_items_n;
static ULONGLONG g_quiet_at;  // finish the batch at this time unless more text arrives
static ULONGLONG g_give_up;   // finish the batch at this time regardless
static int g_screen_spoken;
// Storage (Load Profile's list of saves): its rows are the profiles' names, drawn without a string ID like the
// song titles. Opened, it draws each name, then the highlighted one again; a move redraws the row left and the one
// reached
static int g_storage, g_storage_n, g_storage_said;
static char g_storage_names[16][64];
static char g_storage_intro[MAX_TEXT * 3];  // the screen's announcement, said again with the name (one utterance)
static char g_scr_info[MAX_TEXT * 2];  // header texts drawn before the screen's first row
// the career schedule's header: EARNINGS: and ACCOUNT labels, then their two amounts
static char g_sched_money[2][32];
static int g_sched_money_n, g_sched_acct;
// screens whose highlighted row only shows as its description (My Gym): description id -> row label id
static const struct {
    const char* screen;
    const char* desc;
    const char* label;
    int val;  // where the row's value is drawn: -1 just before its label, 1 just after, 0 no value
} kDescRows[] = {
    {"MYGYM", "$4818", "$4805", 0},  // weight lifting
    {"MYGYM", "$4819", "$4804", 0},  // heavy bag
    {"MYGYM", "$4820", "$4803", 0},  // combo dummy
    {"MYGYM", "$4821", "$4814", 0},  // sparring
    // the pre-fight focus training list redraws all its rows on every move: only the description tells the row
    {"FOCUSTRAINING", "$4809", "$4803", 0},  // combo dummy
    {"FOCUSTRAINING", "$4810", "$4804", 0},  // heavy bag
    {"FOCUSTRAINING", "$4811", "$4805", 0},  // weight lifting
    // create champ: a move redraws the description, then the row left and the row reached, in screen order
    {"CREATEBOXERINFO", "$1313", "$1303", 1},   // first name (the name is drawn after its label)
    {"CREATEBOXERINFO", "$1314", "$1304", 1},   // last name
    {"CREATEBOXERINFO", "$1315", "$1305", -1},  // nickname
    {"CREATEBOXERINFO", "$1316", "$1306", -1},  // hometown
    {"CREATEBOXERINFO", "$1317", "$1307", -1},  // weight class
    {"CREATEBOXERINFO", "$1318", "$1308", -1},  // stance
    {"CREATEBOXERPHYSIQUE", "$1410", "$1401", -1},  // style: balanced
    {"CREATEBOXERPHYSIQUE", "$1415", "$1401", -1},  // style: speed
    {"CREATEBOXERPHYSIQUE", "$1416", "$1401", -1},  // style: power
    {"CREATEBOXERPHYSIQUE", "$1411", "$1405", -1},  // skin tone
    {"CREATEBOXERPHYSIQUE", "$1412", "$1406", -1},  // height
    {"CREATEBOXERHAIR", "$1509", "$1502", -1},  // hair style
    {"CREATEBOXERHAIR", "$1510", "$1503", -1},  // hair color
    {"CREATEBOXERHAIR", "$1511", "$1525", -1},  // eye color
    {"CREATEBOXERHAIR", "$1512", "$1504", -1},  // eyebrow
    {"CREATEBOXERHAIR", "$1513", "$1505", -1},  // facial hair
    {"CREATEBOXERHAIR", "$1514", "$1506", -1},  // facial hair color
    // career schedule: turning pro shows its purse two columns after the label ("--", "$10,000")
    {"CMSCHEDULE", "$4652", "$4651", 2},
    {"CMSCHEDULE", "$4654", "$4622", 0},
    // career: training options before a fight
    {"TRAINOPTS", "$2150", "$2110", 0},
    {"TRAINOPTS", "$2155", "$2115", 0},
    {"TRAINOPTS", "$2160", "$2120", 0},
    // ratings: the level is a bar (its number is followed by RateStep); the points left are text
    {"CREATEBOXERRATINGS", "$1801", "$1813", 0},
    {"CREATEBOXERRATINGS", "$1802", "$1814", 0},
    {"CREATEBOXERRATINGS", "$1803", "$1815", 0},
    {"CREATEBOXERRATINGS", "$1804", "$1816", 0},
    {"CREATEBOXERRATINGS", "$1805", "$1817", 0},
    {"CREATEBOXERRATINGS", "$1806", "$1818", 0},
    {"CREATEBOXERRATINGS", "$1807", "$1819", 0},
    {"CREATEBOXERRATINGS", "$1808", "$1820", 0},
};
static char g_screen_id[32];
static int g_trax;  // EA Trax: rows are (value, name) pairs and the song names have no string ID
static int g_desc_screen;  // the open screen is one of kDescRows': its first row waits for the description
#define MAX_SCR_IDS 128
static char g_scr_id[MAX_SCR_IDS][16], g_scr_text[MAX_SCR_IDS][MAX_TEXT];
static int g_scr_ids_n;
static void KeepScrId(const char* id, const char* text) {
    int i = 0;
    while (i < g_scr_ids_n && lstrcmpA(g_scr_id[i], id)) i++;
    // on a description screen a redrawn text moves to the end, so the newest draw order (value next to its label) is kept
    if (g_desc_screen && i == MAX_SCR_IDS) i = 0;  // full: the oldest text makes room
    if (g_desc_screen && i < g_scr_ids_n) {
        for (int k = i; k + 1 < g_scr_ids_n; k++) {
            lstrcpynA(g_scr_id[k], g_scr_id[k + 1], sizeof g_scr_id[0]);
            lstrcpynA(g_scr_text[k], g_scr_text[k + 1], sizeof g_scr_text[0]);
        }
        i = --g_scr_ids_n;
    }
    if (i == MAX_SCR_IDS) return;
    if (i == g_scr_ids_n) g_scr_ids_n++;
    lstrcpynA(g_scr_id[i], id, sizeof g_scr_id[0]);
    lstrcpynA(g_scr_text[i], text, sizeof g_scr_text[0]);
}

static const char* ScrText(const char* id) {
    for (int i = g_scr_ids_n - 1; i >= 0; i--)
        if (!lstrcmpA(g_scr_id[i], id)) return g_scr_text[i];
    return 0;
}

static const struct {
    const char* id;
    const char* name;
} kScreens[] = {
    {"MAINMENU", "Main menu"},
    {"PLAYNOW", "Play now"},
    {"GAMEMODES", "Game modes"},
    {"MYCORNER", "My corner"},
    {"EAEXTRAS", "EA Extras"},
    {"EATRAX", "EA Trax"},
    {"OPTIONS", "Options"},
    {"SETTINGS", "Settings"},
    {"CONTROLLERCONFIG", "Controller configuration"},
    {"CREDITS", "Credits"},
    {"REWARDS", "Rewards"},
    {"REWARDS2D", "Rewards"},
    {"PROFILEMGR", "Profile manager"},
    {"STORAGE", "Storage"},
    {"SELECTBOXER", "Select boxer"},
    {"SELECTCORNER", "Select corner"},
    {"SELECTVENUE", "Select venue"},
    {"CREATEBOXER", "Create champ"},
    {"CREATEBOXERINFO", "Create champ, info"},
    {"CREATEBOXERMANUALENTRY", "Create champ, name entry"},
    {"CREATEBOXERPHYSIQUE", "Create champ, physique"},
    {"CREATEBOXERBUILD", "Create champ, build"},
    {"CREATEBOXERHEAD", "Create champ, head"},
    {"CREATEBOXERSKIN", "Create champ, skin"},
    {"CREATEBOXERHAIR", "Create champ, hair"},
    {"CREATEBOXERACCESSORY", "Create champ, accessories"},
    {"CREATEBOXERACCCAREER", "Create champ, career accessories"},
    {"CREATEBOXERRATINGS", "Create champ, ratings"},
    {"TROPHYCASE", "Trophy case"},
    {"ECTROPHYCASE", "Trophy case"},
    {"MYGYM", "My gym"},
    {"QUICKTRAINING", "Quick training"},
    {"FOCUSTRAINING", "Focus training"},
    {"TRAININGSUMMARY", "Training summary"},
    {"CMTRAININGSUMMARY", "Training summary"},
    {"TRAINOPTS", "Training options"},
    {"CMCAREERCENTRAL", "Career central"},
    {"CMFIGHTPREPSINVOICE", "Fight prep"},
    {"CMSCHEDULE", "Schedule"},
    {"CMMATCHUP", "Matchup"},
    {"RANKINGS", "Rankings"},
    {"CMSCOUTING", "Scouting"},
    {"CMFIGHTSTORE", "Fight store"},
    {"CMSELECTLEGEND", "Select legend"},
    {"CMENTRANCE", "Entrance"},
    {"CMSUMMARY", "Summary"},
    {"CAREERBOXERINFO", "Boxer info"},
    {"FSTRUNKS", "Trunks"},
    {"FSSHOES", "Shoes"},
    {"FSGEAR", "Gear"},
    {"FSSIGMOVES", "Signature moves"},
    {"FSTATTOOS", "Tattoos"},
};

// string IDs of the button hints along the bottom (help, back, select), never menu items
static int IsHintId(const char* id) {
    return !lstrcmpA(id, "$5") || !lstrcmpA(id, "$7") || !lstrcmpA(id, "$19") || !lstrcmpA(id, "$6") ||
           !lstrcmpA(id, "$22");  // CONTINUE
}

static void Copy(char* dst, const char* src) { lstrcpynA(dst, src, MAX_TEXT); }

static void Trim(char* s) {
    int n = lstrlenA(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
}

static int StartsWith(const char* s, const char* prefix) {
    while (*prefix)
        if (*s++ != *prefix++) return 0;
    return 1;
}

static int StrStrA_(const char* h, const char* n) {
    int ln = lstrlenA(n);
    for (const char* p = h; *p; p++) {
        int i = 0;
        while (i < ln && p[i] == n[i]) i++;
        if (i == ln) return 1;
    }
    return 0;
}

static int StrCmpNA_(const char* a, const char* b, int n) {
    for (int i = 0; i < n; i++)
        if (a[i] != b[i]) return 1;
    return 0;
}

static int HasDollar(const char* s) {
    for (; *s; s++)
        if (*s == '$') return 1;
    return 0;
}

// "$4903": one string from the table, not a text built from several
static int PlainId(const char* id) {
    if (id[0] != '$' || !id[1]) return 0;
    for (const char* p = id + 1; *p; p++)
        if (*p < '0' || *p > '9') return 0;
    return 1;
}

static int IsLabel(const char* text) {
    for (int i = 0; i < g_labels_n; i++)
        if (!lstrcmpA(g_labels[i], text)) return 1;
    return 0;
}

static void AddLabel(const char* text) {
    if (!IsLabel(text) && g_labels_n < MAX_LABELS) Copy(g_labels[g_labels_n++], text);
}

static void Append(char* say, int cap, const char* sep, const char* text) {
    int n = lstrlenA(say);
    if (n && (say[n - 1] == '?' || say[n - 1] == '!' || say[n - 1] == '.') && sep[0] == '.') sep = " ";
    if (n) lstrcpynA(say + n, sep, cap - n);
    lstrcpynA(say + lstrlenA(say), text, cap - lstrlenA(say));
}

static int g_popup, g_vdir;
// the two labels the previous move redrew: the row that was in both moves is the one the cursor left
static char g_move[2][MAX_TEXT];
static int g_move_n;

static int InMove(const char* t) {
    for (int i = 0; i < g_move_n; i++)
        if (!lstrcmpA(g_move[i], t)) return 1;
    return 0;
}

// the row a cursor move reached: the redrawn label that isn't the last announced one, with the value drawn before it
// a description line rather than a row: ends like a sentence and is longer than any row label
static int IsSentence(const char* t) {
    int n = lstrlenA(t);
    return n > 16 && (t[n - 1] == '.' || t[n - 1] == '!' || t[n - 1] == '?');
}

// on a screen in kDescRows: the kDescRows entry of the row a description belongs to, or -1
static int DescRow(const char* text) {
    for (int i = g_scr_ids_n - 1; i >= 0; i--) {
        if (lstrcmpA(g_scr_text[i], text)) continue;
        for (int k = 0; k < (int)(sizeof kDescRows / sizeof kDescRows[0]); k++)
            if (!lstrcmpA(kDescRows[k].screen, g_screen_id) && !lstrcmpA(kDescRows[k].desc, g_scr_id[i]) &&
                ScrText(kDescRows[k].label))
                return k;
    }
    return -1;
}

static int IsRowLabel(const char* text) {
    for (int k = 0; k < (int)(sizeof kDescRows / sizeof kDescRows[0]); k++)
        if (!lstrcmpA(kDescRows[k].screen, g_screen_id)) {
            const char* l = ScrText(kDescRows[k].label);
            if (l && !lstrcmpA(l, text)) return 1;
        }
    return 0;
}

// "LABEL, VALUE. DESCRIPTION", leaving out a description that starts with the label ("POWER:HOW HARD ...")
static void SayDescRow(char* say, int cap, const char* label, const char* value, const char* desc) {
    // a description whose start was lost before its label was drawn ("S TRAINING WILL ..." under FOCUS TRAINING)
    char fixed[MAX_TEXT];
    const int ln = lstrlenA(label);
    for (int lost = 1; desc && lost <= 8 && lost + 3 <= ln; lost++)
        if (StartsWith(desc, label + lost) && (!desc[ln - lost] || desc[ln - lost] == ' ')) {
            lstrcpynA(fixed, label, lost + 1);
            lstrcpynA(fixed + lost, desc, sizeof fixed - lost);
            desc = fixed;
            break;
        }
    if (desc && StartsWith(desc, label)) {
        Append(say, cap, "", desc);
        return;
    }
    Append(say, cap, "", label);
    if (value && value[0]) Append(say, cap, ", ", value);
    if (desc) Append(say, cap, ". ", desc);
}

// "TIT 4 TAT?FABOLOUS FEAT. PHARRELL    (REAL TALK)": title, artist (album)
static void SongName(const char* t, char* out, int cap) {
    int n = 0;
    for (int i = 0; t[i] && n < cap - 3; i++) {
        if (t[i] == '?' && i > 0 && t[i + 1] && t[i + 1] != ' ') {
            out[n++] = ',', out[n++] = ' ';
            continue;
        }
        if (t[i] == ' ' && n && out[n - 1] == ' ') continue;
        out[n++] = t[i];
    }
    out[n] = 0;
}

static void FinishMove(char* say, int cap) {
    if (g_trax && g_items_n >= 4) {
        // two rows redrawn, each as value then name: the one reached is the one whose name isn't the last said
        int pick = -1;
        for (int r = 0; r + 1 < g_items_n && r < 4; r += 2)
            if (lstrcmpA(g_items[r + 1], g_focus)) pick = r;
        if (pick < 0) pick = 2;
        char name[MAX_TEXT];
        SongName(g_items[pick + 1], name, sizeof name);
        Copy(g_focus, g_items[pick + 1]);
        Append(say, cap, "", name);
        Append(say, cap, ", ", g_items[pick]);
        return;
    }
    if (g_desc_screen)
        for (int i = 0; i < g_items_n; i++) {
            if (!lstrcmpA(g_screen_id, "CMSCHEDULE") && StartsWith(g_items[i], "OPPONENT:")) {
                // a fight offer: its description says it all
                Copy(g_focus, g_items[i]);
                Append(say, cap, "", g_items[i]);
                return;
            }
            int k = DescRow(g_items[i]);
            if (k < 0) continue;
            const char* label = ScrText(kDescRows[k].label);
            const char* value = 0;
            for (int j = 0; j < g_items_n && kDescRows[k].val; j++)
                if (!lstrcmpA(g_items[j], label)) {
                    int v = j + kDescRows[k].val;
                    if (v >= 0 && v < g_items_n && !IsSentence(g_items[v]) && !IsRowLabel(g_items[v])) value = g_items[v];
                }
            Copy(g_focus, label);
            SayDescRow(say, cap, label, value, g_items[i]);
            return;
        }
    // a description that starts with a redrawn row's name names the row reached (Training options: "QUICK TRAINING
    // WILL ALLOW YOU ...", redrawn with both rows in screen order); it says it all
    for (int d = 0; d < g_items_n; d++) {
        if (!IsSentence(g_items[d])) continue;
        for (int i = 0; i < g_items_n; i++) {
            int n = lstrlenA(g_items[i]);
            if (n && StartsWith(g_items[d], g_items[i]) && g_items[d][n] == ' ') {
                Copy(g_focus, g_items[i]);
                Append(say, cap, "", g_items[d]);
                return;
            }
        }
    }
    // popup buttons redraw top to bottom: up reaches the top one, down the bottom one
    if (g_popup && g_items_n == 2 && IsLabel(g_items[0]) && IsLabel(g_items[1]) && g_vdir) {
        const char* t = g_items[g_vdir < 0 ? 0 : 1];
        Copy(g_focus, t);
        Append(say, cap, "", t);
        return;
    }
    // settings rows redraw as value then label, so a move redraws the row left and the row reached: 4 texts
    if (g_items_n == 4 && IsLabel(g_items[1]) && IsLabel(g_items[3]) && lstrcmpA(g_items[1], g_items[3])) {
        const char* l[2] = {g_items[1], g_items[3]};
        int pick = -1;
        for (int k = 0; k < 2 && pick < 0; k++)
            if (InMove(l[1 - k]) && !InMove(l[k])) pick = k;
        for (int k = 0; k < 2 && pick < 0; k++)
            if (!lstrcmpA(l[1 - k], g_focus) && lstrcmpA(l[k], g_focus)) pick = k;
        Copy(g_move[0], l[0]);
        Copy(g_move[1], l[1]);
        g_move_n = 2;
        if (pick >= 0) {
            Copy(g_focus, l[pick]);
            Append(say, cap, "", l[pick]);
            Append(say, cap, ", ", g_items[pick * 2]);
            return;
        }
    } else {
        g_move_n = 0;
    }
    int pick = -1, any_label = 0, sentence = -1;
    for (int i = 0; i < g_items_n; i++) {
        if (IsSentence(g_items[i])) {
            if (sentence < 0) sentence = i;
        } else if (IsLabel(g_items[i])) {
            any_label = 1;
        }
    }
    // a row's description (a sentence, like My Gym's "PRACTICE YOUR INDIVIDUAL ARM LIFTS.") is never the row
    for (int i = 0; i < g_items_n && pick < 0; i++)
        if ((!any_label || IsLabel(g_items[i])) && !(any_label && IsSentence(g_items[i])) && lstrcmpA(g_items[i], g_focus))
            pick = i;
    if (pick < 0 && g_items_n) pick = g_items_n - 1;
    if (pick < 0) return;
    Copy(g_focus, g_items[pick]);
    Append(say, cap, "", g_items[pick]);
    if (any_label && sentence >= 0 && sentence != pick) Append(say, cap, ", ", g_items[sentence]);
    else if (any_label && pick > 0 && !IsLabel(g_items[pick - 1])) Append(say, cap, ", ", g_items[pick - 1]);
}

// a value changed: the redrawn texts that aren't labels
static int SeenBefore(int i) {
    for (int k = 0; k < i; k++)
        if (!lstrcmpA(g_items[k], g_items[i])) return 1;
    return 0;
}

static void FinishChange(char* say, int cap) {
    // on Create Champ's screens the first text drawn is the new value, said even when it was on the screen before
    // (the stance back to ORTHODOX, drawn when the screen opened, came out as its description alone), and so is its
    // description, a sentence (STYLE back to BALANCED came out without it: drawn when the screen opened, it was taken
    // for a label)
    for (int i = 0; i < g_items_n; i++)
        if ((i == 0 && g_desc_screen) || (!SeenBefore(i) && (!IsLabel(g_items[i]) || (g_desc_screen && lstrlenA(g_items[i]) > 24))))
            Append(say, cap, ", ", g_items[i]);
    // a lone redraw is the new value even when the same text is drawn elsewhere on the screen (EA Trax's ON)
    if (!say[0] && g_items_n == 1) Append(say, cap, "", g_items[0]);
}

// text that came with no screen change or cursor sound: a popup, or the focused row being highlighted
static int g_popup_open;  // "helpin" played: the next texts are a popup (a question and its buttons) over the screen

static void FinishLooseRows(char* say, int cap);
static void FinishLoose(char* say, int cap) {
    if (g_popup_open) {
        // the question first, then the buttons; the button drawn again at the end is the highlighted one
        // the buttons are drawn first, then the question; a button drawn again after it is the highlighted one
        g_popup_open = 0;
        int q = -1;
        for (int i = 0; i < g_items_n && q < 0; i++) {
            int n = lstrlenA(g_items[i]);
            if (g_items[i][n - 1] == '?' || n > 16) q = i;
        }
        if (q < 0) {
            FinishLooseRows(say, cap);
            return;
        }
        for (int i = q; i < g_items_n; i++) {
            int n = lstrlenA(g_items[i]);
            if (g_items[i][n - 1] == '?' || n > 16) Append(say, cap, ". ", g_items[i]);
        }
        const char* sel = 0;
        for (int i = 0; i < q; i++) {
            int dup = 0;
            for (int k = 0; k < i; k++)
                if (!lstrcmpA(g_items[k], g_items[i])) dup = 1;
            if (dup) continue;
            Append(say, cap, ". ", g_items[i]);
            AddLabel(g_items[i]);
            for (int k = q + 1; k < g_items_n; k++)
                if (!lstrcmpA(g_items[k], g_items[i])) sel = g_items[i];
        }
        if (sel) {
            Copy(g_focus, sel);
            Append(say, cap, ". ", sel);
            Append(say, cap, " ", "selected");
        }
        g_popup = 1;
        return;
    }
    FinishLooseRows(say, cap);
}

static void FinishLooseRows(char* say, int cap) {
    int label = -1;
    for (int i = 0; i < g_items_n; i++)
        if (IsLabel(g_items[i])) label = i;
    if (label >= 0) {
        // a highlighted row: say it only when it's news
        if (!lstrcmpA(g_items[label], g_focus)) return;
        Copy(g_focus, g_items[label]);
        Append(say, cap, "", g_items[label]);
        if (label > 0 && !IsLabel(g_items[label - 1])) Append(say, cap, ", ", g_items[label - 1]);
        return;
    }
    // many unknown texts at once are a screen being built before it opens (its FeInitScreen comes later): skip
    int distinct = 0;
    for (int i = 0; i < g_items_n; i++) {
        int dup = 0;
        for (int k = 0; k < i; k++)
            if (!lstrcmpA(g_items[k], g_items[i])) dup = 1;
        distinct += !dup;
    }
    if (distinct > 4) return;
    // a popup: questions and long text first, then the short ones (buttons), which become rows to move between
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < g_items_n; i++) {
            int dup = 0;
            for (int k = 0; k < i; k++)
                if (!lstrcmpA(g_items[k], g_items[i])) dup = 1;
            int n = lstrlenA(g_items[i]);
            int lead = g_items[i][n - 1] == '?' || n > 16;
            if (!dup && lead == (pass == 0)) Append(say, cap, ". ", g_items[i]);
            if (!dup && !lead) AddLabel(g_items[i]);
        }
    g_popup = 1;
}

// g_popup: the last loose text was a popup, its buttons listed top to bottom; g_vdir: the last up/down arrow the
// movie drew (-1 up 38, 1 down 40), which it redraws only when it changes
static char g_last_loose[MAX_TEXT * 3];
// the last two texts of a screen's first draw: a label drawn a second time at the end is the highlighted row
static char g_scr_last[MAX_TEXT], g_scr_prev[MAX_TEXT];
static int g_scr_last_rep, g_scr_last_new, g_scr_prev_new;  // a screen that keeps redrawing the same text is only read once

// ---- picker screens (boxer, venue, corner): the whole screen redraws on every change, and names have no string ID,
// so what is new compared with the previous redraw is what changed ----
enum { PICK_NONE, PICK_LIST, PICK_CORNER };
static int g_picker;
static char g_prev[MAX_BATCH][MAX_TEXT];
static int g_prev_n;
static int g_corner_pos;  // -1 blue (left), 0 not playing (middle), 1 red (right)
static int g_corner_dir;  // last arrow the movie drew: -1 left (37), 1 right (39); it only redraws when it changes
static int g_corner_cfg;  // the controller config text was drawn since the last move: the pad sits in a corner
static char g_corner_config[MAX_TEXT];
// the game names the boxer or venue it switched to by number ("UpdateBoxer?inboxer=37&side=0"); what was said for
// each number is kept, because going back to one only redraws names already seen
#define MAX_KEYS 128
static int g_pick_key = -1;
static int g_keys[MAX_KEYS];
static char g_key_text[MAX_KEYS][MAX_TEXT];
static int g_keys_n;
// the boxer screen's first draw names each side's boxer after "GetBoxerArray?int=<side>" (weight class, then name),
// and numbers them after ("UpdateBoxer?inboxer=14&side=0"): kept, so going back to the first boxer names him
static int g_arr_side = -1;
static char g_arr_text[2][MAX_TEXT * 2];

static const char* KeyText(int key) {
    for (int i = 0; i < g_keys_n; i++)
        if (g_keys[i] == key) return g_key_text[i];
    return 0;
}

static void KeepKeyText(int key, const char* text) {
    int i = 0;
    while (i < g_keys_n && g_keys[i] != key) i++;
    if (i == MAX_KEYS) return;
    if (i == g_keys_n) g_keys[g_keys_n++] = key;
    Copy(g_key_text[i], text);
}

static int ParseInt(const char* s) {
    int v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return v;
}

static int InPrev(const char* t) {
    for (int i = 0; i < g_prev_n; i++)
        if (!lstrcmpA(g_prev[i], t)) return 1;
    return 0;
}

// a full redraw (3 or more different texts) replaces what we compare against; a partial one (the boxer screen's
// up/down redraws only the weight class and name) is added to it
static void KeepAsPrev(void) {
    int distinct = 0;
    for (int i = 0; i < g_items_n; i++) distinct += !SeenBefore(i);
    if (distinct >= 3) g_prev_n = 0;
    for (int i = 0; i < g_items_n && g_prev_n < MAX_BATCH; i++)
        if (!InPrev(g_items[i])) Copy(g_prev[g_prev_n++], g_items[i]);
}

static void FinishPicker(char* say, int cap) {
    if (g_picker == PICK_CORNER) {
        static const char* kSide[3] = {"Blue corner", "Not playing", "Red corner"};
        // a move into a corner is always toward it, and the middle shows no config text
        g_corner_pos = g_corner_cfg ? g_corner_dir : 0;
        Append(say, cap, "", kSide[g_corner_pos + 1]);
        if (g_corner_pos && g_corner_config[0]) Append(say, cap, ", ", g_corner_config);
        return;
    }
    for (int i = 0; i < g_items_n; i++)
        if (!InPrev(g_items[i]) && !SeenBefore(i)) Append(say, cap, ". ", g_items[i]);
    // nothing new after up/down: another row with the same content, so read what was redrawn
    // or a boxer named like the one on the other side (only its name is redrawn, and that name is not new)
    if (!say[0] && (g_batch == BATCH_MOVE || (g_batch == BATCH_CHANGE && g_pick_key >= 0 && !KeyText(g_pick_key)))) {
        // a full redraw (the boxer screen's left/right) ends with the changed side drawn again, its weight class and
        // name: only those, never the whole screen
        const int from = g_items_n > 4 ? g_items_n - 2 : 0;
        for (int i = from; i < g_items_n; i++)
            if (!SeenBefore(i)) Append(say, cap, ". ", g_items[i]);
    }
    if (g_pick_key >= 0 && g_batch == BATCH_CHANGE) {
        // a boxer or venue said before is said the same way again (a redraw can leave its weight class out)
        const char* known = KeyText(g_pick_key);
        if (known)
            lstrcpynA(say, known, cap);
        else if (say[0])
            KeepKeyText(g_pick_key, say);
    }
    g_pick_key = -1;
    KeepAsPrev();
}

static char g_own_focus[MAX_TEXT];  // MenuOwnFocus
// ---- Rebuild Legend's legend select (CMSELECTLEGEND, cmlegendselect.apt): four rows, WEIGHTCLASS, BOXER NAME, STANCE
// and STYLE (its panel's order, no wrap), each a value beside its label. The boxer's name has no string ID and the
// redraws of a move don't follow the usual value-then-label pairs, so this screen keeps each row's value by the kind of
// text it is (a weight class, a stance, a style, the name) and counts the rows itself from the cursor's direction ----
static int g_legend, g_leg_row, g_leg_spoken, g_leg_after_weight;
static char g_leg_val[4][MAX_TEXT];
static char g_leg_label[4][MAX_TEXT];
static const char* const kLegLabelId[4] = {"$1307", "$5002", "$1308", "$1401"};
static const char* const kLegLabelSay[4] = {"WEIGHTCLASS", "BOXER NAME", "STANCE", "STYLE"};

static void LegendReset(void) {
    g_leg_row = g_leg_spoken = g_leg_after_weight = 0;
    for (int k = 0; k < 4; k++) g_leg_val[k][0] = g_leg_label[k][0] = 0;
    g_vdir = 0;
}

static int StrId(const char* id) {  // "$1309" -> 1309, else -1
    if (!id || id[0] != '$' || !id[1]) return -1;
    int n = 0;
    for (const char* p = id + 1; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
        n = n * 10 + (*p - '0');
    }
    return n;
}

static void LegendRow(char* say, int cap, int k) {
    Append(say, cap, "", g_leg_label[k][0] ? g_leg_label[k] : kLegLabelSay[k]);
    if (g_leg_val[k][0]) Append(say, cap, ", ", g_leg_val[k]);
}

// under g_lock: a text drawn on the screen (digits already set g_vdir)
static void LegendText(const char* id, const char* text, ULONGLONG now) {
    for (int k = 0; k < 4; k++)
        if (id && !lstrcmpA(id, kLegLabelId[k])) {
            Copy(g_leg_label[k], text);
            g_leg_after_weight = 0;
            return;
        }
    const int n = StrId(id);
    int which = -1;
    if (n >= 9 && n <= 16) which = 0, g_leg_after_weight = 1;  // HEAVYWEIGHT .. FEATHERWEIGHT
    else if (n >= 1309 && n <= 1311) which = 2;
    else if (n >= 1402 && n <= 1404) which = 3;
    else if (!HasDollar(id) && (g_batch == BATCH_MOVE || g_batch == BATCH_CHANGE || g_leg_after_weight)) which = 1;
    else if (HasDollar(id)) g_leg_after_weight = 0;
    if (which >= 0) Copy(g_leg_val[which], text);
    if (which == 1) g_leg_after_weight = 0;
    // a change says what it changed: the boxer, his nickname and hometown, stance and style
    if (g_batch == BATCH_CHANGE && g_items_n < MAX_BATCH && (which >= 0 || HasDollar(id))) {
        int seen = 0;
        for (int i = 0; i < g_items_n; i++) seen |= !lstrcmpA(g_items[i], text);
        if (!seen) Copy(g_items[g_items_n++], text);
    }
    if (g_batch != BATCH_NONE) g_quiet_at = now + 300;
}

static void LegendFinish(char* say, int cap) {
    switch (g_batch) {
        case BATCH_SCREEN:
            if (!g_leg_spoken) {
                Copy(say, g_title);
                Append(say, cap, ". ", "");
                LegendRow(say, cap, 0);
                g_leg_spoken = 1;
            }
            break;
        case BATCH_MOVE:
            g_leg_row += g_vdir < 0 ? -1 : 1;
            if (g_leg_row < 0) g_leg_row = 0;
            if (g_leg_row > 3) g_leg_row = 3;
            LegendRow(say, cap, g_leg_row);
            break;
        case BATCH_CHANGE:
            if (g_leg_val[g_leg_row][0]) Append(say, cap, "", g_leg_val[g_leg_row]);
            for (int i = 0; i < g_items_n; i++)
                if (lstrcmpA(g_items[i], g_leg_val[g_leg_row])) Append(say, cap, ", ", g_items[i]);
            break;
        case BATCH_LOOSE:
            if (g_popup_open) FinishLoose(say, cap);
            break;
    }
}

// ---- Create Champ's head and build screens (createboxerhead.apt, createboxerbuild.apt): their values are the 3D
// boxer's shape, set with the thumbsticks and never drawn as text. The head screen has eight zones (up and down,
// "FEA_CreateBoxer_SetEdit?type=N"); each zone's two help texts name what the left and right sticks change, $1601..$1613
// (setActive: zone 0 $1601/$1602, 1 $1601/$1603, 2 $1604/$1605, 3 and 4 $1608/$1609, 5 $1610/$1611, 6 $1606/$1607,
// 7 $1612/$1613). The game's slider steps (access_create.cpp) say the new values ----
static int g_head_zone;
static char g_head_help[13][MAX_TEXT];
static const int kHeadHelpL[8] = {1601, 1601, 1604, 1608, 1608, 1610, 1606, 1612};
static const int kHeadHelpR[8] = {1602, 1603, 1605, 1609, 1609, 1611, 1607, 1613};
static int g_slide_val[6], g_slide_changed;
static ULONGLONG g_slide_quiet, g_slide_said;

static int OnHeadScreen(void) { return !lstrcmpA(g_screen_id, "CREATEBOXERHEAD"); }
static int OnBuildScreen(void) { return !lstrcmpA(g_screen_id, "CREATEBOXERBUILD"); }

static const char* HeadHelp(int id) {
    return id >= 1601 && id <= 1613 && g_head_help[id - 1601][0] ? g_head_help[id - 1601] : 0;
}

static void HeadZoneSay(char* say, int cap) {
    char t[MAX_TEXT];
    const int z = g_head_zone >= 0 && g_head_zone < 8 ? g_head_zone : 0;
    wsprintfA(t, "Zone %d of 8", z + 1);
    Append(say, cap, ". ", t);
    if (const char* l = HeadHelp(kHeadHelpL[z])) Append(say, cap, ". ", "Left stick"), Append(say, cap, ", ", l);
    if (const char* r = HeadHelp(kHeadHelpR[z])) Append(say, cap, ". ", "Right stick"), Append(say, cap, ", ", r);
}

void MenuSlider(int which, int value) {
    if (which < 0 || which > 5) return;
    EnterCriticalSection(&g_lock);
    const ULONGLONG now = GetTickCount64();
    if (!g_slide_changed) g_slide_said = now;  // a new run of moves: its first value after the quiet or the next 700 ms
    g_slide_val[which] = value;
    g_slide_changed |= 1 << which;
    g_slide_quiet = now + 250;
    LeaveCriticalSection(&g_lock);
}

// under g_lock, from MenuTick: the sliders that moved, once they rest (or every 700 ms while a stick is held)
static void SliderSay(char* say, int cap, ULONGLONG now) {
    if (!g_slide_changed || (now < g_slide_quiet && now < g_slide_said + 700)) return;
    static const char* const kAxis[4] = {"left right", "up down", "left right", "up down"};
    char t[MAX_TEXT];
    for (int w = 0; w < 6; w++) {
        if (!(g_slide_changed & (1 << w))) continue;
        if (w >= 4) {
            wsprintfA(t, "%s %d", w == 4 ? "Muscle" : "Fat", g_slide_val[w]);
        } else {
            const int z = g_head_zone >= 0 && g_head_zone < 8 ? g_head_zone : 0;
            const char* name = HeadHelp(w < 2 ? kHeadHelpL[z] : kHeadHelpR[z]);
            wsprintfA(t, "%s, %s %d", name ? name : (w < 2 ? "Left stick" : "Right stick"), kAxis[w], g_slide_val[w]);
        }
        Append(say, cap, ". ", t);
    }
    g_slide_changed = 0;
    g_slide_said = now;
}

// ---- Create Champ's accessories (CREATEBOXERACCESSORY, and the career's CREATEBOXERACCCAREER): rows MOUTHGUARD $1701
// .. HEAD GEAR $1711, and TRUNKS COLOR and SHOES COLOR ("$1704  $5101", "$1706  $5101"), each its item ($10xxx) then its
// label. Opened, the screen draws the focused item's description first, then every label, then the focused row's item
// and label; a move draws the description of the row reached, then the row left and the row reached (item, label each).
// So the row reached is the last item and label, its description the first text ----
static int g_acc_n;
static char g_acc_id[24][32], g_acc_text[24][MAX_TEXT];

static int OnAccScreen(void) {
    return !lstrcmpA(g_screen_id, "CREATEBOXERACCESSORY") || !lstrcmpA(g_screen_id, "CREATEBOXERACCCAREER");
}
static int AccLabel(const char* id) {
    if (!StrCmpNA_(id, "$17", 3) && id[3] >= '0' && id[3] <= '1' && id[4] >= '0' && id[4] <= '9') return 1;
    return 0;
}
// under g_lock: one of its texts, kept while a screen or move batch gathers
static int AccText(const char* id, const char* text) {
    if (!OnAccScreen() || g_popup_open || (g_batch != BATCH_SCREEN && g_batch != BATCH_MOVE)) return 0;
    if (!id || id[0] != '$') return 1;  // the song, numbers
    const int n = StrId(id);
    if (!AccLabel(id) && n < 10000) return 1;  // the title, hints
    if (g_acc_n < 24) Copy(g_acc_id[g_acc_n], id), Copy(g_acc_text[g_acc_n], text), g_acc_n++;
    g_quiet_at = GetTickCount64() + 300;
    return 1;
}
static void AccSay(char* say, int cap, int up) {
    // rows are drawn in screen order: moving up, the row reached is the first drawn; else the last
    int j = -1;
    if (up) {
        for (int i = 1; i < g_acc_n && j < 0; i++)
            if (AccLabel(g_acc_id[i]) && !AccLabel(g_acc_id[i - 1])) j = i;
    } else {
        for (int i = g_acc_n - 1; i >= 1 && j < 0; i--)
            if (AccLabel(g_acc_id[i]) && !AccLabel(g_acc_id[i - 1])) j = i;
    }
    if (j >= 0) {
        const char* item = g_acc_text[j - 1];
        Append(say, cap, ". ", g_acc_text[j]);
        if (lstrcmpiA(item, g_acc_text[j])) Append(say, cap, ", ", item);
        if (j - 1 > 0 && !AccLabel(g_acc_id[0]) && lstrcmpA(g_acc_text[0], item)) Append(say, cap, ". ", g_acc_text[0]);
    }
    g_acc_n = 0;
}

// ---- Create Champ's ratings (CREATEBOXERRATINGS): the bars have no text, so the value is followed here. The row is the
// one whose description ($1801 POWER .. $1808 CUTS) was drawn last; a left or right press plays "slider" (the bar
// moved) or "error", then "leftright", as the script's AdjustRatingBar(-1 or 1) decides: in a career (career=1) the
// bar moves within its limits while points last; otherwise it moves anywhere in 0..100, and "error" also means it
// went past its limits. The direction is the pad's at that moment ----
static int g_rate_row = -1, g_rate_career, g_rate_step;  // g_rate_step: the sound of a step, 1 slider, 2 error
static char g_rate_say[64];

static int g_qt_row;  // quick training: the row whose description was drawn last, 0 FOCUS, 1 INTENSITY
static char g_qt_desc[MAX_TEXT];
static int OnRatingsScreen(void) { return !lstrcmpA(g_screen_id, "CREATEBOXERRATINGS"); }
static void RateValue(char* say, int cap) {
    int v, lo, hi;
    char t[32];
    if (!fn2::CreateRating(g_rate_row, &v, &lo, &hi)) return;
    wsprintfA(t, "%d", v);
    Append(say, cap, ". ", t);
}
// under g_lock, on the step's sound: noted, and worked out when the press's texts are in (RateResolve). Its direction
// is the arrow's key code the screen draws right after a new press ("37" left, "39" right); a held arrow's repeats
// draw none and keep the last direction. The pad read at the sound was wrong for a quick tap (NevEd's log,
// 2026-12-24: "51" said for 49)
static int g_rate_error, g_rate_key, g_rate_dir = 1;
static void RateResolve(void);
static void RateStep(int error) {
    if (g_rate_step) RateResolve();  // two steps in one press's texts: the first counted too
    g_rate_say[0] = 0;
    g_rate_error = error;
    g_rate_key = 0;
    g_rate_step = 1;
}
static void RateResolve(void) {
    int v, lo, hi;
    g_rate_say[0] = 0;
    if (!fn2::CreateRating(g_rate_row, &v, &lo, &hi)) return;
    int amt = g_rate_key;
    if (!amt) {
        const input::Pad p = input::Poll(0);
        if ((p.buttons & 4) || p.lx < -12000) amt = -1;
        if ((p.buttons & 8) || p.lx > 12000) amt = 1;
    }
    if (!amt) amt = g_rate_dir;
    g_rate_dir = amt;
    const int nv = v + amt;
    int moved;
    if (g_rate_career) moved = !g_rate_error;  // a career's bar stays within its limits and the points
    else moved = nv >= 0 && nv <= 100;  // otherwise it moves anywhere; "error" says it is outside the limit marks
    if (moved) fn2::CreateRatingSet(g_rate_row, nv);
    if (moved) wsprintfA(g_rate_say, "%d", nv);
    else wsprintfA(g_rate_say, amt < 0 ? "%d, lowest" : "%d, highest", v);
    if (moved && g_rate_error) Append(g_rate_say, sizeof g_rate_say, ", ", amt < 0 ? "under the limit mark" : "over the limit mark");
}

static void FinishBatch(char* say, int cap) {
    if (OnRatingsScreen() && !g_popup_open && g_batch == BATCH_CHANGE && g_rate_step) {
        RateResolve();
        Copy(say, g_rate_say);
        for (int i = 0; i < g_items_n; i++)
            if (g_items[i][0] >= '0' && g_items[i][0] <= '9')
                Append(say, cap, ", ", g_items[i]);  // the points left, in a career
        g_rate_step = 0;
        g_batch = BATCH_NONE;
        g_items_n = 0;
        return;
    }
    if (!lstrcmpA(g_screen_id, "QUICKTRAINING") && !g_popup_open && g_batch == BATCH_MOVE && g_qt_desc[0]) {
        // a move draws the description of the row reached, then both rows' values (labelled by MenuOnText)
        const char* row = g_qt_row ? "INTENSITY, " : "FOCUS, ";
        for (int i = 0; i < g_items_n; i++)
            if (StartsWith(g_items[i], row)) Copy(say, g_items[i]);
        Append(say, cap, ". ", g_qt_desc);
        g_qt_desc[0] = 0;
        g_batch = BATCH_NONE;
        g_items_n = 0;
        return;
    }
    if (!lstrcmpA(g_screen_id, "QUICKTRAINING") && !g_popup_open && g_batch == BATCH_SCREEN) {
        // the cursor starts on INTENSITY: its value and description, then the focus
        const char *inten = 0, *desc = 0, *focus = 0;
        for (int i = 0; i < g_scr_ids_n; i++) {
            const int n = StrId(g_scr_id[i]);
            if (n > 2230 && n < 2240) inten = g_scr_text[i];
            if (n > 2260 && n < 2270) desc = g_scr_text[i];
            if (n > 2220 && n < 2230) focus = g_scr_text[i];
        }
        Copy(say, g_title);
        if (inten) Append(say, cap, ". ", inten);
        if (desc) Append(say, cap, ". ", desc);
        if (focus) Append(say, cap, ". ", focus);
        g_screen_spoken = 1;
        g_batch = BATCH_NONE;
        g_items_n = 0;
        return;
    }
    const int rate_move = OnRatingsScreen() && !g_popup_open && (g_batch == BATCH_MOVE || g_batch == BATCH_SCREEN);
    if (OnAccScreen() && !g_popup_open && (g_batch == BATCH_SCREEN || g_batch == BATCH_MOVE)) {
        if (g_batch == BATCH_SCREEN) Copy(say, g_title);
        AccSay(say, cap, g_batch == BATCH_MOVE && g_vdir < 0);
        if (say[0] == '.') lstrcpynA(say, say + 2, cap);
        g_batch = BATCH_NONE;
        g_items_n = 0;
        return;
    }
    if (OnBuildScreen() && !g_popup_open && g_batch == BATCH_SCREEN) {
        Copy(say, g_title);
        Append(say, cap, ". ", "Left stick left and right, muscle. Right stick left and right, fat");
        g_batch = BATCH_NONE;
        g_items_n = 0;
        return;
    }
    if (OnHeadScreen() && !g_popup_open && (g_batch == BATCH_MOVE || g_batch == BATCH_SCREEN)) {
        // a zone change redraws only the two help texts, kept by MenuOnText; the screen says its title first
        if (g_batch == BATCH_SCREEN) Copy(say, g_title);
        HeadZoneSay(say, cap);
        g_batch = BATCH_NONE;
        g_items_n = 0;
        return;
    }
    if (g_legend) {
        LegendFinish(say, cap);
        g_batch = BATCH_NONE;
        g_items_n = 0;
        return;
    }
    if (g_picker && g_batch != BATCH_SCREEN) {
        // redraws with no key press on these screens (the corner screen redraws every frame) say nothing
        if (g_batch == BATCH_MOVE || g_batch == BATCH_CHANGE) FinishPicker(say, cap);
        else if (g_picker == PICK_LIST) KeepAsPrev();
        g_batch = BATCH_NONE;
        g_items_n = 0;
        return;
    }
    if (g_batch == BATCH_SCREEN && g_picker) {
        if (!g_screen_spoken) Copy(say, g_title);
        g_batch = BATCH_NONE;
        g_items_n = 0;
        return;
    }
    if (g_batch == BATCH_LOOSE) {
        FinishLoose(say, cap);
        if (!lstrcmpA(say, g_last_loose))
            say[0] = 0;
        else if (say[0])
            lstrcpynA(g_last_loose, say, sizeof(g_last_loose));
        g_batch = BATCH_NONE;
        g_items_n = 0;
        return;
    }
    switch (g_batch) {
        case BATCH_SCREEN:
            if (g_trax) {
                // the song rotation row, drawn as value then label, is highlighted when the screen opens
                for (int i = 1; i < g_scr_ids_n; i++)
                    if (!lstrcmpA(g_scr_id[i], "$9800") || !lstrcmpA(g_scr_id[i], "$FN2CT")) {  // ours: CUSTOM TRACKS
                        Copy(say, g_title);
                        Append(say, cap, ". ", g_scr_text[i]);
                        Append(say, cap, ", ", g_scr_text[i - 1]);
                        Copy(g_focus, g_scr_text[i]);
                        break;
                    }
                if (!say[0] && !g_screen_spoken) Copy(say, g_title);
                g_screen_spoken = 1;
            } else if (!lstrcmpA(g_screen_id, "CMSCHEDULE")) {
                // money first, then the highlighted fight offer
                Copy(say, g_title);
                if (g_sched_money_n == 2) {
                    Append(say, cap, ". Account ", g_sched_money[1]);
                    Append(say, cap, ", earnings ", g_sched_money[0]);
                }
                for (int i = g_scr_ids_n - 1; i >= 0; i--)
                    if (StartsWith(g_scr_text[i], "OPPONENT:")) {
                        Append(say, cap, ". ", g_scr_text[i]);
                        Copy(g_focus, g_scr_text[i]);
                        break;
                    }
                g_screen_spoken = 1;
            } else if (g_desc_screen) {
                // the last description drawn is the highlighted row's
                const char *label = 0, *desc = 0, *value = 0;
                for (int i = g_scr_ids_n - 1; i >= 0 && !label; i--)
                    for (int k = 0; k < (int)(sizeof kDescRows / sizeof kDescRows[0]) && !label; k++)
                        if (!lstrcmpA(kDescRows[k].screen, g_screen_id) && !lstrcmpA(kDescRows[k].desc, g_scr_id[i]) &&
                            ScrText(kDescRows[k].label)) {
                            label = ScrText(kDescRows[k].label);
                            desc = g_scr_text[i];
                            // the value drawn next to the label's latest draw
                            for (int j = g_scr_ids_n - 1; j >= 0 && kDescRows[k].val; j--)
                                if (!lstrcmpA(g_scr_id[j], kDescRows[k].label)) {
                                    int v = j + kDescRows[k].val;
                                    if (v >= 0 && v < g_scr_ids_n) value = g_scr_text[v];
                                    break;
                                }
                        }
                Copy(say, g_title);
                if (label) {
                    Append(say, cap, ". ", "");
                    SayDescRow(say, cap, label, value, desc);
                    Copy(g_focus, label);
                }
                g_screen_spoken = 1;
            } else if (!g_screen_spoken) {
                Copy(say, g_title);
                if (g_scr_info[0]) Append(say, cap, ". ", g_scr_info);
                if (g_own_focus[0] && !lstrcmpA(g_screen_id, "MAINMENU")) Append(say, cap, ". ", g_own_focus);  // menu_layer.cpp's row
            } else if (g_scr_last_rep && lstrcmpA(g_scr_last, g_focus)) {
                // the first row was announced, but the game highlights another one (settings start on DIFFICULTY)
                Copy(g_focus, g_scr_last);
                Append(say, cap, "", g_scr_last);
                if (g_scr_prev[0] && g_scr_prev_new) Append(say, cap, ", ", g_scr_prev);  // its value
            }
            break;
        case BATCH_MOVE: FinishMove(say, cap); break;
        case BATCH_CHANGE: FinishChange(say, cap); break;
        case BATCH_LOOSE: FinishLoose(say, cap); break;
    }
    if (rate_move && say[0]) RateValue(say, cap);
    g_batch = BATCH_NONE;
    g_items_n = 0;
}

static void StartBatch(int kind, ULONGLONG wait, char* say, int cap) {
    if (g_batch != BATCH_NONE) FinishBatch(say, cap);
    g_batch = kind;
    g_items_n = 0;
    g_give_up = GetTickCount64() + wait;
    g_quiet_at = 0;
}

int MenuRepairByLabel(const char* rest, int lost, char* out, int cap) {
    EnterCriticalSection(&g_lock);
    int ok = 0;
    for (int i = 0; i < g_labels_n && !ok; i++) {
        const char* l = g_labels[i];
        const int n = lstrlenA(l);
        if (n < lost + 3 || !StartsWith(rest, l + lost)) continue;
        const char c = rest[n - lost];
        if (c && c != ' ' && c != ',' && c != '.') continue;  // the label is whole words of the text
        lstrcpynA(out, l, lost + 1 < cap ? lost + 1 : cap);
        lstrcpynA(out + lstrlenA(out), rest, cap - lstrlenA(out));
        ok = 1;
    }
    LeaveCriticalSection(&g_lock);
    return ok;
}

void MenuInit(void) { InitializeCriticalSection(&g_lock); }

// a real menu of menus.cpp's (its rows' IDs $FN2M0..8, its title's $FN2MT) is being shown: what was being collected is
// dropped and its first draw is left alone (menus.cpp says the menu); its moves are read like any menu's
static volatile ULONGLONG g_own_until;
// menus.cpp: one of our popups is about to show; the same question asked again is read again
void MenuPopupShown() { g_last_loose[0] = 0; }
// menus.cpp: the game's on-screen keyboard has opened for one of its entries, which says itself (what to type, and
// how): what was being gathered (a popup that closed unread) is dropped, and the keyboard's first draw (its help bar,
// its field) is only noted, not read
static volatile ULONGLONG g_kbq_until;
void MenuDropPending() {
    if (!fn2::access::On()) return;  // the reader off: nothing gathered (and its lock never made)
    EnterCriticalSection(&g_lock);
    g_kbq_until = GetTickCount64() + 500;
    g_batch = BATCH_NONE;
    g_items_n = 0;
    g_popup_open = 0;
    LeaveCriticalSection(&g_lock);
}

// menus.cpp: the next screen is only passed through (GAME MODES' NETPLAY opens at the title): its name is not read
static volatile LONG g_mute_screen;
void MenuMuteNextScreen(const char* id) { InterlockedExchange(&g_mute_screen, !lstrcmpA(id, "MAINMENU") ? 1 : 0); }

// menu_layer.cpp: our own menu is up with this row highlighted; the screen's name is read with it
void MenuOwnFocus(const char* focus) {
    EnterCriticalSection(&g_lock);
    Copy(g_own_focus, focus);
    LeaveCriticalSection(&g_lock);
}

void MenuOwnShown(const char* focus) {
    EnterCriticalSection(&g_lock);
    Copy(g_focus, focus);
    g_batch = BATCH_NONE;
    g_items_n = 0;
    g_own_until = GetTickCount64() + 400;
    LeaveCriticalSection(&g_lock);
}

// ---- the on-screen keyboard (profile and boxer names): a move plays "keyboardnav", then redraws the key left and
// the key reached; the name being typed is drawn with a cursor, "PROFILE_" ----
static ULONGLONG g_kb_at;
// the help popup (the help button held): every text drawn after FE_InvokeHelp, read in full each time it opens
static ULONGLONG g_help_at;
static char g_help_say[MAX_TEXT * 3];  // a move's redraws are being collected until then
static char g_kb_focus[MAX_TEXT], g_kb_new[MAX_TEXT], g_kb_field[MAX_TEXT];
// the keyboard just opened (its SHIFT key drawn): the name field's first draw is announced as an edit field, in place of
// the keys the opening draws
static int g_kb_opening;
static char g_kb_edit[MAX_TEXT * 2];
static char g_kb_last_field[MAX_TEXT];
static ULONGLONG g_kb_last_field_at;
// under g_lock: the game's keyboard said it opened (FN2_VKBOPEN). Opened a second time it draws its field first and
// none of the keys that announce an opening ($2015): the field just drawn is the one being edited
static void KbOpened(void) {
    if (g_kb_edit[0] || g_kb_opening || GetTickCount64() - g_kb_last_field_at > 400) return;
    char cur[MAX_TEXT];
    Copy(cur, g_kb_last_field);
    cur[lstrlenA(cur) - 1] = 0;
    Trim(cur);
    Copy(g_kb_field, cur);
    wsprintfA(g_kb_edit, "Edit, %s. Type with the keyboard, or pick letters with the d-pad and A", cur[0] ? cur : "blank");
    g_batch = BATCH_NONE;  // what the press gathered so far (the field) is the keyboard's
    g_items_n = 0;
}

static void KeyName(const char* t, char* out, int cap) {
    static const struct {
        const char* c;
        const char* name;
    } kSym[] = {{"%", "percent"}, {"^", "caret"}, {"&", "and"}, {"*", "star"}, {"(", "left paren"}, {")", "right paren"},
                {"_", "underscore"}, {"+", "plus"}, {"\\", "backslash"}, {"{", "left brace"}, {"}", "right brace"},
                {":", "colon"}, {"\"", "quote"}, {"‹", "less than"}, {"›", "greater than"},
                {"?", "question"}, {"!", "bang"}, {"@", "at"}, {"#", "number"}, {"$", "dollar"}, {"-", "dash"}, {"=", "equals"},
                {"'", "apostrophe"}, {".", "dot"}, {",", "comma"}, {"/", "slash"}, {";", "semicolon"}, {"<", "less than"},
                {">", "greater than"}, {"[", "left bracket"}, {"]", "right bracket"}, {"|", "bar"}, {"~", "tilde"},
                {"`", "grave"}, {" ", "space"}};
    for (int i = 0; i < (int)(sizeof kSym / sizeof kSym[0]); i++)
        if (!lstrcmpA(t, kSym[i].c)) {
            lstrcpynA(out, kSym[i].name, cap);
            return;
        }
    lstrcpynA(out, t, cap);
}

// the typed name redrawn: say what was added or removed
static void KeyboardField(const char* text, char* say, int cap) {
    char cur[MAX_TEXT];
    Copy(cur, text);
    int n = lstrlenA(cur);
    if (n && cur[n - 1] == '_') cur[--n] = 0;
    int m = lstrlenA(g_kb_field);
    char k[32];
    if (g_kb_field[0] || n) {
        if (n == m + 1 && !StrCmpNA_(cur, g_kb_field, m)) {
            char c[2] = {cur[n - 1], 0};
            KeyName(c, k, sizeof k);
            lstrcpynA(say, k, cap);
        } else if (n + 1 == m && !StrCmpNA_(cur, g_kb_field, n)) {
            char c[2] = {g_kb_field[m - 1], 0};
            KeyName(c, k, sizeof k);
            wsprintfA(say, "deleted %s", k);
        }
    }
    Copy(g_kb_field, cur);
}

// ---- the fight store's item lists (trunks, shoes, gear, signature punches, tattoos): "FEA_SetStoreType?type=X"
// opens one (and each of its tabs), its header is drawn, then "FeInitScreen?type=" (its own name for the list), then
// every row as a name ($N) and its price or state (FREE, EQUIPPED, LOCKED, "$$2,000"), then the highlighted row again
// with its description, $N+1. A move redraws the row left and the row reached, then the description of the one
// reached, so the description says which row is highlighted ----
#define MAX_STORE 64
// ---- career fight prep (CMFIGHTPREPSINVOICE): five rows (trainer, cutman, entrance music, entrance effects,
// entourage), each a choice $7xxx and its price $$N, an account box (balance, expenses, account, set in that order) and
// the highlighted choice's description, the first $7xxx drawn after a key. Every key redraws the description, the rows
// it touched and then the highlighted row's label $6201..$6205; up and down two rows with their prices (or all of them),
// left and right the row's new price first, the description, the balance and expenses, then the row's new choice.
// Read as "Trainer: SPEED SPECIALIST, $1,000. MANNY WILLIAMS ..." once the redraw ends (MenuTick) ----
static int g_prep;          // the screen is open
static int g_prep_key;      // 0 none, 1 opened, 2 up/down, 3 left/right: what the redraw being read answers
static int g_prep_desc;     // the next $7xxx is the description
static int g_prep_row = -1;    // the highlighted row
static int g_prep_value = -1;  // the row whose choice was just drawn: a price next is its price
static int g_prep_money = -1;  // the next money text's slot (0 balance, 1 expenses, 2 account), or -1
static char g_prep_name[5][MAX_TEXT], g_prep_price[5][32], g_prep_label[5][32], g_prep_money_t[3][32];
static char g_prep_text[MAX_TEXT];
static ULONGLONG g_prep_due;

// the row a choice or description belongs to, by its string number
static int PrepRow(int n) {
    if (n >= 7100 && n < 7110) return 0;
    if (n >= 7110 && n < 7120) return 1;
    if (n >= 7120 && n < 7160) return 2;
    if ((n >= 7160 && n < 7200) || (n >= 7300 && n < 7400)) return 3;
    if (n >= 7200 && n < 7300) return 4;
    return -1;
}

static void PrepKey(int key) {
    g_prep_key = key;
    g_prep_desc = 1;
    g_prep_value = -1;
    g_prep_money = -1;
    g_prep_due = 0;
}

// a text drawn on the screen: 1 when it was the screen's (popups over it read as any popup)
static int PrepText(const char* id, const char* text) {
    if (g_popup_open || g_popup) return 0;
    int num = PlainId(id) ? ParseInt(id + 1) : -1;
    if (id[0] == '$' && id[1] == '$') {
        if (g_prep_value >= 0) {
            lstrcpynA(g_prep_price[g_prep_value], text, sizeof g_prep_price[0]);
        } else if (g_prep_key == 3 && g_prep_desc && g_prep_row >= 0) {
            lstrcpynA(g_prep_price[g_prep_row], text, sizeof g_prep_price[0]);  // left/right: the new price first
        } else if (g_prep_money >= 0 && g_prep_money < 3) {
            lstrcpynA(g_prep_money_t[g_prep_money++], text, sizeof g_prep_money_t[0]);
        } else if (!g_prep_desc) {
            g_prep_money = 0;  // left/right: balance and expenses after the description
            lstrcpynA(g_prep_money_t[g_prep_money++], text, sizeof g_prep_money_t[0]);
        }
        g_prep_value = -1;
        if (g_prep_due) g_prep_due = GetTickCount64() + 150;
        return 1;
    }
    g_prep_value = -1;
    if (num == 6103) {  // BALANCE: the account box's three amounts follow
        g_prep_money = 0;
        return 1;
    }
    if (num >= 6201 && num <= 6205) {
        g_prep_row = num - 6201;
        lstrcpynA(g_prep_label[g_prep_row], text, sizeof g_prep_label[0]);
        if (g_prep_key) g_prep_due = GetTickCount64() + 150;  // its price may still follow
        return 1;
    }
    int row = PrepRow(num);
    if (row >= 0) {
        if (g_prep_desc) {
            Copy(g_prep_text, text);
            g_prep_desc = 0;
        } else {
            Copy(g_prep_name[row], text);
            g_prep_value = row;
        }
        if (g_prep_due) g_prep_due = GetTickCount64() + 150;
    }
    return 1;  // the rest (the account box's labels, MATCHUP, the song ticker, hints) is the screen's chrome
}

// "ENTRANCE MUSIC" -> "Entrance music"
static void NameCaseMenu(const char* t, char* out, int cap) {
    int n = 0;
    for (; t[n] && n < cap - 1; n++) out[n] = n && t[n] >= 'A' && t[n] <= 'Z' ? (char)(t[n] + 32) : t[n];
    out[n] = 0;
}

// once a redraw ends: what it answers
static void PrepSay(char* say, int cap) {
    int r = g_prep_row;
    if (r < 0) return;
    char t[MAX_TEXT * 2], label[64];
    NameCaseMenu(g_prep_label[r], label, sizeof label);
    say[0] = 0;
    if (g_prep_key == 1) {
        lstrcpynA(say, "Fight prep", cap);
        if (g_prep_money_t[2][0]) {
            wsprintfA(t, "Account %s, expenses %s, balance %s", g_prep_money_t[2], g_prep_money_t[1], g_prep_money_t[0]);
            Append(say, cap, ". ", t);
        }
    }
    if (g_prep_key == 3) {
        Append(say, cap, ". ", g_prep_name[r]);
    } else {
        wsprintfA(t, "%s: %s", label, g_prep_name[r]);
        Append(say, cap, ". ", t);
    }
    if (g_prep_price[r][0]) Append(say, cap, ", ", g_prep_price[r]);
    if (g_prep_text[0] && lstrcmpA(g_prep_text, g_prep_name[r])) Append(say, cap, ". ", g_prep_text);
    if (g_prep_key == 3 && g_prep_money_t[0][0]) {
        wsprintfA(t, "Balance %s", g_prep_money_t[0]);
        Append(say, cap, ". ", t);
    }
    g_prep_key = 0;
}

static int g_store;          // an item list is open
static int g_store_listing;  // its rows are being drawn (the header came before)
static int g_store_open;     // the next description is the list's first announcement
static int g_store_last;     // the row whose price or state is drawn next, or -1
static int g_store_n;
static int g_store_id[MAX_STORE];
static char g_store_name[MAX_STORE][MAX_TEXT], g_store_state[MAX_STORE][64];
static char g_store_header[MAX_TEXT], g_store_bank[64], g_store_said[MAX_TEXT * 3];
static ULONGLONG g_store_said_at;

static void StoreReset(int open) {
    g_store = open;
    g_store_listing = 0;
    g_store_open = open;
    g_store_last = -1;
    g_store_n = 0;
    g_store_header[0] = 0;
}

static int StoreRow(int id) {
    for (int i = 0; i < g_store_n; i++)
        if (g_store_id[i] == id) return i;
    return -1;
}

static int ParseInt(const char* s);

// a text drawn while an item list is open: 1 when it was the list's (said into say when it tells the highlighted row)
static int StoreText(const char* id, const char* text, char* say, int cap) {
    if (IsHintId(id) || g_popup_open || g_popup) return 0;  // a purchase popup over the list reads as any popup
    if (StartsWith(id, "$10001")) {  // "BANK :   $13,350"
        const char* p = text;
        while (*p && *p != ':') p++;
        if (*p) p++;
        while (*p == ' ') p++;
        wsprintfA(g_store_bank, "Bank %s", p);
        return 1;
    }
    int num = PlainId(id) ? ParseInt(id + 1) : -1;
    if (num >= 10000 && num < 10010) return 1;  // FIGHT STORE and the store's own menu
    if (!g_store_listing) {
        if (num >= 0) Copy(g_store_header, text);
        return 1;
    }
    if (num >= 0) {
        int row = StoreRow(num - 1);
        if (row < 0) {
            row = StoreRow(num);
            if (row < 0 && g_store_n < MAX_STORE) row = g_store_n++;
            if (row >= 0) {
                g_store_id[row] = num;
                Copy(g_store_name[row], text);
                g_store_state[row][0] = 0;
            }
            g_store_last = row;
            return 1;
        }
        // the highlighted row's description
        g_store_last = -1;
        char line[MAX_TEXT * 3];
        line[0] = 0;
        if (g_store_open) {
            if (g_store_header[0]) Append(line, sizeof line, "", g_store_header);
            if (g_store_bank[0]) Append(line, sizeof line, ". ", g_store_bank);
            if (line[0]) Append(line, sizeof line, ". ", "");
        }
        g_store_open = 0;
        Append(line, sizeof line, "", g_store_name[row]);
        if (g_store_state[row][0]) Append(line, sizeof line, ", ", g_store_state[row]);
        if (lstrcmpA(text, g_store_name[row])) Append(line, sizeof line, ". ", text);  // NO CHEST TATTOO. says it twice
        ULONGLONG now = GetTickCount64();
        if (lstrcmpA(line, g_store_said) || now - g_store_said_at > 600) lstrcpynA(say, line, cap);
        lstrcpynA(g_store_said, line, sizeof g_store_said);
        g_store_said_at = now;
        return 1;
    }
    // a row's price or state, drawn just after its name; anything else (the music player's song) is not the list's
    if (g_store_last >= 0) lstrcpynA(g_store_state[g_store_last], text, sizeof g_store_state[0]);
    g_store_last = -1;
    return 1;
}

// a command a menu script sent to the game, such as "FeInitScreen?screen_id=MAINMENU" or "PlayFeSfx?id=updown"
void MenuOnCommand(const char* cmd) {
    if (!lstrcmpA(cmd, "PlayFeSfx?id=updown") && fn2::OwnMenuUp()) return fn2::OwnMenuMoved();
    if (StartsWith(cmd, "FE_InvokeHelp")) {
        EnterCriticalSection(&g_lock);
        g_help_at = GetTickCount64() + 400;
        g_help_say[0] = 0;
        LeaveCriticalSection(&g_lock);
        return;
    }
    if (!lstrcmpA(cmd, "FN2_VKBOPEN?") && !fn2::OwnMenuUp()) {
        EnterCriticalSection(&g_lock);
        KbOpened();
        LeaveCriticalSection(&g_lock);
    }
    if (!lstrcmpA(cmd, "PlayFeSfx?id=keyboardnav")) {
        EnterCriticalSection(&g_lock);
        g_kb_at = GetTickCount64() + 250;
        g_kb_new[0] = 0;
        LeaveCriticalSection(&g_lock);
        return;
    }
    char say[MAX_TEXT * 3];
    say[0] = 0;
    EnterCriticalSection(&g_lock);
    if (StartsWith(cmd, "FEA_CreateBoxer_SetEdit?type=")) g_head_zone = atoi(cmd + 29);
    if (StartsWith(cmd, "FeInitScreen?screen_id=")) {
        const char* id = cmd + 23;
        const char* name = 0;
        for (int i = 0; i < (int)(sizeof(kScreens) / sizeof(kScreens[0])); i++)
            if (!lstrcmpA(kScreens[i].id, id)) name = kScreens[i].name;
        g_batch = BATCH_NONE;  // whatever was pending belongs to the old screen
        StartBatch(BATCH_SCREEN, 6000, say, sizeof(say));  // ends 400 ms after the last label
        Copy(g_title, name ? name : id);
        g_focus[0] = 0;
        lstrcpynA(g_screen_id, id, sizeof g_screen_id);
        g_desc_screen = 0;
        g_trax = !lstrcmpA(id, "EATRAX");
        g_storage = !lstrcmpA(id, "STORAGE");
        g_storage_n = g_storage_said = 0;
        if (!lstrcmpA(id, "CREATEBOXERHEAD")) {
            g_head_zone = 0;
            for (int k = 0; k < 13; k++) g_head_help[k][0] = 0;
        }
        g_slide_changed = 0;
        g_acc_n = 0;
        g_legend = !lstrcmpA(id, "CMSELECTLEGEND");
        if (g_legend) LegendReset();
        g_storage_intro[0] = 0;
        for (int k = 0; k < (int)(sizeof kDescRows / sizeof kDescRows[0]); k++)
            if (!lstrcmpA(kDescRows[k].screen, id)) g_desc_screen = 1;
        g_scr_ids_n = 0;
        g_labels_n = 0;
        g_screen_spoken = InterlockedExchange(&g_mute_screen, 0) && !lstrcmpA(id, "MAINMENU");
        g_scr_info[0] = 0;
        g_sched_money_n = g_sched_acct = 0;
        g_last_loose[0] = 0;
        g_picker = !lstrcmpA(id, "SELECTCORNER")                                  ? PICK_CORNER
                   : (!lstrcmpA(id, "SELECTBOXER") || !lstrcmpA(id, "SELECTVENUE")) ? PICK_LIST
                                                                                    : PICK_NONE;
        g_prev_n = 0;
        g_move_n = 0;
        g_popup = 0;
        g_scr_last[0] = g_scr_prev[0] = 0;
        g_scr_last_rep = 0;
        g_corner_pos = 0;
        g_corner_dir = 0;
        g_corner_cfg = 0;
        g_corner_config[0] = 0;
        StoreReset(0);
        g_prep = !lstrcmpA(id, "CMFIGHTPREPSINVOICE");
        if (g_prep) {
            g_batch = BATCH_NONE;  // the screen is read by PrepSay
            g_prep_row = -1;
            for (int k = 0; k < 5; k++) g_prep_name[k][0] = g_prep_price[k][0] = 0;
            g_prep_money_t[0][0] = g_prep_money_t[1][0] = g_prep_money_t[2][0] = 0;
            g_prep_text[0] = 0;
            PrepKey(1);
        }
    } else if (StartsWith(cmd, "FEA_SetStoreType?type=")) {
        StoreReset(lstrcmpA(cmd + 22, "FIGHTSTORE") != 0);
        if (g_store) g_batch = BATCH_NONE;
    } else if (g_store && StartsWith(cmd, "FeInitScreen?type=")) {
        g_store_listing = 1;
    } else if (!lstrcmpA(cmd, "PlayFeSfx?id=helpin")) {
        StartBatch(BATCH_LOOSE, 1500, say, sizeof(say));
        g_popup_open = 1;
        g_last_loose[0] = 0;  // a popup opened again is read again (the schedule's "FIGHT HUGO GARCIA?" after NO)
    } else if (StartsWith(cmd, "FEA_CreateBoxer_LoadRatings?career=")) {
        g_rate_career = cmd[35] == '1';
        g_rate_row = 0;
    } else if (OnRatingsScreen() && !g_popup_open &&
               (!lstrcmpA(cmd, "PlayFeSfx?id=slider") || !lstrcmpA(cmd, "PlayFeSfx?id=error"))) {
        RateStep(!lstrcmpA(cmd, "PlayFeSfx?id=error"));
    } else if (!lstrcmpA(cmd, "PlayFeSfx?id=confirm") || !lstrcmpA(cmd, "PlayFeSfx?id=cancel")) {
        g_popup = 0;  // a popup closes when its button is pressed
    } else if (g_prep && !g_popup_open && !g_popup && !lstrcmpA(cmd, "PlayFeSfx?id=updown")) {
        PrepKey(2);
    } else if (g_prep && !g_popup_open && !g_popup && !lstrcmpA(cmd, "PlayFeSfx?id=leftright")) {
        PrepKey(3);
    } else if (!lstrcmpA(cmd, "PlayFeSfx?id=updown")) {
        StartBatch(BATCH_MOVE, 900, say, sizeof(say));
    } else if (!lstrcmpA(cmd, "PlayFeSfx?id=leftright") || !lstrcmpA(cmd, "PlayFeSfx?id=bbbleftright") ||
               (!StrCmpNA_(cmd, "PlayFeSfx?id=meter", 18) && !lstrcmpA(g_screen_id, "QUICKTRAINING"))) {
        StartBatch(BATCH_CHANGE, 600, say, sizeof(say));
        // the corner screen draws its arrow and config within a frame or two: read the move soon (the middle draws
        // no config at all)
        if (g_picker == PICK_CORNER) g_quiet_at = GetTickCount64() + 120;
        g_corner_cfg = 0;
        g_pick_key = -1;
    } else if (StartsWith(cmd, "GetBoxerArray?int=") && g_batch == BATCH_SCREEN && g_picker == PICK_LIST) {
        g_arr_side = ParseInt(cmd + 18) & 1;
        g_arr_text[g_arr_side][0] = 0;
    } else if (StartsWith(cmd, "UpdateBoxer?inboxer=") && g_batch == BATCH_SCREEN && g_picker == PICK_LIST) {
        const char* side = cmd + 20;
        while (*side && *side != '=') side++;
        const int s = *side ? ParseInt(side + 1) & 1 : 0;
        if (g_arr_text[s][0]) KeepKeyText(ParseInt(cmd + 20), g_arr_text[s]);
        g_arr_side = -1;
    } else if (StartsWith(cmd, "UpdateBoxer?inboxer=") && g_batch == BATCH_CHANGE) {
        g_pick_key = ParseInt(cmd + 20);
    } else if (StartsWith(cmd, "GetVenuePFilename?venue=") && g_batch == BATCH_CHANGE) {
        g_pick_key = 1000 + ParseInt(cmd + 24);
    }
    LeaveCriticalSection(&g_lock);
    if (say[0]) Speak(say);
}

// a text field got its text: id is what the movie set ("$1000"), text what it shows after lookup ("PLAY NOW")
static volatile ULONGLONG g_quiet_until;
// the texts drawn for the next ms are not read (CUSTOM TRACKS renaming its rows for another page of songs: the rows'
// redraws taken for a move put the reader's focus on the wrong row)
void MenuQuiet(int ms) {
    EnterCriticalSection(&g_lock);
    g_quiet_until = GetTickCount64() + (ULONGLONG)ms;
    LeaveCriticalSection(&g_lock);
}
void MenuOnText(const char* id, const char* text_in) {
    if (GetTickCount64() < g_quiet_until) return;
    if (id && !StrCmpNA_(id, "$FN2M", 5) && (id[5] == 'T' || fn2::OwnMenuUp() || GetTickCount64() < g_own_until)) return;
    // the game's popup our real menus are drawn over ($FN2POP0..3, YES and NO): its buttons redraw as the cursor moves
    // under our rows, but they are not on the screen to pick
    if (id && !StrCmpNA_(id, "$FN2POP", 7) && fn2::OwnMenuUp()) return;
    char text[MAX_TEXT];
    Copy(text, text_in);
    // quick training: its two rows' labels are drawn once; their values ($2221.. focus, $2231.. intensity) carry them
    if (!lstrcmpA(g_screen_id, "QUICKTRAINING") && StrId(id) >= 2221 && StrId(id) <= 2239 && StrId(id) % 10) {
        char t[MAX_TEXT];
        wsprintfA(t, StrId(id) < 2230 ? "FOCUS, %s" : "INTENSITY, %s", text_in);
        Copy(text, t);
    }
    // names use a control character between first and last name; "OPPONENT: X<ctl>TIME TO FIGHT: ..." between lines
    int has_colon = 0;
    for (char* p = text; *p; p++) has_colon |= *p == ':';
    {
        char lines[MAX_TEXT];
        int n = 0;
        for (const char* p = text; *p && n < MAX_TEXT - 3; p++) {
            if ((uint8_t)*p >= 0x20) lines[n++] = *p;
            else if (has_colon && n && p[1]) lines[n++] = '.', lines[n++] = ' ';
            else lines[n++] = ' ';
        }
        lines[n] = 0;
        Copy(text, lines);
    }
    Trim(text);
    int digits = text[0] != 0;
    for (const char* p = text; *p; p++)
        if (*p < '0' || *p > '9') digits = 0;
    EnterCriticalSection(&g_lock);
    if (digits && !lstrcmpA(text, "38")) g_vdir = -1;
    if (digits && !lstrcmpA(text, "40")) g_vdir = 1;
    if (digits && g_rate_step && !lstrcmpA(text, "37")) g_rate_key = -1;
    if (digits && g_rate_step && !lstrcmpA(text, "39")) g_rate_key = 1;
    if (OnRatingsScreen() && StrId(id) >= 1801 && StrId(id) <= 1808) g_rate_row = StrId(id) - 1801;
    if (!lstrcmpA(g_screen_id, "QUICKTRAINING") && StrId(id) > 2250 && StrId(id) < 2270 && StrId(id) % 10) {
        g_qt_row = StrId(id) > 2260;
        if (g_batch == BATCH_MOVE) Copy(g_qt_desc, text);
    }
    if (AccText(id, text)) {
        LeaveCriticalSection(&g_lock);
        return;
    }
    // Create Champ's head and build screens are said whole when they open (FinishBatch): the rest of what they draw
    // then (SELECT AREA, the hints, the song) is left out, and the head's help texts are kept
    if ((OnHeadScreen() || OnBuildScreen()) && !g_popup_open &&
        (g_batch == BATCH_SCREEN || (OnHeadScreen() && StrId(id) >= 1601 && StrId(id) <= 1613))) {
        if (OnHeadScreen() && StrId(id) >= 1601 && StrId(id) <= 1613) Copy(g_head_help[StrId(id) - 1601], text);
        if (g_batch != BATCH_NONE) g_quiet_at = GetTickCount64() + 300;
        LeaveCriticalSection(&g_lock);
        return;
    }
    if (g_legend && !g_popup_open) {
        if (!digits) LegendText(id, text, GetTickCount64());
        LeaveCriticalSection(&g_lock);
        return;
    }
    int picker = g_picker;
    if (picker == PICK_CORNER && digits) {
        // the movie draws the arrow key's code: 37 left, 39 right
        if (!lstrcmpA(text, "37")) g_corner_dir = -1;
        if (!lstrcmpA(text, "39")) g_corner_dir = 1;
    }
    if (picker == PICK_CORNER && StartsWith(id, "$814")) {
        Copy(g_corner_config, text);
        g_corner_cfg = 1;
    }
    ULONGLONG kb_now = GetTickCount64();
    if (g_help_at && kb_now < g_help_at && !digits && text[0] && HasDollar(id)) {
        if (!lstrcmpA(id, "$5300")) {
            // the popup's title goes first
            char t[MAX_TEXT * 3];
            lstrcpynA(t, g_help_say, sizeof t);
            lstrcpynA(g_help_say, text, sizeof g_help_say);
            if (t[0]) Append(g_help_say, sizeof g_help_say, ". ", t);
        } else if (!StrStrA_(g_help_say, text)) {
            Append(g_help_say, sizeof g_help_say, ". ", text);
        }
        g_help_at = kb_now + 300;
        LeaveCriticalSection(&g_lock);
        return;
    }
    // the on-screen keyboard: a key's redraw after a move, or the typed name (with its cursor)
    if (g_kb_at && kb_now < g_kb_at && !digits && text[0] && !IsHintId(id)) {
        if (lstrcmpA(text_in, g_kb_focus)) Copy(g_kb_new, text_in);
        LeaveCriticalSection(&g_lock);
        return;
    }
    if (kb_now < g_kbq_until) {  // the online menus' keyboard opening: its field noted, nothing read
        const int n = lstrlenA(text_in);
        if (!HasDollar(id) && n > 0 && text_in[n - 1] == '_') {
            Copy(g_kb_field, text_in);
            g_kb_field[n - 1] = 0;
            Trim(g_kb_field);
            g_kb_opening = 0;
        }
        LeaveCriticalSection(&g_lock);
        return;
    }
    if (!lstrcmpA(id, "$2015")) {
        g_kb_opening = 1;
        g_kb_field[0] = 0;
    }
    int n_in = lstrlenA(text_in);
    // a field drawn: noted, for an opening that draws it before its keys (the second name field, KbOpened)
    if (!HasDollar(id) && n_in > 1 && text_in[n_in - 1] == '_' && !g_kb_edit[0]) {
        Copy(g_kb_last_field, text_in);
        g_kb_last_field_at = kb_now;
    }
    if (g_kb_opening && !HasDollar(id) && n_in > 0 && text_in[n_in - 1] == '_') {
        char cur[MAX_TEXT];
        Copy(cur, text_in);
        cur[lstrlenA(cur) - 1] = 0;
        Trim(cur);
        Copy(g_kb_field, cur);
        wsprintfA(g_kb_edit, "Edit, %s. Type with the keyboard, or pick letters with the d-pad and A", cur[0] ? cur : "blank");
        g_kb_opening = 0;
        LeaveCriticalSection(&g_lock);
        return;
    }
    if (!HasDollar(id) && n_in > 0 && text_in[n_in - 1] == '_' && lstrcmpA(text_in, "_")) {
        char say_kb[64];
        say_kb[0] = 0;
        KeyboardField(text_in, say_kb, sizeof say_kb);
        LeaveCriticalSection(&g_lock);
        // the runtime already said a character typed on the PC keyboard (only letters picked with the d-pad are ours);
        // deletions are always ours, since the add-on is what sees the field
        int deleted = StartsWith(say_kb, "deleted");
        if (say_kb[0] && (deleted || GetTickCount64() - g_ext_speak_at > 600)) Speak(say_kb);
        return;
    }
    if (g_prep && !digits && text[0] && PrepText(id, text)) {
        LeaveCriticalSection(&g_lock);
        return;
    }
    if (g_store && !digits && text[0]) {
        char say_store[MAX_TEXT * 3];
        say_store[0] = 0;
        int mine = StoreText(id, text, say_store, sizeof say_store);
        LeaveCriticalSection(&g_lock);
        if (say_store[0]) Speak(say_store);
        if (mine) return;
        EnterCriticalSection(&g_lock);
    }
    LeaveCriticalSection(&g_lock);
    // create champ ratings: a change redraws the points left (the rating itself is a bar)
    if (digits && g_batch == BATCH_CHANGE && !lstrcmpA(g_screen_id, "CREATEBOXERRATINGS") && lstrcmpA(text, "37") &&
        lstrcmpA(text, "39")) {
        EnterCriticalSection(&g_lock);
        if (g_batch == BATCH_CHANGE && g_items_n < MAX_BATCH) {
            wsprintfA(g_items[g_items_n++], lstrcmpA(text, "1") ? "%s points left" : "%s point left", text);
            g_quiet_at = GetTickCount64() + 200;
        }
        LeaveCriticalSection(&g_lock);
        return;
    }
    // a popup's CANCEL ($6) is one of its buttons, not the hint along the bottom (Profile manager's load popup)
    int popup_button = (g_popup_open || g_popup) && !lstrcmpA(id, "$6");
    if ((IsHintId(id) && !popup_button) || !text[0] || digits) return;
    // the corner pad's "CONFIG" label, drawn on many screens (My Gym, loading) without a number: not an item
    if (picker != PICK_CORNER && !lstrcmpA(id, "$814")) return;
    // values without a string ID (a typed name, "177 cm") count on create champ's description screens
    int plain_value = g_desc_screen && g_batch != BATCH_NONE && g_batch != BATCH_LOOSE;
    int tn = lstrlenA(text);
    // a popup's question can be built from a name ("FIGHT ERIC COLLINS?"); a reward is told in plain sentences
    if (g_popup_open && tn && text[tn - 1] == '?') plain_value = 1;
    // the on-screen keyboard's popup when it refuses a name: its message and OK are built, not from the string table
    // (the keyboard's own DONE and BACK, redrawn under it, are not the popup's)
    if (g_popup_open && fn2::KeyboardTypingOpen()) {
        if (HasDollar(id)) return;
        plain_value = 1;
    }
    // (at least five words, so a song title like "MANHOOD FEAT. O.G.B." is not one)
    int words = 1;
    for (const char* p = text; *p; p++) words += *p == ' ' && p[1] && p[1] != ' ';
    if ((!lstrcmpA(g_screen_id, "REWARDS") || !lstrcmpA(g_screen_id, "REWARDS2D")) && IsSentence(text) && words >= 5)
        plain_value = 1;
    if (g_storage && (g_batch == BATCH_SCREEN || g_batch == BATCH_MOVE)) plain_value = 1;
    // Profile manager: a loaded profile's slot shows its name (no string ID), drawn first when it is the focused row;
    // a move redraws the rows left and reached (the song titles are drawn with the screen, after its first row)
    int profile_row = !lstrcmpA(g_screen_id, "PROFILEMGR") && !HasDollar(id) &&
                      ((g_batch == BATCH_SCREEN && !g_screen_spoken) || g_batch == BATCH_MOVE);
    if (profile_row) plain_value = 1;
    if (!HasDollar(id) && !picker && !(g_trax && g_batch == BATCH_MOVE) && !plain_value) return;
    char say[MAX_TEXT * 3];
    say[0] = 0;
    EnterCriticalSection(&g_lock);
    ULONGLONG now = GetTickCount64();
    if (g_batch == BATCH_NONE) StartBatch(BATCH_LOOSE, 1500, say, sizeof(say));
    if (g_batch == BATCH_SCREEN && !lstrcmpA(g_screen_id, "CMSCHEDULE")) {
        if (!lstrcmpA(text, "ACCOUNT")) g_sched_acct = 1;
        else if (g_sched_acct && text[0] == '$' && g_sched_money_n < 2) lstrcpynA(g_sched_money[g_sched_money_n++], text, 32);
    }
    if (g_batch == BATCH_SCREEN) {
        if (g_picker && g_prev_n < MAX_BATCH && !InPrev(text)) Copy(g_prev[g_prev_n++], text);
        if (g_picker == PICK_LIST && g_arr_side >= 0 && (int)lstrlenA(g_arr_text[g_arr_side]) < MAX_TEXT)
            Append(g_arr_text[g_arr_side], sizeof g_arr_text[0], ". ", text);
        if (!HasDollar(id) && !profile_row) {
            // Storage: a profile's name drawn a second time is the highlighted one, said after the screen's name
            if (g_storage) {
                int seen = 0;
                for (int k = 0; k < g_storage_n; k++) seen |= !lstrcmpA(g_storage_names[k], text);
                if (!seen && g_storage_n < 16) lstrcpynA(g_storage_names[g_storage_n++], text, 64);
                if (seen && g_screen_spoken && !g_storage_said) {
                    g_storage_said = 1;
                    Copy(g_focus, text);
                    lstrcpynA(say, g_storage_intro, sizeof say);
                    Append(say, sizeof say, ". ", text);
                }
                LeaveCriticalSection(&g_lock);
                if (say[0]) Speak(say);
                return;
            }
            // a name on a picker screen: part of the first announcement only
            if (g_desc_screen) KeepScrId(id, text);
            LeaveCriticalSection(&g_lock);
            return;
        }
        g_scr_prev_new = g_scr_last_new;
        g_scr_last_new = !IsLabel(text);
        g_scr_last_rep = IsLabel(text) && lstrcmpA(text, g_scr_last);
        Copy(g_scr_prev, g_scr_last);
        Copy(g_scr_last, text);
        AddLabel(text);
        KeepScrId(id, text);
        // the first item is the focused one: say it with the title right away (skipping a header that repeats it).
        // A text built from several pieces ("1995 - $4614 1 $1414 20") is a header, read after that row
        // (quick training is said whole when its batch ends: FinishBatch)
        const int whole = !lstrcmpA(g_screen_id, "QUICKTRAINING");
        if (whole) {
        } else if (!g_screen_spoken && !g_desc_screen && !PlainId(id) && !profile_row) {
            if (lstrlenA(g_scr_info) < (int)sizeof(g_scr_info) - MAX_TEXT) Append(g_scr_info, sizeof g_scr_info, ". ", text);
        } else if (!g_screen_spoken && !g_desc_screen && lstrcmpiA(text, g_title)) {
            // the LAN rules screen draws its rows' labels in the movie's order, not the panel's: its first row (GAME
            // TYPE) is said by the highlight that follows, so only the screen's name here
            if (fn2::LanRulesMode()) lstrcpynA(say, "LAN rules", sizeof say);
            else wsprintfA(say, "%s. %s", g_title, text);
            if (g_scr_info[0]) Append(say, sizeof say, ". ", g_scr_info);
            if (g_storage) lstrcpynA(g_storage_intro, say, sizeof g_storage_intro);
            Copy(g_focus, text);
            g_screen_spoken = 1;
        }
        g_quiet_at = now + 400;
    } else if (picker == PICK_CORNER && (g_batch == BATCH_CHANGE || g_batch == BATCH_MOVE) && g_items_n &&
               !lstrcmpA(g_items[g_items_n - 1], text)) {
        // the corner screen draws its config text every frame: the same again does not hold the move open
    } else if (g_items_n < MAX_BATCH) {
        if (g_desc_screen && HasDollar(id)) KeepScrId(id, text);  // descriptions first drawn on a move
        Copy(g_items[g_items_n++], text);
        g_quiet_at = now + (g_batch == BATCH_LOOSE ? 300 : 200);
    }
    LeaveCriticalSection(&g_lock);
    if (say[0]) Speak(say);
}

namespace fn2::net {
bool RemoteMenuPress();  // netplay.cpp: the other LAN player moved this menu
}

// ---- in-fight menus (pause, end of fight): built by the game, not by the menu scripts. Each item is its own object
// whose label comes from the game's string table; the items of one menu are built together ----
static char g_game_title[MAX_TEXT];
static char g_game_say[MAX_TEXT * 3];
static ULONGLONG g_game_at;

void MenuOnGameTitle(const char* text) {
    EnterCriticalSection(&g_lock);
    Copy(g_game_title, text);
    LeaveCriticalSection(&g_lock);
}

void MenuOnGameItem(const char* text) {
    EnterCriticalSection(&g_lock);
    if (!g_game_at) {
        g_game_say[0] = 0;
        if (g_game_title[0]) Append(g_game_say, sizeof(g_game_say), "", g_game_title);
        g_game_title[0] = 0;
    }
    Append(g_game_say, sizeof(g_game_say), ". ", text);
    g_game_at = GetTickCount64() + 300;
    LeaveCriticalSection(&g_lock);
}

// called every 30 ms: finishes a batch once its texts have stopped arriving
void MenuTick(void) {
    char say[MAX_TEXT * 3];
    say[0] = 0;
    EnterCriticalSection(&g_lock);
    ULONGLONG now = GetTickCount64();
    if (g_help_at && now >= g_help_at) {
        g_help_at = 0;
        if (g_help_say[0]) {
            lstrcpynA(say, g_help_say, sizeof say);
            LeaveCriticalSection(&g_lock);
            Speak(say);
            return;
        }
    }
    if (g_prep_due && now >= g_prep_due) {
        g_prep_due = 0;
        PrepSay(say, sizeof say);
        if (say[0] && !fn2::net::RemoteMenuPress()) {
            LeaveCriticalSection(&g_lock);
            Speak(say);
            return;
        }
    }
    if (g_kb_at && now >= g_kb_at) {
        g_kb_at = 0;
        if (g_kb_new[0]) {
            Copy(g_kb_focus, g_kb_new);
            KeyName(g_kb_new, say, sizeof say);
            g_kb_new[0] = 0;
            LeaveCriticalSection(&g_lock);
            Speak(say);
            return;
        }
    }
    if (g_game_at && now >= g_game_at) {
        lstrcpynA(say, g_game_say, sizeof(say));
        g_game_at = 0;
        LeaveCriticalSection(&g_lock);
        Speak(say);
        return;
    }
    if (g_batch != BATCH_NONE && ((g_quiet_at && now >= g_quiet_at) || now >= g_give_up)) {
        const int batch = g_batch;
        FinishBatch(say, sizeof(say));
        // in a LAN fight, the other player's moves and changes on menus are theirs to hear
        if ((batch == BATCH_MOVE || batch == BATCH_CHANGE) && fn2::net::RemoteMenuPress()) say[0] = 0;
    }
    if (!say[0] && g_batch == BATCH_NONE) SliderSay(say, sizeof say, now);
    if (g_kb_edit[0] && g_batch == BATCH_NONE) {
        lstrcpynA(say, g_kb_edit, sizeof say);  // said in place of the keys the keyboard drew when it opened
        g_kb_edit[0] = 0;
    }
    LeaveCriticalSection(&g_lock);
    if (say[0]) Speak(say);
}
