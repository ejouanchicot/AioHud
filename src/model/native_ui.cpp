// native_ui.cpp -- hide / offset the client's own windows. See native_ui.h for the two placement paths and
// docs/game-data/native-windows.md for every offset below and how each was proven (2026-11-15).
#include "model/native_ui.h"
#include "model/ui_config.h"
#include "model/ffximain_rva.h"
#include "model/zones.h"         // zone_name : the door's zone page
#include "model/party_state.h"   // job_abbr : Change Jobs' log   // FM_MENU_PTR : the menu manager sits 0x54 before the focused-menu slot
#include "model/game_mem.h"       // ffximain_base
#include "model/paths.h"          // plugin_path : the crash-recovery file
#include "model/native_ui_undo.h" // the crash-recovery files, one per client (audit R4)
#include "model/xy_write.h"
#include "model/hook_relay.h"     // the hooks : a permanent relay switched by one atomic write (audit R1)       // X and Y written as one change : a refused Y puts X back (audit R8)
#include "model/chat_log.h"       // chat_seed_line / chat_seed_end : the client's own log, replayed at load
#include "model/item_text.h"      // item_text_detail::decode : the item card page 2
#include "model/map_dat.h"        // dat_resolve_path / dat_read_file : the client's d_msg files (Job Points' texts)
#include "windower.h"
#include "windower_debug.h"
#include <windows.h>
#include <intrin.h>        // _ReturnAddress (NUIDIAG)
#include <cstdio>
#include <cstring>

namespace aio {
void worn_sig_refresh();   // the worn pieces' signatures (below)
void sig_resolve();        // ... and a card's item, any bag (below)

using windower::u32;
using windower::valid_ptr;
using windower::safe_read;

u32 aob_masked(const char* pat);   // below : a masked, unique AOB in FFXiMain
bool jobs_read(NativeJobs& J);      // below : the Job / Master Levels
u32 menu_event_fn();                // below : the client's menu event function (found by signature) -- the trade's lines hook it

bool gen_skip_name(const char* n);   // below (GEN_SKIP : the windows a module reads -- never the learned rule's)
namespace {

// ---- the client's structures (FFXiMain, proven on the 2026-11-15 client) ----------------------------------------
const u32 MGR_BEFORE_MENU_SLOT = 0x54;   // manager = &focused-menu slot - 0x54
const u32 MGR_OPEN_LIST  = 0x00;         // list of OPEN menu objects   (FUN_05DBDB20 find-open-by-name)
const u32 MGR_DEF_LIST   = 0x1C;         // list of every loaded DEFINITION (FUN_05DBDF40 find-def-by-name)
const u32 NODE_NEXT = 0x00, NODE_VAL = 0x10;
const u32 DEF_LAYOUT = 0x08, DEF_TAG = 0x46, DEF_NAME = 0x4E;   // layout = *(def+8), record = *layout
const u32 REC_X = 0x02, REC_Y = 0x04, REC_ANCHOR = 0x13;        // 512x448 virtual screen, anchor 1 right / 2 bottom
const u32 OBJ_DEF = 0x04, OBJ_HANDLER = 0x0C, OBJ_RECT = 0x3A, OBJ_CLOSING = 0x6E;
const int HIDE_DY = 3000;                // a hidden window is parked this far below its place (screen px)

typedef void (__thiscall* SetRectFn)(u32 self, int x, int y, int w, int h, u32 a6, int keepKids, int a8);
typedef void (__thiscall* MoveToFn)(u32 self, int x, int y);
typedef void (__thiscall* HandlerFn)(u32 self);

// ---- guarded little readers / writers (a bad pointer degrades to "nothing", rule 5) ----
bool rd16(u32 a, short& v)  { __try { v = *(const short*)a; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool rd8 (u32 a, unsigned char& v) { __try { v = *(const unsigned char*)a; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool wr16(u32 a, short v)   { __try { *(short*)a = v; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
// A window record's X then Y as ONE change (model/xy_write.h, audit R8) ; every outcome but XY_OK is logged, at most one
// line per 5 s with the running count -- a record that refuses every frame must show as repeating, not as once.
int wr_xy(u32 rec, short x, short y, short oldX, const char* who) {
    const int rc = write_xy([](unsigned a, short v) { return wr16(a, v); }, rec + REC_X, rec + REC_Y, x, y, oldX);
    if (rc != XY_OK) {
        static unsigned s_n = 0, s_next = 0; ++s_n;
        const unsigned now = GetTickCount();
        if (s_n == 1 || (int)(now - s_next) >= 0) { s_next = now + 5000;
            windower::debug::log("NATIVEUI '%s' record %08X : move to %d,%d -- %s (%u such write(s) this session)", who, rec, x, y, xy_write_name(rc), s_n); }
    }
    return rc;
}
bool rdname(u32 def, char out[9]) {
    memset(out, 0, 9);
    __try {
        if (memcmp((const void*)(def + DEF_TAG), "menu    ", 8)) return false;   // not a menu definition
        memcpy(out, (const void*)(def + DEF_NAME), 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    for (int i = 7; i >= 0 && out[i] == ' '; --i) out[i] = 0;                    // "inline  " -> "inline"
    return out[0] != 0;
}
u32 layout_rec(u32 def) {
    u32 lay = 0, rec = 0;
    if (!safe_read(def + DEF_LAYOUT, &lay) || !valid_ptr(lay) || !safe_read(lay, &rec) || !valid_ptr(rec)) return 0;
    return rec;
}

// ---- which windows belong to which option ----
bool in_list(const char* n, const char* const* L) { for (; *L; ++L) if (!strcmp(n, *L)) return true; return false; }
// ptw0..ptw6 are partywin's SIZE VARIANTS (0..6 members) : at each join / leave the client switches the open party
// window's frame to ptw<count>'s RECORD (FUN_05545290 -> FUN_0545BD80 -> the setter, never the hooked move-to), so an
// unshifted ptwN put the hidden window back on screen until heal_hud caught it -- the "it pops for a second when someone
// joins" of 2026-11-17. Shifted with partywin, the switch lands parked. (docs/notes/re-2026-11-25/job-equip-storage-menus.md)
// + the client's own HP / MP / TP gauge (gaugewin, shown ENGAGED) and its Casting Time gauge (casttime, while casting) :
// top-left, 16,48 -- AioHUD's party box shows both (Gab 2026-11-27, measured live 2026-11-28)
const char* const PARTY_W[] = { "partywin", "targetwi", "ptw0", "ptw1", "ptw2", "ptw3", "ptw4", "ptw5", "ptw6", "gaugewin", "casttime", 0 };
const char* const ALLY_W[]  = { "raid1", "raid2", 0 };
const char* const CHAT_W[]  = { "logwindo", "logwin2", "fulllog", "spoolmsg", "splmsg2", "eventlog", "log8", "rem1line", "rem2line", "rem3line", 0 };
const char* const HELP_W[]  = { "helpwind", "titlewin", 0 };
const char* const COST_W[]  = { "subwindo", 0 };
const char* const NET_W[]   = { "netstat", "polwindo", 0 };
const char* const BUFF_W[]  = { "buff", 0 };                                             // your status icons (NU_BUFF)
const char* const MACRO_W[] = { "mcr1pall", "mcr2pall", "mcr1long", "mcr2long", 0 };   // the macro bar (NU_MACRO) : placed by code (move-to, hooked)
const char* const TRADE_W[] = { "trade", "gift", "handover", 0 };                      // the player / NPC trade (NU_TRADE) : records only
extern NativeTopBar g_tb;   // the top bar (below) : confyn's question
const char* const DIALOG_W[] = { "comyn", "confyn", "merityn", "resyn", "resynus", "resynde", "resynfr", "shopbuy", "shopsell", 0 };   // the Yes / No confirms (NU_DIALOG)
const char* const ACT_SUB_W[] = { "magselec", "abiselec", "chatctrl", 0 };
const char* const ACT_LIST_W[] = { "magic", "ability", "mount", 0 };                   // the lists AioHUD redraws (NU_ACT)   // the action menu's submenus AioHUD redraws (NU_ACT)
const char* const NPC_W[]   = { "rem4line", "rem4li2", "query", 0 };
bool g_profDataOk = false;   // the Profile's data reads (read_profile_mem) : AioHUD may draw it, so park the client's
bool g_jobsOurs = false;     // Job / Master Levels read -> AioHUD draws them : desired_offset parks their records
bool g_persDataOk = false;   // the stat panels' data reads (read_persona_mem) : same rule for `persona` / `level`
bool g_skillsOkRule = false; // the skill array reads : same rule for `btlskill` / `mgcskill` (mirrors g_skillsOk)
extern bool g_eqRule;
bool g_eqUp = false;        // AioHUD draws the Equipment screen (the item cards' rule)       // the equipment reads : `equip` born parked (defined with g_equip)
extern bool g_mcatRule;     // the merit list reads : `meritinf` born parked (defined with g_mcat)
bool g_faithRule = false;   // the faith points read : `fp_info` (Alter Ego's points) is born parked, as levmeri2
bool g_jpRule = false;       // the JP mirror reads : `levmeri2` (Job Points' CP / JP) is born parked -- its numbers are drawn
                             // where it opened, so a park after the fact left them on screen (2026-11-18)
extern NativeRegion g_rg;    // defined below (Region Info) : its panels are born parked only under the map
extern NativeTrade g_trade;  // defined below (the player trade) : its Current Gil is born parked
DWORD g_tradeBornMs = 0;     // when `trade` was born : the `money` box born with it, before trade_poll sees it
extern NativeShop g_shop;   // (defined with the shop, below : its owner tells your bazaar's price box)
bool g_shopMainUp = false;   // shop_poll : a shop's entry menu is up (shopmain, guildsho, bazaar) : its list and `money` born parked
bool g_shopUp = false;       // shop_poll : a shop's LIST is ours : its item card and quantity born parked (a new `iteminfo` per row)
bool g_inspUp = false;       // inspect_poll : a player's Check is ours : its item card born parked (a new `iteminfo` per slot)
bool g_lootUp = false;       // loot_poll : the Treasure list is ours : its item card born parked
bool g_dlvUp = false;        // dlv_poll : a delivery box is ours : its item card born parked (a new `iteminfo` per slot)
bool g_mogPostUp = false;    // mog_poll : `mogpost` (Receive / Send) is up -- the box it opens comes with `money`, BORN first
const char* const MOG_W[] = { "myroom", "mogext", "storage", "storage2", "mogcont", "itmstora", "itmsortw", "mogpost", "jobchang", "bankmenu", "rmlo1", "rmlo2", "rmlo4", "mogdoor", 0 };   // the Mog House's menus (NU_NPC)
const char* const JOBSEL_W[] = { "jobcselu", 0 };
// the AUCTION HOUSE : the counter is up (auc1), its menus read through their help lines
bool g_aucUp = false, g_aucNot = false;
bool g_genListUp = false;   // gen_poll : a generic list with items is AioHUD's -- its item card born parked
// the generic engine LEARNS (2026-11-21) : a window it drew once is remembered (<plugin>\AioHud\data\gen_learned.txt) and born
// parked from then on -- no frame of the client's window. Rule 10 : learned but not drawn for 5 s -> refused for the
// session (logged) and the rescue pass brings the client's back.
char g_genLearn[96][9]; int g_genLearnN = -1; char g_genRefused[32][9]; int g_genRefusedN = 0;
void gen_learn_load() {
    if (g_genLearnN >= 0) return; g_genLearnN = 0;
    char p[MAX_PATH]; plugin_path(p, sizeof(p), "data\\gen_learned.txt");
    FILE* f = fopen(p, "r"); if (!f) return;
    char line[32]; while (g_genLearnN < 96 && fgets(line, sizeof(line), f)) { int n = 0; while (line[n] && line[n] != '\n' && line[n] != '\r' && n < 8) ++n; if (n < 2) continue; memcpy(g_genLearn[g_genLearnN], line, (size_t)n); g_genLearn[g_genLearnN][n] = 0; ++g_genLearnN; }
    fclose(f);
}
bool gen_learned(const char* n) {
    gen_learn_load();
    for (int i = 0; i < g_genRefusedN; ++i) if (!strcmp(g_genRefused[i], n)) return false;
    for (int i = 0; i < g_genLearnN; ++i) if (!strcmp(g_genLearn[i], n)) return true;
    return false;
}
void gen_learn(const char* n) {
    gen_learn_load(); if (!n || !n[0] || g_genLearnN >= 96) return;
    for (int i = 0; i < g_genLearnN; ++i) if (!strcmp(g_genLearn[i], n)) return;
    memcpy(g_genLearn[g_genLearnN++], n, 9);
    char p[MAX_PATH]; plugin_path(p, sizeof(p), "data\\gen_learned.txt");
    FILE* f = fopen(p, "a"); if (f) { fprintf(f, "%s\n", n); fclose(f); }
    windower::debug::log("NATIVEUI generic : '%s' learned -- born parked from its next opening%s", n, f ? "" : " (the file NOT written : this session only)");
}
void gen_refuse(const char* n) {
    for (int i = 0; i < g_genRefusedN; ++i) if (!strcmp(g_genRefused[i], n)) return;
    if (g_genRefusedN < 32) memcpy(g_genRefused[g_genRefusedN++], n, 9);
    windower::debug::log("NATIVEUI generic : '%s' learned but NOT drawn for 5 s -- refused this session, the client's window comes back", n);
}
// an auction menu : auc* (not its lists) ; a sort ("...sort") only while the counter is up
static bool auc_menu_name(const char* n) {
    if (!strncmp(n, "auc", 3)) return strcmp(n, "auclist") && strcmp(n, "auchisto");
    const size_t l = strlen(n); return g_aucUp && l > 4 && !strcmp(n + l - 4, "sort");
}
static int auc_tier(const char* n) {                // auc1 < auc2 < a category < auc3 < a sort
    if (!strcmp(n, "auc1")) return 0; if (!strcmp(n, "auc2")) return 1; if (!strcmp(n, "auc3")) return 3;
    return strncmp(n, "auc", 3) ? 4 : 2;
}
// Rule 10 for the BORN-PARKED windows below : a window parked at birth counts as ours, so the rescue pass never brings it
// back -- if its reader cannot read it, the client's must come back. Present-but-unread for 30 polls -> the flag stops the
// rule (logged) ; `inspect` in its mannequin mode is not ours at once.
bool g_shopNot = false, g_inspNot = false, g_lootNot = false, g_mogNot = false, g_jsNot = false;
static bool born_guard(bool present, bool read, int& bad, bool& notOurs, const char* what) {
    if (!present || read) { bad = 0; if (!present) notOurs = false; return notOurs; }
    if (++bad == 30 && !notOurs) { notOurs = true; windower::debug::log("NATIVEUI %s : open but UNREADABLE for 30 frames -- the client's own window is given back", what); }
    return notOurs;
}
DWORD g_rgMapBornMs = 0;    // when cnqframe was born : its panels born in the same moment, before region_poll sees it open
const char* const MAIN_W[]  = { "menuwind", "socialme", 0 };                  // the main menu's two pages (NU_MAIN)
const char* const MAIN_SUB_W[] = { "mgcmenu", "statcom2", "ut_menu", "fe_main", "merit1", "merit2", "merit3", "mnstorag", "mcrmogc", "iuse", "cmbmenu", "cmbhwin", "abimenu", "prty1", "prty2", "prty3", "prty7", "prty4", "prty8", "prty5us", "alarm",
    "searchma", "scsibori", "searchjo", "searchna", "searchra", "searchle", "scchar", "scmlev", "comgenre", "sccompar", "sccomite", "sccomls", "scname",
    "link1", "link2", "link3", "link4", "link13", "link7", "link8", "link9", "link10", "region", 0 };   // later = opened over the earlier ones      // what it opens that AioHUD redraws (NU_MAIN) : Magic's categories, Status's list, Status -> Unity's (opened OVER statcom2 : listed after it, it wins)
const char* const MAIN_SORT_W[] = { "mgcsortw", "blusortw", "itmsort2", "abisortw", 0 };               // the spell list's sort options (NU_MAIN) ; Blue Magic's has a 3rd row
const char* const MAIN_YN_W[] = { "sortyn", 0 };                               // Auto-sort's Yes / No (parked by inv-style code, not by name)          // the NPC windows AioHUD redraws (NU_NPC)
const char* const INPUT_W[] = { "inline", "inlink", "inparty", "intell", "inshout", "insay", "msgline", "passinpu", "log1", 0 };

// the offset a window SHOULD carry under the current config
void desired_offset(const char* n, short ox, short oy, unsigned char anc, int hide, int mdx, int mdy, int& dx, int& dy) {
    dx = dy = 0;
    if ((hide & NU_PARTY) && in_list(n, PARTY_W)) { dy = HIDE_DY; return; }
    if ((hide & NU_ALLY)  && in_list(n, ALLY_W))  { dy = HIDE_DY; return; }
    if ((hide & NU_CHAT)  && in_list(n, CHAT_W))  { dy = HIDE_DY; return; }
    if ((hide & NU_HELP)  && in_list(n, HELP_W))  { dy = HIDE_DY; return; }
    if ((hide & NU_COST)  && in_list(n, COST_W))  { dy = HIDE_DY; return; }
    if ((hide & NU_NET)   && in_list(n, NET_W))   { dy = HIDE_DY; return; }
    if ((hide & NU_BUFF)  && in_list(n, BUFF_W))  { dy = HIDE_DY; return; }
    if ((hide & NU_MACRO) && in_list(n, MACRO_W)) { dy = HIDE_DY; return; }
    if ((hide & NU_TRADE) && in_list(n, TRADE_W)) { if (!strcmp(n, "trade") || !strcmp(n, "handover")) g_tradeBornMs = GetTickCount() | 1; dy = HIDE_DY; return; }
    if ((hide & NU_DIALOG) && in_list(n, DIALOG_W) && (strcmp(n, "confyn") || g_tb.ok)) { dy = HIDE_DY; return; }   // BORN parked : AioHUD draws every confirm (confyn : read off the top bar -- only while it reads)
    // the trade's Current Gil (`money`) draws its digits WHERE IT OPENED and does not follow a later park (2026-11-20 :
    // "on voit les chiffres de gil ... ceux du jeu") : BORN parked while a trade is up (or `trade` was born a moment ago)
    if ((hide & NU_TRADE) && !strcmp(n, "money") && (g_trade.open || (g_tradeBornMs && GetTickCount() - g_tradeBornMs < 1000))) { dy = HIDE_DY; return; }
    // ... and while it is up, its count / gil fields and the item card BORN parked : parked a frame later (by the trade's
    // own list), they flashed on screen when an item was picked (2026-11-28 : "la fenetre du jeu flash subtilement")
    if ((hide & NU_TRADE) && g_trade.open && (!strcmp(n, "itemctrl") || !strcmp(n, "moneyctr") || !strcmp(n, "iteminfo"))) { dy = HIDE_DY; return; }
    // actionm1..actiom10 : playermo's SIZE VARIANTS (1..10 rows) -- the same switch as partywin's ptwN at each row-count
    // change (engage, a drop adds Treasure : 0x0546CA44), so they carry playermo's park (gauges-system-map-commands.md s.4.1)
    if ((hide & NU_ACT)   && (!strcmp(n, "playermo") || !strncmp(n, "actionm", 7) || !strcmp(n, "actiom10") || in_list(n, ACT_SUB_W) || in_list(n, ACT_LIST_W))) { dy = HIDE_DY; return; }
    // the NPC SHOP : Buy / Sell, then its list and its Current Gil born parked (the client RESIZES `shop` once it is up and
    // `money` draws where it was born : shops-re s.7, the trade's lesson) -- only under an NPC shop's menu (the bazaar and
    // the guild shops reuse `shop` : the client's)
    if ((hide & NU_NPC) && !g_shopNot && (!strcmp(n, "shopmain") || !strcmp(n, "guildsho") || !strcmp(n, "bazaar") || (g_shopMainUp && (!strcmp(n, "shop") || !strcmp(n, "money") || (g_shop.owner == 4 && !strcmp(n, "moneyctr")))))) { dy = HIDE_DY; return; }
    // ... and, its list up, the item card the client opens ANEW at each row (2026-11-21, a guild : "la description des
    // articles derriere pop en flash") and the quantity : born parked, as Equipment's cards
    if ((hide & NU_NPC) && g_shopUp && (!strcmp(n, "iteminfo") || !strcmp(n, "itemctrl"))) { dy = HIDE_DY; return; }
    if ((hide & NU_ACT) && g_inspUp && (!strcmp(n, "iteminfo") || !strcmp(n, "comment"))) { dy = HIDE_DY; return; }   // Check : its card, the target's comment
    if ((hide & NU_ACT) && !g_inspNot && !strcmp(n, "inspect")) { dy = HIDE_DY; return; }
    if ((hide & NU_NPC) && !g_mogNot && in_list(n, MOG_W) && strcmp(n, "mogdoor")) { dy = HIDE_DY; return; }   // (the door : parked once read)
    if ((hide & NU_NPC) && !g_jsNot && in_list(n, JOBSEL_W)) { dy = HIDE_DY; return; }   // Change Jobs : the job grid
    // the AUCTION HOUSE : its labelled menus and its two lists always ; while the counter is up, the item card, the price
    // typed, Current Gil, the inventory (Sell) -- each drawn by AioHUD (an unlabelled menu stays the client's)
    if ((hide & NU_NPC) && !g_aucNot && (auc_menu_name(n) || !strcmp(n, "auclist") || !strcmp(n, "auchisto")
        || (g_aucUp && (!strcmp(n, "iteminfo") || !strcmp(n, "moneyctr") || !strcmp(n, "money") || !strcmp(n, "inventor"))))) { dy = HIDE_DY; return; }
    if ((hide & NU_NPC) && g_dlvUp && !strcmp(n, "iteminfo")) { dy = HIDE_DY; return; }
    if ((hide & NU_NPC) && g_genListUp && !strcmp(n, "iteminfo")) { dy = HIDE_DY; return; }   // a generic list's item card
    // the delivery box's Current Gil : born parked (it draws its digits where it is born : 2026-11-21, "les gils reste affiche")
    if ((hide & NU_NPC) && (g_dlvUp || g_mogPostUp) && !strcmp(n, "money")) { dy = HIDE_DY; return; }
    if ((hide & NU_NPC) && g_dlvUp && (!strcmp(n, "moneyctr") || !strcmp(n, "itemctrl"))) { dy = HIDE_DY; return; }   // the gil to send, a count (2026-11-21 : "la saisie des gils ouvre la box du jeu")   // the Mog House's menus (unread : the rescue pass brings one back)
    // Treasure : the list and Pass all born parked (a read failure : the rescue pass brings them back) ; its card once ours
    if ((hide & NU_ACT) && !g_lootNot && (!strcmp(n, "loot") || !strcmp(n, "lnowin") || !strcmp(n, "lootope") || (g_lootUp && !strcmp(n, "iteminfo")))) { dy = HIDE_DY; return; }   // Check : born parked (a mannequin, not ours, is brought back by the rescue pass)
    if ((hide & NU_NPC)   && in_list(n, NPC_W)) { dy = HIDE_DY; return; }
    if ((hide & NU_NPC) && gen_learned(n) && !gen_skip_name(n)) { dy = HIDE_DY; return; }   // (a module's window : never the learned rule's)   // the generic engine drew it before : born parked
    if ((hide & NU_MAIN)  && (in_list(n, MAIN_W) || in_list(n, MAIN_SUB_W) || in_list(n, MAIN_SORT_W))) { dy = HIDE_DY; return; }
    // Status -> Profile : BORN parked (its record) -- its flag, rank bar and icons are drawn where it OPENED and do not
    // follow a later move (2026-11-18, "plein d'elements sont toujours la, la barre, l'icone") ; only while its data
    // reads (g_profDataOk), else the client's own panel stays
    if ((hide & NU_MAIN)  && g_profDataOk && !strcmp(n, "profile")) { dy = HIDE_DY; return; }
    // Region Info's panels (the points, the overview, a region's detail) : AioHUD draws them -- BORN parked, else the one
    // the client opens on each hover shows for the frames before it is moved (user 2026-11-19 "ca pop le temps de se replacer")
    // Only under AioHUD's map (cnqframe up, or born just before them this frame) : one opened anywhere else stays the client's
    if ((hide & NU_MAIN) && !strcmp(n, "cnqframe")) g_rgMapBornMs = GetTickCount() | 1;
    { static const char* const RG_BORN[] = { "conq3pts", "imperial", "allied", "colopoin", "conq6sta", "beseige1", "campresu", "conquer1", "beseige2", "camparea", "colorank", 0 };
      const bool mapUp = g_rg.open || (g_rgMapBornMs && GetTickCount() - g_rgMapBornMs < 1000);
      if ((hide & NU_MAIN) && mapUp && in_list(n, RG_BORN)) { dy = HIDE_DY; return; } }
    // Status's stat panels : the same (born parked, only while their data reads)
    if ((hide & NU_MAIN)  && g_persDataOk && (!strcmp(n, "persona") || !strcmp(n, "level"))) { dy = HIDE_DY; return; }
    // Job / Master Levels : born parked too. The client re-places masterle by code EVERY frame (move-to) : a park after
    // the fact was undone at once, the client's list showing between Status and AioHUD's panel (a tester 2026-11-28 ;
    // re-seen at UI scale 1.0, 2026-11-29 : 20 parks in a row, each read back on screen). The record's offset follows it.
    if ((hide & NU_MAIN)  && g_jobsOurs && (!strcmp(n, "joblevel") || !strcmp(n, "masterle"))) { dy = HIDE_DY; return; }
    if ((hide & NU_MAIN)  && g_jpRule && !strcmp(n, "levmeri2")) { dy = HIDE_DY; return; }
    if ((hide & NU_MAIN)  && g_faithRule && !strcmp(n, "fp_info")) { dy = HIDE_DY; return; }
    if ((hide & NU_MAIN)  && g_mcatRule && !strcmp(n, "meritinf")) { dy = HIDE_DY; return; }
    if ((hide & NU_MAIN)  && g_eqRule && (!strcmp(n, "equip") || !strcmp(n, "mcresed"))) { dy = HIDE_DY; return; }
    // while AioHUD draws the Equipment screen, the client's item cards : it re-places them at every item and every page
    // (Y / numpad -), and a park after the fact let them show for a frame each time (2026-11-18, "ca fait pop les
    // vieilles box") -- the record's offset makes the move-to hook put them away as they are placed
    if ((hide & NU_MAIN)  && g_eqUp && (!strcmp(n, "iteminfo") || !strcmp(n, "itemxinf"))) { dy = HIDE_DY; return; }
    if ((hide & NU_MAIN)  && g_skillsOkRule && (!strcmp(n, "btlskill") || !strcmp(n, "mgcskill") || !strcmp(n, "trdskill"))) { dy = HIDE_DY; return; }
    // the HUD-like windows never follow the MENUS offset -- they have their own option above
    if (in_list(n, PARTY_W) || in_list(n, ALLY_W) || in_list(n, CHAT_W) || in_list(n, COST_W) || in_list(n, NET_W) || in_list(n, INPUT_W)) return;
    if (ox == 0 && oy == 0 && anc == 0) return;   // frames the client places by CODE (mapframe, cnqframe...)
    dx = mdx; dy = mdy;
}

// ---- one entry per layout RECORD we know (a record can be shared ; keying on it never shifts one twice) ----
struct Entry { u32 rec, def; char name[9]; short ox, oy; unsigned char anc; short ax, ay; bool alive; };

// ---- the INPUT LINE docked under AioHUD's chat box (UiConfig::chDock) ----
// Records are in the client's UI units, not backbuffer px : the UI is scaled (2560x1400 backbuffer, a 929-high UI
// on 2026-11-15). The UI screen size is the pair of shorts at manager+0x80 (lo W, hi H) -- what the client's own
// re-layout reads (FUN_05D7A820). A record's place on that screen : x (+ W-512 when anchored right), y (+ H-448
// when anchored bottom). Target = the chat box's bottom-left, or its top-left minus the line's height when the line
// would leave the screen below it.
struct Dock { bool on; int tx, ty, tyAbove; int W, H; };
Dock g_dock = { false, 0, 0, 0, 0, 0 };
void dock_compute(u32 mgr) {
    const UiConfig& c = ui_config();
    g_dock.on = false;
    const float* R = c.chDockRect;
    // docked under the box : mode 1, and mode 2 whenever the client's text cannot be read (never type blind)
    const bool dockMode = c.chDock == 1 || (c.chDock == 2 && c.chInputOk == 0);
    if (!dockMode || !c.chShow[0] || R[2] <= 0.0f || R[4] <= 0.0f || R[5] <= 0.0f) return;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return;
    const int W = (short)(wh & 0xFFFF), H = (short)(wh >> 16);
    if (W < 320 || H < 240 || W > 8000 || H > 8000) return;               // not a screen size : leave the line alone
    const float sx = (float)W / R[4], sy = (float)H / R[5];               // backbuffer px -> UI units
    g_dock.on = true; g_dock.W = W; g_dock.H = H;
    g_dock.tx = (int)(R[0] * sx + 0.5f);
    g_dock.ty = (int)((R[1] + R[3]) * sy + 0.5f) + 2;
    g_dock.tyAbove = (int)(R[1] * sy + 0.5f) - 2;                         // minus the line's own height, per window
}
bool dock_offset(const Entry& e, int& dx, int& dy) {
    // mode 2 (the line drawn INSIDE the chat box) : the client's own `inline` is parked off-screen while its text reads
    const UiConfig& c = ui_config();
    if (c.chDock == 2 && c.chShow[0] && c.chInputOk != 0 && !strcmp(e.name, "inline")) { dx = 0; dy = HIDE_DY; return true; }
    if (!g_dock.on || !in_list(e.name, INPUT_W) || !strcmp(e.name, "passinpu")) return false;
    const int nx = e.ox + ((e.anc & 1) ? g_dock.W - 512 : 0), ny = e.oy + ((e.anc & 2) ? g_dock.H - 448 : 0);
    short h = 22; rd16(e.rec + 0x0C, h); if (h <= 0 || h > 200) h = 22;
    int ty = g_dock.ty; if (ty + h > g_dock.H) ty = g_dock.tyAbove - h;   // no room below : above the box
    dx = g_dock.tx - nx; dy = ty - ny;
    return true;
}
Entry g_e[768]; int g_eN = 0;
bool  g_anyApplied = false;

// ---- the ACTION menu mirror (NU_ACT) ----
// If its rows stop reading while the client's menu is parked off-screen, the player would see NO menu at all : after
// 3 bad frames the client's own menu comes back (g_actFail), and goes away again after 5 s of good reads.
NativeEntryMenu g_sub;
NativeChatInfo  g_chat;
NativeList      g_list;
NativeMenu g_act; bool g_actFail = false; int g_actBad = 0; DWORD g_actGoodSince = 0;
u32 g_actObj = 0;          // the playermo object of the last good read (re-read before any call into the client)
// the same fallback for the NPC windows : an NPC window open but unreadable 3 frames -> the client's own come back
NativeNpc g_npc; bool g_npcFail = false; int g_npcBad = 0; DWORD g_npcGoodSince = 0;
// and for the MAIN menu
NativeEntryMenu g_mainM, g_mainSub, g_mainSort, g_mainYn; bool g_mainFail = false;
extern NativeMacroBooks g_mbk;   // the macro book list (macro_books_poll, below)
extern NativeMacroEdit g_med;    // the macro editor (macro_edit_poll, below)
extern NativeEquipSets g_es;     // the equipment set list (equip_sets_poll, below)
extern NativeCfgFilter g_cff;    // Config's filter lists (cfg_filter_poll, below)
extern NativeMap g_map;          // the map (map_poll, below)
extern NativeFriends g_frl;       // the friend list (friends_poll, below)
extern NativeOlstat g_ols;        // the online status (olstat_poll, below)
bool g_mainNative = false;   // a main-menu child the client keeps drawing, in the main menu's place (main_poll)
NativeTopBar g_tb; bool g_tbFail = false;                                               // the top bar (titlewin + helpwind)
NativeMacro g_mc; bool g_mcFail = false;                                                // the macro bar
NativeNet g_net; bool g_nsFail = false;                                                 // the connection box (netstat)
NativeShop g_shop;                                                                        // the NPC shop (shop_poll)
NativeInspect g_insp;                                                                     // a player's Check (inspect_poll)
NativeLoot g_loot;                                                                        // Treasure (loot_poll)
NativeMogMenus g_mog;
// a Mog House storage's sort options are up (itmsortw) : its Yes / No (sortyn) is AioHUD's too (2026-11-22 : "il reste des yes no")
static bool mog_sort_open() { for (int i = 0; i < g_mog.n; ++i) if (!strcmp(g_mog.m[i].name, "itmsortw")) return true; return false; }                                                                     // the Mog House's menus (mog_poll)
NativeDelivery g_dlv;                                                                     // the delivery box (dlv_poll)
NativeJobSel g_js;                                                                        // Change Jobs' grid (jobsel_poll)
NativeRoomList g_room; bool g_roomNot = false;                                            // Remodel's styles (room_poll)
NativeAuction g_auc;                                                                      // the auction house (auc_poll)
NativeGenMenus g_gen;                                                                     // the generic engine's menus (gen_poll)
const char* const POST1_W[] = { "post1", 0 }; const char* const POST2_W[] = { "post2", 0 };
const char* const DELIV_W[] = { "delivery", 0 }; const char* const STRDL_W[] = { "stringdl", 0 };
const char* const LOOT_W[] = { "loot", 0 };
const char* const LOOTOPE_W[] = { "lootope", 0 };
const char* const LNOWIN_W[] = { "lnowin", 0 };
const char* const INSPECT_W[] = { "inspect", 0 };
const char* const SHOPMAIN_W[] = { "shopmain", 0 };
const char* const GUILDSHO_W[] = { "guildsho", 0 };
const char* const BAZAAR_W[] = { "bazaar", 0 };
const char* const* const SHOP_OWNER_W[3] = { SHOPMAIN_W, GUILDSHO_W, BAZAAR_W };   // owners 1, 2, 4
NativeTrade g_trade; bool g_trFail = false;                                             // the player trade
NativeDialog g_dlg; bool g_dlgFail = false; u32 g_dlgObj = 0;                           // the Yes / No confirms (+ the open one's window, the driver)
NativeProfile g_prof;
NativePanel g_persona, g_levelW; PersonaMem g_persData;
NativePanel g_jobW, g_mlW; NativeJobs g_jobs;   // (g_jobsOurs : above, desired_offset reads it)   // Status -> Job / Master Levels
NativePanel g_btlW, g_mgcW; NativeSkills g_skills; bool g_skillsOk = false;   // Status -> Combat / Magic Skills
NativePanel g_utW; NativeUnity g_unity; bool g_unityOk = false;
ItemExtra g_iix[2];                                                                   // iteminfo / itemxinf : their page 2
NativeEquip g_equip; bool g_eqRule = false;                                            // the main menu's Equipment
NativeItems g_items;                                                                     // the main menu's Items
NativeSynth g_syn;                                                                       // the main menu's Synthesis
NativeComment g_cmt;                                                                     // Search -> Edit your comment
NativeLinkshell g_ls;
NativeRegion g_rg;                                                                       // Region Info : the map + the data                                                                    // the main menu's Linkshell
NativeMeritCat g_mcat; bool g_mcatRule = false;                                        // Merit Points -> Categories
NativeCelestite g_cel;                                                                // Alter Ego -> Change Celestite
NativeFaith g_faith;                                         // Status -> Alter Ego (fp_cat / fp_cat2 / fp_info)
NativeJpCat g_jcat;
NativeJobPoints g_jpts;                                                               // Status -> Job Points (merit2ca, levmeri2)
NativeRgbEdit g_rgbEd;   // Font Colors' RGB editor (rgb_poll)
NativeGauges g_gauges;   // the client's casttime / gaugewin (gauges_poll)
char g_tcTitle[60] = "";   // Font Colors' last title read (textcol2) : the editor blanks it while it is up
NativeAreaList g_area; NativeSearch g_search; NativeEntryMenu g_scopt;               // Unity Lists : arealist, scresult, scoption
const char* const SCOPT_W[] = { "scoption", 0 };
NativeUnityRank g_urank;                                                              // Ranking Info -> its two lists (quest01)
NativeUnityInfo g_uinfo;                                                              // Status -> Unity -> Unity Info (quest00 mode 1)
const char* const QUEST_W[] = { "quest00", 0 };                  // Status -> Unity's points box
NativePanel g_trdW, g_lmW; NativeMerits g_merits; bool g_meritsOk = false;     // Status -> Crafts ; Merit Points' panel
NativeCurrencies g_cur;                                                          // Status -> Currencies 1 / 2
// one read of `evitem` in its Currencies modes ; false = not open, not in mode 1 / 2, or unreadable
bool cur_read(u32 mgr, u32 focus, NativeCurrencies& C) {
    memset(&C, 0, sizeof(C));
    u32 node = 0; if (!mgr || !safe_read(mgr + MGR_OPEN_LIST, &node)) return false;
    u32 obj = 0;
    for (int g = 0; valid_ptr(node) && g < 400 && !obj; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "evitem") && rd8(o + OBJ_CLOSING, cl) && !cl) obj = o;
        node = next;
    }
    if (!obj) return false;
    u32 hd = 0, rows = 0; unsigned char mode = 0, loaded = 0; int n = 0, top = 0, cur = 0, vis = 0;
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !rd8(hd + 0x88, mode) || (mode != 1 && mode != 2) || !rd8(hd + 0x8A, loaded)
        || !safe_read(hd + 0x40, (u32*)&n) || !safe_read(hd + 0x38, (u32*)&top) || !safe_read(hd + 0x30, (u32*)&cur) || !safe_read(hd + 0x48, (u32*)&vis)
        || !safe_read(hd + 0x20, &rows)) return false;
    const int cap = mode == 1 ? 99 : 97;
    if (n < 0 || n > cap || vis < 1 || vis > 8 || top < 0 || (n > 0 && (!valid_ptr(rows) || top >= n))) return false;
    C.mode = mode; C.loaded = loaded != 0 && n > 0; C.n = n; C.top = top; C.cursor = cur; C.vis = vis;
    for (int i = 0; i < vis && top + i < n; ++i) { u32 v = 0; if (!safe_read(rows + (u32)(top + i) * 8, &v)) return false; C.value[i] = (int)v; }
    for (int r = 0; r < n; ++r) { u32 v = 0; if (!safe_read(rows + (u32)r * 8, &v)) return false; C.all[r] = (int)v; }
    if (!rd16(obj + OBJ_RECT, C.rx0) || !rd16(obj + OBJ_RECT + 2, C.ry0) || !rd16(obj + OBJ_RECT + 4, C.rx1) || !rd16(obj + OBJ_RECT + 6, C.ry1)) return false;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return false;
    C.uiW = (short)(wh & 0xFFFF); C.uiH = (short)(wh >> 16);
    if (C.uiW < 320 || C.uiH < 240 || C.uiW > 8000 || C.uiH > 8000) return false;
    if (C.ry0 >= C.uiH) { C.ry0 = (short)(C.ry0 - HIDE_DY); C.ry1 = (short)(C.ry1 - HIDE_DY); }
    C.focused = focus == obj;
    C.open = true;
    return true;
}
int entry_read(const char* const* W, NativeEntryMenu& m, u32* objOut);   // below
// Unity Info's addresses, from the client's own code (docs/notes/unity-info-re-2026-11-18.md section 7), cross-checked :
// R1 the 0x116 re-request (have-data[2] at +0x02 == +0x1E, loaded[2] at +0x25 == have + 2), R3 the mode-1 draw (list 0
// at +0x06 == have + 4, list 1 at +0x16 == list 0 + 0x1000), P the evaluations' getter (the stats-refresh flags at +0x02,
// 0x061 + 0x5C at +0x0E == FM_PW_BLOCK + 0x4C). Retried every 5 s until it holds, logged both ways.
struct UnityRes { u32 loaded, list0, list1, gate, eval; };
UnityRes g_ur; bool g_urOk = false; int g_urTries = 0; DWORD g_urNext = 0;
bool unity_res() {
    if (g_urOk) return true;
    const DWORD now = GetTickCount();
    if (g_urTries && (int)(now - g_urNext) < 0) return false;
    ++g_urTries; g_urNext = now + 5000;
    const u32 r1 = aob_masked("8A 8E ?? ?? ?? ?? 84 C9 74 ?? 84 C0 0F 95 C0 50 E8 ?? ?? ?? ?? 83 C4 04 84 C0 74 ?? C6 86 ?? ?? ?? ?? 00 C6 86 ?? ?? ?? ?? 00 B0 01");
    const u32 r3 = aob_masked("68 ?? ?? ?? ?? 68 ?? ?? ?? ?? 53 E8 ?? ?? ?? ?? 68 ?? ?? ?? ?? 68 ?? ?? ?? ?? 53 A2 ?? ?? ?? ?? E8 ?? ?? ?? ?? A2 ?? ?? ?? ?? 83 C4 18 C6 46 6C 00");
    const u32 p = aob_masked("8A 0D ?? ?? ?? ?? 33 C0 F6 C1 01 74 05 A1 ?? ?? ?? ?? C3 90 90 90 90 90 90 90 90 90 90 90 90 90 E8 DB FF FF FF 25 FF FF 00 00 C3 90 90 90 90 90 E8 CB FF FF FF C1 E8 10 C3");
    u32 h1 = 0, h2 = 0, ld = 0, l0 = 0, l1 = 0, gate = 0, ev = 0;
    const u32 blk = fm_addr(FM_PW_BLOCK);
    if (r1 && r3 && p && blk && safe_read(r1 + 0x02, &h1) && safe_read(r1 + 0x1E, &h2) && safe_read(r1 + 0x25, &ld)
        && safe_read(r3 + 0x06, &l0) && safe_read(r3 + 0x16, &l1) && safe_read(p + 0x02, &gate) && safe_read(p + 0x0E, &ev)
        && h1 == h2 && ld == h1 + 2 && l0 == h1 + 4 && l1 == l0 + 0x1000 && ev == blk + 0x4C && valid_ptr(l0) && valid_ptr(gate)) {
        g_ur.loaded = ld; g_ur.list0 = l0; g_ur.list1 = l1; g_ur.gate = gate; g_ur.eval = ev; g_urOk = true;
        windower::debug::log("NATIVEUI unity info resolved (try %d) : loaded FFXiMain+%X, lists +%X / +%X, gate +%X, evaluations +%X", g_urTries,
                             ld - ffximain_base(), l0 - ffximain_base(), l1 - ffximain_base(), gate - ffximain_base(), ev - ffximain_base());
    } else if (g_urTries == 1 || g_urTries % 12 == 0)
        windower::debug::log("NATIVEUI unity info NOT resolved (try %d : R1 %d R3 %d P %d block %d)", g_urTries, !!r1, !!r3, !!p, !!blk);
    return g_urOk;
}
// a list's score of one Unity : T[2][id] / T[1][id] ; false on a bad read
bool unity_score(u32 list, int id, int& score) {
    u32 t1 = 0, t2 = 0;
    if (!safe_read(list + (u32)(0x20 + id) * 4, &t1) || !safe_read(list + (u32)(0x40 + id) * 4, &t2)) return false;
    score = t1 ? (int)(t2 / t1) : 0;
    return true;
}
bool uinfo_read(u32 mgr, u32 focus, NativeUnityInfo& U) {
    memset(&U, 0, sizeof(U));
    if (!unity_res()) return false;
    u32 node = 0; if (!mgr || !safe_read(mgr + MGR_OPEN_LIST, &node)) return false;
    u32 obj = 0; bool utMenu = false;
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && rd8(o + OBJ_CLOSING, cl) && !cl) {
            if (!strcmp(nm, "quest00")) obj = o;
            if (!strcmp(nm, "ut_menu")) utMenu = true;
        }
        node = next;
    }
    if (!obj || !utMenu) return false;                                  // quest00 is Records of Eminence's too
    u32 hd = 0; unsigned char mode = 0, chat = 0;
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !rd8(hd + 0x68, mode) || (mode != 1 && mode != 2) || !rd8(hd + 0x6E, chat)) return false;
    U.mode = mode;
    if (!rd16(obj + OBJ_RECT, U.rx0) || !rd16(obj + OBJ_RECT + 2, U.ry0) || !rd16(obj + OBJ_RECT + 4, U.rx1) || !rd16(obj + OBJ_RECT + 6, U.ry1)) return false;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return false;
    U.uiW = (short)(wh & 0xFFFF); U.uiH = (short)(wh >> 16);
    if (U.uiW < 320 || U.uiH < 240 || U.uiW > 8000 || U.uiH > 8000) return false;
    if (U.ry0 >= U.uiH) { U.ry0 = (short)(U.ry0 - HIDE_DY); U.ry1 = (short)(U.ry1 - HIDE_DY); }
    // the chat setting's rows (entries 1 / 2 only : 3 / 4 are hidden, 5 is not the setting's)
    NativeEntryMenu m; if (entry_read(QUEST_W, m, 0) != 1) return false;
    for (int i = 0; i < m.n; ++i) if (m.entry[i] == 1 || m.entry[i] == 2) {
        const int k = U.rows.n++; U.rows.entry[k] = m.entry[i]; U.rows.state[k] = m.state[i];
    }
    if (U.rows.n != 2) return false;
    U.rows.cursor = m.cursor; U.rows.open = true;
    U.chat = chat ? 1 : 0;
    // the data
    unsigned char gate = 0, ld0 = 0, ld1 = 0; u32 w = 0, ev = 0;
    const u32 blk = fm_addr(FM_PW_BLOCK);
    if (!blk || !rd8(g_ur.gate, gate) || !rd8(g_ur.loaded, ld0) || !rd8(g_ur.loaded + 1, ld1) || !safe_read(blk + 0x48, &w) || !safe_read(g_ur.eval, &ev)) return false;
    U.unity = (int)(w & 0x1F); if (U.unity > 11) U.unity = 0;
    U.loading = !(gate & 1) || !ld0 || !ld1;
    U.personal = (int)(ev >> 16); U.partial = (int)(ev & 0xFFFF);
    for (int k = 0; k < 2 && !U.loading; ++k) {
        const u32 list = k ? g_ur.list1 : g_ur.list0;
        int sc[12] = { 0 }; bool any = false;
        for (int id = 1; id <= 11; ++id) { if (!unity_score(list, id, sc[id])) return false; if (sc[id] > 0) any = true; }
        if (!any || !U.unity) continue;                                 // rank 0 : "--"
        int r = 1; for (int id = 1; id <= 11; ++id) if (sc[id] > sc[U.unity]) ++r;
        U.rank[k] = r; U.pts[k] = sc[U.unity] > 999999 ? 999999 : sc[U.unity];
    }
    U.focused = focus == obj;
    U.open = true;
    return true;
}
// Ranking Info's list : quest01 open while quest00 (Ranking Info, mode 2) and ut_menu are. Which list : quest01's mode
// (5 / 6) when it reads so, else quest00's cursor (its entry 1 / 2 opened it).
bool urank_read(u32 mgr, u32 focus, const NativeUnityInfo& Q, NativeUnityRank& K) {
    memset(&K, 0, sizeof(K)); K.cursor = -1;
    if (!Q.open || Q.mode != 2 || !unity_res()) return false;
    u32 node = 0; if (!mgr || !safe_read(mgr + MGR_OPEN_LIST, &node)) return false;
    u32 obj = 0;
    for (int g = 0; valid_ptr(node) && g < 400 && !obj; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "quest01") && rd8(o + OBJ_CLOSING, cl) && !cl) obj = o;
        node = next;
    }
    if (!obj) return false;
    if (!rd16(obj + OBJ_RECT, K.rx0) || !rd16(obj + OBJ_RECT + 2, K.ry0) || !rd16(obj + OBJ_RECT + 4, K.rx1) || !rd16(obj + OBJ_RECT + 6, K.ry1)) return false;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return false;
    K.uiW = (short)(wh & 0xFFFF); K.uiH = (short)(wh >> 16);
    if (K.uiW < 320 || K.uiH < 240 || K.uiW > 8000 || K.uiH > 8000) return false;
    if (K.ry0 >= K.uiH) { K.ry0 = (short)(K.ry0 - HIDE_DY); K.ry1 = (short)(K.ry1 - HIDE_DY); }
    u32 hd = 0; unsigned char mode = 0; int cur = -1, cnt = -1;
    const bool hOk = safe_read(obj + OBJ_HANDLER, &hd) && valid_ptr(hd) && rd8(hd + 0x68, mode)
                  && safe_read(hd + 0x30, (u32*)&cur) && safe_read(hd + 0x40, (u32*)&cnt);
    K.list = (hOk && (mode == 5 || mode == 6)) ? mode - 5 : (Q.rows.cursor == 2 ? 1 : 0);
    if (hOk && cnt >= 1 && cnt <= 11 && cur >= 0 && cur < cnt) K.cursor = cur;
    {   static int said = 0;                                // what the list class holds, measured (bounded)
        if (said < 3) { ++said; windower::debug::log("NATIVEUI unity ranking : quest01 handler %s (mode %d, cursor %d, count %d, quest00 cursor %d) -> list %d",
                                                     hOk ? "read" : "UNREADABLE", (int)mode, cur, cnt, Q.rows.cursor, K.list); } }
    K.loading = Q.loading;
    if (!K.loading) {
        const u32 list = K.list ? g_ur.list1 : g_ur.list0;
        int sc[12] = { 0 };
        for (int id = 1; id <= 11; ++id) if (!unity_score(list, id, sc[id])) return false;
        int ord[11]; for (int i = 0; i < 11; ++i) ord[i] = i + 1;
        for (int i = 1; i < 11; ++i) {                      // by score, high first ; then by id
            const int v = ord[i]; int j = i;
            while (j > 0 && (sc[ord[j - 1]] < sc[v] || (sc[ord[j - 1]] == sc[v] && ord[j - 1] > v))) { ord[j] = ord[j - 1]; --j; }
            ord[j] = v;
        }
        for (int i = 0; i < 11; ++i) {
            K.id[i] = ord[i]; K.score[i] = sc[ord[i]] > 999999 ? 999999 : sc[ord[i]];
            K.rank[i] = (i > 0 && sc[ord[i]] == sc[ord[i - 1]]) ? K.rank[i - 1] : i + 1;   // ties share a rank
        }
        K.n = 11;
    }
    K.focused = focus == obj;
    K.open = true;
    return true;
}
// one guarded block copy
bool rdblk(u32 a, void* out, unsigned n) { __try { memcpy(out, (const void*)a, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
// a TEXT LIST window by name : its window object and handler (handler +0x08 == the window : the class check), its page
struct TextList { u32 obj, h; int vis, top, count, cursor; short rx0, ry0, rx1, ry1; int uiW, uiH; };
bool tl_find(u32 mgr, const char* want, TextList& T) {
    memset(&T, 0, sizeof(T)); T.cursor = -1;
    u32 node = 0; if (!mgr || !safe_read(mgr + MGR_OPEN_LIST, &node)) return false;
    for (int g = 0; valid_ptr(node) && g < 400 && !T.obj; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, want) && rd8(o + OBJ_CLOSING, cl) && !cl) T.obj = o;
        node = next;
    }
    if (!T.obj) return false;
    u32 back = 0; short vis = 0, top = 0, cnt = 0, ent = 0;
    if (!safe_read(T.obj + OBJ_HANDLER, &T.h) || !valid_ptr(T.h) || !safe_read(T.h + 0x08, &back) || back != T.obj
        || !rd16(T.h + 0x18, vis) || !rd16(T.h + 0x1E, top) || !rd16(T.h + 0x20, cnt) || !rd16(T.obj + 0x4C, ent)) return false;
    if (vis < 1 || vis > 16 || cnt < 0 || cnt > 700 || top < 0 || (cnt > 0 && top >= cnt)) return false;
    T.vis = vis; T.top = top; T.count = cnt;
    if (ent >= 1 && ent <= vis && top + ent - 1 < cnt) T.cursor = top + ent - 1;
    if (!rd16(T.obj + OBJ_RECT, T.rx0) || !rd16(T.obj + OBJ_RECT + 2, T.ry0) || !rd16(T.obj + OBJ_RECT + 4, T.rx1) || !rd16(T.obj + OBJ_RECT + 6, T.ry1)) return false;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return false;
    T.uiW = (short)(wh & 0xFFFF); T.uiH = (short)(wh >> 16);
    if (T.uiW < 320 || T.uiH < 240 || T.uiW > 8000 || T.uiH > 8000) return false;
    if (T.ry0 >= T.uiH) { T.ry0 = (short)(T.ry0 - HIDE_DY); T.ry1 = (short)(T.ry1 - HIDE_DY); }
    return true;
}
bool area_read(u32 mgr, u32 focus, NativeAreaList& A) {
    memset(&A, 0, sizeof(A));
    TextList T; if (!tl_find(mgr, "arealist", T)) return false;
    unsigned char mode = 0; if (!rd8(T.h + 0x6C, mode)) return false;
    if (mode == 4 && T.count != 12) return false;                       // the Unity rows
    if (mode != 4 && mode != 0 && mode != 3) return false;             // 1 / 2 : an NPC's zone picker, not ours
    A.mode = mode; A.n = T.count; A.top = T.top; A.vis = T.vis; A.cursor = T.cursor;
    if (mode != 4) {
        u32 rows = 0, vals = 0;
        if (!safe_read(T.h + 0x38, &rows) || (T.count > 0 && !valid_ptr(rows)) || !safe_read(T.h + 0x64, &vals)) return false;
        static int saidAr = 0;
        A.arTop = A.top; if (A.arTop > A.n - 12) A.arTop = A.n - 12; if (A.arTop < 0) A.arTop = 0;
        for (int i = 0; i < 12 && A.arTop + i < A.n; ++i) {
            unsigned char b[0x54]; if (!rdblk(rows + (u32)(A.arTop + i) * 0x54, b, sizeof(b))) return false;
            int v = 0x7FFFFFFF; if (valid_ptr(vals)) safe_read(vals + (u32)(A.arTop + i) * 8, (u32*)&v);
            A.arVal[i] = v; A.arCount[i] = -1; A.arLabel[i][0] = 0;
            for (int c = 0; c < 8; ++c) {
                u32 cv = 0; memcpy(&cv, b + 0x28 + 4 * c, 4);
                if (!b[c]) continue;
                if (!A.arLabel[i][0] && valid_ptr(cv)) {               // a text cell : printable ASCII, 2 chars at least
                    char t[32]; if (rdblk(cv, t, sizeof(t))) { int k = 0; for (; k < 31 && t[k] >= 0x20 && t[k] < 0x7F; ++k) A.arLabel[i][k] = t[k];
                        if (k >= 2 && (k == 31 || !t[k])) A.arLabel[i][k] = 0; else A.arLabel[i][0] = 0; }
                } else if (cv < 1000 && A.arCount[i] < 0 && c > 0) A.arCount[i] = (int)cv;
            }
            if (saidAr < 14) { ++saidAr; windower::debug::log("NATIVEUI search : arealist mode %d row %d : value %d, cells %02X %02X %02X %02X = %08X %08X %08X %08X, label '%s', count %d",
                mode, A.arTop + i, v, b[0], b[1], b[2], b[3], *(u32*)(b + 0x28), *(u32*)(b + 0x2C), *(u32*)(b + 0x30), *(u32*)(b + 0x34), A.arLabel[i], A.arCount[i]); }
            ++A.arRows;
        }
    }
    A.rx0 = T.rx0; A.ry0 = T.ry0; A.rx1 = T.rx1; A.ry1 = T.ry1; A.uiW = T.uiW; A.uiH = T.uiH;
    A.focused = focus == T.obj; A.open = true;
    return true;
}
bool search_read(u32 mgr, u32 focus, NativeSearch& S, const char* win = "scresult", unsigned lsId = 0) {
    memset(&S, 0, sizeof(S)); S.cursor = -1;
    TextList T; if (!tl_find(mgr, win, T)) return false;
    S.n = T.count; S.top = T.top; S.vis = T.vis > 16 ? 16 : T.vis; S.cursor = T.cursor;
    S.rx0 = T.rx0; S.ry0 = T.ry0; S.rx1 = T.rx1; S.ry1 = T.ry1; S.uiW = T.uiW; S.uiH = T.uiH;
    u32 rows = 0; if (!safe_read(T.h + 0x38, &rows)) return false;
    if (S.n > 0 && !valid_ptr(rows)) return false;
    if (S.n == 0) {                                                   // the client's own words for an empty list
        u32 tp = 0;
        char t[64];
        if (safe_read(T.h + 0x3C, &tp) && valid_ptr(tp) && rdblk(tp, t, sizeof(t))) {   // printable ASCII only, up to the NUL
            int k = 0; for (; k < 63 && t[k]; ++k) S.empty[k] = ((unsigned char)t[k] >= 0x20 && (unsigned char)t[k] < 0x7F) ? t[k] : ' ';
            S.empty[k] = 0;
        }
    }
    for (int i = 0; i < S.vis && S.top + i < S.n; ++i) {
        u32 rec = 0; if (!safe_read(rows + (u32)(S.top + i) * 0x54 + 0x48, &rec) || !valid_ptr(rec)) return false;
        unsigned char b[0x4C]; if (!rdblk(rec, b, sizeof(b))) return false;
        NativeSearchRow& r = S.row[i];
        r.type = b[0];
        if (r.type == 1) {                                            // the header : " [Searching]" or " [N]"
            char t[24]; int k = 0; for (; k < 23 && b[4 + k]; ++k) t[k] = (char)b[4 + k]; t[k] = 0;
            const char* o = strchr(t, '[');
            if (o && o[1] >= '0' && o[1] <= '9') { S.counted = true; S.total = atoi(o + 1); }
        } else if (r.type == 0) {
            const unsigned char* e = b + 4;
            int k = 0; for (; k < 15 && e[4 + k]; ++k) r.name[k] = ((e[4 + k] >= 0x20 && e[4 + k] < 0x7F) ? (char)e[4 + k] : '?'); r.name[k] = 0;
            u32 mask = 0; memcpy(&mask, e, 4); memcpy(&r.flags, e + 0x30, 4);
            if (lsId) for (int q = 0; q < 3; ++q) { u32 id = 0; memcpy(&id, b + 0x40 + 4 * q, 4); if (id == lsId) { r.lsRank = b[0x3C + q]; break; } }
            r.mjob = e[0x20]; r.sjob = e[0x21]; r.mlvl = e[0x22]; r.slvl = e[0x23]; r.ml = e[0x24]; r.mlShown = (e[0x25] & 1) != 0;
            unsigned short z = 0; memcpy(&z, e + 0x28, 2); r.zone = z;
            r.race = e[0x1D] & 0x0F;
            r.hasJob = (mask & 0x40) && !(r.flags & 0x4000);
        }
    }
    S.focused = focus == T.obj; S.open = true;
    return true;
}
bool panel_read(u32 mgr, const char* want, NativePanel& P);   // below
bool inStatusNow();              // below : Status's list (statcom2) is open
bool jpts_read(u32 mgr, u32 focus, NativeJobPoints& P) {
    memset(&P, 0, sizeof(P)); P.cursor = -1;
    TextList T; if (!tl_find(mgr, "merit2ca", T) || T.count < 1 || T.count > 32) return false;
    P.n = T.count; P.top = T.top; P.vis = T.vis; P.cursor = T.cursor;
    P.rx0 = T.rx0; P.ry0 = T.ry0; P.rx1 = T.rx1; P.ry1 = T.ry1; P.uiW = T.uiW; P.uiH = T.uiH;
    u32 rows = 0, ch = 0; if (!safe_read(T.h + 0x38, &rows) || !valid_ptr(rows) || !safe_read(T.h + 0x54, &ch)) return false;
    P.chosen = (int)(ch & 0xFF);
    for (int r = 0; r < P.n; ++r) { u32 id = 0; if (!safe_read(rows + (u32)r * 0x54 + 0x48, &id) || id < 1 || id > 23) return false; P.job[r] = (int)id; }
    // the JP mirror
    const u32 mer = fm_addr(FM_PW_MERIT); unsigned char fl = 0;
    if (mer && rd8(mer - 2, fl) && (fl & 4)) {
        unsigned char b[0x94];
        if (rdblk(mer + 0x0A, b, sizeof(b))) {
            P.ok = true;
            for (int j = 0; j < 24; ++j) {
                unsigned short cp = 0, jp = 0, sp = 0;
                memcpy(&cp, b + 4 + 6 * j, 2); memcpy(&jp, b + 6 + 6 * j, 2); memcpy(&sp, b + 8 + 6 * j, 2);
                if (cp > 30000 || jp > 500) { P.ok = false; break; }            // implausible : not the mirror
                P.capPts[j] = cp; P.jobPts[j] = jp; P.jpSpent[j] = sp;
            }
        }
    }
    NativeJobs J; if (jobs_read(J)) for (int j = 1; j <= 22; ++j) P.lvl[j] = J.lvl[j];
    panel_read(mgr, "levmeri2", P.box);
    P.focused = focus == T.obj; P.open = true;
    return true;
}
bool jcat_read(u32 mgr, u32 focus, NativeJpCat& K) {
    memset(&K, 0, sizeof(K)); K.cursor = -1;
    TextList T; if (!tl_find(mgr, "jbpcat", T)) return false;
    unsigned char job = 0, tab = 0;
    if (!rd8(T.h + 0x54, job) || !rd8(T.h + 0x58, tab) || job < 1 || job > 22 || tab > 1) return false;
    K.job = job; K.tab = tab; K.n = T.count; K.top = T.top; K.vis = T.vis > 16 ? 16 : T.vis; K.cursor = T.cursor;
    K.rx0 = T.rx0; K.ry0 = T.ry0; K.rx1 = T.rx1; K.ry1 = T.ry1; K.uiW = T.uiW; K.uiH = T.uiH;
    u32 rows = 0; if (!safe_read(T.h + 0x38, &rows) || (K.n > 0 && !valid_ptr(rows))) return false;
    for (int i = 0; i < K.vis && K.top + i < K.n; ++i) {
        unsigned char b[0x54]; if (!rdblk(rows + (u32)(K.top + i) * 0x54, b, sizeof(b))) return false;
        NativeJpRow& r = K.row[i]; r.id = r.gift = -1;
        for (int c = 0; c < 8; ++c) {
            u32 v = 0, col = 0; memcpy(&v, b + 0x28 + 4 * c, 4); memcpy(&col, b + 8 + 4 * c, 4);
            switch (b[c]) {
            case 0x35: r.id = (int)v; r.colName = col; break;
            case 0x36: r.lvl = (int)v - 1; r.colLvl = col; break;
            case 0x37: r.max = (int)v - 1; break;
            case 0x38: r.cost = v ? (int)v - 1 : -1; r.colCost = col; break;     // 0 : not drawn (maxed)
            case 0x39: r.gift = (int)v - 1; r.colName = col; break;
            case 0x3A: r.thr = (int)v; r.colThr = col; break;
            default: break;
            }
        }
    }
    K.focused = focus == T.obj; K.open = true;
    return true;
}
// ---- the client's d_msg files (the format : header fields at 0x18 = header size, toc, entry size, data size, count ;
// u16 at 0x0A = the body XOR 0xFF ; an entry = { u32 field count ; { u32 offset, u32 type }... }, a type-0 field =
// its text at entry + offset + 0x1C) ----
struct Dmsg { unsigned id; unsigned char* buf; unsigned size, hs, toc, esz, n; int tries; DWORD next; bool ok; };
Dmsg g_dm[6] = { { 55694, 0, 0, 0, 0, 0, 0, 0, 0, false }, { 55674, 0, 0, 0, 0, 0, 0, 0, 0, false }, { 55683, 0, 0, 0, 0, 0, 0, 0, 0, false }, { 55686, 0, 0, 0, 0, 0, 0, 0, 0, false },
                 { 55701, 0, 0, 0, 0, 0, 0, 0, 0, false }, { 55733, 0, 0, 0, 0, 0, 0, 0, 0, false } };   // + the abilities' names / descriptions (by the client's ability id)
bool dmsg_ready(Dmsg& D) {
    if (D.ok) return true;
    const DWORD now = GetTickCount();
    if (D.tries >= 8 || (D.tries && (int)(now - D.next) < 0)) return false;
    ++D.tries; D.next = now + 5000;
    char path[MAX_PATH + 8];
    const char* last = D.tries >= 8 ? " -- giving up : its texts stay blank this session" : "";
    if (!dat_resolve_path(D.id, path, sizeof(path))) { windower::debug::log("NATIVEUI d_msg %u : no path (try %d/8)%s", D.id, D.tries, last); return false; }
    unsigned sz = 0; unsigned char* b = dat_read_file(path, sz);
    if (!b || sz < 0x40) { if (b) dat_free_file(b); windower::debug::log("NATIVEUI d_msg %u : unreadable '%s' (try %d/8)%s", D.id, path, D.tries, last); return false; }
    unsigned hs = 0, toc = 0, esz = 0, n = 0; unsigned short enc = 0;
    memcpy(&hs, b + 0x18, 4); memcpy(&toc, b + 0x1C, 4); memcpy(&esz, b + 0x20, 4); memcpy(&n, b + 0x28, 4); memcpy(&enc, b + 0x0A, 2);
    if (hs < 0x40 || hs >= sz || n == 0 || n > 200000 || (toc && toc > sz - hs) || (!toc && (!esz || (unsigned long long)esz * n > sz - hs))) {
        dat_free_file(b); windower::debug::log("NATIVEUI d_msg %u : not a d_msg file (header %u, toc %u, count %u)", D.id, hs, toc, n); return false; }
    if (enc) for (unsigned i = hs; i < sz; ++i) b[i] ^= 0xFF;
    D.buf = b; D.size = sz; D.hs = hs; D.toc = toc; D.esz = esz; D.n = n; D.ok = true;
    windower::debug::log("NATIVEUI d_msg %u : %u strings from '%s' (try %d)", D.id, n, path, D.tries);
    return true;
}
const char* dmsg_str(Dmsg& D, unsigned i) {
    if (!dmsg_ready(D) || i >= D.n) return 0;
    const unsigned char* body = D.buf + D.hs; const unsigned blen = D.size - D.hs;
    unsigned base = 0, len = 0;
    if (D.toc) { if ((unsigned long long)i * 8 + 8 > blen) return 0; unsigned off = 0; memcpy(&off, body + i * 8, 4); memcpy(&len, body + i * 8 + 4, 4); base = D.toc + off; }
    else { base = i * D.esz; len = D.esz; }
    if (base >= blen || len < 12 || len > blen - base) return 0;
    const unsigned char* e = body + base;
    unsigned cnt = 0, fo = 0, ft = 0; memcpy(&cnt, e, 4); memcpy(&fo, e + 4, 4); memcpy(&ft, e + 8, 4);
    if (!cnt || ft != 0 || fo + 0x1C >= len) return 0;
    const char* s = (const char*)e + fo + 0x1C;
    for (unsigned k = fo + 0x1C; k < len; ++k) if (!e[k]) return s;          // terminated inside its entry
    return 0;
}
// the faith points : the client's accessor F (&P at +0x01 == +0x12, the points' offset at +0x0B) and its gate G (&P at +0x01,
// the flag byte's offset at +0x0E) -- docs/notes/status-panels-b-re-2026-11-18.md C4. Retried every 5 s, logged.
struct FaithRes { u32 pVar, ptsOff, flagOff; };
FaithRes g_fr; bool g_frOk = false; int g_frTries = 0; DWORD g_frNext = 0;
bool faith_res() {
    if (g_frOk) return true;
    const DWORD now = GetTickCount();
    if (g_frTries && (int)(now - g_frNext) < 0) return false;
    ++g_frTries; g_frNext = now + 5000;
    const u32 f = aob_masked("A1 ?? ?? ?? ?? 85 C0 75 01 C3 05 ?? ?? ?? ?? C3 8B 0D ?? ?? ?? ?? 85 C9 75 06 66 33 C0 C2 04 00 8B 44 24 04 66 3D 20 00 72 06 66 33 C0 C2 04 00 25 FF FF 00 00 66 8B 84 41 ?? ?? ?? ?? C2 04 00");
    const u32 g = aob_masked("A1 ?? ?? ?? ?? 85 C0 75 03 32 C0 C3 8A 80 ?? ?? ?? ?? C0 E8 04 24 01");
    u32 p1 = 0, p2 = 0, p3 = 0, pts = 0, fl = 0;
    if (f && g && safe_read(f + 0x01, &p1) && safe_read(f + 0x12, &p2) && safe_read(f + 0x0B, &pts) && safe_read(g + 0x01, &p3) && safe_read(g + 0x0E, &fl)
        && p1 == p2 && p1 == p3 && valid_ptr(p1) && pts < 0x100000 && fl < 0x100000) {
        g_fr.pVar = p1; g_fr.ptsOff = pts; g_fr.flagOff = fl; g_frOk = true;
        windower::debug::log("NATIVEUI faith resolved (try %d) : *(FFXiMain+%X), points +0x%X, loaded flag +0x%X", g_frTries, p1 - ffximain_base(), pts, fl);
    } else if (g_frTries == 1 || g_frTries % 12 == 0)
        windower::debug::log("NATIVEUI faith NOT resolved (try %d : F %d G %d)", g_frTries, !!f, !!g);
    return g_frOk;
}
// The equipped linkshells : the client's own reader of LS1 / LS2 (LS_SLOT, FUN_05429870 -- linkshell-re-2026-11-19.md
// s.10) holds the three P offsets : +0x18 the slots' item index (0x9808), +0x2B their container (0x980F), +0x41 / +0x49
// the item array (0x9868 ; stride 0x2C, 0x51 per bag in its fixed bytes) ; +0x02 &P. Taken from the code, never hard-
// coded : a client patch that moves them is followed, one that breaks the pattern says so. Retried every 5 s, logged.
struct LsRes { u32 pVar, idx, bag, items; };
LsRes g_lsr; bool g_lsrOk = false; int g_lsrTries = 0; DWORD g_lsrNext = 0;
bool ls_res() {
    if (g_lsrOk) return true;
    const DWORD now = GetTickCount();
    if (g_lsrTries && (int)(now - g_lsrNext) < 0) return false;
    ++g_lsrTries; g_lsrNext = now + 5000;
    const u32 a = aob_masked("8B 15 ?? ?? ?? ?? 56 85 D2 74 44 8B 74 24 14 81 E6 FF 00 00 00 8A 8C 16 ?? ?? 00 00 84 C9 74 2F 33 C0 81 E1 FF 00 00 00 8A 84 16 ?? ?? 00 00 8D 04 C0 8D 04 C0 03 C1 8D 0C 80 8D 04 48 66 83 BC 82 ?? ?? 00 00 00 8D 84 82 ?? ?? 00 00 75 04");
    u32 p = 0, ix = 0, bg = 0, it = 0, it2 = 0;
    if (a && safe_read(a + 0x02, &p) && safe_read(a + 0x18, &ix) && safe_read(a + 0x2B, &bg) && safe_read(a + 0x41, &it) && safe_read(a + 0x49, &it2)
        && valid_ptr(p) && it == it2 && bg == ix + 7 && it > bg && it < 0x100000) {
        g_lsr.pVar = p; g_lsr.idx = ix; g_lsr.bag = bg; g_lsr.items = it; g_lsrOk = true;
        windower::debug::log("NATIVEUI linkshell slots resolved (try %d) : *(FFXiMain+%X), index +0x%X, container +0x%X, items +0x%X%s", g_lsrTries,
            p - ffximain_base(), ix, bg, it, (ix == 0x9808 && it == 0x9868) ? "" : " -- MOVED since 2026-11-19 (was 0x9808 / 0x980F / 0x9868)");
    } else if (g_lsrTries == 1 || g_lsrTries % 12 == 0)
        windower::debug::log("NATIVEUI linkshell slots NOT resolved (try %d : pattern %s) -- the equipped LS name / colour / rank stay blank", g_lsrTries, a ? "found, operands off" : "missing");
    return g_lsrOk;
}
bool faith_points(int& pts) {
    if (!faith_res()) return false;
    u32 P = 0; unsigned char fl = 0; short v = 0;
    if (!safe_read(g_fr.pVar, &P) || !valid_ptr(P) || !rd8(P + g_fr.flagOff, fl) || !(fl & 0x10) || !rd16(P + g_fr.ptsOff, v)) return false;
    pts = (unsigned short)v; return pts <= 60000;
}
bool faith_read(u32 mgr, u32 focus, NativeFaith& F) {
    memset(&F, 0, sizeof(F)); F.cursor = -1;
    TextList T; F.level = 1;
    if (!tl_find(mgr, "fp_cat2", T)) { F.level = 0; if (!tl_find(mgr, "fp_cat", T)) return false; }
    F.n = T.count; F.top = T.top; F.vis = T.vis > 16 ? 16 : T.vis; F.cursor = T.cursor;
    F.rx0 = T.rx0; F.ry0 = T.ry0; F.rx1 = T.rx1; F.ry1 = T.ry1; F.uiW = T.uiW; F.uiH = T.uiH;
    u32 rows = 0; if (!safe_read(T.h + 0x38, &rows) || (F.n > 0 && !valid_ptr(rows))) return false;
    for (int i = 0; i < F.vis && F.top + i < F.n; ++i) {
        unsigned char b[0x54]; if (!rdblk(rows + (u32)(F.top + i) * 0x54, b, sizeof(b))) return false;
        NativeJpRow& r = F.row[i]; r.id = -1; r.cost = -1;
        u32 rid = 0; memcpy(&rid, b + 0x48, 4); F.rowId[i] = (int)rid;
        for (int c = 0; c < 8; ++c) {
            u32 v = 0, col = 0; memcpy(&v, b + 0x28 + 4 * c, 4); memcpy(&col, b + 8 + 4 * c, 4);
            switch (b[c]) {
            case 0x49: r.id = (int)v; r.colName = col; break;
            case 0x4A: r.lvl = (int)v - 1; r.colLvl = col; break;
            case 0x4B: r.max = (int)v - 1; break;
            case 0x4C: r.cost = v ? (int)v - 1 : -1; r.colCost = col; break;
            default: break;
            }
        }
    }
    F.pointsOk = faith_points(F.points);
    F.focused = focus == T.obj; F.open = true;
    return true;
}
bool cel_list(u32 mgr, u32 focus, const char* name, NativeCelList& L, TextList& T) {
    memset(&L, 0, sizeof(L)); L.cursor = -1;
    if (!tl_find(mgr, name, T)) return false;
    L.n = T.count; L.top = T.top; L.vis = T.vis > 16 ? 16 : T.vis; L.cursor = T.cursor;
    L.rx0 = T.rx0; L.ry0 = T.ry0; L.rx1 = T.rx1; L.ry1 = T.ry1; L.uiW = T.uiW; L.uiH = T.uiH;
    u32 rows = 0; if (!safe_read(T.h + 0x38, &rows) || (L.n > 0 && !valid_ptr(rows))) return false;
    for (int i = 0; i < L.vis && L.top + i < L.n; ++i) {
        unsigned char b[0x54]; if (!rdblk(rows + (u32)(L.top + i) * 0x54, b, sizeof(b))) return false;
        u32 n = 0; memcpy(&n, b + 0x48, 4); if (n > 255) return false;
        L.cel[i] = (int)n;
        for (int c = 0; c < 8; ++c) {
            u32 v = 0, col = 0; memcpy(&v, b + 0x28 + 4 * c, 4); memcpy(&col, b + 8 + 4 * c, 4);
            if (b[c] == 0x0E) L.badge[i] = (int)v;                    // the Lv badge (its raw value : logged)
            if (b[c] == 0x19) L.col[i] = col;                         // the name, in the client's colour
        }
    }
    L.focused = focus == T.obj; L.open = true;
    return true;
}
bool cel_read(u32 mgr, u32 focus, NativeCelestite& K) {
    memset(&K, 0, sizeof(K));
    TextList TE, TI;
    if (!cel_list(mgr, focus, "fe_equip", K.equip, TE) || !cel_list(mgr, focus, "fe_inven", K.inven, TI)) return false;
    int type = -1, ps = -1, pr = -1; unsigned char may = 0;
    if (!safe_read(TE.h + 0x58, (u32*)&type) || type < 0 || type > 5 || !safe_read(TE.h + 0x54, (u32*)&ps) || !rd8(TE.h + 0x50, may)
        || !safe_read(TI.h + 0x50, (u32*)&pr)) return false;
    K.type = type; K.picked = ps; K.pickedRow = pr; K.mayChange = may != 0;
    // the Lv badge : the cell's value when it is the level (1..3) or the keytops3 index (0x235 + level) ; else the slot's
    // place (the client lists Lv3, Lv2, Lv1 top down)
    for (int i = 0; i < K.equip.vis && K.equip.top + i < K.equip.n; ++i) {
        const int v = K.equip.badge[i];
        K.equip.badge[i] = (v >= 1 && v <= 3) ? v : (v >= 0x236 && v <= 0x238) ? v - 0x235 : (K.equip.n - (K.equip.top + i));
    }
    K.open = true;
    return true;
}
// the 0x08C merit list in P : MLIST_GET (FUN_05424C70) holds its two offsets (list +0x0A, count +0x19) ; &P from faith_res
u32 g_mlList = 0, g_mlCount = 0; bool g_mlOk = false; int g_mlTries = 0; DWORD g_mlNext = 0;
bool mlist_res() {
    if (g_mlOk) return true;
    const DWORD now = GetTickCount();
    if (g_mlTries && (int)(now - g_mlNext) < 0) return false;
    ++g_mlTries; g_mlNext = now + 5000;
    const u32 a = aob_masked("8B 54 24 04 85 D2 74 20 8B 8A ?? ?? ?? ?? 85 C9 74 16 8B 44 24 08 66 3B 82 ?? ?? ?? ?? 73 09 25 FF FF 00 00 8D 04 81 C3");
    u32 l = 0, c = 0;
    if (a && safe_read(a + 0x0A, &l) && safe_read(a + 0x19, &c) && l == c + 2 && l < 0x100000) {
        g_mlList = l; g_mlCount = c; g_mlOk = true;
        windower::debug::log("NATIVEUI merit list resolved (try %d) : P + 0x%X (count + 0x%X)", g_mlTries, l, c);
    } else if (g_mlTries == 1 || g_mlTries % 12 == 0) windower::debug::log("NATIVEUI merit list NOT resolved (try %d : AOB %d)", g_mlTries, !!a);
    return g_mlOk;
}
// the list is there (cheap : its count and pointer, every frame) -- meritinf's born-parked rule
bool merit_list_ok() {
    if (!faith_res() || !mlist_res()) return false;
    u32 P = 0, lst = 0; short n = 0;
    return safe_read(g_fr.pVar, &P) && valid_ptr(P) && rd16(P + g_mlCount, n) && n > 0 && n <= 3072 && safe_read(P + g_mlList, &lst) && valid_ptr(lst);
}
// every category's spent levels in ONE walk of the list ; false unreadable
bool merit_spent_all(short out[96]) {
    memset(out, 0, sizeof(short) * 96);
    if (!faith_res() || !mlist_res()) return false;
    u32 P = 0, lst = 0; short n = 0;
    if (!safe_read(g_fr.pVar, &P) || !valid_ptr(P) || !rd16(P + g_mlCount, n) || n < 0 || n > 3072 || !safe_read(P + g_mlList, &lst)) return false;
    if (n > 0 && !valid_ptr(lst)) return false;
    for (int k = 0; k < n; ++k) { u32 e = 0; if (!safe_read(lst + (u32)k * 4, &e)) return false; const u32 c = (e & 0xFFFF) >> 6; if (c < 96) out[c] = (short)(out[c] + (e >> 24)); }
    return true;
}
// the categories' caps : file 0x59 (96 x 12 B) read once ; the entry whose +3 == cat, its +4. Checked : entry 1 = HP/MP (id 1)
unsigned char g_mcap[96 * 12]; bool g_mcapOk = false; int g_mcapTries = 0; DWORD g_mcapNext = 0;
int merit_cap(int cat) {
    if (!g_mcapOk) {
        const DWORD now = GetTickCount();
        if (g_mcapTries >= 5 || (g_mcapTries && (int)(now - g_mcapNext) < 0)) return -1;
        ++g_mcapTries; g_mcapNext = now + 5000;
        char path[MAX_PATH + 8]; unsigned sz = 0; unsigned char* b = 0;
        if (dat_resolve_path(0x59, path, sizeof(path)) && (b = dat_read_file(path, sz)) != 0 && sz >= sizeof(g_mcap)) {
            memcpy(g_mcap, b, sizeof(g_mcap));
            short id1 = 0; memcpy(&id1, g_mcap + 12, 2);
            g_mcapOk = id1 == 1 && g_mcap[12 + 3] == 1 && g_mcap[12 + 4] > 0;
        }
        if (b) dat_free_file(b);
        windower::debug::log("NATIVEUI merit caps (file 0x59) : %s (try %d)", g_mcapOk ? "read" : "NOT a plain table -- the caps stay unknown", g_mcapTries);
        if (!g_mcapOk) return -1;
    }
    for (int e = 0; e < 96; ++e) if (g_mcap[e * 12 + 3] == (unsigned char)cat && g_mcap[e * 12 + 4]) {
        int c = g_mcap[e * 12 + 4];
        if (cat == 26) { if (owns_key_item(3224)) c += 5; if (owns_key_item(3225)) c += 5; if (c > 100) c = 100; }
        return c;
    }
    return -1;
}
bool mcat_read(u32 mgr, u32 focus, NativeMeritCat& K) {
    memset(&K, 0, sizeof(K)); K.cursor = -1; K.meritsLeft = -1; K.cap = K.cap2 = -1;
    TextList T; if (!tl_find(mgr, "meritcat", T)) return false;
    signed char cat = 0; if (!rd8(T.h + 0x50, *(unsigned char*)&cat) || cat < 0 || cat > 95) return false;
    K.cat = cat; K.n = T.count; K.top = T.top; K.vis = T.vis > 16 ? 16 : T.vis; K.cursor = T.cursor;
    K.rx0 = T.rx0; K.ry0 = T.ry0; K.rx1 = T.rx1; K.ry1 = T.ry1; K.uiW = T.uiW; K.uiH = T.uiH;
    u32 rows = 0; if (!safe_read(T.h + 0x38, &rows) || (K.n > 0 && !valid_ptr(rows))) return false;
    for (int i = 0; i < K.vis && K.top + i < K.n; ++i) {
        unsigned char b[0x54]; if (!rdblk(rows + (u32)(K.top + i) * 0x54, b, sizeof(b))) return false;
        NativeMeritRow& r = K.row[i]; r.cost = -1;
        int rid = 0; memcpy(&rid, b + 0x48, 4);
        r.header = rid == -1; r.id = cat ? -1 : rid;                        // a category row : its id ; a merit row : below
        for (int c = 0; c < 8; ++c) {
            u32 v = 0, col = 0; memcpy(&v, b + 0x28 + 4 * c, 4); memcpy(&col, b + 8 + 4 * c, 4);
            switch (b[c]) {
            case 0x1E: if (cat) r.id = (int)v; r.colName = col; break;
            case 0x08: r.lvl = (int)v - 1; r.colLvl = col; break;
            case 0x1F: r.cost = v > 1 ? (int)v - 1 : -1; r.colCost = col; break;
            case 0x07: r.cap = (int)v; break;
            default: break;
            }
        }
    }
    // meritinf's numbers : merits left (the merit mirror), the category under the hand / shown, and its group 2 (jobs)
    PwMem pw; if (read_pointwatch(pw) && pw.merOk) K.meritsLeft = pw.merits;
    int cc = cat;
    if (!cc) { const int r = K.cursor - K.top; if (r >= 0 && r < K.vis && K.top + r < K.n) cc = K.row[r].id; }
    K.comboCat = cc;
    const bool all = merit_spent_all(K.spentAll);
    for (int c = 0; c < 96; ++c) K.capAll[c] = all ? (short)merit_cap(c) : (short)-1;
    if (cc > 0 && all) {
        K.spent = K.spentAll[cc]; K.cap = K.capAll[cc];
        if (cc >= 6 && cc <= 28 && cc != 26) { K.spent2 = K.spentAll[cc + 26]; K.cap2 = K.capAll[cc + 26]; }
    } else if (cc > 0) K.spent = K.spent2 = -1;
    K.focused = focus == T.obj; K.open = true;
    return true;
}
u32 win_named(u32 mgr, const char* want);   // below
// the equipment SET's grid (mcresed, MacroPalette -> Edit Equip. Set -> Edit) : the same 4 x 4 entries as `equip` ; the set
// being edited = handler +0x78, 16 u32 (item id << 16 | 1, or 2 = keep the piece worn), the order of the set records
bool equip_set_grid(u32 obj, NativeEquip& E) {
    u32 hd = 0; unsigned char b[0x40];
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !rdblk(hd + 0x78, b, sizeof(b))) return false;
    for (int s = 0; s < 16; ++s) { u32 v = 0; memcpy(&v, b + s * 4, 4); E.id[s] = (v & 3) == 1 ? (unsigned short)(v >> 16) : 0; E.keep[s] = (v & 3) == 2; }
    E.idsOk = true; E.setMode = true;
    if (g_es.open && g_es.cursor >= 1 && g_es.cursor <= 20) lstrcpynA(E.setName, g_es.name[g_es.cursor - 1], sizeof(E.setName));
    return true;
}
static int client_item_bag(const unsigned char* row, unsigned short wantId);   // the bag of a list row (defined below)
bool equip_read(u32 mgr, u32 focus, NativeEquip& E) {
    memset(&E, 0, sizeof(E)); E.lcursor = -1;
    u32 node = 0; if (!mgr || !safe_read(mgr + MGR_OPEN_LIST, &node)) return false;
    u32 obj = 0;
    for (int g = 0; valid_ptr(node) && g < 400 && !obj; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "equip") && rd8(o + OBJ_CLOSING, cl) && !cl) obj = o;
        node = next;
    }
    bool setGrid = false;
    if (!obj && (obj = win_named(mgr, "mcresed")) != 0) setGrid = true;
    if (!obj) return false;
    short cur = 0;
    if (!rd16(obj + 0x4C, cur) || !rd16(obj + OBJ_RECT, E.rx0) || !rd16(obj + OBJ_RECT + 2, E.ry0) || !rd16(obj + OBJ_RECT + 4, E.rx1) || !rd16(obj + OBJ_RECT + 6, E.ry1)) return false;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return false;
    E.uiW = (short)(wh & 0xFFFF); E.uiH = (short)(wh >> 16);
    if (E.uiW < 320 || E.uiH < 240 || E.uiW > 8000 || E.uiH > 8000) return false;
    if (E.ry0 >= E.uiH) { E.ry0 = (short)(E.ry0 - HIDE_DY); E.ry1 = (short)(E.ry1 - HIDE_DY); }
    E.cursor = cur >= 1 && cur <= 16 ? cur : 0;
    if (setGrid) { if (!equip_set_grid(obj, E)) return false; }
    else { EquipSet es; if (read_equipment(es)) { E.idsOk = true; for (int s = 0; s < 16; ++s) E.id[s] = es.id[s]; } }
    if (!setGrid) {   // each slot's bag : the grid's copy at handler +0x34 + s*4 (bags 8, 10..16 = Mog Wardrobe 1, 2..8)
        u32 hd = 0;
        if (safe_read(obj + OBJ_HANDLER, &hd) && valid_ptr(hd)) for (int s = 0; s < 16; ++s) {
            u32 bag = 0; if (!safe_read(hd + 0x34 + (u32)s * 4, &bag)) break;
            E.ward[s] = (unsigned char)(bag == 8 ? 1 : (bag >= 10 && bag <= 16) ? bag - 8 : 0);
        }
    }
    const u32 blk = setGrid ? 0 : fm_addr(FM_PW_BLOCK); unsigned char b[0x14];
    if (blk && rdblk(blk + 0x20, b, sizeof(b))) {
        unsigned short a = 0, d = 0; memcpy(&a, b, 2); memcpy(&d, b + 2, 2); E.atk = a; E.def = d;
        for (int i = 0; i < 8; ++i) memcpy(&E.res[i], b + 4 + 2 * i, 2);
        E.statsOk = a < 10000 && d < 10000;
    }
    E.focused = focus == obj; E.open = true;
    if (!setGrid) panel_read(mgr, "money", E.money);                     // Current Gil
    { NativePanel X; E.compare = panel_read(mgr, "itemxinf", X) && X.open;
      static int was = -1, said = 0;                                      // measured, not guessed : each change, bounded
      if ((int)E.compare != was && said < 20) { ++said; was = (int)E.compare; windower::debug::log("NATIVEUI equipment : compare card %s (itemxinf rect %d,%d)", E.compare ? "UP" : "down", X.rx0, X.ry0); } }
    E.gilOk = !setGrid && read_player_gil(E.gil);
    // the slot's item list (inventor in its equipment mode)
    TextList T;
    if (tl_find(mgr, "inventor", T)) {
        u32 rows = 0;
        if (safe_read(T.h + 0x38, &rows) && (T.count == 0 || valid_ptr(rows))) {
            E.ln = T.count; E.ltop = T.top; E.lvis = T.vis > 16 ? 16 : T.vis; E.lcursor = T.cursor;
            E.lx0 = T.rx0; E.ly0 = T.ry0; E.lx1 = T.rx1; E.ly1 = T.ry1;
            bool ok = true;
            for (int i = 0; i < E.lvis && E.ltop + i < E.ln && ok; ++i) {
                unsigned char r[0x54]; if (!rdblk(rows + (u32)(E.ltop + i) * 0x54, r, sizeof(r))) { ok = false; break; }
                int rec = 0; u32 id = 0, cnt = 0, col = 0; memcpy(&rec, r + 0x48, 4); memcpy(&id, r + 0x2C, 4); memcpy(&cnt, r + 0x30, 4); memcpy(&col, r + 0x0C, 4);
                NativeEqRow& w = E.lrow[i]; w.header = rec == -1; w.id = (unsigned short)(id & 0xFFFF); w.count = (int)(cnt > 9999 ? 9999 : cnt); w.col = col;
                w.bag = (signed char)client_item_bag(r, w.id);
                if (rec == -1) {                                      // a row with no item : cell 1 = its TEXT (type 0x41 the bag chooser, its arrow ; 0x01 a plain line,
                    w.id = 0; w.count = 0;                              // the set editor's "Remove piece." -- live 2026-11-25) ; its +0x2C is that text's pointer, not an id
                    u32 v = 0; memcpy(&v, r + 0x2C, 4);
                    if ((r[1] & 0x3F) == 1 && valid_ptr(v)) { char t[24]; if (rdblk(v, t, sizeof(t) - 1)) { t[23] = 0; int o2 = 0; for (int j2 = 0; t[j2] && o2 < 23; ++j2) if ((unsigned char)t[j2] >= 0x20 && (unsigned char)t[j2] < 0x7F) w.text[o2++] = t[j2]; w.text[o2] = 0; } }
                    w.header = r[1] == 0x41;
                }
            }
            E.lopen = ok; E.lfocused = focus == T.obj;
        }
    }
    return true;
}
// the main menu's Synthesis : the grid (tskill1), History (cmbhlst) -- docs/notes/synthesis-re-2026-11-19.md
u32 win_named(u32 mgr, const char* want) {
    u32 node = 0; if (!mgr || !safe_read(mgr + MGR_OPEN_LIST, &node)) return 0;
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, want) && rd8(o + OBJ_CLOSING, cl) && !cl) return o;
        node = next;
    }
    return 0;
}
// the k-th entry child's state (1-based ; -1 unreadable)
int entry_state(u32 obj, int want) {
    u32 cn = 0; safe_read(obj + 0x14, &cn); int k = 0;
    for (int g = 0; valid_ptr(cn) && g < 64; ++g) {
        u32 cnext = 0, ch = 0; unsigned char cdead = 0; short type = -1; safe_read(cn, &cnext); safe_read(cn + 0x10, &ch); rd8(cn + 0x14, cdead);
        if (valid_ptr(ch) && !cdead && rd16(ch, type) && type == 1 && ++k == want) { u32 st = 0; return safe_read(ch + 0x10, &st) ? (int)(st & 0xFF) : -1; }
        cn = cnext;
    }
    return -1;
}
bool syn_read(u32 mgr, u32 focus, NativeSynth& Y) {
    memset(&Y, 0, sizeof(Y)); Y.hCursor = -1;
    { NativePanel CM; if (!panel_read(mgr, "cmbmenu", CM)) return false; }
    Y.open = true;
    const u32 to = win_named(mgr, "tskill1");
    u32 th = 0, back = 0;
    if (to && safe_read(to + OBJ_HANDLER, &th) && valid_ptr(th) && safe_read(th + 8, &back) && back == to) {
        unsigned char b[0x78]; short cur = 0;
        if (rdblk(th, b, sizeof(b)) && rd16(to + 0x4C, cur) && rd16(to + OBJ_RECT, Y.gx0) && rd16(to + OBJ_RECT + 2, Y.gy0)) {
            u32 wh = 0; safe_read(mgr + 0x80, &wh); Y.gUiW = (short)(wh & 0xFFFF); Y.gUiH = (short)(wh >> 16);
            if (Y.gUiW >= 320 && Y.gUiH >= 240 && Y.gUiW <= 8000 && Y.gUiH <= 8000) {
                if (Y.gy0 >= Y.gUiH) Y.gy0 = (short)(Y.gy0 - HIDE_DY);
                u32 mode = 0; memcpy(&mode, b + 0x70, 4);
                Y.gridMode = (int)mode; Y.gridCursor = cur >= 1 && cur <= 10 ? cur : 0;
                memcpy(&Y.crystalId, b + 0x20, 2); Y.crystalHave = b[0x14] != 0;
                for (int i = 0; i < 8; ++i) {
                    memcpy(&Y.slotId[i], b + 0x22 + 2 * i, 2); Y.slotQty[i] = b[0x36 + i];
                    Y.slotMiss[i] = Y.slotId[i] && mode == 2 && (signed char)b[0x15 + i] < 0;
                }
                Y.synAllowed = entry_state(to, 9) != 5;
                Y.gridFocused = focus == to; Y.gridOpen = mode <= 2;
            }
        }
    }
    TextList T;
    if (tl_find(mgr, "cmbhlst", T)) {
        u32 rows = 0;
        if (safe_read(T.h + 0x38, &rows) && (T.count == 0 || valid_ptr(rows))) {
            Y.hN = T.count; Y.hTop = T.top; Y.hVis = T.vis > 16 ? 16 : T.vis; Y.hCursor = T.cursor;
            Y.hx0 = T.rx0; Y.hy0 = T.ry0; Y.hUiW = T.uiW; Y.hUiH = T.uiH;
            bool ok = true;
            for (int i = 0; i < Y.hVis && Y.hTop + i < Y.hN && ok; ++i) {
                u32 node = 0; short id = 0; unsigned char fav = 0;
                ok = safe_read(rows + (u32)(Y.hTop + i) * 0x54 + 0x48, &node) && valid_ptr(node) && rd16(node + 6, id) && rd8(node + 9, fav);
                Y.hItem[i] = (unsigned short)id; Y.hFav[i] = (fav & 0x80) != 0;
            }
            Y.histOpen = ok; Y.histFocused = focus == T.obj;
        }
    }
    return true;
}
// the quantity box `itemctrl` (a stack : the bin's retrieve, a synthesis material) : handler +0x22 max, +0x23 value
void qty_read(u32 mgr, u32 focus, NativeItems& I) {
    {
        u32 node = 0, qo = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
        for (int g = 0; valid_ptr(node) && g < 400 && !qo; ++g) {
            u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
            safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
            if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "itemctrl") && rd8(o + OBJ_CLOSING, cl) && !cl) qo = o;
            node = next;
        }
        u32 qh = 0; unsigned char mx = 0, v = 0;
        if (qo && safe_read(qo + OBJ_HANDLER, &qh) && valid_ptr(qh) && rd8(qh + 0x22, mx) && rd8(qh + 0x23, v)) {
            I.qtyOk = mx >= 1 && v <= mx; I.qtyVal = v; I.qtyMax = mx; I.qtyFocused = focus == qo;
        }
        static int saidQ = 0; static bool wasQ = false;
        if (!!qo != wasQ && saidQ < 10) { ++saidQ; wasQ = !!qo;
            windower::debug::log("NATIVEUI items : quantity box (itemctrl) %s -- value %d / max %d%s", qo ? "open" : "closed", I.qtyVal, I.qtyMax, qo ? (I.qtyOk ? " : AioHUD draws it" : " : NOT plausible, the client's stays") : ""); }
    }
}
// the main menu's Items : inventor with handler +0x90 == 1 (set by the main menu's opener only ; Equipment's and the action
// menu's leave it 0), the Recycling Bin (bank) not open
// THE BAG OF A LIST ROW (2026-11-27, "on ne sait pas dans quel sac on est") : a text-list row of an item holds, at +0x28,
// the address of the client's OWN item record (0x2C bytes : u16 id, u16 index in its bag, u32 count ...). The client's
// bags are ONE array, 18 bags x 81 records, each 0x2C -- measured live : the inventory's record and Wardrobe 2's start
// exactly 10 x 0xDEC apart. The bag is then (record - index * 0x2C - base) / 0xDEC, the base being the inventory's
// record 0 : the GIL entry (id 0xFFFF, count = your gil). The base is FOUND, never hard-coded : from a row's bag start,
// step back one bag at a time until a record reads 0xFFFF + your gil. Cached ; dropped when it stops checking out.
static u32 g_cliItemBase = 0;
static bool cli_base_ok(u32 b) {
    if (!valid_ptr(b)) return false;
    unsigned char e[8]; if (!rdblk(b, e, sizeof(e))) return false;
    unsigned short id = 0; u32 cnt = 0; memcpy(&id, e, 2); memcpy(&cnt, e + 4, 4);
    unsigned gil = 0; if (!read_player_gil(gil)) return false;
    return id == 0xFFFF && cnt == gil;
}
static int client_item_bag(const unsigned char* row, unsigned short wantId) {
    u32 ip = 0; memcpy(&ip, row + 0x28, 4);
    if (!wantId || !valid_ptr(ip)) return -1;
    unsigned char e[4]; if (!rdblk(ip, e, sizeof(e))) return -1;
    unsigned short id = 0, idx = 0; memcpy(&id, e, 2); memcpy(&idx, e + 2, 2);
    if (id != wantId || idx > 80) return -1;                               // not the record we think : no bag shown
    const u32 start = ip - (u32)idx * 0x2Cu;
    if (g_cliItemBase && !(start >= g_cliItemBase && (start - g_cliItemBase) % 0xDECu == 0 && (start - g_cliItemBase) / 0xDECu < 18 && cli_base_ok(g_cliItemBase))) {
        static int said = 0; if (said < 4) { ++said; windower::debug::log("NATIVEUI item bags : the base %08X no longer checks out -- found again", g_cliItemBase); }
        g_cliItemBase = 0;
    }
    if (!g_cliItemBase) {
        for (int k = 0; k < 18; ++k) {
            const u32 b = start - (u32)k * 0xDECu;
            if (cli_base_ok(b)) { g_cliItemBase = b; static int said = 0; if (said < 4) { ++said; windower::debug::log("NATIVEUI item bags : base found at %08X (the row's bag %d)", b, k); } break; }
        }
        if (!g_cliItemBase) return -1;
    }
    const u32 d = start - g_cliItemBase;
    return d % 0xDECu == 0 && d / 0xDECu < 18 ? (int)(d / 0xDECu) : -1;
}
bool items_read(u32 mgr, u32 focus, NativeItems& I, bool layout = false) {   // layout : the Mog House Layout flow's furnishings (no mode to test)
    memset(&I, 0, sizeof(I)); I.itCursor = -1; I.binCursor = -1;
    TextList T; if (!tl_find(mgr, "inventor", T)) return false;
    {   // `bank` open : the Recycling Bin when its delegate's bag is 0x11 (else a Mog House storage : not ours)
        NativePanel BP;
        if (panel_read(mgr, "bank", BP)) {
            TextList B; u32 dl = 0, bag = 0; static int said = 0;
            const bool tl = tl_find(mgr, "bank", B);
            const bool dOk = tl && safe_read(B.h + 0x58, &dl) && valid_ptr(dl) && safe_read(dl + 8, &bag);
            const bool bagOk = dOk && bag >= 1 && bag <= 0x11 && bag != 3;   // a storage bag (Mog House), or the Recycling Bin
            static u32 saidBag = 0xFFFFFFFFu;
            if (said < 12 && bag != saidBag) { ++said; saidBag = bag; windower::debug::log("NATIVEUI items : 'bank' open -- text list %s (rows %d, top %d, vis %d, cursor %d), delegate %08X bag %u%s",
                tl ? "read" : "UNREADABLE", B.count, B.top, B.vis, B.cursor, dl, bag, !bagOk ? " -- not a bag AioHUD knows : the client's" : bag == 0x11 ? " -> the Recycling Bin, AioHUD draws it" : " -> a Mog House storage, AioHUD draws it (with the inventory beside)"); }
            if (!bagOk) return false;
            u32 rows = 0; if (!safe_read(B.h + 0x38, &rows) || (B.count > 0 && !valid_ptr(rows))) return false;
            I.binMode = true; I.binBag = (int)bag; I.binN = B.count; I.binTop = B.top; I.binVis = B.vis > 16 ? 16 : B.vis; I.binCursor = B.cursor;
            I.bx0 = B.rx0; I.by0 = B.ry0; I.binUiW = B.uiW; I.binUiH = B.uiH; I.binFocused = focus == B.obj;
            for (int i = 0; i < I.binVis && I.binTop + i < I.binN; ++i) {
                unsigned char r[0x54]; if (!rdblk(rows + (u32)(I.binTop + i) * 0x54, r, sizeof(r))) return false;
                u32 id = 0, cnt = 0, col = 0; memcpy(&id, r + 0x2C, 4); memcpy(&cnt, r + 0x30, 4); memcpy(&col, r + 0x0C, 4);
                NativeItemRow& w = I.binRow[i];
                w.itemId = (unsigned short)(id & 0xFFFF); w.itemCount = (int)(cnt > 9999 ? 9999 : cnt); w.itemCol = col; w.tempRow = false;
            }
            { ItemBagInfo bi; if (item_bag_info((int)bag, bi) && bi.max) I.binCap = bi.max; }
            static int saidR = 0;
            if (saidR < 4) { ++saidR; windower::debug::log("NATIVEUI items : bin rows %d/%d, row 0 id %u count %d colour %08X", I.binN, I.binCap, I.binRow[0].itemId, I.binRow[0].itemCount, I.binRow[0].itemCol); }
        }
    }
    if (!I.binMode) {
        unsigned char fromMain = 0; rd8(T.h + 0x90, fromMain);
        // a TRADE's picker (player or NPC handover) : AioHUD draws it beside its trade panel, whatever the open mode says
        // (2026-11-20, an NPC trade : "l'inventaire a cote c'est celui du jeu" -- the handover's mode is not 1)
        static int saidTm = 0; static unsigned char lastTm = 0xFF;
        if (g_trade.open && fromMain != lastTm && saidTm < 8) { ++saidTm; lastTm = fromMain; windower::debug::log("NATIVEUI items : the trade's picker (open mode %u, %s) -- AioHUD draws it", fromMain, g_trade.npc ? "NPC trade" : "player trade"); }
        // View House (mogcont) away from the Mog House : the storages you cannot touch there open `inventor` on THEIR
        // contents, read-only (2026-11-26 : the Mog Safe's list and its card stayed the client's). The bag : mogcont's entry
        const u32 mc = fromMain != 1 && !g_trade.open && !layout ? win_named(mgr, "mogcont") : 0;
        if (mc) {
            short e = 0; rd16(mc + 0x4C, e);
            static const int BAG_OF[16] = { 0, 1, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };   // entry -> bag (map-menus : mogcont)
            I.viewBag = e >= 1 && e <= 15 ? BAG_OF[e] : 0;
            static int saidV = 0; static int lastE = -1;
            if (e != lastE && saidV < 8) { ++saidV; lastE = e; windower::debug::log("NATIVEUI items : View House lists a storage (entry %d -> bag %d) -- AioHUD draws it, read-only", e, I.viewBag); }
            if (!I.viewBag) return false;
        }
        else if (fromMain != 1 && !g_trade.open && !layout) {      // Synthesis's pickers (cmbmenu up) : the crystals, or the materials beside tskill1
            NativePanel CM, TS; if (!panel_read(mgr, "cmbmenu", CM)) return false;
            I.synMode = panel_read(mgr, "tskill1", TS) ? 2 : 1;
        }
    }
    if (I.binMode || I.synMode) qty_read(mgr, focus, I);
    short tmp = 0; if (!rd16(T.h + 0x54, tmp) || tmp < 0 || tmp > T.count) return false;
    u32 rows = 0; if (!safe_read(T.h + 0x38, &rows) || (T.count > 0 && !valid_ptr(rows))) return false;
    I.itN = T.count; I.itTop = T.top; I.itVis = T.vis > 16 ? 16 : T.vis; I.itCursor = T.cursor; I.tempRows = tmp;
    I.rx0 = T.rx0; I.ry0 = T.ry0; I.rx1 = T.rx1; I.ry1 = T.ry1; I.uiW = T.uiW; I.uiH = T.uiH;
    for (int i = 0; i < I.itVis && I.itTop + i < I.itN; ++i) {
        unsigned char r[0x54]; if (!rdblk(rows + (u32)(I.itTop + i) * 0x54, r, sizeof(r))) return false;
        u32 id = 0, cnt = 0, col = 0; memcpy(&id, r + 0x2C, 4); memcpy(&cnt, r + 0x30, 4); memcpy(&col, r + 0x0C, 4);
        NativeItemRow& w = I.itRow[i];
        w.itemId = (unsigned short)(id & 0xFFFF); w.itemCount = (int)(cnt > 9999 ? 9999 : cnt); w.itemCol = col; w.tempRow = I.itTop + i < tmp;
    }
    I.invUsed = I.itN - tmp;
    { ItemBagInfo bi; if (item_bag_info(I.viewBag, bi) && bi.max) I.invCap = bi.max; }
    I.focused = focus == T.obj; I.open = true;
    return true;
}
// the two item cards' page 2, read from their handler (+0x24 the item, +0x1B8 augments, +0x2C "<...>", +0x278 item level)
void item_extra_poll(u32 mgr) {
    static const char* const W[2] = { "iteminfo", "itemxinf" };
    for (int c = 0; c < 2; ++c) {
        ItemExtra& X = g_iix[c]; X.id = 0;
        u32 node = 0; if (!mgr || !safe_read(mgr + MGR_OPEN_LIST, &node)) continue;
        u32 obj = 0;
        for (int g = 0; valid_ptr(node) && g < 400 && !obj; ++g) {
            u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
            safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
            if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, W[c]) && rd8(o + OBJ_CLOSING, cl) && !cl) obj = o;
            node = next;
        }
        u32 h = 0; short id = 0;
        if (!obj || !safe_read(obj + OBJ_HANDLER, &h) || !valid_ptr(h) || !rd16(h + 0x24, id) || !id) continue;
        unsigned char a[0xC0], l[0x80], v[0xC0];
        if (!rdblk(h + 0x1B8, a, sizeof(a)) || !rdblk(h + 0x2C, l, sizeof(l)) || !rdblk(h + 0x278, v, sizeof(v))) continue;
        item_text_detail::decode(a, sizeof(a), X.aug, sizeof(X.aug));
        item_text_detail::decode(l, sizeof(l), X.line, sizeof(X.line));
        item_text_detail::decode(v, sizeof(v), X.ilvl, sizeof(X.ilvl));
        X.id = (unsigned)(unsigned short)id;
        // THE PAGE IT SHOWS (2026-11-29, measured : numpad - cycled the Nyame mail's card 0 -> 1 -> 2 -> 0 ; handler +0x36C
        // the lines shown, 12 / 11 / 7) : the low byte of +0x380. Unreadable or out of range : the first page
        {   unsigned char pg = 0; X.page = rd8(h + 0x380, pg) && pg < 8 ? (int)pg : 0;
            static int lastPg[2] = { -1, -1 }, saidP = 0;
            if (X.page != lastPg[c] && saidP < 30) { ++saidP; lastPg[c] = X.page; windower::debug::log("NATIVEUI %s page %d (item %u)", W[c], X.page, (unsigned)(unsigned short)id); } }
        static unsigned lastId[2] = { 0, 0 }; static int said = 0;
        if (X.id != lastId[c] && said < 30) { ++said; lastId[c] = X.id;
            char a60[64]; lstrcpynA(a60, X.aug, sizeof(a60)); for (char* p = a60; *p; ++p) if (*p == '\n') *p = '|';
            windower::debug::log("NATIVEUI %s page 2 : item %u, augments '%s', line '%s', '%s'", W[c], X.id, a60, X.line, X.ilvl); }
    }
}
// the skill array : FM_PW_BLOCK + 0x60 (the 0x062 handler's copy) ; plausible = every level <= 1000
bool skills_read(NativeSkills& K) {
    memset(&K, 0, sizeof(K));
    const u32 blk = fm_addr(FM_PW_BLOCK); if (!blk) return false;
    for (int i = 0; i < 64; i += 2) {
        u32 w = 0; if (!safe_read(blk + 0x60 + (u32)i * 2, &w)) return false;
        K.v[i] = (unsigned short)(w & 0xFFFF); K.v[i + 1] = (unsigned short)(w >> 16);
    }
    bool any = false;
    for (int i = 1; i < 48; ++i) { if ((K.v[i] & 0x7FFF) > 1000) return false; if (K.v[i] != 0x8000 && K.v[i]) any = true; }
    K.ok = any;
    return K.ok;
}
// an open panel by name : its rect (parked : where it would be) ; false when not open
bool panel_read(u32 mgr, const char* want, NativePanel& P) {
    memset(&P, 0, sizeof(P));
    u32 node = 0; if (!mgr || !safe_read(mgr + MGR_OPEN_LIST, &node)) return false;
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, want)
            && rd8(o + OBJ_CLOSING, cl) && !cl && rd16(o + OBJ_RECT, P.rx0) && rd16(o + OBJ_RECT + 2, P.ry0) && rd16(o + OBJ_RECT + 4, P.rx1) && rd16(o + OBJ_RECT + 6, P.ry1)) {
            u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return false;
            P.uiW = (short)(wh & 0xFFFF); P.uiH = (short)(wh >> 16);
            if (P.uiW < 320 || P.uiH < 240 || P.uiW > 8000 || P.uiH > 8000) return false;
            if (P.ry0 >= P.uiH) { P.ry0 = (short)(P.ry0 - HIDE_DY); P.ry1 = (short)(P.ry1 - HIDE_DY); }
            P.open = true; return true;
        }
        node = next;
    }
    return false;
} int g_mainBad = 0; DWORD g_mainGoodSince = 0;
NativeFep g_fep; DWORD g_fepDrawnMs = 0; int g_fepBadLog = 0; u32 g_fepIn = 0;
int eff_hide(const UiConfig& c) {
    int h = c.nuHide;
    // the windows AioHUD does not redraw but REPLACES with a module : hidden only while that module shows -- never
    // leave the player without a chat log or a party list (the config audit 2026-11-26)
    if (!c.chShow[0] && !c.chShow[1]) h &= ~NU_CHAT;
    // Party / Alliance (2026-11-27) : the game's windows FOLLOW AioHUD's boxes -- shown by AioHUD, hidden in the game ;
    // switched off in AioHUD, back in the game. Two party lists on screen was never a choice, only a missed setting.
    if (c.partyShow) h |= (NU_PARTY | NU_COST); else h &= ~(NU_PARTY | NU_COST);
    if (c.allyShow)  h |= NU_ALLY;               else h &= ~NU_ALLY;
    if (g_actFail) h &= ~NU_ACT;
    if (g_npcFail) h &= ~NU_NPC;
    if (g_mainFail) h &= ~NU_MAIN;
    if (g_tbFail) h &= ~NU_HELP;     // AioHUD's top bar cannot read the client's : the client's own shows
    if (g_mcFail) h &= ~NU_MACRO;    // the same for the macro bar
    if (g_nsFail) h &= ~NU_NET;      // ... and the connection box
    if (g_trFail) h &= ~NU_TRADE;    // ... and the trade
    if (g_dlgFail) h &= ~NU_DIALOG;  // ... and the confirms
    return h;
}

// ---- resolution (bounded retry : a miss right after load must not kill the feature for the session, rule 10) ----
u32   g_setter = 0, g_moveto = 0;
// The two client functions that move a LIST RELATIVE to where it already is (found 2026-11-15, both optional : without
// them the engine works, a list's scrollbar just lags) :
//   g_listPlace  FUN_054A0D60 (stdcall(holder, list), ret 8) puts a list beside its parent menu : x = the list's CURRENT x, y
//                computed ; then it writes the scrollbar itself (obj+0x88 = old right - 8, that y) AFTER the move.
//   g_listRelRet the return address of FUN_05563DE0's move-to call : x = current x, y = current y + delta.
u32   g_listPlace = 0, g_listRelRet = 0;
int   g_tries = 0; DWORD g_nextTry = 0; bool g_loggedSlow = false;
bool  g_recovered = false;
char  g_why[96] = "not needed (nothing hidden or moved)";

void image_range(u32& lo, u32& hi) {
    lo = hi = 0; const u32 b = ffximain_base(); if (!b) return;
    u32 e = 0, sz = 0; if (!safe_read(b + 0x3C, &e) || !safe_read(b + e + 0x50, &sz) || !sz || sz > 0x4000000) return;
    lo = b; hi = b + sz;
}
// AOB with a wildcard window [wlo,whi) ; returns the address only when it is UNIQUE
// Relay-aware (model/hook_relay.h) : our JMPs stay in the client's code for good, so a hooked function's own prologue is
// compared with the bytes the client had there -- or the second load would never find what the first one hooked.
u32 aob_unique(const unsigned char* P, int n, int wlo, int whi) {
    u32 lo = 0, hi = 0; image_range(lo, hi); if (!lo || n > 96) return 0;
    bool W[96]; for (int i = 0; i < n; ++i) W[i] = (i >= wlo && i < whi);
    return relay_aware_find(lo, hi, P, W, n);
}

bool manager_ok(u32 mgr);
// The manager is a STATIC object of the client (FFXiMain's image) : once proven it does not move for the session.
// fm's live-menu slot can be swapped under us for a decoy that also showed "two different menu names" (2026-11-23 :
// +0x622A44 -> +0x622AB0 'newt'/'menu', and -> +0x623988 'usta'/'ytop') ; slot - 0x54 is then no manager at all and
// EVERY native-UI write stopped -- the shutdown restore included, which left the windows parked off-screen (the
// auction house "no longer popped" in the next sessions). So : a derived address is used only once PROVEN, and the
// last proven one is kept while the slot is wrong.
u32 g_mgrGood = 0, g_mgrBad = 0;
u32 manager() {
    const u32 slot = fm_addr(FM_MENU_PTR);
    const u32 m = slot ? slot - MGR_BEFORE_MENU_SLOT : 0;
    if (!m) return g_mgrGood;
    if (m == g_mgrGood) return m;
    if (m != g_mgrBad) {
        if (manager_ok(m)) {
            if (g_mgrGood) windower::debug::log("NATIVEUI manager moved : %08X -> %08X (proven)", g_mgrGood, m);
            g_mgrGood = m; g_mgrBad = 0; return m;
        }
        g_mgrBad = m;
        windower::debug::log("NATIVEUI manager derived from the live-menu slot (%08X) is NOT a manager -- %s", m,
                             g_mgrGood ? "keeping the last proven one" : "none proven yet");
    }
    return g_mgrGood ? g_mgrGood : m;
}
// the manager is PROVEN, not assumed : its definition list must hold real menu definitions
bool manager_ok(u32 mgr) {
    u32 node = 0; if (!mgr || !safe_read(mgr + MGR_DEF_LIST, &node)) return false;
    int good = 0; char nm[9];
    for (int g = 0; valid_ptr(node) && g < 200; ++g) {
        u32 next = 0, def = 0; safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &def);
        if (valid_ptr(def) && rdname(def, nm)) ++good;
        node = next;
    }
    return good >= 50;
}

// The crash-recovery files live in data\ : this client's is native_ui_undo_<pid>.txt (native_ui_undo.h -- one per
// process, so a second client of a multibox never consumes or deletes the first one's).
const char* undo_dir() { static char p[MAX_PATH] = {0}; if (!p[0]) plugin_path(p, sizeof(p), "data"); return p; }
const char* undo_path() {
    static char p[MAX_PATH] = {0};
    if (!p[0]) aio::undo::path_for(p, sizeof(p), undo_dir(), (unsigned)GetCurrentProcessId());
    return p;
}
// A pid is "running" only when it is the same game client : a pid reused by another program counts as closed.
bool undo_alive(unsigned pid, void*) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    DWORD code = 0; bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    if (alive) {
        char mine[MAX_PATH] = {0}, his[MAX_PATH] = {0}; DWORD n = MAX_PATH;
        GetModuleFileNameA(NULL, mine, MAX_PATH);
        if (QueryFullProcessImageNameA(h, 0, his, &n)) {
            const char* a = strrchr(mine, '\\'); const char* b = strrchr(his, '\\');
            alive = !_stricmp(a ? a + 1 : mine, b ? b + 1 : his);
        }
    }
    CloseHandle(h);
    return alive;
}
void undo_log(const char* line, void*) { windower::debug::log("%s", line); }

u32 def_by_name(u32 mgr, const char* want) {
    u32 node = 0; safe_read(mgr + MGR_DEF_LIST, &node); char nm[9];
    for (int g = 0; valid_ptr(node) && g < 2000; ++g) {
        u32 next = 0, def = 0; safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &def);
        if (valid_ptr(def) && rdname(def, nm) && !strcmp(nm, want)) return def;
        node = next;
    }
    return 0;
}

// A previous session that ended WITHOUT shutdown (crash, killed client) left records shifted in game memory -- the
// client keeps them until it restarts. The file names every record we had moved and where it really belongs.
// Files : this client's own (a reload without shutdown) and those of clients that no longer run ; a running OTHER
// client's file is left alone. Missed records stay in their file for the next load (bounded : undo::MAX_TRIES).
bool undo_apply(const char* nm, int x, int y, void* u) {
    const u32 rec = layout_rec(def_by_name(*(const u32*)u, nm));
    short oldX = 0;
    return rec && rd16(rec + REC_X, oldX) && wr_xy(rec, (short)x, (short)y, oldX, nm) == XY_OK;   // a half-written record is not "restored"
}
void recover_from_file(u32 mgr) {
    const aio::undo::Hooks h = { undo_alive, undo_apply, undo_log, &mgr };
    const aio::undo::Result r = aio::undo::recover_all(undo_dir(), (unsigned)GetCurrentProcessId(), h);
    windower::debug::log("NATIVEUI recovery : %d file(s), %d record(s) put back, %d missed (kept), %d given up, %d file(s) cleaned, %d of a running client left alone",
                         r.files, r.put, r.missed, r.dropped, r.cleaned, r.skipped);
}

void save_undo() {
    if (!g_anyApplied) { DeleteFileA(undo_path()); return; }
    FILE* f = fopen(undo_path(), "w");
    if (!f) { windower::debug::log("NATIVEUI undo file NOT written (%s) -- a crash now would leave windows moved until the client restarts", undo_path()); return; }
    for (int i = 0; i < g_eN; ++i) if (g_e[i].ax || g_e[i].ay) fprintf(f, "%s|%d|%d\n", g_e[i].name, g_e[i].ox, g_e[i].oy);
    fclose(f);
}

// true when a CALL rel32 at `at` lands on the client's move-to function
bool calls_moveto(u32 at) {
    if (!at || !g_moveto) return false;
    unsigned char op = 0; int rel = 0;
    __try { op = *(const unsigned char*)at; rel = *(const int*)(at + 1); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return op == 0xE8 && at + 5 + (u32)rel == g_moveto;
}

bool resolve() {
    if (g_setter && g_moveto) return true;
    const DWORD now = GetTickCount();
    if (g_tries && (int)(now - g_nextTry) < 0) return false;
    ++g_tries;
    g_nextTry = now + (g_tries < 30 ? 2000u : 30000u);   // fast for a minute, then slow -- never "give up forever"
    const u32 mgr = manager();
    if (!manager_ok(mgr)) { lstrcpynA(g_why, "menu manager not found yet", sizeof(g_why)); goto miss; }
    if (!g_setter) {   // 83 EC 08 56 8B F1 8D 4E 14 E8 ?? ?? ?? ?? 85 C0 89 44 24 08 C7 44 24 04 00 00 00 00 0F 84
        static const unsigned char P[] = { 0x83,0xEC,0x08,0x56,0x8B,0xF1,0x8D,0x4E,0x14,0xE8,0,0,0,0,0x85,0xC0,0x89,0x44,0x24,0x08,0xC7,0x44,0x24,0x04,0,0,0,0,0x0F,0x84 };
        g_setter = aob_unique(P, sizeof(P), 10, 14);
    }
    if (!g_moveto) {   // 83 EC 0C 66 8B 44 24 14 53 55 8B 6C 24 18 56 8B
        static const unsigned char P[] = { 0x83,0xEC,0x0C,0x66,0x8B,0x44,0x24,0x14,0x53,0x55,0x8B,0x6C,0x24,0x18,0x56,0x8B };
        g_moveto = aob_unique(P, sizeof(P), 0, 0);
    }
    if (!g_setter || !g_moveto) { _snprintf(g_why, sizeof(g_why), "client functions not found (setter %s, move-to %s)", g_setter ? "ok" : "MISSING", g_moveto ? "ok" : "MISSING"); g_why[sizeof(g_why) - 1] = 0; goto miss; }
    windower::debug::log("NATIVEUI resolved after %d tr%s : manager %08X, setter FFXiMain+0x%X, move-to FFXiMain+0x%X",
                         g_tries, g_tries > 1 ? "ies" : "y", mgr, g_setter - ffximain_base(), g_moveto - ffximain_base());
    {   // relative list movers : each must CALL move-to at a known spot, or it is not the function we think it is
        static const unsigned char LP[] = { 0x8B,0x44,0x24,0x04,0x83,0xEC,0x18,0x53,0x56,0x57,0x8B,0x38,0x33,0xDB,0x3B,0xFB,0x0F,0x84 };
        static const unsigned char LR[] = { 0x83,0xEC,0x08,0x56,0x8B,0xF1,0x57,0x33,0xFF,0x39,0x7E,0x24,0x74,0x3A,0x8B,0x4E,0x08,0x8D,0x44,0x24,0x08,0x50 };
        const u32 lp = aob_unique(LP, sizeof(LP), 0, 0), lr = aob_unique(LR, sizeof(LR), 0, 0);
        g_listPlace  = calls_moveto(lp ? lp + 0x126 : 0) ? lp : 0;
        g_listRelRet = calls_moveto(lr ? lr + 0x43 : 0) ? lr + 0x48 : 0;
        windower::debug::log("NATIVEUI list movers : beside-parent %s, relative %s", g_listPlace ? "found" : "NOT found (list scrollbars may lag)",
                             g_listRelRet ? "found" : "NOT found (a scrolled list may take the offset twice)");
    }
    if (!g_recovered) { g_recovered = true; recover_from_file(mgr); }
    g_why[0] = 0;
    return true;
miss:
    if (g_tries <= 3 || g_tries == 30 || (g_tries > 30 && !g_loggedSlow)) {
        windower::debug::log("NATIVEUI not ready (try %d) : %s%s", g_tries, g_why, g_tries >= 30 ? " -- retrying every 30 s from now" : "");
        if (g_tries > 30) g_loggedSlow = true;
    }
    return false;
}

// ---- the HOOKS : a window placed by its screen's code gets its offset before it is ever drawn ----
// A 5-byte JMP over a function's first `len` bytes (whole instructions, no relative operand). Since 2026-11-24 (audit R1)
// the JMP leads to a PERMANENT relay block (model/hook_relay.h), never into this DLL, and it is never taken out : on and
// off -- the unload included -- are one atomic write of the relay's slot. Every handler below brackets itself with
// relay_enter / relay_leave, so the shutdown can wait for a call still inside this DLL.
const unsigned char PRO_MOVETO[8]    = { 0x83,0xEC,0x0C,0x66,0x8B,0x44,0x24,0x14 };
const unsigned char PRO_LISTPLACE[7] = { 0x8B,0x44,0x24,0x04,0x83,0xEC,0x18 };
Hook g_hkMove  = { 0, PRO_MOVETO,    8, 0, 0, {0}, false, "move-to" };
Hook g_hkPlace = { 0, PRO_LISTPLACE, 7, 0, 0, {0}, false, "list beside-parent" };
typedef int (__fastcall* ListPlaceFn)(u32 ecx_, u32 edx_, int* holder, u32 list);   // ret 8 : callee pops ; ecx passed through untouched (cdecl here crashed the client, 2026-11-15)

// (the guarded prologue compare lives in the relay now : model/hook_relay.cpp, read_guarded)
// Inside FFXiMain's image : no hook is ever placed anywhere else.
bool in_image(u32 at, int len) { u32 lo = 0, hi = 0; image_range(lo, hi); return lo && at >= lo && at + (u32)len <= hi; }

bool hook_on(Hook& h) {
    if (h.on) return true;
    if (!h.at) return false;
    if (!in_image(h.at, h.len)) { windower::debug::log("NATIVEUI %s at %08X is outside FFXiMain -- NOT hooked", h.what, h.at); return false; }
    return relay_on(h);   // installs, or adopts the relay a previous load left, then switches it to our handler ; says every refusal
}
// Never writes the client's code any more : the relay's slot goes back to the trampoline, the JMP stays (audit R1). The
// old byte restore -- from the unload thread, over code the game's thread runs -- was the race.
bool hook_off(Hook& h) {
    if (!h.on) return true;
    relay_off(h);
    windower::debug::log("NATIVEUI %s off (relay to the original ; the JMP stays)", h.what);
    return true;
}
// DIAG (2026-11-15) : the next N move-to calls on a window AioHUD offsets -- caller, request, rect + scrollbar
// (obj+0x88 : x, y) before and after. It is how the relative list movers above were found. DEV ONLY now : armed by
// `//aio movediag` (aiohud_probes.cpp, native_ui_movediag) -- it used to re-arm at every record change, and with the
// redrawn menus parking windows on each open / close the parked log window (logwin2) spent ~1300 lines a session.
int g_diagN = 0;
void diag_state(u32 obj, short& rx, short& ry, int& sx, int& sy) {
    rx = ry = 0; sx = sy = -1; u32 sb = 0;
    rd16(obj + OBJ_RECT, rx); rd16(obj + OBJ_RECT + 2, ry);
    if (safe_read(obj + 0x88, &sb) && valid_ptr(sb)) { u32 a = 0, b2 = 0; safe_read(sb, &a); safe_read(sb + 4, &b2); sx = (int)a; sy = (int)b2; }
}

int find_entry_by_obj(u32 obj) {
    u32 def = 0;
    if (valid_ptr(obj) && safe_read(obj + OBJ_DEF, &def)) for (int i = 0; i < g_eN; ++i) if (g_e[i].def == def) return i;
    return -1;
}

u32 g_placingList = 0;   // the list FUN_054A0D60 is placing right now (main thread only)

u32 g_movetoRet = 0;   // hk_moveto's caller in the client (main thread only)
void __fastcall hk_moveto_body(u32 obj, u32 /*edx*/, int x, int y) {
    const u32 ret = g_movetoRet;   // the CLIENT caller, taken by the wrapper (here it would be the wrapper itself)
    const int k = find_entry_by_obj(obj); const int rx0 = (short)x, ry0 = (short)y;
    int addX = 0, addY = 0;
    if (k >= 0) {
        addX = g_e[k].ax; addY = g_e[k].ay;
        if (g_listRelRet && ret == g_listRelRet) addX = addY = 0;   // from where the list already is : offset inside
        else if (obj == g_placingList) addX = 0;                    // beside its parent : x is the list's current x
        x = (short)x + addX; y = (short)y + addY;
    }
    const bool diag = k >= 0 && g_diagN > 0 && (g_e[k].ax || g_e[k].ay);
    short bx = 0, by = 0; int bsx = -1, bsy = -1; if (diag) diag_state(obj, bx, by, bsx, bsy);
    ((MoveToFn)g_hkMove.tramp)(obj, x, y);
    if (diag) {
        --g_diagN; short axx = 0, ayy = 0; int asx = -1, asy = -1; diag_state(obj, axx, ayy, asx, asy);
        windower::debug::log("NUIDIAG moveto '%s' from FFXiMain+0x%X : asked %d,%d (+%d,%d) | before %d,%d sb %d,%d | after %d,%d sb %d,%d",
                             g_e[k].name, ret - ffximain_base(), rx0, ry0, addX, addY, bx, by, bsx, bsy, axx, ayy, asx, asy);
    }
}
void __fastcall hk_moveto(u32 obj, u32 edx, int x, int y) {   // relay_enter / relay_leave : a call in flight is seen by the shutdown (R1)
    g_movetoRet = (u32)_ReturnAddress();
    relay_enter(); hk_moveto_body(obj, edx, x, y); relay_leave();
}

// FUN_054A0D60 writes the scrollbar from ITS OWN numbers after the move (old right - 8, the y it asked for) : put
// it back where the client's rule puts it for the window as it now stands -- x = right - 8, y = top.
int __fastcall hk_listplace_body(u32 ecx_, u32 edx_, int* holder, u32 list) {
    const u32 prev = g_placingList; g_placingList = list;
    const int r = ((ListPlaceFn)g_hkPlace.tramp)(ecx_, edx_, holder, list);
    g_placingList = prev;
    const int k = find_entry_by_obj(list);
    if (k >= 0 && (g_e[k].ax || g_e[k].ay)) {
        u32 sb = 0; short top = 0, right = 0;
        if (safe_read(list + 0x88, &sb) && valid_ptr(sb) && rd16(list + OBJ_RECT + 2, top) && rd16(list + OBJ_RECT + 4, right)) {
            __try { *(int*)sb = right - 8; *(int*)(sb + 4) = top; } __except (EXCEPTION_EXECUTE_HANDLER) {}
            if (g_diagN > 0) { --g_diagN; windower::debug::log("NUIDIAG listplace '%s' : scrollbar -> %d,%d", g_e[k].name, right - 8, top); }
        }
    }
    return r;
}
int __fastcall hk_listplace(u32 ecx_, u32 edx_, int* holder, u32 list) {   // relay_enter / relay_leave : a call in flight is seen by the shutdown (R1)
    relay_enter(); const auto r = hk_listplace_body(ecx_, edx_, holder, list); relay_leave(); return r;
}

// ---- the TRADE's navigation, in LINES (the user 2026-11-20) : gil / slots 1-4 / slots 5-8 / Cancel - OK. Every input
// (keyboard, GAME PAD, mouse) reaches a menu through the client's event function (live 2026-11-16, //aio mhook) : hooked,
// the 4 directions sent to `trade` are AioHUD's -- the cursor set where the lines say, the client's own "cursor was set"
// event (9) replayed so it refreshes ; everything else, and every other window, passes untouched.
//   up from the top row -> the gil ; down from the bottom row -> Cancel (columns 1-2) / OK (3-4) ; left / right at a
//   row's end : nothing (the client went to OK / Cancel there, and down from the bottom row into the partner's side)
typedef int (__thiscall* MenuEventFn)(u32 obj, int ev);          // (the same as below, by the event function)
const unsigned char PRO_MENUEVENT[6] = { 0x51, 0x55, 0x56, 0x8B, 0xF1, 0x57 };
Hook g_hkEvent = { 0, PRO_MENUEVENT, 6, 0, 0, {0}, false, "menu events (the trade's lines)" };
extern u32 g_tradeObj;   // below (trade_poll) : `trade`'s window object this frame
u32 g_bwObj = 0, g_bwH = 0;  // `buff`'s window object and handler this frame (buffwin_poll fills them)
int g_bwOrd[32] = { 0 }; int g_bwOrdN = 0; DWORD g_bwOrdMs = 0; bool g_bwInner = false;
int g_trNavCol = 1;
int trade_nav_to(int cur, int dx, int dy) {
    if (cur >= 1 && cur <= 8) g_trNavCol = (cur - 1) % 4 + 1;
    const int col = g_trNavCol;
    if (cur == 11) return dy > 0 ? col : 11;                                        // the gil : down -> the top row
    if (cur >= 1 && cur <= 4) { if (dy < 0) return 11; if (dy > 0) return cur + 4; const int c = cur + dx; return c >= 1 && c <= 4 ? c : cur; }
    if (cur >= 5 && cur <= 8) { if (dy < 0) return cur - 4; if (dy > 0) return (cur - 5) < 2 ? 10 : 9; const int c = cur + dx; return c >= 5 && c <= 8 ? c : cur; }
    if (cur == 10) { if (dy < 0) return col <= 2 ? col + 4 : 5; return dx > 0 ? 9 : 10; }      // Cancel (bottom left)
    if (cur == 9)  { if (dy < 0) return col >= 3 ? col + 4 : 8; return dx < 0 ? 10 : 9; }      // OK (bottom right)
    return cur;
}
int __fastcall hk_menuevent_body(u32 obj, u32 /*edx*/, int ev) {
    // a CONFIRM drawn by AioHUD lays Yes / No side by side : left -> Yes (1), right -> No (2) ; up / down stay the client's
    // (shopbuy / shopsell are a 2-row MENU -- Buy or Sell / Cancel, live 2026-11-20 -- : vertical, the client's own moves)
    if ((ev == 3 || ev == 4) && obj && obj == g_dlgObj && (ui_config().nuHide & NU_DIALOG) && !g_dlgFail && strncmp(g_dlg.name, "shop", 4)) {
        short cur = 0;
        if (rd16(obj + 0x4C, cur) && (cur == 1 || cur == 2)) {
            const short to = ev == 4 ? 1 : 2;                                       // 4 = LEFT, 3 = RIGHT (live 2026-11-20)
            if (to != cur && wr16(obj + 0x4C, to)) return ((MenuEventFn)g_hkEvent.tramp)(obj, 9);
            return 0;
        }
    }
    if (ev >= 1 && ev <= 4 && obj && obj == g_tradeObj && (ui_config().nuHide & NU_TRADE) && !g_trFail) {
        short cur = 0;
        if (rd16(obj + 0x4C, cur) && cur >= 1 && cur <= 11) {
            // 3 = RIGHT, 4 = LEFT (the note said the reverse ; the user saw it mirrored 2026-11-20 -- and moneyctr agrees :
            // 4 multiplies the step, i.e. moves to the digit on the LEFT)
            const int dx = ev == 3 ? 1 : ev == 4 ? -1 : 0, dy = ev == 1 ? 1 : ev == 2 ? -1 : 0;
            const int to = trade_nav_to(cur, dx, dy);
            if (to != cur && wr16(obj + 0x4C, (short)to)) return ((MenuEventFn)g_hkEvent.tramp)(obj, 9);   // the client refreshes for its new cursor
            return 0;                                                               // a row's end : nothing
        }
    }
    // YOUR BUFFS drawn in the party's order : left / right walk that order. The client's own step is kept (it does the
    // help line, its sound) : its cursor is put on the GAME index just before the target (right ; it steps +1, wrapping)
    // or just after it (left), then the same event is passed on. Only while the drawn order is fresh and the whole list.
    if ((ev == 3 || ev == 4) && !g_bwInner && obj && obj == g_bwObj && g_bwH && (ui_config().nuHide & NU_BUFF)
        && g_bwOrdN > 1 && GetTickCount() - g_bwOrdMs < 500) {
        u32 cu = 0, cn = 0;
        if (safe_read(g_bwH + 0x30, &cu) && safe_read(g_bwH + 0x40, &cn) && (int)cn == g_bwOrdN && cu < cn) {
            int pos = -1; for (int i = 0; i < g_bwOrdN; ++i) if (g_bwOrd[i] == (int)cu) { pos = i; break; }
            if (pos >= 0) {
                const int n = g_bwOrdN, np = ev == 3 ? (pos + 1) % n : (pos + n - 1) % n, to = g_bwOrd[np];
                const u32 pre = (u32)(ev == 3 ? (to + n - 1) % n : (to + 1) % n);
                bool ok = true;
                __try { *(volatile u32*)(g_bwH + 0x30) = pre; } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
                if (ok) return ((MenuEventFn)g_hkEvent.tramp)(obj, ev);
            }
        }
    }
    return ((MenuEventFn)g_hkEvent.tramp)(obj, ev);
}
int __fastcall hk_menuevent(u32 obj, u32 edx, int ev) {   // relay_enter / relay_leave : a call in flight is seen by the shutdown (R1)
    relay_enter(); const auto r = hk_menuevent_body(obj, edx, ev); relay_leave(); return r;
}
bool trade_nav_hook() {                                                             // installed once the event function is known
    if (g_hkEvent.on) return true;
    const u32 fn = menu_event_fn(); if (!fn) return false;
    g_hkEvent.at = fn; g_hkEvent.dst = (void*)&hk_menuevent;
    return hook_on(g_hkEvent);
}
// the event hook, for the trade's lines and the confirms' left / right : a bounded retry (20 x 5 s), logged, then given up
// (the client's own moves stay -- nothing breaks)
void ensure_event_hook() {
    static int tries = 0; static DWORD next = 0;
    if (g_hkEvent.on || tries >= 20 || (int)(GetTickCount() - next) < 0) return;
    ++tries; next = GetTickCount() + 5000;
    if (!trade_nav_hook() && (tries == 1 || tries == 20))
        windower::debug::log("NATIVEUI the menu-event hook is not installed (try %d)%s -- the client's own moves stay in the trade / confirms", tries, tries == 20 ? ", giving up" : "");
}
// ---- TEXT CAPTURE (list-text-capture-re-2026-11-21.md) : the lists whose rows have no text in their definition (Missions,
// Quests, the map list, the chat filters...) get theirs from the client's own text calls. The window draw (FUN_05458C60)
// is detoured to know WHICH window is drawing ; the four text functions every row text ends in record (x, y, colour,
// string) for it. A parked window is still drawn (no rect culling, re s.2a) : its texts come at y + 3000. Immediate mode :
// each window's buffer is reset when its draw starts, so it always holds its last complete frame.
const unsigned char PRO_WINDRAW[5]   = { 0x83,0xEC,0x24,0x53,0x55 };
const unsigned char PRO_TEXTCORE[5]  = { 0x83,0xEC,0x08,0x53,0x55 };
const unsigned char PRO_SPRITE[7]    = { 0x51,0x53,0x55,0x56,0x8B,0x71,0x14 };
const unsigned char PRO_ASCII[8]     = { 0x83,0xEC,0x08,0x53,0x8B,0x5C,0x24,0x18 };
const unsigned char PRO_ASCIIR[6]    = { 0x51,0x56,0x8B,0x74,0x24,0x14 };
const unsigned char PRO_ASCIIC[7]    = { 0x8B,0x54,0x24,0x10,0x83,0xEC,0x10 };
Hook g_hkWinDraw = { 0, PRO_WINDRAW,  5, 0, 0, {0}, false, "text capture : window draw" };
Hook g_hkTxCore  = { 0, PRO_TEXTCORE, 5, 0, 0, {0}, false, "text capture : proportional text" };
Hook g_hkTxAsc   = { 0, PRO_ASCII,    8, 0, 0, {0}, false, "text capture : ascii text" };
Hook g_hkTxAscR  = { 0, PRO_ASCIIR,   6, 0, 0, {0}, false, "text capture : right-aligned ascii" };
Hook g_hkTxAscC  = { 0, PRO_ASCIIC,   7, 0, 0, {0}, false, "text capture : clipped ascii" };
Hook g_hkSprite  = { 0, PRO_SPRITE,   7, 0, 0, {0}, false, "text capture : entry images" };
const unsigned char PRO_PLATE[8]     = { 0x66,0x83,0xB9,0xB2,0x00,0x00,0x00,0x00 };   // cmp word [ecx+0xB2], 0
Hook g_hkPlate1 = { 0, PRO_PLATE,    8, 0, 0, {0}, false, "name plates : line 1 (icons + name)" };
Hook g_hkPlate2 = { 0, PRO_PLATE,    8, 0, 0, {0}, false, "name plates : line 2 (the badge)" };
unsigned char PRO_NAMES[5] = { 0xA1, 0, 0, 0, 0 };   // mov eax, [game state] -- its operand read off the client at install
Hook g_hkNames  = { 0, PRO_NAMES,    5, 0, 0, {0}, false, "name plates : the names pass" };
const unsigned char PRO_SPRITES[5]   = { 0x83,0xEC,0x0C,0x53,0x55 };   // 5 : a relay of that length was left on it by a 2026-11-25 dev load (kept for life, R1)
Hook g_hkSpriteS = { 0, PRO_SPRITES,  5, 0, 0, {0}, false, "text capture : scaled images (the map)" };
struct CapRun { short x, y; u32 col; char s[60]; };
struct CapWin { u32 win; DWORD ms; int n; CapRun r[40]; };
CapWin g_cap[24]; u32 g_capCur = 0; int g_capSlot = -1, g_capDepth = 0, g_capWy = 0; short g_capR[4] = { 0, 0, 0, 0 };
// the windows whose handler paints the WHOLE screen (the map) : AioHUD draws them, so ALL their images / texts go HIDE_DY
// lower while they draw -- their rect is a 106x14 focus holder, the rect-limited park below cannot reach the map
u32 g_fullPark[2] = { 0, 0 }; bool g_capFull = false;
// a parked window's text that still lands on the screen : some rows keep the origin the client cached BEFORE the park
// (quest00's, 2026-11-25 : the client's rows showed under AioHUD's Journal). Drawn HIDE_DY lower -- off-screen with
// their window ; the capture keeps the real y (gen_panel_read folds it back), the return value (end x) is unchanged
// ONLY inside the window's own unparked rect (+ a margin) : a window also draws things at WORLD places -- the target
// window's cursor over a character / NPC went off-screen with it (2026-11-25, "je ne vois plus le curseur de selection")
inline u32 cap_park_y(int x, u32 y) {
    if (g_capFull && g_capCur) return y + (u32)HIDE_DY;
    if (!g_capCur || (int)y - g_capWy >= -HIDE_DY / 2) return y;
    const int uy = (int)y + HIDE_DY;
    return (x >= g_capR[0] - 24 && x <= g_capR[2] + 24 && uy >= g_capR[1] - 24 && uy <= g_capR[3] + 24) ? y + (u32)HIDE_DY : y;
}
// ---- NAME PLATES (nameplate-re-2026-11-26) : the per-actor plate draw FUN_05410510 calls, once every filter of its own
// passed (the /names command included), FUN_05410880 (line 1 : thiscall actor, (pos, text, size, colour, tint), ret 0x14)
// and FUN_054108B0 (line 2 : (pos, text, size), ret 0xC). Both are detoured : what the client is about to draw is
// written to a buffer (one frame : the poller takes it and starts a new one) ; the client still draws (step 1) ----
struct PlateW { NativePlate p[160]; int n; };
volatile bool g_passOurs = false;          // this names pass : AioHUD draws the plates at its end (the client's skipped)
PlatePassDrawer g_passDrawer = 0; DWORD g_passMs = 0;   // the UI's drawer ; when it last ran
PlateW g_plW; NativePlates g_plates;
volatile bool g_platesTake = false;   // AioHUD drew the last frame's plates : the client draws none (its line draws return at once)
bool g_platesWant = false; bool g_platesBoth = false; int g_platesDev = -1;   // (g_platesDev : the dev command's choice, -1 = the config's)
u32 g_scrBlk = 0;   // the screen / camera block's global (*it : +0x94 view, +0x154 projection)
typedef u32 (__fastcall* Plate1Fn)(u32 actor, u32 edx, u32 pos, u32 text, u32 size, u32 colour, u32 tint);
typedef u32 (__fastcall* Plate2Fn)(u32 actor, u32 edx, u32 pos, u32 text, u32 size);
static NativePlate* plate_slot(u32 actor) {
    for (int i = g_plW.n - 1; i >= 0 && i >= g_plW.n - 2; --i) if (g_plW.p[i].actor == actor) return &g_plW.p[i];   // line 2 follows its line 1
    if (g_plW.n >= 160) return 0;
    NativePlate& P = g_plW.p[g_plW.n++]; memset(&P, 0, sizeof(P)); P.actor = actor; return &P;
}
u32 __fastcall hk_plate1_body(u32 actor, u32 edx, u32 pos, u32 text, u32 size, u32 colour, u32 tint) {
    if (NativePlate* P = plate_slot(actor)) {
        __try { memcpy(P->pos, (const void*)pos, 16); memcpy(&P->size, &size, 4); P->colour = colour; P->tint = tint;
                strncpy((char*)P->text, (const char*)text, sizeof(P->text) - 1); P->entity = *(const u32*)(actor + 0x70); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (g_platesTake || g_passOurs) return 0;   // ours : the client's line 1 is not drawn
    return ((Plate1Fn)g_hkPlate1.tramp)(actor, edx, pos, text, size, colour, tint);
}
u32 __fastcall hk_plate1(u32 actor, u32 edx, u32 pos, u32 text, u32 size, u32 colour, u32 tint) {   // relay_enter / relay_leave (R1)
    relay_enter(); const auto r = hk_plate1_body(actor, edx, pos, text, size, colour, tint); relay_leave(); return r;
}
u32 __fastcall hk_plate2_body(u32 actor, u32 edx, u32 pos, u32 text, u32 size) {
    if (NativePlate* P = plate_slot(actor)) { __try { strncpy((char*)P->line2, (const char*)text, sizeof(P->line2) - 1); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    if (g_platesTake || g_passOurs) return 0;
    return ((Plate2Fn)g_hkPlate2.tramp)(actor, edx, pos, text, size);
}
u32 __fastcall hk_plate2(u32 actor, u32 edx, u32 pos, u32 text, u32 size) {   // relay_enter / relay_leave (R1)
    relay_enter(); const auto r = hk_plate2_body(actor, edx, pos, text, size); relay_leave(); return r;
}
// installed with the text capture (its retry) ; one frame published per poll
void plates_ensure() {
    static int tries = 0; static DWORD next = 0;
    if ((g_hkPlate1.on && g_hkPlate2.on) || tries >= 20 || (int)(GetTickCount() - next) < 0) return;
    ++tries; next = GetTickCount() + 5000;
    const u32 a1 = aob_masked("66 83 B9 B2 00 00 00 00 75 21 8B 44 24 14 8B 4C 24 10");   // unique Nov + June
    const u32 a2 = aob_masked("66 83 B9 B2 00 00 00 00 75 17 8B 44 24 0C 8B 4C 24 08");
    if (a1 && !g_hkPlate1.on) { g_hkPlate1.at = a1; g_hkPlate1.dst = (void*)&hk_plate1; hook_on(g_hkPlate1); }
    if (a2 && !g_hkPlate2.on) { g_hkPlate2.at = a2; g_hkPlate2.dst = (void*)&hk_plate2; hook_on(g_hkPlate2); }
    windower::debug::log("NATIVEUI name plates : line 1 %s, line 2 %s (try %d)%s", g_hkPlate1.on ? "hooked" : "NOT hooked", g_hkPlate2.on ? "hooked" : "NOT hooked", tries,
                         (!g_hkPlate1.on && tries == 20) ? " -- giving up : the client's plates stay, AioHUD draws none" : "");
}
// the NAMES PASS (nameplate-re s.1 : FUN_053C17F0, cdecl, no argument) : the client's plates are captured during it ; at
// its end, while the scene's depth is still there, AioHUD's drawer draws them (depth-tested). Its own render states are
// the drawer's business (a state block around it, ui side)
NativePlates g_passPl;
typedef u32 (__cdecl* NamesFn)();
u32 __cdecl hk_names_body() {
    g_passOurs = g_passDrawer && g_platesWant && !g_platesBoth && g_hkPlate1.on && g_scrBlk;
    g_plW.n = 0;                                   // this pass's plates, from now
    const u32 r = ((NamesFn)g_hkNames.tramp)();
    if (g_passOurs) {
        u32 blk = 0, dev = 0, d0 = 0;
        g_passPl.camOk = safe_read(g_scrBlk, &blk) && valid_ptr(blk) && rdblk(blk + 0x94, g_passPl.view, 64) && rdblk(blk + 0x154, g_passPl.proj, 64);
        g_passPl.ok = true; g_passPl.wanted = true; g_passPl.both = false;
        g_passPl.n = g_plW.n; if (g_plW.n) memcpy(g_passPl.p, g_plW.p, sizeof(NativePlate) * (size_t)g_plW.n);
        static u32 devVar = 0; if (!devVar) { const u32 a = aob_masked("A1 ?? ?? ?? ?? 83 38 60 0F 85 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 56 6A 01 6A 0E"); if (a) safe_read(a + 0x10, &devVar); }   // the "8B 0D [dev holder]" operand
        if (devVar && safe_read(devVar, &d0) && valid_ptr(d0) && safe_read(d0 + 0x0C, &dev) && valid_ptr(dev) && g_passPl.camOk) {
            __try { g_passDrawer(dev, g_passPl); g_passMs = GetTickCount(); }
            __except (EXCEPTION_EXECUTE_HANDLER) { static int said = 0; if (said++ < 3) windower::debug::log("NATIVEUI name plates : the drawer FAULTED in the names pass -- the client's plates come back"); g_passDrawer = 0; }
        }
    }
    return r;
}
u32 __cdecl hk_names() { relay_enter(); const u32 r = hk_names_body(); relay_leave(); return r; }   // relay_enter / relay_leave (R1)
void names_ensure() {
    static int tries = 0; static DWORD next = 0;
    if (g_hkNames.on || tries >= 20 || (int)(GetTickCount() - next) < 0) return;
    ++tries; next = GetTickCount() + 5000;
    const u32 a = aob_masked("A1 ?? ?? ?? ?? 83 38 60 0F 85 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 56 6A 01 6A 0E");   // unique Nov + June
    // its prologue = mov eax, [the game state] : read off the client -- or, when a previous load's relay JMP sits there (it
    // stays for life, R1), off that relay's saved original bytes (2026-11-26 : after a reload the JMP was read, refused)
    bool proOk = false;
    if (a && rdblk(a, PRO_NAMES, 5)) {
        if (PRO_NAMES[0] == 0xE9) { int rel = 0; memcpy(&rel, PRO_NAMES + 1, 4); const u32 blk = (u32)(a + 5 + rel) - RELAY_OFF_STUB; proOk = rdblk(blk + RELAY_OFF_ORIG, PRO_NAMES, 5) && PRO_NAMES[0] == 0xA1; }
        else proOk = PRO_NAMES[0] == 0xA1;
    }
    if (proOk) { g_hkNames.at = a; g_hkNames.dst = (void*)&hk_names; hook_on(g_hkNames); }
    windower::debug::log("NATIVEUI name plates : the names pass %s (try %d)", g_hkNames.on ? "hooked -- AioHUD's plates drawn inside it, depth-tested" : "NOT hooked", tries);
}
void plates_poll() {
    if (g_platesDev < 0) { g_platesWant = ui_config().plShow != 0; g_platesBoth = false; }   // Game UI -> the name plates (the dev command wins while used)
    if (!g_platesWant && !g_hkPlate1.on) return;                // never asked : no hook at all
    plates_ensure();
    names_ensure();
    g_platesTake = false;                  // re-armed by the UI's draw of this frame (a draw that stops gives the plates back)
    { static int tries = 0; static DWORD next = 0;   // the camera block (nameplate-re s.7) : bounded retry, said
      if (!g_scrBlk && tries < 20 && (int)(GetTickCount() - next) >= 0) { ++tries; next = GetTickCount() + 5000; const u32 a = aob_masked("A1 ?? ?? ?? ?? 66 8B 40 18");
          if (a) safe_read(a + 1, &g_scrBlk); if (tries == 1 || g_scrBlk || tries == 20) windower::debug::log("NATIVEUI name plates : camera block %s (try %d)", g_scrBlk ? "found" : "NOT found", tries); } }
    u32 blk = 0; g_plates.camOk = g_scrBlk && safe_read(g_scrBlk, &blk) && valid_ptr(blk) && rdblk(blk + 0x94, g_plates.view, 64) && rdblk(blk + 0x154, g_plates.proj, 64);
    g_plates.ok = g_hkPlate1.on; g_plates.wanted = g_platesWant && g_plates.ok && g_plates.camOk; g_plates.both = g_platesBoth;
    g_plates.n = g_plW.n; if (g_plW.n) memcpy(g_plates.p, g_plW.p, sizeof(NativePlate) * (size_t)g_plW.n);
    g_plW.n = 0;
}

// DRAWPROBE (dev, 2026-11-26) : who draws the names / icons over the characters -- each caller of a text or sprite draw
// made OUTSIDE any window draw, logged once with a sample (kind, x, y, colour, text). Off unless //aio drawprobe on.
volatile int g_drawProbe = 0; u32 g_dpRet = 0;
void draw_probe_note(char kind, u32 ret, int x, int y, u32 col, const char* s, int len) {
    static u32 seen[160]; static int n = 0;
    for (int i = 0; i < n; ++i) if (seen[i] == ret) return;
    if (n >= 160) return; seen[n++] = ret;
    char t[48] = ""; if (s) { int o = 0; __try { for (int i = 0; (len <= 0 || i < len) && i < 46 && s[i]; ++i) { const unsigned char c = (unsigned char)s[i]; t[o++] = c >= 0x20 && c < 0x7F ? (char)c : '.'; } } __except (EXCEPTION_EXECUTE_HANDLER) {} t[o] = 0; }
    windower::debug::log("DRAWPROBE %c caller FFXiMain+%X at %d,%d col %08X '%s'", kind, ret - ffximain_base(), x, y, col, t);
}
typedef u32 (__fastcall* WinDrawFn)(u32 win, u32 edx);
typedef u32 (__fastcall* TextCoreFn)(u32 font, u32 edx, u32 x, u32 y, const char* s, u32 len, u32 col, u32 fl, u32 sx, u32 sy);
typedef u32 (__cdecl* Cdecl10Fn)(u32, u32, u32, u32, u32, u32, u32, u32, u32, u32);
// the client's bytes -> plain text : colour / control pairs dropped (0x1E / 0x1F / 0x7F + a byte), a double-byte glyph
// (Shift-JIS lead) skipped, the rest kept when printable
void cap_clean(const char* s, int len, char* out, int cap) {
    int o = 0; out[0] = 0;
    __try {
        for (int i = 0; (len <= 0 || i < len) && i < 200 && o < cap - 1; ++i) {
            const unsigned char c = (unsigned char)s[i];
            if (!c) break;
            if (c == 0x1E || c == 0x1F || c == 0x7F || c == 0xEF) { if (s[i + 1]) ++i; continue; }
            if ((c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC)) { if (s[i + 1]) ++i; if (o && out[o - 1] != ' ') out[o++] = ' '; continue; }
            if (c >= 0x20 && c < 0x7F) out[o++] = (char)c;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    while (o && out[o - 1] == ' ') --o; out[o] = 0;
}
void cap_add(int x, int y, const char* s, int len, u32 col) {
    if (!g_capCur || g_capSlot < 0 || g_capDepth) return;
    CapWin& W = g_cap[g_capSlot]; if (W.win != g_capCur || W.n >= 40) return;
    CapRun& R = W.r[W.n]; cap_clean(s, len, R.s, sizeof(R.s)); if (!R.s[0]) return;
    R.x = (short)x; R.y = (short)y; R.col = col; ++W.n;
}
u32 __fastcall hk_windraw_body(u32 win, u32 edx) {
    const u32 pc = g_capCur; const int ps = g_capSlot;
    int s = -1, old = 0; const DWORD now = GetTickCount();
    for (int i = 0; i < 24; ++i) if (g_cap[i].win == win) { s = i; break; }
    if (s < 0) for (int i = 0; i < 24; ++i) if (s < 0 || (int)(now - g_cap[i].ms) > (int)(now - g_cap[old].ms)) { s = i; old = i; }
    g_cap[s].win = win; g_cap[s].ms = now; g_cap[s].n = 0;
    const int pwy = g_capWy; short pr[4]; memcpy(pr, g_capR, sizeof(pr)); short r4[4] = { 0, 0, 0, 0 }; if (!rdblk(win + OBJ_RECT, r4, 8)) memset(r4, 0, 8);
    const bool pf = g_capFull;
    g_capCur = win; g_capSlot = s; g_capWy = r4[1]; memcpy(g_capR, r4, sizeof(r4)); g_capFull = win && (win == g_fullPark[0] || win == g_fullPark[1]);
    const u32 r = ((WinDrawFn)g_hkWinDraw.tramp)(win, edx);
    g_capCur = pc; g_capSlot = ps; g_capWy = pwy; memcpy(g_capR, pr, sizeof(pr)); g_capFull = pf;
    return r;
}
u32 __fastcall hk_windraw(u32 win, u32 edx) {   // relay_enter / relay_leave : a call in flight is seen by the shutdown (R1)
    relay_enter(); const auto r = hk_windraw_body(win, edx); relay_leave(); return r;
}
u32 __fastcall hk_txcore_body(u32 font, u32 edx, u32 x, u32 y, const char* s, u32 len, u32 col, u32 fl, u32 sx, u32 sy) {
    if (g_capCur) cap_add((int)x, (int)y, s, (int)len, col);
    else if (g_drawProbe) draw_probe_note('T', g_dpRet, (int)x, (int)y, col, s, (int)len);
    ++g_capDepth; const u32 r = ((TextCoreFn)g_hkTxCore.tramp)(font, edx, x, cap_park_y((int)x, y), s, len, col, fl, sx, sy); --g_capDepth;
    return r;
}
// the window IMAGES : the inner sprite draw FUN_05460FF0 (Nov ; thiscall (x, y, colour, ?, ?) ret 0x14, 213 callers) under
// both the entry images (FUN_05461110, the window draw's children) and the draw-rect helper FUN_05458580 (a row's bullet,
// the RoE row callback) : quest00's bullets stayed on the screen with the rows' texts -- the same park (cap_park_y)
typedef u32 (__fastcall* Sprite5Fn)(u32 spr, u32 edx, u32 x, u32 y, u32 a3, u32 a4, u32 a5);
u32 __fastcall hk_sprite_body(u32 spr, u32 edx, u32 x, u32 y, u32 a3, u32 a4, u32 a5) {
    if (!g_capCur && g_drawProbe) draw_probe_note('S', g_dpRet, (int)x, (int)y, a3, 0, 0);
    return ((Sprite5Fn)g_hkSprite.tramp)(spr, edx, x, cap_park_y((int)x, y), a3, a4, a5);
}
u32 __fastcall hk_sprite(u32 spr, u32 edx, u32 x, u32 y, u32 a3, u32 a4, u32 a5) {   // relay_enter / relay_leave (R1)
    if (g_drawProbe) g_dpRet = (u32)_ReturnAddress();
    relay_enter(); const auto r = hk_sprite_body(spr, edx, x, y, a3, a4, a5); relay_leave(); return r;
}
// the SCALED sprite draw FUN_05461110 (Nov ; thiscall (x, y, colour, f32 sx, f32 sy, ?, ?, ?) ret 0x20) : at scale 1 it calls
// the inner one above, otherwise it draws itself -- the map image (zoom) and its icons. Only a FULL park moves it here
// (a scale-1 call is then parked twice : still off-screen) ; every other window keeps the inner hook's rect-limited rule
typedef u32 (__fastcall* Sprite8Fn)(u32 spr, u32 edx, u32 x, u32 y, u32 a3, u32 a4, u32 a5, u32 a6, u32 a7, u32 a8);
u32 __fastcall hk_sprites_body(u32 spr, u32 edx, u32 x, u32 y, u32 a3, u32 a4, u32 a5, u32 a6, u32 a7, u32 a8) {
    if (!g_capCur && g_drawProbe) draw_probe_note('Z', g_dpRet, (int)x, (int)y, a3, 0, 0);
    return ((Sprite8Fn)g_hkSpriteS.tramp)(spr, edx, x, (g_capFull && g_capCur) ? y + (u32)HIDE_DY : y, a3, a4, a5, a6, a7, a8);
}
u32 __fastcall hk_sprites(u32 spr, u32 edx, u32 x, u32 y, u32 a3, u32 a4, u32 a5, u32 a6, u32 a7, u32 a8) {   // relay_enter / relay_leave (R1)
    if (g_drawProbe) g_dpRet = (u32)_ReturnAddress();
    relay_enter(); const auto r = hk_sprites_body(spr, edx, x, y, a3, a4, a5, a6, a7, a8); relay_leave(); return r;
}
u32 __fastcall hk_txcore(u32 font, u32 edx, u32 x, u32 y, const char* s, u32 len, u32 col, u32 fl, u32 sx, u32 sy) {   // relay_enter / relay_leave : a call in flight is seen by the shutdown (R1)
    if (g_drawProbe) g_dpRet = (u32)_ReturnAddress();
    relay_enter(); const auto r = hk_txcore_body(font, edx, x, y, s, len, col, fl, sx, sy); relay_leave(); return r;
}
// the ascii ones are cdecl : 10 slots forwarded (the caller cleans ; the extra ones are its own stack, untouched)
u32 __cdecl hk_txasc_body(u32 a1, u32 a2, u32 a3, u32 a4, u32 a5, u32 a6, u32 a7, u32 a8, u32 a9, u32 a10) {
    if (!g_capCur && g_drawProbe) draw_probe_note('A', g_dpRet, (short)a1, (short)a2, a4, (const char*)a3, 0);
    if (g_capCur) cap_add((short)a1, (short)a2, (const char*)a3, 0, a4);
    ++g_capDepth; const u32 r = ((Cdecl10Fn)g_hkTxAsc.tramp)(a1, cap_park_y((short)a1, a2), a3, a4, a5, a6, a7, a8, a9, a10); --g_capDepth;
    return r;
}
u32 __cdecl hk_txasc(u32 a1, u32 a2, u32 a3, u32 a4, u32 a5, u32 a6, u32 a7, u32 a8, u32 a9, u32 a10) {   // relay_enter / relay_leave : a call in flight is seen by the shutdown (R1)
    if (g_drawProbe) g_dpRet = (u32)_ReturnAddress();
    relay_enter(); const auto r = hk_txasc_body(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10); relay_leave(); return r;
}
u32 __cdecl hk_txascr_body(u32 a1, u32 a2, u32 a3, u32 a4, u32 a5, u32 a6, u32 a7, u32 a8, u32 a9, u32 a10) {
    if (!g_capCur && g_drawProbe) draw_probe_note('R', g_dpRet, (short)a1, (short)a2, a4, (const char*)a3, 0);
    if (g_capCur) cap_add((short)a1, (short)a2, (const char*)a3, 0, a4 | 0x01000000u);   // right-aligned : x is its RIGHT edge (bit 24 of the colour marks it)
    ++g_capDepth; const u32 r = ((Cdecl10Fn)g_hkTxAscR.tramp)(a1, (u32)(short)cap_park_y((short)a1, (u32)(int)(short)a2), a3, a4, a5, a6, a7, a8, a9, a10); --g_capDepth;
    return r;
}
u32 __cdecl hk_txascr(u32 a1, u32 a2, u32 a3, u32 a4, u32 a5, u32 a6, u32 a7, u32 a8, u32 a9, u32 a10) {   // relay_enter / relay_leave : a call in flight is seen by the shutdown (R1)
    if (g_drawProbe) g_dpRet = (u32)_ReturnAddress();
    relay_enter(); const auto r = hk_txascr_body(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10); relay_leave(); return r;
}
u32 __cdecl hk_txascc_body(u32 a1, u32 a2, u32 a3, u32 a4, u32 a5, u32 a6, u32 a7, u32 a8, u32 a9, u32 a10) {
    if (!g_capCur && g_drawProbe) draw_probe_note('C', g_dpRet, (int)a2, (short)a3, a5, (const char*)a4, 0);
    if (g_capCur) cap_add((int)a2, (short)a3, (const char*)a4, 0, a5);
    ++g_capDepth; const u32 r = ((Cdecl10Fn)g_hkTxAscC.tramp)(a1, a2, (u32)(short)cap_park_y((int)a2, (u32)(int)(short)a3), a4, a5, a6, a7, a8, a9, a10); --g_capDepth;
    return r;
}
u32 __cdecl hk_txascc(u32 a1, u32 a2, u32 a3, u32 a4, u32 a5, u32 a6, u32 a7, u32 a8, u32 a9, u32 a10) {   // relay_enter / relay_leave : a call in flight is seen by the shutdown (R1)
    if (g_drawProbe) g_dpRet = (u32)_ReturnAddress();
    relay_enter(); const auto r = hk_txascc_body(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10); relay_leave(); return r;
}
// installed by AOB (re s.4), a bounded retry (20 x 5 s), logged ; the window-draw hook goes in LAST (nothing is attributed
// before every text hook it can be is in)
bool g_capOk = false;
void ensure_text_capture() {
    static int tries = 0; static DWORD next = 0;
    if (g_capOk || tries >= 20 || (int)(GetTickCount() - next) < 0) return;
    ++tries; next = GetTickCount() + 5000;
    const u32 core = aob_masked("83 EC 08 53 55 56 57 8B 7C 24 30 8B E9 8B C7 8B CF C1 F8 06 C1 F9 02 83 E0 03");
    const u32 aw   = aob_masked("8B 44 24 10 8B 4C 24 0C 8B 54 24 08 6A 00 68 00 00 80 3F 68 00 00 80 3F 50 8B 44 24 14 51 52 50 E8 ?? ?? ?? ?? 83 C4 1C C3");
    const u32 ac   = aob_masked("8B 54 24 10 83 EC 10 85 D2 75 09 0F BF 44 24 18 83 C4 10 C3 53 55 56 57 6A 00 E8");
    const u32 ar   = aob_masked("51 56 8B 74 24 14 85 F6 75 08 0F BF 44 24 0C 5E 59 C3 53");
    const u32 wd   = aob_masked("83 EC 24 53 55 56 57 8B E9 E8 ?? ?? ?? ?? 66 8B 45 56 33 FF 66 3B C7");
    const u32 sp   = aob_masked("51 53 55 56 8B 71 14 8D 59 04 57 8B CB E8 ?? ?? ?? ?? 89 44 24 10 8B 44 24 28");   // unique Nov + June
    const u32 ss   = aob_masked("83 EC 0C 53 55 56 8B F1 57 8B 6E 14 8D 4E 04 89 6C 24 18 89 4C 24 14 E8 ?? ?? ?? ?? D9 44 24 28 D8 1D");   // unique Nov + June
    u32 asc = 0; if (aw) { u32 rel = 0; if (safe_read(aw + 0x21, &rel)) asc = aw + 0x25 + rel; }
    if (!core || !wd) {
        if (tries == 1 || tries == 20) windower::debug::log("NATIVEUI text capture : not found (try %d : core %08X, window draw %08X)%s", tries, core, wd, tries == 20 ? " -- giving up : the unnamed lists stay the client's" : "");
        return;
    }
    g_hkTxCore.at = core; g_hkTxCore.dst = (void*)&hk_txcore;
    g_hkTxAsc.at = asc;   g_hkTxAsc.dst = (void*)&hk_txasc;
    g_hkTxAscR.at = ar;   g_hkTxAscR.dst = (void*)&hk_txascr;
    g_hkTxAscC.at = ac;   g_hkTxAscC.dst = (void*)&hk_txascc;
    g_hkSprite.at = sp;   g_hkSprite.dst = (void*)&hk_sprite;
    g_hkSpriteS.at = ss;  g_hkSpriteS.dst = (void*)&hk_sprites;
    g_hkWinDraw.at = wd;  g_hkWinDraw.dst = (void*)&hk_windraw;
    if (!hook_on(g_hkTxCore)) return;
    if (asc) hook_on(g_hkTxAsc); if (ar) hook_on(g_hkTxAscR); if (ac) hook_on(g_hkTxAscC); if (sp) hook_on(g_hkSprite); if (ss) hook_on(g_hkSpriteS);
    if (!hook_on(g_hkWinDraw)) { hook_off(g_hkTxCore); hook_off(g_hkTxAsc); hook_off(g_hkTxAscR); hook_off(g_hkTxAscC); hook_off(g_hkSprite); hook_off(g_hkSpriteS); return; }
    g_capOk = true;
    windower::debug::log("NATIVEUI text capture : on (try %d ; ascii %d, right %d, clipped %d, entry images %d, scaled %d)", tries, g_hkTxAsc.on, g_hkTxAscR.on, g_hkTxAscC.on, g_hkSprite.on, g_hkSpriteS.on);
}
void text_capture_off() { hook_off(g_hkWinDraw); hook_off(g_hkSprite); hook_off(g_hkSpriteS); hook_off(g_hkTxCore); hook_off(g_hkTxAsc); hook_off(g_hkTxAscR); hook_off(g_hkTxAscC); g_capOk = false; g_capCur = 0; }
// a window's texts of its last drawn frame (none when it was not drawn for 300 ms)
int text_capture(u32 win, const CapRun*& runs) {
    runs = 0; if (!g_capOk || !win) return 0;
    for (int i = 0; i < 24; ++i) if (g_cap[i].win == win) { if ((int)(GetTickCount() - g_cap[i].ms) > 300) return 0; runs = g_cap[i].r; return g_cap[i].n; }
    return 0;
}
bool hook_install() {
    g_hkMove.at = g_moveto;     g_hkMove.dst = (void*)&hk_moveto;
    g_hkPlace.at = g_listPlace; g_hkPlace.dst = (void*)&hk_listplace;
    const bool ok = hook_on(g_hkMove);
    if (ok && g_listPlace) hook_on(g_hkPlace);   // optional : without it only the list scrollbars lag
    return ok;
}
void hook_remove() { hook_off(g_hkPlace); hook_off(g_hkMove); }   // (the trade's event hook : its own life, off at shutdown)

// After the setter, the window's handler refreshes the origins it caches : slot 5 is what the client itself calls
// on every re-show (query's question line) ; titlewin's slot 5 is empty and its text origin is copied by slot 1.
void refresh_handler(u32 obj, const char* name) {
    u32 hd = 0, vt = 0, f5 = 0, f1 = 0;
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !safe_read(hd, &vt) || !valid_ptr(vt)) return;
    __try {
        if (safe_read(vt + 0x14, &f5) && valid_ptr(f5)) ((HandlerFn)f5)(hd);
        if (!strcmp(name, "titlewin") && safe_read(vt + 0x04, &f1) && valid_ptr(f1)) ((HandlerFn)f1)(hd);
    } __except (EXCEPTION_EXECUTE_HANDLER) { windower::debug::log("NATIVEUI '%s' handler refresh faulted", name); }
}

// move every OPEN window whose record just changed by its delta (they were placed before the change)
struct Delta { u32 def; int dx, dy; };
void move_open(u32 mgr, const Delta* D, int nD) {
    if (!nD || !g_setter) return;
    u32 wh = 0; const int uiH = safe_read(mgr + 0x80, &wh) ? (short)(wh >> 16) : 0;
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, obj = 0, def = 0; safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &obj);
        unsigned char cl = 0; short r[4] = {0}; char nm[9];
        if (valid_ptr(obj) && safe_read(obj + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && rd8(obj + OBJ_CLOSING, cl) && !cl
            && rd16(obj + OBJ_RECT, r[0]) && rd16(obj + OBJ_RECT + 2, r[1]) && rd16(obj + OBJ_RECT + 4, r[2]) && rd16(obj + OBJ_RECT + 6, r[3])) {
            const int w = r[2] - r[0], h = r[3] - r[1];
            for (int i = 0; i < nD; ++i) if (D[i].def == def) {
                // a PARK onto a window already parked, or an unpark of one already on screen, is a double move : skipped.
                // (2026-11-18 : a reload with Status open -- the stat panels were parked by name before this first apply,
                // which parked them again ; the box read 3000 too low and sat on the chat)
                const bool parked = uiH >= 240 && r[1] >= uiH;
                const bool twice = (D[i].dy >= HIDE_DY / 2 && parked) || (D[i].dy <= -HIDE_DY / 2 && !parked && uiH >= 240);
                if (twice) { static int said = 0; if (said < 20) { ++said; windower::debug::log("NATIVEUI '%s' at y %d : its move of %d not applied (already there)", nm, r[1], D[i].dy); } break; }
                if (w > 0 && h > 0 && w < 4000 && h < 4000) {
                    __try { ((SetRectFn)g_setter)(obj, r[0] + D[i].dx, r[1] + D[i].dy, w, h, 1, 0, 0); }
                    __except (EXCEPTION_EXECUTE_HANDLER) { windower::debug::log("NATIVEUI setter faulted on '%s'", nm); }
                    refresh_handler(obj, nm);
                }
                break;
            }
        }
        node = next;
    }
}

// ---- the HUD-like windows the client places STRAIGHT from their record : keep the open one where its record says ----
// 2026-11-16 ("Party window ON -> the game's party window SHOWS") : with everything native the open partywin sat at
// y -1844 -- its place (record 298 + H-448 = 1156) MINUS HIDE_DY, moved twice by a delta at some point -- so every
// toggle after that was inverted (ON added 3000 and brought it ON screen). A delta can only carry a drift forward ;
// these windows have an absolute truth (x + W-512 when anchored right, y + H-448 when anchored bottom, UI units), so
// any open one off it by half a park or more is put back there (a smaller difference is the client's own business).
static bool hud_like(const char* n) {
    return in_list(n, PARTY_W) || in_list(n, ALLY_W) || in_list(n, CHAT_W) || in_list(n, HELP_W) || in_list(n, COST_W) || in_list(n, NET_W) || in_list(n, BUFF_W);
}
static int g_healLog = 0;
void heal_hud(u32 mgr) {
    if (!g_setter) return;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return;
    const int W = (short)(wh & 0xFFFF), H = (short)(wh >> 16);
    if (W < 320 || H < 240 || W > 8000 || H > 8000) return;
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, obj = 0, def = 0; safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &obj);
        unsigned char cl = 0; short r[4] = {0, 0, 0, 0}; char nm[9];
        if (valid_ptr(obj) && safe_read(obj + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && hud_like(nm) && rd8(obj + OBJ_CLOSING, cl) && !cl
            && rd16(obj + OBJ_RECT, r[0]) && rd16(obj + OBJ_RECT + 2, r[1]) && rd16(obj + OBJ_RECT + 4, r[2]) && rd16(obj + OBJ_RECT + 6, r[3])) {
            const int k = find_entry_by_obj(obj);
            if (k >= 0 && (g_e[k].ox || g_e[k].oy || g_e[k].anc)) {
                const Entry& e = g_e[k];
                const int tx = e.ox + e.ax + ((e.anc & 1) ? W - 512 : 0), ty = e.oy + e.ay + ((e.anc & 2) ? H - 448 : 0);
                const int w = r[2] - r[0], h = r[3] - r[1];
                const int ddx = r[0] - tx, ddy = r[1] - ty;
                // only when it SHOWS where it should be hidden, or the reverse : a window the client places relative to
                // another (logwin2 under the log) can sit elsewhere off-screen, and fighting it there is noise
                const bool onNow = r[1] < H && r[3] > 0 && r[0] < W && r[2] > 0, onWant = ty < H && ty + h > 0 && tx < W && tx + w > 0;
                if (onNow != onWant && (ddx >= HIDE_DY / 2 || ddx <= -HIDE_DY / 2 || ddy >= HIDE_DY / 2 || ddy <= -HIDE_DY / 2) && w > 0 && h > 0 && w < 4000 && h < 4000) {
                    // the formula is only good to a few dozen units (2026-11-16 : it parked partywin at 4076, the client's own
                    // place was 4156 -> shown back 80 too high) : it only COUNTS the whole parks the window is off by, and
                    // exactly those are taken out -- the client's own fine placement is kept
                    const int kx = (ddx + (ddx >= 0 ? HIDE_DY / 2 : -HIDE_DY / 2)) / HIDE_DY, ky = (ddy + (ddy >= 0 ? HIDE_DY / 2 : -HIDE_DY / 2)) / HIDE_DY;
                    const int nx = r[0] - kx * HIDE_DY, ny = r[1] - ky * HIDE_DY;
                    bool ok = true;
                    __try { ((SetRectFn)g_setter)(obj, nx, ny, w, h, 1, 0, 0); }
                    __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
                    if (ok) refresh_handler(obj, nm);
                    if (g_healLog < 40) { ++g_healLog; windower::debug::log("NATIVEUI '%s' was at %d,%d, its record says ~%d,%d (applied %d,%d) : %d,%d park(s) off -> %d,%d : %s", nm, r[0], r[1], tx, ty, e.ax, e.ay, kx, ky, nx, ny, ok ? "put back" : "setter faulted"); }
                }
            }
        }
        node = next;
    }
}

// Walk every definition, keep our picture of each record TRUE, and bring each record to its desired offset.
// zero=true : every desired offset is 0 (shutdown / nothing configured).
void apply(bool zero) {
    const u32 mgr = manager(); if (!manager_ok(mgr)) return;
    const UiConfig& c = ui_config();
    const int hide = zero ? 0 : eff_hide(c), mdx = zero ? 0 : c.nuMenuDx, mdy = zero ? 0 : c.nuMenuDy;
    if (zero) g_dock.on = false; else dock_compute(mgr);
    for (int i = 0; i < g_eN; ++i) g_e[i].alive = false;
    static Delta D[768]; int nD = 0; int changed = 0;
    u32 node = 0; safe_read(mgr + MGR_DEF_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 2000; ++g) {
        u32 next = 0, def = 0; safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &def);
        char nm[9]; const u32 rec = (valid_ptr(def) && rdname(def, nm)) ? layout_rec(def) : 0;
        short cx = 0, cy = 0; unsigned char anc = 0;
        if (rec && rd16(rec + REC_X, cx) && rd16(rec + REC_Y, cy) && rd8(rec + REC_ANCHOR, anc)) {
            int at = -1; for (int i = 0; i < g_eN; ++i) if (g_e[i].rec == rec) { at = i; break; }
            if (at < 0 && g_eN < (int)(sizeof(g_e) / sizeof(g_e[0]))) {
                Entry& e = g_e[g_eN]; memset(&e, 0, sizeof(e)); e.rec = rec; e.def = def; memcpy(e.name, nm, 9);
                e.ox = cx; e.oy = cy; e.anc = anc; at = g_eN++;
            } else if (at < 0) {   // FULL : this window is neither tracked nor hidden -- say it once, with its name
                static bool s_fullSaid = false;
                if (!s_fullSaid) { s_fullSaid = true; windower::debug::log("NATIVEUI window table FULL (%d entries) : '%s' and any later one are not tracked (neither hidden nor moved)", g_eN, nm); }
            }
            if (at >= 0) {
                Entry& e = g_e[at]; e.alive = true;
                if (xy_client_rewrote(cx, cy, e.ox, e.oy, e.ax, e.ay)) {   // the CLIENT rewrote it (relog, DAT reload) : re-learn
                    if (!(cx == e.ox && cy == e.oy)) { e.ox = cx; e.oy = cy; }
                    e.ax = e.ay = 0;
                }
                int dx = 0, dy = 0;
                if (zero || !dock_offset(e, dx, dy)) desired_offset(e.name, e.ox, e.oy, e.anc, hide, mdx, mdy, dx, dy);
                if (dx != e.ax || dy != e.ay) {
                    // X and Y as ONE change (audit R8) : a refused Y used to leave X moved and untracked, and the next
                    // frame re-learned that moved X as the window's ORIGIN -- shifted for good, and saved for the next load.
                    const int rc = wr_xy(rec, (short)(e.ox + dx), (short)(e.oy + dy), cx, e.name);
                    if (rc == XY_OK) {
                        if (nD < 768) { D[nD].def = e.def; D[nD].dx = dx - e.ax; D[nD].dy = dy - e.ay; ++nD; }
                        ++changed;
                    }
                    xy_track(rc, (short)dx, (short)dy, e.ax, e.ay);   // the offsets follow what the record HOLDS
                }
            }
        }
        node = next;
    }
    int k = 0; bool any = false;   // forget records that are gone -- never write to one we did not just see
    for (int i = 0; i < g_eN; ++i) if (g_e[i].alive) { g_e[k++] = g_e[i]; if (g_e[i].ax || g_e[i].ay) any = true; }
    g_eN = k;
    {   // the SIZE VARIANTS carried with their window (ptw0..6 with partywin, actionm1..actiom10 with playermo) : said when
        // the count changes -- the success path is the only proof the switch-on-resize cannot pop the native window back
        int pv = 0, av = 0;
        for (int i = 0; i < g_eN; ++i) if (g_e[i].ax || g_e[i].ay) {
            if (!strncmp(g_e[i].name, "ptw", 3) && g_e[i].name[3] >= '0' && g_e[i].name[3] <= '6' && !g_e[i].name[4]) ++pv;
            else if (!strncmp(g_e[i].name, "actionm", 7) || !strcmp(g_e[i].name, "actiom10")) ++av;
        }
        static int lastPv = -1, lastAv = -1;
        if (pv != lastPv || av != lastAv) { windower::debug::log("NATIVEUI size variants carried : %d / 7 party (ptwN), %d / 10 action menu (actionmN)", pv, av); lastPv = pv; lastAv = av; }
    }
    if (any) hook_install();          // before moving : a window re-placed during the move must already get its offset
    move_open(mgr, D, nD);
    heal_hud(mgr);                    // a HUD-like window off its record by a park (a drift) : back to its absolute place
    if (!any) hook_remove();
    if (changed || any != g_anyApplied) {
        g_anyApplied = any;
        save_undo();
        windower::debug::log("NATIVEUI applied : %d record(s) changed, %d window(s) moved now, hide mask %d, menus offset %d,%d -- %s",
                             changed, nD, hide, mdx, mdy, any ? "active" : "everything native");
    }
}

int  g_lastSig = -1; DWORD g_nextWalk = 0;
int  config_sig(const UiConfig& c) {
    // every NativeUiBits bit (was & 0xFF : NU_MAIN / NU_MACRO toggles waited for the once-a-second walk) ; offsets 11 bits each
    int s = (eff_hide(c) & NU_ALL) ^ ((c.nuMenuDx & 0x7FF) << 11) ^ ((c.nuMenuDy & 0x7FF) << 21);   // a change detector : XOR overlap is fine
    if (g_eqUp) s ^= 0x2A5B3C1D;                              // the Equipment screen's item-card rule : applied at once
    s ^= (c.chDock & 3) << 30 ^ (c.chInputOk + 1) << 28;      // the input-line mode, and whether its text reads
    if (c.chDock && c.chShow[0] && c.chDockRect[2] > 0.0f)   // the docked input line follows the chat box : re-apply when it moves
        s ^= (int)c.chDockRect[0] * 73856093 ^ (int)(c.chDockRect[1] + c.chDockRect[3]) * 19349663 ^ (int)c.chDockRect[5] * 83492791 ^ 0x5A5A;
    return s;
}

} // namespace

void chat_info_read(u32 obj);   // below : the Chat submenu's extras (Tell name, linkshells, Unity)
int  list_read(NativeList& L);   // below : the spell list

int inv_read(u32 focus, NativeList& L);   // below, at namespace scope : the Items list (inventor, from the action menu)
bool comment_read(u32 mgr, u32 focus, NativeComment& K);   // below, at namespace scope : Search -> Edit your comment
bool ls_read(u32 mgr, u32 focus, NativeLinkshell& L);       // below : the Linkshell items
bool ls_equipped(int n, unsigned& lsId, unsigned& rgb, char* name, int cap);   // below : equipped LS n (1 / 2)
void mon_read(NativeProfile& P);          // below : the Profile's Mentor + Monstrosity (statics found by signature)
bool jobs_read(NativeJobs& J);            // below : the Job / Master Levels (the player object, found by signature)
namespace {
// One read of "playermo" : open (in the manager's open list, not dying), its handler's row codes, cursor, rect.
// Returns -1 when it is not open, 0 when open but unreadable, 1 when read.
int act_read(NativeMenu& m, u32* objOut = 0) {
    memset(&m, 0, sizeof(m)); if (objOut) *objOut = 0;
    const u32 mgr = manager(); if (!mgr) return -1;
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    u32 obj = 0;
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0;
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        char nm[9];
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "playermo")) { obj = o; break; }
        node = next;
    }
    if (!obj) return -1;
    unsigned char closing = 0; rd8(obj + OBJ_CLOSING, closing);
    if (closing) return -1;
    u32 hd = 0, cur = 0;
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !safe_read(obj + 0x4C, &cur)) return 0;
    unsigned char n = 0; if (!rd8(hd + 0x53, n) || n < 1 || n > 16) return 0;
    for (int i = 0; i < n; ++i) {
        short v = 0; if (!rd16(hd + 0x1C + 2 * i, v) || v < 1 || v > 0x1B) return 0;   // the client's code table holds 1..0x1B
        m.code[i] = (unsigned short)v;
    }
    m.n = n;
    m.cursor = (int)(cur & 0xFFFF); if (m.cursor < 1 || m.cursor > n) m.cursor = 1;
    if (!rd16(obj + OBJ_RECT, m.rx0) || !rd16(obj + OBJ_RECT + 2, m.ry0) || !rd16(obj + OBJ_RECT + 4, m.rx1) || !rd16(obj + OBJ_RECT + 6, m.ry1)) return 0;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return 0;
    m.uiW = (short)(wh & 0xFFFF); m.uiH = (short)(wh >> 16);
    if (m.uiW < 320 || m.uiH < 240 || m.uiW > 8000 || m.uiH > 8000) return 0;
    if (m.ry0 >= m.uiH) { m.ry0 = (short)(m.ry0 - HIDE_DY); m.ry1 = (short)(m.ry1 - HIDE_DY); }   // parked : where it would be
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    m.focused = focus == obj;
    m.open = true;
    if (objOut) *objOut = obj;
    return 1;
}
// the label of entry k (1-based) as the menu's DEFINITION writes it : *(def+4) = the entries, 0x14 each, +0x0C the label
// (section 8 ; the client's own FUN_0545C770). Printable ASCII only ; "" when there is none.
void def_label(u32 obj, int k, char* out, int cap) {
    out[0] = 0;
    u32 def = 0, arr = 0, cnt = 0, lp = 0;
    if (!safe_read(obj + OBJ_DEF, &def) || !valid_ptr(def) || !safe_read(def + 0x04, &arr) || !safe_read(def + 0x18, &cnt)) return;
    if (!valid_ptr(arr) || k < 1 || k > (short)cnt || !safe_read(arr + (u32)(k - 1) * 0x14 + 0x0C, &lp) || !valid_ptr(lp)) return;
    int n = 0;
    for (; n < cap - 1; ++n) { unsigned char b = 0; if (!rd8(lp + (u32)n, b) || b < 0x20 || b >= 0x7F) break; out[n] = (char)b; }
    out[n] = 0;
}
// One read of an open ENTRY menu named in W (the action SUBMENUS ACT_SUB_W, the MAIN menu's pages MAIN_W ; the focused
// one when two are open). -1 none, 0 unreadable, 1 read.
int entry_read(const char* const* W, NativeEntryMenu& m, u32* objOut) {
    memset(&m, 0, sizeof(m)); if (objOut) *objOut = 0;
    const u32 mgr = manager(); if (!mgr) return -1;
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    u32 obj = 0; char name[9] = ""; int objAt = -1;
    auto at_of = [&](const char* n) { for (int i = 0; W[i]; ++i) if (!strcmp(W[i], n)) return i; return -1; };
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0;
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        char nm[9];
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && in_list(nm, W)
            && rd8(o + OBJ_CLOSING, cl) && !cl) {
            // the focused one ; else the one listed LAST (a menu opened over another : Unity's over Status's, whose child
            // -- ut_point, quest00 -- then has the focus)
            const int a = at_of(nm);
            if (!obj || o == focus || (obj != focus && a > objAt)) { obj = o; memcpy(name, nm, 9); objAt = a; }
        }
        node = next;
    }
    if (!obj) return -1;
    u32 cur = 0; if (!safe_read(obj + 0x4C, &cur)) return 0;
    // the entry children, in list order (= the cursor's numbering)
    short ys[32]; int k = 0;
    u32 cn = 0; safe_read(obj + 0x14, &cn);
    for (int g = 0; valid_ptr(cn) && g < 64 && k < 32; ++g) {
        u32 cnext = 0, ch = 0; unsigned char cdead = 0; safe_read(cn, &cnext); safe_read(cn + 0x10, &ch); rd8(cn + 0x14, cdead);
        short type = -1;
        if (valid_ptr(ch) && !cdead && rd16(ch, type) && type == 1) {
            ++k;                                                         // entry index k (1-based), shown or not
            u32 st = 0; short r[4] = { 0, 0, 0, 0 };
            if (!safe_read(ch + 0x10, &st) || !rd16(ch + 0x32, r[0]) || !rd16(ch + 0x34, r[1]) || !rd16(ch + 0x36, r[2]) || !rd16(ch + 0x38, r[3])) return 0;
            // skipped / not laid out / a DECORATION, not a row (chatctrl's 8th entry : 18 x 12, never under the cursor)
            // (Config's small round buttons ARE rows : Misc.'s Icon Type 1 / 2, Windows' Window Type 1..8 -- 16 px wide ;
            // dropped, those settings had no buttons at all : Gab 2026-11-27)
            const int minW = (!strcmp(name, "conf3win") || !strcmp(name, "conf5win")) ? 10 : 24;
            if ((st & 0x10) || r[2] - r[0] < minW || r[3] - r[1] <= 0 || m.n >= 32) { cn = cnext; continue; }
            int at = m.n;                                                // insert by screen y
            while (at > 0 && ys[at - 1] > r[1]) { ys[at] = ys[at - 1]; m.entry[at] = m.entry[at - 1]; m.state[at] = m.state[at - 1]; memcpy(m.label[at], m.label[at - 1], sizeof(m.label[at])); --at; }
            ys[at] = r[1]; m.entry[at] = (unsigned char)k; m.state[at] = (unsigned char)(st & 0xFF);
            def_label(obj, k, m.label[at], sizeof(m.label[at]));
            ++m.n;
        }
        cn = cnext;
    }
    if (m.n < 1) return 0;
    {   // each row's image label : def +0x04 -> 0x14 B entry objects, +0x00 the raw record (+0x1B its ref count), +0x04 the
        // refs (0x1C each : u16 state, u16 sprite, char[16] sheet) -- the client resolved them from its menu DAT
        u32 def = 0, arr = 0; unsigned short dn = 0;
        if (safe_read(obj + OBJ_DEF, &def) && valid_ptr(def) && safe_read(def + 0x04, &arr) && valid_ptr(arr) && rd16(def + 0x18, *(short*)&dn))
            for (int i = 0; i < m.n; ++i) {
                const int k = m.entry[i]; if (k < 1 || k > dn || dn > 64) continue;
                u32 raw = 0, refs = 0; unsigned char nr = 0;
                if (!safe_read(arr + (u32)(k - 1) * 0x14, &raw) || !valid_ptr(raw) || !rd8(raw + 0x1B, nr) || !safe_read(arr + (u32)(k - 1) * 0x14 + 4, &refs) || !valid_ptr(refs) || nr > 8) continue;
                for (int q = 0; q < nr; ++q) {
                    unsigned char b[0x14]; if (!rdblk(refs + (u32)q * 0x1C, b, sizeof(b))) break;
                    const unsigned short st = (unsigned short)(b[0] | b[1] << 8), id = (unsigned short)(b[2] | b[3] << 8);
                    const int sh = !memcmp(b + 4, "menu    windowps", 16) ? 1 : !memcmp(b + 4, "menu    keytops3", 16) ? 2 : 0;
                    if (!sh || (m.sheet[i] && m.sheet[i] != sh)) continue;
                    const int slot = st == 0 ? 0 : st == 1 ? 1 : st == 4 ? 2 : -1; if (slot < 0) continue;
                    m.sheet[i] = (unsigned char)sh; m.spr[i][slot] = (unsigned short)(id + 1);
                }
            }
    }
    m.cursor = (int)(cur & 0xFFFF);
    if (!rd16(obj + OBJ_RECT, m.rx0) || !rd16(obj + OBJ_RECT + 2, m.ry0) || !rd16(obj + OBJ_RECT + 4, m.rx1) || !rd16(obj + OBJ_RECT + 6, m.ry1)) return 0;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return 0;
    m.uiW = (short)(wh & 0xFFFF); m.uiH = (short)(wh >> 16);
    if (m.uiW < 320 || m.uiH < 240 || m.uiW > 8000 || m.uiH > 8000) return 0;
    if (m.ry0 >= m.uiH) { m.ry0 = (short)(m.ry0 - HIDE_DY); m.ry1 = (short)(m.ry1 - HIDE_DY); }
    memcpy(m.name, name, 9);
    m.focused = focus == obj;
    m.open = true;
    if (objOut) *objOut = obj;
    return 1;
}
int sub_read(NativeEntryMenu& m, u32* objOut = 0) { return entry_read(ACT_SUB_W, m, objOut); }
int main_read(NativeEntryMenu& m, u32* objOut = 0) { return entry_read(MAIN_W, m, objOut); }

// The MAIN menu : the same fallback as the action menu -- 3 unreadable frames while open, the client's own comes back ;
// 5 s of good reads, AioHUD's again. Logged both ways.
// Status's list is up -- or a menu opened over it that is itself a main-menu submenu (Merit Points' merit1 / merit2 /
// merit3 : the submenu read then names THAT one, 2026-11-18 -- Categories was never read)
bool inStatusNow() {
    if (!g_mainSub.open) return false;
    const char* n = g_mainSub.name;
    return !strcmp(n, "statcom2") || !strcmp(n, "merit1") || !strcmp(n, "merit2") || !strcmp(n, "merit3");
}
void main_poll(bool on) {
    if (!on) { g_eqUp = false; g_items.open = false; g_syn.open = false; g_cmt.open = false; g_ls.open = false; g_equip.open = false; g_equip.lopen = false; g_eqRule = false; g_mcat.open = false; g_mcatRule = false; g_cel.open = false; g_faith.open = false; g_faithRule = false; g_jpRule = false; g_jcat.open = false; g_jpts.open = false; g_jpts.box.open = false; g_area.open = false; g_search.open = false; g_scopt.open = false; g_urank.open = false; g_uinfo.open = false; g_utW.open = false; g_unityOk = false; g_cur.open = false; g_meritsOk = false; g_trdW.open = g_lmW.open = false; g_skillsOk = false; g_skillsOkRule = false; g_btlW.open = g_mgcW.open = false; g_jobsOurs = false; g_jobW.open = g_mlW.open = false; g_profDataOk = false; g_persDataOk = false; g_persona.open = false; g_levelW.open = false; g_prof.open = false; g_mainM.open = false; g_mainSub.open = false; g_mainSort.open = false; g_mainYn.open = false; g_mainBad = 0; g_mainFail = false; return; }
    NativeEntryMenu m; int r = main_read(m);
    NativeEntryMenu sm; u32 smObj = 0; const int rs = entry_read(MAIN_SUB_W, sm, &smObj);
    for (int e = 0; e < 32; ++e) sm.entVal[e] = sm.entVal2[e] = -1;
    if (rs == 1 && smObj && (!strcmp(sm.name, "scchar") || !strcmp(sm.name, "scmlev"))) {
        // two number fields : handler +0x14 editing, +0x16 the field (0 min, 1 max), +0x18 min, +0x1A max (search-re s.6)
        u32 hd = 0; unsigned char b[0x1C];
        if (safe_read(smObj + OBJ_HANDLER, &hd) && valid_ptr(hd) && rdblk(hd, b, sizeof(b))) {
            short mn = 0, mx = 0; memcpy(&mn, b + 0x18, 2); memcpy(&mx, b + 0x1A, 2);
            if (mn >= 0 && mn <= 99 && mx >= 0 && mx <= 99) { sm.entVal[1] = mn; sm.entVal[2] = mx; }
            if (b[0x14] && b[0x16] <= 1) { sm.entMarks = 1u << (b[0x16] + 1); sm.entMarkKind = 3; }
        }
    }
    if (rs == 1 && smObj && !strcmp(sm.name, "scname")) {
        // the name : handler +0x14 = the text input while typing (its display copy +0x3A0, length +0x690 ; 7F FF = the caret),
        // else +0x18 = the name committed (search-re s.5)
        u32 hd = 0, in = 0;
        if (safe_read(smObj + OBJ_HANDLER, &hd) && valid_ptr(hd) && safe_read(hd + 0x14, &in)) {
            unsigned char t[64]; int o = 0;
            if (valid_ptr(in)) {
                u32 len = 0; safe_read(in + 0x690, &len); if (len > 60) len = 60;
                if (rdblk(in + 0x3A0, t, sizeof(t))) for (u32 i = 0; i < len && t[i] && o < 15; ++i) {
                    if (t[i] == 0x7F) { ++i; continue; }                     // the caret / a control pair
                    if (t[i] >= 0x20 && t[i] < 0x7F) sm.entName[o++] = (char)t[i];
                }
                sm.entMarks = 1u << 1; sm.entMarkKind = 3;                  // typing : the field is being edited
            } else if (rdblk(hd + 0x18, t, 16)) { for (int i = 0; i < 15 && t[i]; ++i) if (t[i] >= 0x20 && t[i] < 0x7F) sm.entName[o++] = (char)t[i]; }
            sm.entName[o] = 0; sm.entVal[1] = 1;
        }
    }
    if (rs == 1 && !strcmp(sm.name, "scsibori")) {
        // Refine Search : the request R = scresult's handler + 0x5C (search-re s.2) -- what the search holds now
        TextList T; unsigned char q[0x6C];
        if (tl_find(manager(), "scresult", T) && rdblk(T.h + 0x5C, q, sizeof(q))) {
            u32 fl = 0, sp = 0; memcpy(&fl, q, 4); memcpy(&sp, q + 0x60, 4);
            if (fl & 0x2) { short z = 0; memcpy(&z, q + 0x24, 2); int n = 0; for (int i = 0; i < 16; ++i) { short zz = 0; memcpy(&zz, q + 0x24 + 2 * i, 2); if (zz < 1) break; ++n; }
                            sm.entVal[1] = z; sm.entVal2[1] = n; }
            if (fl & 0x1) { int k = 0; for (; k < 15 && q[0x0C + k]; ++k) sm.entName[k] = (q[0x0C + k] >= 0x20 && q[0x0C + k] < 0x7F) ? (char)q[0x0C + k] : '?'; sm.entName[k] = 0; if (k) sm.entVal[2] = 1; }
            if (fl & 0x8) sm.entVal[3] = q[0x46];
            if (fl & 0x4) sm.entVal[4] = q[0x44];
            if (fl & 0x20) sm.entVal[5] = q[0x48];
            short lmn = 0, lmx = 0; memcpy(&lmn, q + 0x1C, 2); memcpy(&lmx, q + 0x1E, 2);
            if (fl & 0x10) { sm.entVal[6] = lmn; sm.entVal2[6] = lmx; }
            if (fl & 0x80) { sm.entVal[15] = lmn; sm.entVal2[15] = lmx; }
            if (fl & 0x10000) { sm.entVal[7] = q[0x4C]; sm.entVal2[7] = q[0x4D]; }
            if (fl & 0x1000) sm.entVal[8] = 1;
            if (fl & 0x800) sm.entVal[9] = 1;
            if (fl & 0x80000) sm.entVal[13] = 1;
            if (fl & 0x20000) sm.entVal[11] = q[0x5C] >> 4;
            if ((fl & 0x40) && (sp & 0x10000000)) sm.entVal[14] = 1;
            if ((fl & 0x40) && (sp & 0x000F0000)) sm.entVal[10] = 1;
            if ((fl & 0x40) && (sp & 0x0FC00000)) sm.entVal[12] = 1;
            static int saidR = 0; static u32 wasF = 0xFFFFFFFF;
            if (fl != wasF && saidR < 10) { ++saidR; wasF = fl; windower::debug::log("NATIVEUI search : refine -- request flags %08X special %08X (area %d x%d, job %d, level %d-%d, name '%s')", fl, sp, sm.entVal[1], sm.entVal2[1], sm.entVal[3], sm.entVal[6], sm.entVal2[6], sm.entName); }
        }
    }
    if (rs == 1 && smObj && !strncmp(sm.name, "prty", 4) || (rs == 1 && smObj && !strcmp(sm.name, "alarm"))) {
        // party-re-2026-11-19.md : the toggles = the player flags P+0x2CFD8.. (seek bit 0 ; autogroup +1 bit 7 ; request +3
        // bit 5) ; Alarm Type : handler +0x14 = the chosen entry - 1 ; Languages (EN client) : handler +0x2C = the mask,
        // entry 1 English bit 1, 2 French bit 3, 3 German bit 2, 4 Japanese bit 0, 5 other bit 4
        u32 hd = 0; safe_read(smObj + OBJ_HANDLER, &hd);
        if (!strcmp(sm.name, "alarm")) { u32 v = 0; if (valid_ptr(hd) && safe_read(hd + 0x14, &v) && v < 8) { sm.entMarks = 1u << (v + 1); sm.entMarkKind = 2; } }
        else if (!strcmp(sm.name, "prty5us")) {
            u32 m = 0; static const int BIT[6] = { 0, 1, 3, 2, 0, 4 };
            if (valid_ptr(hd) && safe_read(hd + 0x2C, &m)) { for (int e = 1; e <= 5; ++e) if (m & (1u << BIT[e])) sm.entMarks |= 1u << e; sm.entMarkKind = 2; }
        } else if (faith_res()) {
            u32 P = 0; unsigned char f[4] = { 0, 0, 0, 0 };
            if (safe_read(g_fr.pVar, &P) && valid_ptr(P) && rdblk(P + 0x2CFD8, f, 4)) {
                const bool seek = (f[0] & 1) != 0, ag = (f[1] & 0x80) != 0, req = (f[3] & 0x20) != 0;
                if (!strcmp(sm.name, "prty1")) sm.entMarks = (seek ? 1u << 1 : 0) | (ag ? 1u << 3 : 0) | (req ? 1u << 5 : 0);
                else if (!strcmp(sm.name, "prty2")) sm.entMarks = req ? 1u << 6 : 0;
                else if (!strcmp(sm.name, "prty3") || !strcmp(sm.name, "prty7")) sm.entMarks = req ? 1u << 11 : 0;
                sm.entMarkKind = 1;
            }
        }
    }
    g_mainSub = sm; if (rs != 1) g_mainSub.open = false;
    {   // the Macro family stays the client's (its book names are drawn by no text path the capture hooks) : it opens IN
        // PLACE of the main menu, so the main menu steps aside while it is up (2026-11-25 : the client's Macro menu sat on
        // the header of AioHUD's main menu)
        const u32 mg = manager();
        g_mainNative = mg && (win_named(mg, "mcrselec") || win_named(mg, "mcres20"));
    }
    {   // the first sight of each sub menu : its rows as read (bounded) -- what the labels are, measured not guessed
        static int said = 0;
        if (rs == 1 && said < 4) { ++said; char b[400]; int o = 0;
            for (int i = 0; i < sm.n && o < 360; ++i) o += _snprintf(b + o, sizeof(b) - o, "%s%d '%s'", i ? ", " : "", sm.entry[i], sm.label[i]);
            b[sizeof(b) - 1] = 0; windower::debug::log("NATIVEUI '%s' (from the main menu) : %d row(s) : %s", sm.name, sm.n, b); }
    }
    NativeEntryMenu so; const int ro = entry_read(MAIN_SORT_W, so, 0);
    g_mainSort = so; if (ro != 1) g_mainSort.open = false;
    NativeEntryMenu yn; memset(&yn, 0, sizeof(yn)); const int ry = (g_mainSort.open || mog_sort_open()) ? entry_read(MAIN_YN_W, yn, 0) : -1;
    g_mainYn = yn; if (ry != 1) g_mainYn.open = false;
    if (rs == 0 || ro == 0 || ry == 0) r = 0;
    {   // Status -> Profile : the panel's rect, and its data (drawn by AioHUD only when every field reads)
        NativeProfile P; memset(&P, 0, sizeof(P));
        const u32 mgr = manager(); u32 node = 0; if (mgr) safe_read(mgr + MGR_OPEN_LIST, &node);
        for (int g = 0; valid_ptr(node) && g < 400 && !P.open; ++g) {
            u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
            safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
            if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "profile")
                && rd8(o + OBJ_CLOSING, cl) && !cl && rd16(o + OBJ_RECT, P.rx0) && rd16(o + OBJ_RECT + 2, P.ry0) && rd16(o + OBJ_RECT + 4, P.rx1) && rd16(o + OBJ_RECT + 6, P.ry1)) {
                u32 wh = 0;
                if (safe_read(mgr + 0x80, &wh)) { P.uiW = (short)(wh & 0xFFFF); P.uiH = (short)(wh >> 16); }
                if (P.uiW >= 320 && P.uiH >= 240 && P.uiW <= 8000 && P.uiH <= 8000) {
                    if (P.ry0 >= P.uiH) { P.ry0 = (short)(P.ry0 - HIDE_DY); P.ry1 = (short)(P.ry1 - HIDE_DY); }
                    P.open = true;
                }
            }
            node = next;
        }
        { ProfileMem D0; g_profDataOk = read_profile_mem(D0); }
        {   // the JP mirror : valid (flags & 4) and plausible -> levmeri2's rule (before it opens)
            const u32 mer = fm_addr(FM_PW_MERIT); unsigned char fl = 0, b[0x94]; bool ok = false;
            if (mer && rd8(mer - 2, fl) && (fl & 4) && rdblk(mer + 0x0A, b, sizeof(b))) {
                ok = true;
                for (int j = 0; j < 24 && ok; ++j) { unsigned short cp = 0, jp = 0; memcpy(&cp, b + 4 + 6 * j, 2); memcpy(&jp, b + 6 + 6 * j, 2); if (cp > 30000 || jp > 500) ok = false; }
            }
            g_jpRule = ok;
        }
        { int fp = 0; g_faithRule = faith_points(fp); }
        {   // the stat panels
            PersonaMem D; g_persDataOk = read_persona_mem(D); g_persData = D;
            panel_read(mgr, "persona", g_persona); panel_read(mgr, "level", g_levelW);
            // Job / Master Levels : ours only while STATUS's list is up (the Mog House's job change reuses joblevel)
            panel_read(mgr, "joblevel", g_jobW); panel_read(mgr, "masterle", g_mlW);
            panel_read(mgr, "btlskill", g_btlW); panel_read(mgr, "mgcskill", g_mgcW);
            panel_read(mgr, "trdskill", g_trdW); panel_read(mgr, "levmerit", g_lmW);
            {   // Currencies 1 / 2 (evitem in its mode 1 / 2)
                u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
                cur_read(mgr, focus, g_cur);
                static int saidC = 0;
                if (g_cur.open && g_cur.loaded && saidC < 3) { ++saidC; windower::debug::log("NATIVEUI currencies %d : read -- AioHUD draws it (%d rows, top %d, cursor %d, first %d)", g_cur.mode, g_cur.n, g_cur.top, g_cur.cursor, g_cur.value[0]); }
            }
            {   // Unity Info (quest00 mode 1, under ut_menu)
                u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
                uinfo_read(mgr, focus, g_uinfo);
                urank_read(mgr, focus, g_uinfo, g_urank);
                // Job Points : under Status's list only (the Mog House has its own way there)
                if (!(inStatusNow() && jpts_read(mgr, focus, g_jpts))) { g_jpts.open = false; g_jpts.box.open = false; }
                if (!(g_jpts.open && jcat_read(mgr, focus, g_jcat))) g_jcat.open = false;
                // Alter Ego : under fe_main only
                const bool feUp = g_mainSub.open && !strcmp(g_mainSub.name, "fe_main");
                if (!(feUp && faith_read(mgr, focus, g_faith))) g_faith.open = false;
                if (!(feUp && cel_read(mgr, focus, g_cel))) g_cel.open = false;
                // Equipment (from the main menu) : the grid, the slot's item list
                if (!equip_read(mgr, focus, g_equip)) { g_equip.open = false; g_equip.lopen = false; }
                if (g_equip.open) worn_sig_refresh();                       // the worn pieces' signatures (Gab 2026-11-27)
                // Items (from the main menu) : the list ; the item cards' rule as for Equipment
                if (!syn_read(mgr, focus, g_syn)) g_syn.open = false;
                // the comment editor : the search comment (mode 2) and the bazaar's (mode 0, Set Bazaar -> Comment, 2026-11-26) ;
                // the others stay the client's (mode 1 is a Check's, read by inspect)
                if (!comment_read(mgr, focus, g_cmt) || (g_cmt.cmMode != 2 && g_cmt.cmMode != 0)) g_cmt.open = false;
                static int saidCm = 0; static int wasCm = -1;
                if ((int)g_cmt.open * 4 + (int)g_cmt.typing * 2 != wasCm && saidCm < 12) { ++saidCm; wasCm = (int)g_cmt.open * 4 + (int)g_cmt.typing * 2;
                    windower::debug::log("NATIVEUI search comment : %s (mode %d, genre %02X, line %d, typing %d : %d bytes) line 0 '%.40s'", g_cmt.open ? "open -- AioHUD draws it" : "closed", g_cmt.cmMode, g_cmt.cmGenre, g_cmt.cmLine, (int)g_cmt.typing, g_cmt.cmLiveN, g_cmt.cmText[0]); }
                if (g_equip.open || !items_read(mgr, focus, g_items)) g_items.open = false;
                g_eqUp = g_equip.open || g_items.open || g_syn.open;
                static int saidSy = 0; static int wasSy = -1;
                { const int st = (int)g_syn.open + 2 * (int)g_syn.gridOpen + 4 * (int)g_syn.histOpen + 8 * g_syn.gridMode;
                  if (st != wasSy && saidSy < 16) { ++saidSy; wasSy = st;
                    windower::debug::log("NATIVEUI synthesis : screen %d, grid %d (mode %d, cursor %d, focus %d, crystal %u have %d, slot 0 id %u qty %u miss %d, synthesize %s), history %d (%d rows, cursor %d, row 0 item %u fav %d)",
                        (int)g_syn.open, (int)g_syn.gridOpen, g_syn.gridMode, g_syn.gridCursor, (int)g_syn.gridFocused, g_syn.crystalId, (int)g_syn.crystalHave,
                        g_syn.slotId[0], g_syn.slotQty[0], (int)g_syn.slotMiss[0], g_syn.synAllowed ? "allowed" : "refused", (int)g_syn.histOpen, g_syn.hN, g_syn.hCursor, g_syn.hItem[0], (int)g_syn.hFav[0]); } }
                static int saidIt = 0; static int wasI = 0;
                if ((int)g_items.open + 2 * (int)g_items.binMode != wasI && saidIt < 12) { ++saidIt; wasI = (int)g_items.open + 2 * (int)g_items.binMode;
                    windower::debug::log("NATIVEUI items : list %s%s (%d rows, %d temporary, top %d, cursor %d, focus %d, %d/%d ; row 0 id %u count %d colour %08X)",
                        g_items.open ? "read -- AioHUD draws it" : "gone", g_items.binMode ? " with the Recycling Bin" : "", g_items.itN, g_items.tempRows, g_items.itTop, g_items.itCursor, (int)g_items.focused,
                        g_items.invUsed, g_items.invCap, g_items.itRow[0].itemId, g_items.itRow[0].itemCount, g_items.itRow[0].itemCol); }
                { EquipSet es; g_eqRule = read_equipment(es); }                   // the equipment reads : equip born parked
                static int saidE = 0, saidL = 0;
                if (g_equip.open && saidE < 3) { ++saidE; windower::debug::log("NATIVEUI equipment : grid read (cursor %d, ids %s : main %u head %u, stats %s : atk %d def %d fire %d)",
                    g_equip.cursor, g_equip.idsOk ? "ok" : "UNREADABLE", g_equip.id[0], g_equip.id[4], g_equip.statsOk ? "ok" : "UNREADABLE", g_equip.atk, g_equip.def, g_equip.res[0]); }
                if (g_equip.lopen && saidL < 4) { ++saidL; windower::debug::log("NATIVEUI equipment : list read (%d rows, top %d, cursor %d, focus %d ; row 0 header %d id %u ; row 1 id %u count %d colour %08X)",
                    g_equip.ln, g_equip.ltop, g_equip.lcursor, (int)g_equip.lfocused, (int)g_equip.lrow[0].header, g_equip.lrow[0].id, g_equip.lrow[1].id, g_equip.lrow[1].count, g_equip.lrow[1].col); }
                // Merit Points -> Categories : under Status's list
                if (!(inStatusNow() && mcat_read(mgr, focus, g_mcat))) g_mcat.open = false;
                g_mcatRule = merit_list_ok();                                      // the list reads : meritinf born parked
                static int saidM2 = 0;
                if (g_mcat.open && saidM2 < 5) { ++saidM2; windower::debug::log("NATIVEUI merits : meritcat read (cat %d, %d rows, top %d, cursor %d ; row 0 : header %d id %d lvl %d cost %d cap %d colours %08X %08X ; left %d, combo cat %d : %d/%d, group 2 %d/%d)",
                    g_mcat.cat, g_mcat.n, g_mcat.top, g_mcat.cursor, (int)g_mcat.row[0].header, g_mcat.row[0].id, g_mcat.row[0].lvl, g_mcat.row[0].cost, g_mcat.row[0].cap, g_mcat.row[0].colLvl, g_mcat.row[0].colCost,
                    g_mcat.meritsLeft, g_mcat.comboCat, g_mcat.spent, g_mcat.cap, g_mcat.spent2, g_mcat.cap2); }
                static int saidC2 = 0;
                if (g_cel.open && saidC2 < 4) { ++saidC2; windower::debug::log("NATIVEUI celestite : type %d, may change %d, picked slot %d row %d ; equip %d rows (cursor %d, focus %d, row 0 : n %d badge %d) ; inven %d rows (cursor %d, focus %d, row 0 : n %d colour %08X)",
                    g_cel.type, (int)g_cel.mayChange, g_cel.picked, g_cel.pickedRow, g_cel.equip.n, g_cel.equip.cursor, (int)g_cel.equip.focused, g_cel.equip.cel[0], g_cel.equip.badge[0],
                    g_cel.inven.n, g_cel.inven.cursor, (int)g_cel.inven.focused, g_cel.inven.cel[0], g_cel.inven.col[0]); }
                static int saidF = 0;
                if (g_faith.open && saidF < 5) { ++saidF; windower::debug::log("NATIVEUI alter ego : %s read (%d rows, top %d, cursor %d ; row 0 : name %d id %d lvl %d max %d cost %d colours %08X %08X ; points %s %d)",
                    g_faith.level ? "fp_cat2" : "fp_cat", g_faith.n, g_faith.top, g_faith.cursor, g_faith.row[0].id, g_faith.rowId[0], g_faith.row[0].lvl, g_faith.row[0].max, g_faith.row[0].cost, g_faith.row[0].colLvl, g_faith.row[0].colCost, g_faith.pointsOk ? "ok" : "UNREADABLE", g_faith.points); }
                static int saidJ3 = 0;
                if (g_jcat.open && saidJ3 < 4) { ++saidJ3; windower::debug::log("NATIVEUI job points : jbpcat read (job %d, tab %d, %d rows, top %d, cursor %d ; row 0 : id %d lvl %d max %d cost %d gift %d thr %d colours %08X %08X)",
                    g_jcat.job, g_jcat.tab, g_jcat.n, g_jcat.top, g_jcat.cursor, g_jcat.row[0].id, g_jcat.row[0].lvl, g_jcat.row[0].max, g_jcat.row[0].cost, g_jcat.row[0].gift, g_jcat.row[0].thr, g_jcat.row[0].colLvl, g_jcat.row[0].colCost); }
                static int saidJ2 = 0;
                if (g_jpts.open && saidJ2 < 3) { ++saidJ2; windower::debug::log("NATIVEUI job points : merit2ca read (%d rows, top %d, cursor %d, first job %d, chosen %d, mirror %s : WAR cp %d jp %d spent %d)",
                    g_jpts.n, g_jpts.top, g_jpts.cursor, g_jpts.job[0], g_jpts.chosen, g_jpts.ok ? "ok" : "UNREADABLE", g_jpts.capPts[1], g_jpts.jobPts[1], g_jpts.jpSpent[1]); }
                // Unity Lists : under ut_menu only (the main menu's Search reuses these windows)
                const bool utUp = g_mainSub.open && !strcmp(g_mainSub.name, "ut_menu");
                // Party (prty* : Find Member / Member List / View Request = scresult ; Level Sync = levelsyn, the same records)
                const bool ptUp = g_mainSub.open && !strncmp(g_mainSub.name, "prty", 4);
                // Search (searchma, Refine Search scsibori and their pickers) : the results are theirs
                static const char* const SR_W[] = { "searchma", "scsibori", "searchjo", "searchna", "searchra", "searchle", "scchar", "scmlev", "comgenre", "sccompar", "sccomite", "sccomls", "scname", 0 };
                const bool srUp = g_mainSub.open && in_list(g_mainSub.name, SR_W);
                // Linkshell : the items (link5), its menus (link*) and the members (link12)
                if (!ls_read(mgr, focus, g_ls)) g_ls.open = false;
                const bool lsUp = g_ls.open || (g_mainSub.open && !strncmp(g_mainSub.name, "link", 4)) || win_named(mgr, "link12");
                if (!(utUp || srUp) || !area_read(mgr, focus, g_area)) g_area.open = false;
                if (utUp && search_read(mgr, focus, g_search)) g_search.ctx = 0;
                else if (ptUp && search_read(mgr, focus, g_search)) g_search.ctx = 1;
                else if (srUp && search_read(mgr, focus, g_search)) g_search.ctx = 3;
                // the /search (/sea) command : the same results with no menu behind them (2026-11-21, "/sea all Kaories")
                else if (!lsUp && !g_mainSub.open && search_read(mgr, focus, g_search)) g_search.ctx = 3;
                else if (lsUp) {                                   // a linkshell's members : link12, its LS = handler +0x894
                    TextList T12; unsigned char slot = 0; unsigned id = 0, rgb = 0; char nm[24] = "";
                    if (tl_find(mgr, "link12", T12) && rd8(T12.h + 0x894, slot) && !ls_equipped(slot, id, rgb, nm, sizeof(nm))) {
                        static int saidLs = 0;                          // the members still show, without their shell's name / colour / ranks : say why
                        if (saidLs < 3) { ++saidLs; windower::debug::log("NATIVEUI link12 : the shell of slot %u not read (slots %s) -- members shown without its name, colour and ranks", slot, g_lsrOk ? "resolved" : "NOT resolved"); }
                    }
                    if (search_read(mgr, focus, g_search, "link12", id)) { g_search.ctx = 4; lstrcpynA(g_search.lsName, nm, sizeof(g_search.lsName)); g_search.lsRgb = rgb;
                        static unsigned saidSig = 0; unsigned sig = (unsigned)g_search.n * 131u + (unsigned)g_search.top;   // once per list / page : the raw race + rank of each member
                        for (int q = 0; q < g_search.vis && q < 16; ++q) sig = sig * 31u + g_search.row[q].race * 7u + g_search.row[q].lsRank;
                        static int saidPages = 0;                       // the first few pages only : a long scroll stays out of the log
                        if (sig != saidSig && saidPages < 6) { saidSig = sig; ++saidPages;
                            for (int q = 0; q < g_search.vis && q < 16 && g_search.top + q < g_search.n; ++q) if (g_search.row[q].type == 0)
                                windower::debug::log("NATIVEUI link12 member '%s' race %u rank %u job %u/%u", g_search.row[q].name, g_search.row[q].race, g_search.row[q].lsRank, g_search.row[q].mjob, g_search.row[q].sjob); } }
                    else g_search.open = false;
                }
                else if (ptUp && search_read(mgr, focus, g_search, "levelsyn")) g_search.ctx = 2;
                else g_search.open = false;
                { NativeEntryMenu so; if ((utUp || ptUp || srUp || lsUp) && entry_read(SCOPT_W, so, 0) == 1) g_scopt = so; else g_scopt.open = false; }
                static int saidPt = 0, wasPt = -1;
                if ((ptUp ? g_search.ctx * 2 + (int)g_search.open : -1) != wasPt && saidPt < 12) { ++saidPt; wasPt = ptUp ? g_search.ctx * 2 + (int)g_search.open : -1;
                    windower::debug::log("NATIVEUI party : submenu '%s' (marks %X kind %d), list %s (%d rows, cursor %d)", ptUp ? g_mainSub.name : "-", g_mainSub.entMarks, g_mainSub.entMarkKind,
                        !g_search.open ? "none" : g_search.ctx == 2 ? "levelsyn" : "scresult", g_search.n, g_search.cursor); }
                static int saidA = 0, saidS = 0;
                if (g_area.open && saidA < 3) { ++saidA; windower::debug::log("NATIVEUI unity lists : arealist read (mode %d, %d rows, top %d, visible %d, cursor %d)", g_area.mode, g_area.n, g_area.top, g_area.vis, g_area.cursor); }
                if (g_search.open && saidS < 6) { ++saidS; windower::debug::log("NATIVEUI unity lists : scresult read (%d rows, top %d, cursor %d, %s %d, first '%s' job %d/%d lv %d zone %d flags %08X)",
                    g_search.n, g_search.top, g_search.cursor, g_search.counted ? "total" : "searching", g_search.total, g_search.row[1].name, g_search.row[1].mjob, g_search.row[1].sjob, g_search.row[1].mlvl, g_search.row[1].zone, g_search.row[1].flags); }
                static int saidI = 0;
                if (g_uinfo.open && saidI < 3) { ++saidI; windower::debug::log("NATIVEUI unity info : read -- AioHUD draws it (%s, unity %d, ranks %d / %d, pts %d / %d, personal %d / %d, chat %d, cursor %d)",
                    g_uinfo.loading ? "loading" : "loaded", g_uinfo.unity, g_uinfo.rank[0], g_uinfo.rank[1], g_uinfo.pts[0], g_uinfo.pts[1], g_uinfo.personal, g_uinfo.partial, g_uinfo.chat, g_uinfo.rows.cursor); }
            }
            {   // Unity's points box : the 0x061 mirror's Unity word (FM_PW_BLOCK + 0x48)
                panel_read(mgr, "ut_point", g_utW);
                NativeUnity U; memset(&U, 0, sizeof(U));
                const u32 blk = fm_addr(FM_PW_BLOCK); u32 v = 0;
                if (blk && safe_read(blk + 0x48, &v)) {
                    U.unity = (int)(v & 0x1F); U.rank = (int)((v >> 5) & 0x1F); U.points = (int)((v >> 10) & 0x1FFFF); U.maxPoints = 99999;
                    U.ok = U.unity >= 1 && U.unity <= 11 && U.points <= 99999;     // in a Unity, a plausible count
                }
                g_unity = U; g_unityOk = U.ok;
                static int saidU = 0;
                if (g_utW.open && saidU < 3) { ++saidU; windower::debug::log("NATIVEUI unity points : %s (word %08X : unity %d rank %d points %d)", U.ok ? "read -- AioHUD draws it" : "data unreadable -- the client's own stays", v, U.unity, U.rank, U.points); }
            }
            {   // Merit Points' panel : AioHUD's own PointWatch read of the merit mirror (FM_PW_MERIT)
                PwMem pw; read_pointwatch(pw);
                NativeMerits M; memset(&M, 0, sizeof(M));
                if (pw.merOk) { M.ok = true; M.lp = (int)pw.lpCur; M.merits = pw.merits; M.maxMerits = pw.maxMerits; }
                g_merits = M; g_meritsOk = M.ok;
                static int saidM = 0;
                if (g_lmW.open && saidM < 3) { ++saidM; windower::debug::log("NATIVEUI merit panel : %s (lp %d merits %d/%d)", M.ok ? "read -- AioHUD draws it" : "data unreadable -- the client's own stays", M.lp, M.merits, M.maxMerits); }
            }
            { NativeSkills K; g_skillsOk = skills_read(K); g_skills = K; g_skillsOkRule = g_skillsOk; }
            static int saidK = 0;
            if ((g_btlW.open || g_mgcW.open || g_trdW.open) && saidK < 3) { ++saidK; windower::debug::log("NATIVEUI skills panel : %s (sword %04X evasion %04X divine %04X)", g_skillsOk ? "read -- AioHUD draws it" : "data unreadable -- the client's own stays", g_skills.v[3], g_skills.v[29], g_skills.v[32]); }
            const bool inStatus = g_mainSub.open && !strcmp(g_mainSub.name, "statcom2");
            NativeJobs J; memset(&J, 0, sizeof(J));
            if (inStatus) jobs_read(J);   // in Status, BEFORE a panel opens (as the skills) : the record rule is up when the client creates it
            g_jobs = J; g_jobsOurs = inStatus && J.ok;
            static int saidJ = 0;
            if ((g_jobW.open || g_mlW.open) && saidJ < 3) { ++saidJ; windower::debug::log("NATIVEUI job levels panel : %s (status %d, main %d sub %d, mastered %08X)", g_jobsOurs ? "read -- AioHUD draws it" : "the client's own", (int)inStatus, J.mjob, J.sjob, J.mastered); }
            static int said = 0;
            if ((g_persona.open || g_levelW.open) && said < 3) { ++said; windower::debug::log("NATIVEUI stat panels : %s (job %d/%d sub %d/%d hp %u mp %u ml %d)", D.ok ? "read -- AioHUD draws them" : "data unreadable -- the client's own stay", D.mjob, D.mlvl, D.sjob, D.slvl, D.maxHp, D.maxMp, D.ml); }
        }
        if (P.open) {
            ProfileMem D;
            if (read_profile_mem(D)) { P.ok = true; P.nation = D.nation; P.race = D.race; P.home = D.home; P.rank = D.rank; P.rankPts = D.rankPts; P.mastery = D.mastery; P.title = D.title; }
            mon_read(P);
            static int said = 0;
            if (said < 3) { ++said; windower::debug::log("NATIVEUI 'profile' : %s (nation %d race %d home %d rank %d pts %d mastery %d)", P.ok ? "read -- AioHUD draws it" : "data unreadable -- the client's own stays", P.nation, P.race, P.home, P.rank, P.rankPts, P.mastery); }
        }
        g_prof = P;
    }                        // a parked submenu that cannot be read : the client's own back
    if (r == 0) {
        g_mainM.open = false; g_mainGoodSince = 0;
        if (++g_mainBad == 3 && !g_mainFail) { g_mainFail = true; windower::debug::log("NATIVEUI main menu : rows unreadable -- the client's own menu is shown"); }
        return;
    }
    g_mainBad = 0;
    if (r < 0) { g_mainM.open = false; return; }
    g_mainM = m;
    if (g_mainFail) {
        const DWORD now = GetTickCount();
        if (!g_mainGoodSince) g_mainGoodSince = now;
        else if (now - g_mainGoodSince >= 5000) { g_mainFail = false; windower::debug::log("NATIVEUI main menu : rows read again -- AioHUD's menu back"); }
    }
}

void act_poll(bool on) {
    if (!on) { g_act.open = false; g_sub.open = false; g_list.open = false; g_actBad = 0; g_actFail = false; return; }
    NativeMenu m; int r = act_read(m);
    NativeEntryMenu sm; u32 subObj = 0; const int rs = sub_read(sm, &subObj);
    g_sub = sm; if (rs != 1) g_sub.open = false;
    if (rs == 1 && !strcmp(sm.name, "chatctrl")) chat_info_read(subObj); else g_chat.ok = false;
    NativeList lst; int rl = list_read(lst);
    if (rl < 0 && r == 1) { u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus); rl = inv_read(focus, lst); }   // Items : the inventory list
    g_list = lst; if (rl != 1) g_list.open = false;
    if (rl == 0) r = 0;                                   // a parked list that cannot be read : the client's own back
    if (rs == 0) r = 0;                                   // a parked submenu that cannot be read : same fallback
    const DWORD now = GetTickCount();
    if (r == 0) {
        g_act.open = false;
        if (++g_actBad == 3 && !g_actFail) { g_actFail = true; windower::debug::log("NATIVEUI action menu : rows unreadable -- the client's own menu is shown"); }
        g_actGoodSince = 0;
        return;
    }
    g_actBad = 0;
    if (r == 1) {
        g_act = m; g_actObj = 0;
        if (g_actFail) {
            if (!g_actGoodSince) g_actGoodSince = now;
            else if (now - g_actGoodSince >= 5000) { g_actFail = false; windower::debug::log("NATIVEUI action menu : rows read again -- AioHUD's menu back"); }
        }
    } else g_act.open = false;
}
} // namespace

// The client places a SUBMENU beside its parent (Chat -> chatctrl, Magic -> magselec / magic, Abilities -> abiselec /
// ability / mount...) : with playermo parked HIDE_DY below the screen, its submenus are born parked too (2026-11-16 :
// "on n'a pas les sous-menus"). Any OPEN window we did not hide that sits that far below the UI screen is brought
// back by -HIDE_DY through the client's setter -- whatever path placed it. Logged (bounded), the success path too.
int g_rescueLog = 0;
// AioHUD's NPC box this frame (native_npc_box) : the windows that open with the answers go beside it
float g_npcBoxR[4] = { 0, 0, 0, 0 }; DWORD g_npcBoxMs = 0; bool g_npcCard = false;
// The Items list's own window : `inventor` is placed by its CODE at every open (the inventory has 17 placement modes,
// section 3), never parked with the action menu -- so it popped over AioHUD's list (2026-11-17, "la box items du jeu
// pop toujours"). While AioHUD draws the list (g_list kind 3 : only when it came from the action menu), it is moved
// HIDE_DY down through the client's setter ; once AioHUD stops (closed, unreadable), rescue_children (invOurs false)
// brings it back like any window parked under its parent. Logged (bounded), the success path too.
// 2026-11-17 ("elle pop moins d'une seconde") : parked as soon as it shows WHILE the action menu is up -- not after the
// list's first good read -- and the frames between its first sight and the park are logged, to measure what is left.
// Only for ITEMS : the action menu open with its cursor on Items (code 9) -- Trade (19) opens the inventory too, and that
// one AioHUD does not draw.
bool act_on_items() { return g_act.open && g_act.cursor >= 1 && g_act.cursor <= g_act.n && g_act.code[g_act.cursor - 1] == 9; }
int g_invParkLog = 0; u32 g_invSeenObj = 0; int g_invSeenFrames = 0;
void inv_park(u32 mgr) {
    if (!g_setter || !(act_on_items() || (g_list.open && g_list.kind == 3))) { g_invSeenObj = 0; return; }
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return;
    const int uiH = (short)(wh >> 16); if (uiH < 240 || uiH > 8000) return;
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, obj = 0, def = 0; unsigned char cl = 0; short r[4] = { 0, 0, 0, 0 }; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &obj);
        if (valid_ptr(obj) && safe_read(obj + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "inventor") && rd8(obj + OBJ_CLOSING, cl) && !cl
            && rd16(obj + OBJ_RECT, r[0]) && rd16(obj + OBJ_RECT + 2, r[1]) && rd16(obj + OBJ_RECT + 4, r[2]) && rd16(obj + OBJ_RECT + 6, r[3])) {
            const int w = r[2] - r[0], h = r[3] - r[1];
            if (obj != g_invSeenObj) { g_invSeenObj = obj; g_invSeenFrames = 0; } else ++g_invSeenFrames;
            if (r[1] < uiH + HIDE_DY / 2 && w > 0 && h > 0 && w < 4000 && h < 4000) {
                bool ok = true;
                __try { ((SetRectFn)g_setter)(obj, r[0], r[1] + HIDE_DY, w, h, 1, 0, 0); }
                __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
                if (ok) refresh_handler(obj, nm);
                if (g_invParkLog < 20) { ++g_invParkLog; windower::debug::log("NATIVEUI 'inventor' (Items, from the action menu) : %s (y %d, %d frame(s) after it showed)", ok ? "parked -- AioHUD draws the list" : "setter faulted", r[1], g_invSeenFrames); }
            }
            return;
        }
        node = next;
    }
    g_invSeenObj = 0;
}
// Auto-sort's confirmation `sortyn` : placed by its CODE (never born under a parked parent -- it showed at once, 2026-11-18
// "auto sort ouvre un autre menu ... Yes No"). Parked while the spell list's sort options are AioHUD's ; anywhere else
// (the inventory, the Mog House) it stays the client's. Once they close, rescue_children brings a parked one back.
int g_ynParkLog = 0, g_profParkLog = 0;
void park_named(u32 mgr, const char* want, int& logN, const char* what);
bool g_parkClosing = false;   // park_named also takes a CLOSING instance (Region Info : the panel the client fades out on a hover)
// Region Info : the map is up (cnqframe) ; its mode = the always-shown panel open ; the client's own panels AioHUD redraws
const char* const RG_PTS[4] = { "conq3pts", "imperial", "allied", "colopoin" };      // the points (one per mode)
const char* const RG_TOP[4] = { "conq6sta", "beseige1", "campresu", 0 };             // the overview (Colonization : none)
// The client's copies (region-info-re-2026-11-19.md s.9 : the anchors, unique in two client builds ; their operands are
// the live addresses). G = the 0x05E copy from pkt+4 (0xB0 B) + its valid byte ; the campaign block's pointer ; the
// colonization points. Resolved once (bounded retry, logged) ; read only while the map is up, SEH-guarded.
namespace {
u32 g_rgG = 0, g_rgGValid = 0, g_rgCampPtr = 0, g_rgColoPts = 0; int g_rgTries = 0; DWORD g_rgNext = 0; bool g_rgResolved = false;
void region_resolve() {
    if (g_rgResolved || g_rgTries >= 5 || (g_rgTries && (int)(GetTickCount() - g_rgNext) < 0)) return;
    ++g_rgTries; g_rgNext = GetTickCount() + 5000;
    const u32 a = aob_masked("56 8B 74 24 08 57 B9 2C 00 00 00 BF ?? ?? ?? ?? F3 A5 E8 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 6A 02 6A 00 A3 ?? ?? ?? ?? C6 05 ?? ?? ?? ?? 01");
    const u32 b = aob_masked("A1 ?? ?? ?? ?? 85 C0 75 1C 6A 02 6A 06 6A 09");
    const u32 c = aob_masked("33 C9 33 C0 A3 ?? ?? ?? ?? 89 0D ?? ?? ?? ?? 66 A3 ?? ?? ?? ?? B8 ?? ?? ?? ?? BA 03 00 00 00 88 48 FF 88 08 88 48 01");
    if (a) { safe_read(a + 0x0C, &g_rgG); safe_read(a + 0x28, &g_rgGValid); }
    if (b) safe_read(b + 1, &g_rgCampPtr);
    if (c) safe_read(c + 0x0B, &g_rgColoPts);
    g_rgResolved = valid_ptr(g_rgG) && valid_ptr(g_rgGValid) && valid_ptr(g_rgCampPtr) && valid_ptr(g_rgColoPts);
    windower::debug::log("NATIVEUI region copies %s (try %d) : conquest G %08X valid %08X, campaign ptr %08X, colonization points %08X",
        g_rgResolved ? "resolved" : "NOT resolved", g_rgTries, g_rgG, g_rgGValid, g_rgCampPtr, g_rgColoPts);
    if (!g_rgResolved && g_rgTries >= 5)   // a pattern miss is the client's code, not a timing : stop, and say what that costs
        windower::debug::log("NATIVEUI region copies : giving up after %d tries -- Region Info waits for the server's packets (no client copy)", g_rgTries);
}
// fill what no packet has given us from the client's copies (a packet received this session always wins)
void region_from_client() {
    region_resolve(); if (!g_rgResolved) return;
    static bool said[3] = {};
    unsigned char v = 0;
    if (!g_rg.conqOk && rd8(g_rgGValid, v) && v == 1) {
        unsigned char t[0xB0];
        if (rdblk(g_rgG, t, sizeof(t))) { memset(g_rg.conq, 0, sizeof(g_rg.conq)); memcpy(g_rg.conq + 4, t, sizeof(t)); g_rg.conqOk = true;
            if (!said[0]) { said[0] = true; windower::debug::log("NATIVEUI region : conquest / besieged taken from the client's copy (no 0x05E since the load)"); } }
    }
    u32 cp = 0;
    if (!g_rg.campOk && safe_read(g_rgCampPtr, &cp) && valid_ptr(cp)) {
        u32 notes = 0, cnt = 0;
        // the pointer IS the valid flag : zeroed at each request, set by the callback once the second half of the 0x071
        // type 2 has been copied (note s.2a / 2c) -- a non-null pointer means real data, zeros included
        if (safe_read(cp, &notes) && safe_read(cp + 4, &cnt)) { memset(g_rg.camp, 0, sizeof(g_rg.camp)); memcpy(g_rg.camp + 0x0C, &notes, 4); memcpy(g_rg.camp + 0x10, &cnt, 4); g_rg.campOk = true;
            for (int a = 0; a < 26; ++a) if (rdblk(cp + 0x24 + (u32)a * 12, g_rg.campArea[a], 12)) g_rg.campAreaOk[a] = true;   // CP+0x24 : the area records
            if (!said[1]) { said[1] = true; windower::debug::log("NATIVEUI region : campaign taken from the client's copy"); } }
    }
    u32 pts = 0;   // no valid flag : zero until the client's first answer -- a zero is "not yet", not "0 bayld"
    if (!g_rg.coloOk && safe_read(g_rgColoPts, &pts) && pts) {
        memset(g_rg.colo, 0, sizeof(g_rg.colo)); memcpy(g_rg.colo + 0x38, &pts, 4); g_rg.coloOk = true;
        if (!said[2]) { said[2] = true; windower::debug::log("NATIVEUI region : colonization taken from the client's copy"); }
    }
}
}   // namespace
void region_poll(u32 mgr) {
    const bool was = g_rg.open; const int wasMode = g_rg.mode;
    g_rg.open = win_named(mgr, "cnqframe") != 0;    g_rg.mode = -1;
    if (g_rg.open) for (int m = 0; m < 4; ++m) if (win_named(mgr, RG_PTS[m])) { g_rg.mode = m; break; }
    g_rg.hover = -1; g_rg.home = -1;
    if (const u32 o = g_rg.open ? win_named(mgr, "cnqframe") : 0) {          // the map's handler (its back-pointer checked)
        u32 h = 0, back = 0; short hv = -1, hm = -1, cx = 0, cy = 0;
        if (safe_read(o + OBJ_HANDLER, &h) && valid_ptr(h) && safe_read(h + 0x08, &back) && back == o && rd16(h + 0x16C, hv) && rd16(h + 0x170, hm)) { g_rg.hover = hv; g_rg.home = hm; if (rd16(h + 0x1C, cx) && rd16(h + 0x1E, cy)) { g_rg.curX = cx; g_rg.curY = cy; } }
    }
    u32 wh = 0; if (safe_read(mgr + 0x80, &wh)) { g_rg.uiW = (short)(wh & 0xFFFF); g_rg.uiH = (short)(wh >> 16); }
    if (g_rg.open) region_from_client();
    g_rg.stronghold = -1;                                                       // Besieged : the stronghold detail the client shows
    if (const u32 o = (g_rg.open && g_rg.mode == 1) ? win_named(mgr, "beseige2") : 0) {
        u32 h = 0; unsigned char v = 0xFF;
        if (safe_read(o + OBJ_HANDLER, &h) && valid_ptr(h) && rd8(h + 0x3C, v) && v <= 2) g_rg.stronghold = v;
    }
    if (g_rg.open != was || g_rg.mode != wasMode)
        windower::debug::log("NATIVEUI region : map %s, mode %d (data : conquest %d, campaign %d, colonization %d)", g_rg.open ? "up" : "closed", g_rg.mode, g_rg.conqOk, g_rg.campOk, g_rg.coloOk);
}
void key_read(u32 o, u32 focusObj);   // below (Key Items as data)
extern NativeKeyItems g_key;
void yn_park(u32 mgr) {
    { u32 focus = 0; const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focus); key_read(win_named(mgr, "evitem"), focus); }
    static int kLog = 0; if (g_key.ok) park_named(mgr, "evitem", kLog, "Key Items");
    region_poll(mgr);
    static int rgLog[8] = {};
    if (g_rg.open && g_rg.mode >= 0) {
        g_parkClosing = true;   // a hover closes the overview and opens a region's detail (and back) : the client FADES the closing one out, on screen
        park_named(mgr, RG_PTS[g_rg.mode], rgLog[g_rg.mode], "Region Info -> the points");
        if (RG_TOP[g_rg.mode]) park_named(mgr, RG_TOP[g_rg.mode], rgLog[4 + g_rg.mode], "Region Info -> the overview");
        static int c1Log = 0;
        if (g_rg.mode == 0) park_named(mgr, "conquer1", c1Log, "Region Info -> a region's detail");
        static int dLog[3] = {};
        if (g_rg.mode == 1) park_named(mgr, "beseige2", dLog[0], "Region Info -> a stronghold's detail");
        if (g_rg.mode == 2) park_named(mgr, "camparea", dLog[1], "Region Info -> an area's detail");
        if (g_rg.mode == 3) park_named(mgr, "colorank", dLog[2], "Region Info -> the coalition ranks");
        g_parkClosing = false;
    }
    if (g_mainSort.open || (mog_sort_open() && g_mainYn.open)) park_named(mgr, "sortyn", g_ynParkLog, "Auto-sort / Dispose, from the spell list, the items or a Mog House storage");
    if (g_prof.open && g_prof.ok) park_named(mgr, "profile", g_profParkLog, "Status -> Profile");   // placed by code too
    // the stat panels are BORN parked by their record ; a late one (opened before the record took) is moved too
    static int persLog = 0, lvlLog = 0;
    if (g_persDataOk && g_persona.open) park_named(mgr, "persona", persLog, "Status -> stats");
    if (g_persDataOk && g_levelW.open) park_named(mgr, "level", lvlLog, "Status -> Master Level");
    static int jlLog = 0, mlLog = 0;                     // placed by code (joblevel through move-to) : moved once shown
    if (g_jobsOurs && g_jobW.open) park_named(mgr, "joblevel", jlLog, "Status -> Job Levels");
    if (g_jobsOurs && g_mlW.open) park_named(mgr, "masterle", mlLog, "Status -> Master Levels");
    static int bsLog = 0, msLog = 0;                     // placed by their record : born parked (the name rule) ; a late one moved
    if (g_skillsOk && g_btlW.open) park_named(mgr, "btlskill", bsLog, "Status -> Combat Skills");
    if (g_skillsOk && g_mgcW.open) park_named(mgr, "mgcskill", msLog, "Status -> Magic Skills");
    static int tsLog = 0, lmLog = 0;
    if (g_skillsOk && g_trdW.open) park_named(mgr, "trdskill", tsLog, "Status -> Crafts");
    if (g_meritsOk && g_lmW.open) park_named(mgr, "levmerit", lmLog, "Status -> Merit Points' panel");
    static int utLog = 0, uiLog = 0;
    if (g_uinfo.open) park_named(mgr, "quest00", uiLog, "Status -> Unity Info / Ranking Info");
    static int jpLog = 0, j2Log = 0, jcLog = 0, bhLog = 0;
    if (g_jcat.open && g_jpts.ok) park_named(mgr, "jbpcat", jcLog, "Status -> Job Points' categories / gifts");
    static int fcLog = 0, f2Log = 0, fhLog = 0, ceLog = 0, ciLog = 0, cbLog = 0, mcLog = 0, mhLog = 0, eiLog = 0, ecLog = 0;
    if (g_equip.open && g_equip.lopen) park_named(mgr, "inventor", eiLog, "Equipment -> a slot's items");
    if (g_equip.open) park_named(mgr, "iteminfo", ecLog, "Equipment -> the item card");
    static int itLog = 0, icLog = 0;
    if (g_items.open) { park_named(mgr, "inventor", itLog, "Items -> the list"); park_named(mgr, "iteminfo", icLog, "Items -> the item card"); }
    static int bnLog = 0; if (g_items.open && g_items.binMode) park_named(mgr, "bank", bnLog, "Items -> the Recycling Bin / a Mog House storage");
    static int qtLog = 0; if (g_items.open && (g_items.binMode || g_items.synMode) && g_items.qtyOk) park_named(mgr, "itemctrl", qtLog, "Items / Synthesis -> the quantity");
    static int tsLog2 = 0, hlLog = 0, siLog = 0;
    if (g_syn.open && g_syn.gridOpen) park_named(mgr, "tskill1", tsLog2, "Synthesis -> the grid");
    if (g_syn.open && g_syn.histOpen) park_named(mgr, "cmbhlst", hlLog, "Synthesis -> History");
    if (g_syn.open) park_named(mgr, "iteminfo", siLog, "Synthesis -> the item card");
    static int cmLog = 0; if (g_cmt.open) park_named(mgr, "comment", cmLog, "Search / Set Bazaar -> the comment");
    static int gmLog = 0; if (g_equip.open && g_equip.gilOk) park_named(mgr, "money", gmLog, "Equipment -> Current Gil");
    static int gxLog = 0; if (g_equip.open && g_equip.compare) park_named(mgr, "itemxinf", gxLog, "Equipment -> the compare card");
    if (g_mcat.open) { park_named(mgr, "meritcat", mcLog, "Merit Points -> Categories"); park_named(mgr, "bluehelp", mhLog, "Merit Points -> description"); }
    if (g_cel.open) { park_named(mgr, "fe_equip", ceLog, "Alter Ego -> Celestite slots"); park_named(mgr, "fe_inven", ciLog, "Alter Ego -> Celestite owned");
                      park_named(mgr, "bluehelp", cbLog, "Alter Ego -> Celestite description"); }
    if (g_faith.open && g_faith.level == 0) park_named(mgr, "fp_cat", fcLog, "Status -> Alter Ego's categories");
    if (g_faith.open && g_faith.level == 1) park_named(mgr, "fp_cat2", f2Log, "Status -> Alter Ego's abilities");
    if (g_faith.open) park_named(mgr, "bluehelp", fhLog, "Status -> Alter Ego's description");
    if (g_jpts.open && g_jpts.ok) park_named(mgr, "bluehelp", bhLog, "Status -> Job Points' description");
    if (g_jpts.open && g_jpts.ok) park_named(mgr, "merit2ca", jpLog, "Status -> Job Points");
    if (g_jpts.open && g_jpts.ok && g_jpts.box.open) park_named(mgr, "levmeri2", j2Log, "Status -> Job Points' CP / JP");
    static int alLog = 0, srLog = 0, soLog = 0;
    if (g_area.open) park_named(mgr, "arealist", alLog, "Status -> Unity -> Unity Lists");
    if (g_search.open) park_named(mgr, g_search.ctx == 2 ? "levelsyn" : g_search.ctx == 4 ? "link12" : "scresult", srLog, "Unity Lists / Party / Search / Linkshell -> the list");
    static int l5Log = 0, l6Log = 0, mbLog = 0;
    if (g_ls.open) park_named(mgr, "link5", l5Log, "Linkshell -> the items");
    if (g_mbk.open) park_named(mgr, "mcrselec", mbLog, "MacroPalette -> the books");
    {   static int m1Log = 0, m2Log = 0, m3Log = 0, m4Log = 0, mmLog = 0;
        if (g_med.pal) { park_named(mgr, "mcr1edlo", m1Log, "MacroPalette -> the palette (Ctrl)"); park_named(mgr, "mcr2edlo", m2Log, "MacroPalette -> the palette (Alt)");
                         park_named(mgr, "mcr1edit", m3Log, "MacroPalette -> the palette (Ctrl)"); park_named(mgr, "mcr2edit", m4Log, "MacroPalette -> the palette (Alt)"); }
        if (g_med.ed) park_named(mgr, "macro", mmLog, "MacroPalette -> a macro");
        static int esLog = 0; if (g_es.open) park_named(mgr, "mcres20", esLog, "MacroPalette -> the equipment sets");
        static int cfLog = 0; if (g_cff.open) park_named(mgr, g_cff.name, cfLog, "Config -> a filter list");
        static int frLog = 0, thLog = 0; if (g_frl.open) { park_named(mgr, "friend", frLog, "Friend List -> the list"); park_named(mgr, "titlehan", thLog, "Friend List -> its header"); }
        static int osLog = 0; if (g_ols.open) park_named(mgr, "olstat", osLog, "Friend List -> the online status"); }
    if (g_ls.open || (g_search.open && g_search.ctx == 4)) park_named(mgr, "link6", l6Log, "Linkshell -> the header");
    if (g_scopt.open) park_named(mgr, "scoption", soLog, "Status -> Unity -> a player's options");
    static int urLog = 0;
    if (g_urank.open) park_named(mgr, "quest01", urLog, "Status -> Unity -> Ranking Results");
    if (g_unityOk && g_utW.open) park_named(mgr, "ut_point", utLog, "Status -> Unity Points");
    static int evLog = 0;                                // evitem : ONLY in its Currencies modes (mode 0 = an NPC's item pick)
    if (g_cur.open) park_named(mgr, "evitem", evLog, "Status -> Currencies");
}
// a window the client places by CODE (never born under a parked parent), moved HIDE_DY down through its setter, logged
void park_named(u32 mgr, const char* want, int& logN, const char* what) {
    if (!g_setter) return;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return;
    const int uiH = (short)(wh >> 16); if (uiH < 240 || uiH > 8000) return;
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, obj = 0, def = 0; unsigned char cl = 0, dead = 0; short r[4] = { 0, 0, 0, 0 }; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &obj); rd8(node + 0x14, dead);
        if (dead) { node = next; continue; }   // a closed instance still listed (Region Info's panels : the live one comes later)
        if (valid_ptr(obj) && safe_read(obj + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, want) && rd8(obj + OBJ_CLOSING, cl) && (!cl || g_parkClosing)
            && rd16(obj + OBJ_RECT, r[0]) && rd16(obj + OBJ_RECT + 2, r[1]) && rd16(obj + OBJ_RECT + 4, r[2]) && rd16(obj + OBJ_RECT + 6, r[3])) {
            const int w = r[2] - r[0], h = r[3] - r[1];
            if (r[1] < uiH + HIDE_DY / 2 && w > 0 && h > 0 && w < 4000 && h < 4000) {
                bool ok = true;
                __try { ((SetRectFn)g_setter)(obj, r[0], r[1] + HIDE_DY, w, h, 1, 0, 0); }
                __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
                if (ok) refresh_handler(obj, nm);
                if (logN < 20) { ++logN; windower::debug::log("NATIVEUI '%s' (%s) : %s (y %d)", want, what, ok ? "parked -- AioHUD draws it" : "setter faulted", r[1]); }
            }
            if (!g_parkClosing) return;   // closing instances : park every one of that name (the fading one AND the new one)
        }
        node = next;
    }
}
void rescue_children(u32 mgr, int hide) {
    if (!g_setter) return;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return;
    const int uiW = (short)(wh & 0xFFFF), uiH = (short)(wh >> 16); if (uiH < 240 || uiH > 8000 || uiW < 320 || uiW > 8000) return;
    const bool besideNpc = g_npc.query && g_npcBoxR[2] > 0.0f && GetTickCount() - g_npcBoxMs < 500u;
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, obj = 0, def = 0; safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &obj);
        unsigned char cl = 0; short r[4] = {0, 0, 0, 0}; char nm[9];
        if (valid_ptr(obj) && safe_read(obj + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && rd8(obj + OBJ_CLOSING, cl) && !cl
            && rd16(obj + OBJ_RECT, r[0]) && rd16(obj + OBJ_RECT + 2, r[1]) && rd16(obj + OBJ_RECT + 4, r[2]) && rd16(obj + OBJ_RECT + 6, r[3])
            && r[1] >= uiH + HIDE_DY / 2) {
            int dx = 0, dy = 0; desired_offset(nm, 0, 0, 0, hide, 0, 0, dx, dy);
            // parked by US for ANY reason (an option, the chat's input line "in the box" -- dock_offset) : leave it. The
            // record table is the truth : desired_offset alone missed the input line, which this then un-parked at
            // every open (2026-11-16, "le input du jeu, on veut pas le voir" ; CHATIN trace : inline at y1188, read OK)
            const int ek = find_entry_by_obj(obj);
            const bool ours = dy == HIDE_DY || (ek >= 0 && g_e[ek].ay >= HIDE_DY / 2);
            const int w = r[2] - r[0], h = r[3] - r[1];
            // AioHUD draws the item card itself : the client's description stays where its parked parent put it
            const bool cardOurs = besideNpc && g_npcCard && !strcmp(nm, "iteminfo");
            // AioHUD draws the auto-translate picker itself (above its input line) : the client's stays parked
            const bool fepOurs = g_fep.open && GetTickCount() - g_fepDrawnMs < 500u && !strcmp(nm, "fep");
            // AioHUD draws the ITEMS list (and its item card) opened from the action menu : the client's stay parked
            const bool invOurs = (act_on_items() || (g_list.open && g_list.kind == 3)) && (!strcmp(nm, "inventor") || !strcmp(nm, "iteminfo"));
            // AioHUD draws Auto-sort's Yes / No while the spell list's sort options are up
            const bool ynOurs = (g_rg.open && g_rg.mode >= 0 && (!strcmp(nm, RG_PTS[g_rg.mode]) || (RG_TOP[g_rg.mode] && !strcmp(nm, RG_TOP[g_rg.mode])) || (g_rg.mode == 0 && !strcmp(nm, "conquer1")) || (g_rg.mode == 1 && !strcmp(nm, "beseige2"))
                                 || (g_rg.mode == 2 && !strcmp(nm, "camparea")) || (g_rg.mode == 3 && !strcmp(nm, "colorank"))))
                             || ((g_mainSort.open || (mog_sort_open() && g_mainYn.open)) && !strcmp(nm, "sortyn")) || (g_prof.open && g_prof.ok && !strcmp(nm, "profile"))
                             || (g_persDataOk && (!strcmp(nm, "persona") || !strcmp(nm, "level")))
                             || (g_jobsOurs && (!strcmp(nm, "joblevel") || !strcmp(nm, "masterle")))
                             || (g_skillsOk && (!strcmp(nm, "btlskill") || !strcmp(nm, "mgcskill") || !strcmp(nm, "trdskill")))
                             || (g_meritsOk && !strcmp(nm, "levmerit"))
                             || (g_unityOk && !strcmp(nm, "ut_point"))
                             || (g_uinfo.open && !strcmp(nm, "quest00"))
                             || (g_urank.open && !strcmp(nm, "quest01"))
                             || (g_jpts.open && g_jpts.ok && (!strcmp(nm, "merit2ca") || !strcmp(nm, "levmeri2") || !strcmp(nm, "bluehelp") || !strcmp(nm, "jbpcat")))
                             || (g_items.open && (!strcmp(nm, "inventor") || !strcmp(nm, "iteminfo") || (g_items.binMode && !strcmp(nm, "bank")) || ((g_items.binMode || g_items.synMode) && g_items.qtyOk && !strcmp(nm, "itemctrl"))))
                             || (g_cmt.open && !strcmp(nm, "comment"))
                             || (g_syn.open && ((g_syn.gridOpen && !strcmp(nm, "tskill1")) || (g_syn.histOpen && !strcmp(nm, "cmbhlst")) || !strcmp(nm, "iteminfo")))
                             || (g_equip.open && (!strcmp(nm, "equip") || !strcmp(nm, "mcresed") || !strcmp(nm, "inventor") || !strcmp(nm, "iteminfo") || !strcmp(nm, "money") || !strcmp(nm, "itemxinf")))
                             || (g_mcat.open && (!strcmp(nm, "meritcat") || !strcmp(nm, "bluehelp") || !strcmp(nm, "meritinf")))
                             || (g_cel.open && (!strcmp(nm, "fe_equip") || !strcmp(nm, "fe_inven") || !strcmp(nm, "bluehelp")))
                             || (g_faith.open && (!strcmp(nm, "fp_cat") || !strcmp(nm, "fp_cat2") || !strcmp(nm, "bluehelp") || !strcmp(nm, "fp_info")))
                             || (g_area.open && !strcmp(nm, "arealist")) || (g_search.open && !strcmp(nm, g_search.ctx == 2 ? "levelsyn" : g_search.ctx == 4 ? "link12" : "scresult"))
                             || (g_ls.open && !strcmp(nm, "link5")) || (g_mbk.open && !strcmp(nm, "mcrselec")) || (g_med.pal && (!strcmp(nm, "mcr1edlo") || !strcmp(nm, "mcr2edlo") || !strcmp(nm, "mcr1edit") || !strcmp(nm, "mcr2edit"))) || (g_med.ed && !strcmp(nm, "macro")) || (g_es.open && !strcmp(nm, "mcres20")) || (g_cff.open && !strcmp(nm, g_cff.name)) || (g_frl.open && (!strcmp(nm, "friend") || !strcmp(nm, "titlehan"))) || (g_ols.open && !strcmp(nm, "olstat")) || ((g_ls.open || (g_search.open && g_search.ctx == 4)) && !strcmp(nm, "link6"))
                             || (g_scopt.open && !strcmp(nm, "scoption"))
                             || (g_insp.open && (!strcmp(nm, "inspect") || !strcmp(nm, "iteminfo") || !strcmp(nm, "comment")))
                             || (g_loot.open && (!strcmp(nm, "loot") || !strcmp(nm, "lootope") || !strcmp(nm, "lnowin") || !strcmp(nm, "iteminfo")))
                             || [&]() { for (int i = 0; i < g_mog.n; ++i) if (!strcmp(nm, g_mog.m[i].name)) return true; return false; }()
                             || (g_js.open && !strcmp(nm, "jobcselu")) || (g_room.open && !strcmp(nm, "roomlist"))
                             || (g_dlv.box && (!strcmp(nm, "post1") || !strcmp(nm, "post2") || !strcmp(nm, "delivery") || !strcmp(nm, "stringdl") || !strcmp(nm, "iteminfo") || !strcmp(nm, "money") || !strcmp(nm, "inventor")
                                               || (g_dlv.gilUp && !strcmp(nm, "moneyctr")) || (g_dlv.qtyUp && !strcmp(nm, "itemctrl"))))
                             || (g_shop.owner && ((g_shop.owner == 1 && !strcmp(nm, "shopmain")) || (g_shop.owner == 2 && !strcmp(nm, "guildsho")) || (g_shop.owner == 4 && !strcmp(nm, "bazaar"))
                                                  || (g_shop.open && (!strcmp(nm, "shop") || !strcmp(nm, "iteminfo") || !strcmp(nm, "money") || (g_shop.qtyOk && !strcmp(nm, "itemctrl")) || (g_shop.priceUp && !strcmp(nm, "moneyctr"))))))
                             || (g_auc.up && !g_aucNot && (auc_menu_name(nm) || !strcmp(nm, "auclist") || !strcmp(nm, "auchisto") || !strcmp(nm, "iteminfo")
                                                           || !strcmp(nm, "moneyctr") || !strcmp(nm, "money") || !strcmp(nm, "inventor")))
                             || [&]() { for (int i = 0; i < g_gen.n; ++i) if (!strcmp(nm, g_gen.m[i].name)) return true; for (int i = 0; i < g_gen.np; ++i) if (!strcmp(nm, g_gen.p[i].name)) return true; return (g_gen.grid && !strcmp(nm, g_gen.gm.name)) || (g_gen.list && (!strcmp(nm, g_gen.listName) || (g_gen.anyItem && !strcmp(nm, "iteminfo")) || (!strcmp(g_gen.listName, "msglist") && !strcmp(nm, "titlehan")))); }()
                             || ((g_cur.open || g_key.ok) && !strcmp(nm, "evitem"))
                             || (g_rgbEd.open && (!strcmp(nm, "textcol3") || !strcmp(nm, "textcol2")))
                             || (!strcmp(nm, "textcol2") && [&]() { for (int i = 0; i < g_gen.np; ++i) if (!strcmp(g_gen.p[i].name, "textcol1")) return true; return false; }())   // Font Colors' sample : textcol1's title
                             || (g_trade.open && (!strcmp(nm, "moneyctr") || !strcmp(nm, "itemctrl") || !strcmp(nm, "iteminfo") || !strcmp(nm, "gift") || !strcmp(nm, "money")));
            if (!ours && !cardOurs && !fepOurs && !invOurs && !ynOurs && w > 0 && h > 0 && w < 4000 && h < 4000) {     // parked by its parent, not by us
                int nx = r[0], ny = r[1] - HIDE_DY;
                // the NPC answers are up : ABOVE AioHUD's box, left edges level (user 2026-11-17 "on la veut au-dessus") ;
                // no room above : below it ; always inside the UI screen
                if (besideNpc) {
                    const int L = (int)(g_npcBoxR[0] * uiW), T = (int)(g_npcBoxR[1] * uiH), B = (int)((g_npcBoxR[1] + g_npcBoxR[3]) * uiH);
                    nx = L; if (nx + w > uiW) nx = uiW - w; if (nx < 0) nx = 0;
                    ny = T - 4 - h; if (ny < 0) ny = B + 4; if (ny + h > uiH) ny = uiH - h; if (ny < 0) ny = 0;
                }
                bool ok = true;
                __try { ((SetRectFn)g_setter)(obj, nx, ny, w, h, 1, 0, 0); }
                __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
                if (ok) refresh_handler(obj, nm);
                if (g_rescueLog < 40) { ++g_rescueLog; windower::debug::log("NATIVEUI '%s' was parked with its parent (y %d) : %s", nm, r[1], !ok ? "setter faulted" : besideNpc ? "put beside AioHUD's NPC box" : "brought back on screen"); }
            }
        }
        node = next;
    }
}

const NativeMenu& native_action_menu() { return g_act; }
const NativeEntryMenu& native_sub_menu() { return g_sub; }
const NativeEntryMenu& native_main_menu() { return g_mainM; }
const NativeEntryMenu& native_main_sub() { return g_mainSub; }
bool native_main_native_child() { return g_mainNative; }
const NativeEntryMenu& native_main_sort() { return g_mainSort; }
const NativeEntryMenu& native_main_yn() { return g_mainYn; }
const NativeProfile& native_profile() { return g_prof; }
const NativePanel& native_persona() { return g_persona; }
const NativePanel& native_level() { return g_levelW; }
const PersonaMem& native_persona_data() { return g_persData; }
const NativePanel& native_joblevel() { return g_jobW; }
const NativePanel& native_masterle() { return g_mlW; }
const NativeJobs& native_jobs() { return g_jobs; }
const NativePanel& native_btlskill() { return g_btlW; }
const NativePanel& native_mgcskill() { return g_mgcW; }
const NativeSkills& native_skills() { return g_skills; }
const NativePanel& native_trdskill() { return g_trdW; }
const NativePanel& native_levmerit() { return g_lmW; }
const NativeMerits& native_merits() { return g_merits; }
const NativePanel& native_utpoint() { return g_utW; }
const NativeUnity& native_unity() { return g_unity; }
const NativeUnityInfo& native_unity_info() { return g_uinfo; }
const NativeUnityRank& native_unity_rank() { return g_urank; }
const NativeAreaList& native_arealist() { return g_area; }
const NativeSearch& native_search() { return g_search; }
const NativeJobPoints& native_job_points() { return g_jpts; }
const NativeJpCat& native_jp_cat() { return g_jcat; }
const NativeFaith& native_faith() { return g_faith; }
const NativeCelestite& native_celestite() { return g_cel; }
const NativeMeritCat& native_merit_cat() { return g_mcat; }
const NativeEquip& native_equip() { return g_equip; }
const NativeItems& native_items() { return g_items; }
const NativeSynth& native_synth() { return g_syn; }
const NativeComment& native_comment() { return g_cmt; }
const NativeLinkshell& native_linkshell() { return g_ls; }
const NativeRegion& native_region() { return g_rg; }
void native_ui_movediag(int n) { g_diagN = n < 0 ? 0 : (n > 2000 ? 2000 : n); }
// `//aio winlist` (aiohud_probes.cpp) : every OPEN window, its name, rect (UI units and backbuffer px), closing flag,
// handler, and whether AioHUD parked it -- to find a window by where it sits on screen (the buff icons, 2026-11-20).
int native_ui_winlist(int screenW, int screenH) {
    const u32 mgr = manager(); if (!mgr) { windower::debug::log("WINLIST : no manager"); return -1; }
    u32 wh = 0; safe_read(mgr + 0x80, &wh);
    const int uiW = (short)(wh & 0xFFFF), uiH = (short)(wh >> 16);
    const float kx = uiW > 0 ? (float)screenW / (float)uiW : 1.0f, ky = uiH > 0 ? (float)screenH / (float)uiH : 1.0f;
    windower::debug::log("WINLIST === UI %dx%d units, backbuffer %dx%d (x%d.%03d) ===", uiW, uiH, screenW, screenH, (int)kx, (int)(kx * 1000.0f) % 1000);
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node); int n = 0;
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, o = 0, def = 0, hd = 0; unsigned char dead = 0, cl = 0; char nm[9] = "?"; short r[4] = { 0, 0, 0, 0 };
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm)) {
            rd8(o + OBJ_CLOSING, cl); safe_read(o + OBJ_HANDLER, &hd);
            rd16(o + OBJ_RECT, r[0]); rd16(o + OBJ_RECT + 2, r[1]); rd16(o + OBJ_RECT + 4, r[2]); rd16(o + OBJ_RECT + 6, r[3]);
            const bool parked = uiH > 0 && r[1] >= uiH + HIDE_DY / 2;
            const int py0 = parked ? r[1] - HIDE_DY : r[1];
            windower::debug::log("WINLIST %2d '%-8s' units %d,%d -> %d,%d (%dx%d) ; px %d,%d %dx%d%s%s%s ; obj %08X handler %08X",
                n, nm, r[0], r[1], r[2], r[3], r[2] - r[0], r[3] - r[1],
                (int)(r[0] * kx), (int)(py0 * ky), (int)((r[2] - r[0]) * kx), (int)((r[3] - r[1]) * ky),
                parked ? " PARKED" : "", cl ? " closing" : "", dead ? " dead" : "", o, hd);
            // the buff icons' window : its handler dumped (0x180 bytes, dwords) -- to find the count / the icon size
            if (!strcmp(nm, "buff") && valid_ptr(hd)) {
                for (u32 off = 0; off < 0x180; off += 0x20) {
                    u32 d[8] = { 0 }; for (int i = 0; i < 8; ++i) safe_read(hd + off + (u32)i * 4, &d[i]);
                    windower::debug::log("WINLIST    buff h+%03X : %08X %08X %08X %08X  %08X %08X %08X %08X", off, d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]);
                }
            }
            ++n;
        }
        node = next;
    }
    windower::debug::log("WINLIST === %d window(s) ===", n);
    return n;
}

// ---- the TOP BAR (titlewin + helpwind) -- docs/notes/top-bar-re-2026-11-20.md (static + live 2026-11-20) ----
// Every global and field offset from the client's own code (self-healing, rule 7) : TB_FADE (the fade test : both
// globals, both help-line offsets), TB_PICK (the slot base, the ticker flags), TB_EMPTY (busy / shown slot / text ptr).
// Retried every 5 s, logged ; three misses -> g_tbFail : the client's own bar stays (eff_hide), never a blank one.
namespace {
struct TbRes { u32 glob[2], soff[2], busy, slot, ptr, base, tick; };   // [0] titlewin, [1] helpwind
TbRes g_tbr; bool g_tbrOk = false; int g_tbrTries = 0; DWORD g_tbrNext = 0;
bool tb_res() {
    if (g_tbrOk) return true;
    const DWORD now = GetTickCount();
    if (g_tbrTries && (int)(now - g_tbrNext) < 0) return false;
    ++g_tbrTries; g_tbrNext = now + 5000;
    const u32 f = aob_masked("8B 35 ?? ?? ?? ?? 8D 8E ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 0F 84 ?? ?? ?? ?? 66 83 BE ?? ?? ?? ?? 00 0F 85 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 0F 84 ?? ?? ?? ?? A1 ?? ?? ?? ?? 8D 48 ?? E8");
    const u32 p = aob_masked("A1 ?? ?? ?? ?? 53 55 56 8B F1 8A 48 ?? 33 DB 57 3A CB 74 ?? 8D BE ?? ?? ?? ?? 83 C9 FF 33 C0 F2 AE F7 D1 49 74 ?? BA 03 00 00 00 8D 04 92 89 56 ?? 8D 0C 80 8D 04 8A 8D 0C 16 8D 44 41 ?? 50 89 46 ?? E8 ?? ?? ?? ?? 8B 4E ?? 83 C4 04 3B C1 89 46 ?? 89 5E ?? 7F ?? 88 9E");
    const u32 e = aob_masked("8B 41 ?? 85 C0 74 03 32 C0 C3 83 79 ?? 04 7C 03 B0 01 C3 8B 41 ?? 85 C0 75 03 B0 01 C3 8B 41 ?? 85 C0 0F 94 C0 C3");
    TbRes r = {}; unsigned char hs = 0, b1 = 0, b2 = 0, b3 = 0, sb = 0;
    bool ok = f && p && e && safe_read(f + 0x02, &r.glob[0]) && safe_read(f + 0x08, &r.soff[0]) && safe_read(f + 0x3B, &r.glob[1]) && rd8(f + 0x41, hs)
           && rd8(e + 0x02, b1) && rd8(e + 0x0C, b2) && rd8(e + 0x15, b3) && rd8(p + 0x3D, sb) && safe_read(p + 0x59, &r.tick);
    if (ok) {
        r.soff[1] = hs; r.busy = b1; r.slot = b2; r.ptr = b3; r.base = sb;
        ok = valid_ptr(r.glob[0]) && valid_ptr(r.glob[1]) && r.soff[0] < 0x400 && r.base + 4 * 0xCB <= 0x3A0 && r.tick + 2 <= 0x3A4
             && r.busy < r.base && r.slot < r.base && r.ptr < r.base;
    }
    if (ok) { g_tbr = r; g_tbrOk = true; g_tbFail = false;
        windower::debug::log("NATIVEUI top bar resolved (try %d) : titlewin FFXiMain+%X (line +0x%X), helpwind FFXiMain+%X (line +0x%X) ; busy +0x%X, shown slot +0x%X, text +0x%X, slots +0x%X, ticker +0x%X",
            g_tbrTries, r.glob[0] - ffximain_base(), r.soff[0], r.glob[1] - ffximain_base(), r.soff[1], r.busy, r.slot, r.ptr, r.base, r.tick); }
    else {
        if (g_tbrTries == 3 && !g_tbFail) g_tbFail = true;
        if (g_tbrTries == 1 || g_tbrTries == 3 || g_tbrTries % 12 == 0)
            windower::debug::log("NATIVEUI top bar NOT resolved (try %d : fade %d pick %d empty %d)%s", g_tbrTries, !!f, !!p, !!e, g_tbFail ? " -- the client's own bar is shown" : "");
    }
    return g_tbrOk;
}
bool tb_line(int i, NativeTopLine& L) {
    memset(&L, 0, sizeof(L));
    u32 h = 0, win = 0;
    if (!safe_read(g_tbr.glob[i], &h) || !valid_ptr(h)) return false;
    static unsigned char S[0x3A4];
    if (!rdblk(h + g_tbr.soff[i], S, sizeof(S))) return false;
    L.up = safe_read(h + 0x08, &win) && win != 0;
    u32 busy = 0, tick = 0; int slot = 4;
    memcpy(&busy, S + g_tbr.busy, 4); memcpy(&slot, S + g_tbr.slot, 4); memcpy(&tick, S + g_tbr.ptr, 4);
    L.busy = busy != 0;
    if (slot >= 0 && slot < 4 && tick) {                    // shown : the slot's text (the ticker pointer only says "something is shown")
        const unsigned char* t = S + g_tbr.base + slot * 0xCB;
        int n = 0; while (n < 0xCA && t[n]) { L.text[n] = (char)t[n]; ++n; }
        L.text[n] = 0;
        if (S[g_tbr.tick + 1] && n >= 2 && L.text[n - 1] == ' ' && L.text[n - 2] == ' ') L.text[n - 2] = 0;   // the ticker's loop padding
    }
    return true;
}
void topbar_poll(bool on) {
    if (!on) { g_tb.ok = false; return; }
    if (!tb_res()) { g_tb.ok = false; return; }
    NativeTopBar t; t.ok = tb_line(0, t.title) && tb_line(1, t.help);
    static int bad = 0;
    if (!t.ok) { if (++bad == 30) windower::debug::log("NATIVEUI top bar : unreadable for 30 frames (handlers gone ? a zone) -- nothing drawn meanwhile"); }
    else { if (bad >= 30) windower::debug::log("NATIVEUI top bar : read again"); bad = 0; }
    g_tb = t;
}

// ---- the MACRO BAR (mcr1pall / mcr2pall) -- docs/notes/macro-bar-re-2026-11-20.md (static + live 2026-11-20) ----
// MCR_INIT gives M's slot (M = *slot), the controller C and the Ctrl bar's handler (Alt = +4) ; MCR_BOOKNAME the book /
// title offsets ; MCR_EXEC the macro stride's base ; MCR_LONG the manager's long-bar byte. Retried, logged, g_mcFail.
struct McRes { u32 mSlot, cGlob, bar[2], book, title, longB; };
McRes g_mcr; bool g_mcrOk = false; int g_mcrTries = 0; DWORD g_mcrNext = 0;
bool mc_res() {
    if (g_mcrOk) return true;
    const DWORD now = GetTickCount();
    if (g_mcrTries && (int)(now - g_mcrNext) < 0) return false;
    ++g_mcrTries; g_mcrNext = now + 5000;
    const u32 a = aob_masked("53 E8 ?? ?? ?? ?? 6A 24 A3 ?? ?? ?? ?? E8 ?? ?? ?? ?? 33 DB 83 C4 04 3B C3 74 15 8B 0D ?? ?? ?? ?? 51 8B C8 E8 ?? ?? ?? ?? A3 ?? ?? ?? ?? EB 06 89 1D ?? ?? ?? ?? 6A 50 E8 ?? ?? ?? ?? 83 C4 04 3B C3 74 1C 8B 15 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 52 51 8B C8 E8 ?? ?? ?? ?? A3 ?? ?? ?? ?? EB 06 89 1D ?? ?? ?? ?? 6A 50");
    const u32 b = aob_masked("8B 44 24 04 85 C0 7C 05 83 F8 28 7C 06 8B 81 C0 1D 00 00 C1 E0 04 8D 84 08 C6 1D 00 00 C2 04 00");
    const u32 l = aob_masked("8A 86 B5 00 00 00 84 C0 0F 85 ?? ?? ?? ?? BF ?? ?? ?? ?? 8B F3 B9 11 00 00 00 33 D2 F3 A6 75 17");
    const u32 d = aob_masked("83 EC 1C 53 8B D9 8B 43 08 85 C0 0F 84 ?? ?? ?? ?? 66 8B 48 4C 50 66 89 4C 24 10 B9 ?? ?? ?? ??");   // MCR_PALDRAW head : +0x1C MGR
    McRes r = {}; u32 mgr = 0;
    bool ok = a && b && l && d && safe_read(a + 0x09, &r.mSlot) && safe_read(a + 0x2A, &r.cGlob) && safe_read(a + 0x5A, &r.bar[0])
           && safe_read(b + 0x0F, &r.book) && safe_read(b + 0x19, &r.title) && safe_read(d + 0x1C, &mgr);
    if (ok) { r.bar[1] = r.bar[0] + 4; r.longB = mgr + 0xB5;
        ok = valid_ptr(r.mSlot) && valid_ptr(r.cGlob) && valid_ptr(r.bar[0]) && valid_ptr(mgr) && r.book < 0x2360 && r.title < 0x2360 && r.title + 40 * 16 <= 0x2360; }
    if (ok) { g_mcr = r; g_mcrOk = true; g_mcFail = false;
        windower::debug::log("NATIVEUI macro bar resolved (try %d) : data FFXiMain+%X, controller FFXiMain+%X, bars FFXiMain+%X, book +0x%X, titles +0x%X, long byte FFXiMain+%X",
            g_mcrTries, r.mSlot - ffximain_base(), r.cGlob - ffximain_base(), r.bar[0] - ffximain_base(), r.book, r.title, r.longB - ffximain_base()); }
    else {
        if (g_mcrTries == 3 && !g_mcFail) g_mcFail = true;
        if (g_mcrTries == 1 || g_mcrTries == 3 || g_mcrTries % 12 == 0)
            windower::debug::log("NATIVEUI macro bar NOT resolved (try %d : init %d book %d long %d draw %d)%s", g_mcrTries, !!a, !!b, !!l, !!d, g_mcFail ? " -- the client's own bar is shown" : "");
    }
    return g_mcrOk;
}
void macro_poll(bool on, u32 mgr) {
    NativeMacro& K = g_mc;
    if (!on || !mc_res()) { K.ok = false; K.open = 0; return; }
    NativeMacro t; memset(&t, 0, sizeof(t)); t.lastRun[0] = t.lastRun[1] = -1;
    u32 M = 0, C = 0;
    if (!safe_read(g_mcr.mSlot, &M) || !valid_ptr(M) || !safe_read(g_mcr.cGlob, &C) || !valid_ptr(C)) { K.ok = false; K.open = 0; return; }
    unsigned char c[0x1C]; u32 book = 0, set2 = 0;
    if (!rdblk(C, c, sizeof(c)) || !safe_read(M + g_mcr.book, &book) || !safe_read(M + 0x1DB8, &set2) || book >= 40 || set2 >= 20) { K.ok = false; K.open = 0; return; }
    t.book = (int)book; t.set = (int)(set2 / 2);
    t.open = c[0x0C] <= 2 ? c[0x0C] : 0;
    t.lastRun[0] = c[0x0E] < 10 ? c[0x0E] : -1; t.lastRun[1] = c[0x0F] < 10 ? c[0x0F] : -1;
    rdblk(M + g_mcr.title + book * 16, t.bookTitle, 16); t.bookTitle[16] = 0;
    for (int i = 0; i < 16 && t.bookTitle[i]; ++i) if ((unsigned char)t.bookTitle[i] < 0x20) t.bookTitle[i] = '?';
    for (int k = 0; k < 20; ++k) {
        if (!rdblk(M + 4 + (u32)k * 0x17C + 0x172, t.name[k], 8)) t.name[k][0] = 0;
        t.name[k][8] = 0;
    }
    unsigned char lb = 1; rd8(g_mcr.longB, lb); t.longBar = lb == 0;
    if (t.open) {                                              // the open bar's window : its rect (parked : where it would be), its hand
        const u32 o = win_named(mgr, t.open == 1 ? (t.longBar ? "mcr1long" : "mcr1pall") : (t.longBar ? "mcr2long" : "mcr2pall"));
        const u32 o2 = o ? o : win_named(mgr, t.open == 1 ? (t.longBar ? "mcr1pall" : "mcr1long") : (t.longBar ? "mcr2pall" : "mcr2long"));
        u32 wh = 0; short hc = 0;
        if (o2 && rd16(o2 + OBJ_RECT, t.rx0) && rd16(o2 + OBJ_RECT + 2, t.ry0) && rd16(o2 + OBJ_RECT + 4, t.rx1) && rd16(o2 + OBJ_RECT + 6, t.ry1) && safe_read(mgr + 0x80, &wh)) {
            t.uiW = (short)(wh & 0xFFFF); t.uiH = (short)(wh >> 16);
            if (t.ry0 >= t.uiH) { t.ry0 = (short)(t.ry0 - HIDE_DY); t.ry1 = (short)(t.ry1 - HIDE_DY); }
            if (rd16(o2 + 0x4C, hc) && hc >= 1 && hc <= 10) t.hand = hc;
        } else t.open = 0;                                     // the controller says open, the window is not up yet (the next tick)
    }
    t.ok = true;
    if (t.book != K.book || t.set != K.set || !K.ok) windower::debug::log("NATIVEUI macro bar : book %d '%s' set %d (%s bar)", t.book + 1, t.bookTitle, t.set + 1, t.longBar ? "long" : "short");
    K = t;
}
// ---- the macro BOOK LIST (mcrselec) -- macro-bar-re s.6 : handler +0x1C chosen row, +0x20 the rename input (non-0 while
// typing ; display copy +0x3A0, length +0x690 like scname's), +0x68 cursor row, +0x6C page. Titles from M. ----
NativeMacroBooks g_mbk;
const char* const MBOOK_W[] = { "mcrselec", 0 };
void macro_books_poll(bool on, u32 mgr, u32 focusObj) {
    NativeMacroBooks t; memset(&t, 0, sizeof(t));
    u32 o = 0, hd = 0, M = 0;
    if (!on || !mgr || !g_mcrOk || !(o = win_named(mgr, "mcrselec")) || !safe_read(o + OBJ_HANDLER, &hd) || !valid_ptr(hd)
        || !safe_read(g_mcr.mSlot, &M) || !valid_ptr(M)) { g_mbk = t; return; }
    u32 page = 0, row = 0, chosen = 0, in = 0, book = 0; short cur = 0, wh[2] = { 0, 0 };
    if (!safe_read(hd + 0x6C, &page) || page > 1 || !safe_read(hd + 0x68, &row) || !safe_read(hd + 0x1C, &chosen) || !safe_read(hd + 0x20, &in)
        || !safe_read(M + g_mcr.book, &book) || book >= 40 || !rd16(o + 0x4C, cur)
        || !rd16(o + OBJ_RECT, t.rx0) || !rd16(o + OBJ_RECT + 2, t.ry0) || !rd16(o + OBJ_RECT + 4, t.rx1) || !rd16(o + OBJ_RECT + 6, t.ry1)
        || !rdblk(mgr + 0x80, wh, 4)) { g_mbk = t; return; }
    t.uiW = wh[0]; t.uiH = wh[1];
    if (t.ry0 >= t.uiH) { t.ry0 = (short)(t.ry0 - HIDE_DY); t.ry1 = (short)(t.ry1 - HIDE_DY); }
    t.page = (int)page; t.cursor = cur >= 1 && cur <= 22 ? cur : 0; t.current = (int)book; t.focused = focusObj == o;
    for (int i = 0; i < 20; ++i) {
        unsigned char b[16]; int k = 0;
        if (rdblk(M + g_mcr.title + (page * 20 + (u32)i) * 16, b, 16)) for (int j = 0; j < 15 && b[j]; ++j) t.title[i][k++] = (b[j] >= 0x20 && b[j] < 0x7F) ? (char)b[j] : '?';
        t.title[i][k] = 0;
    }
    if (valid_ptr(in)) {                                       // renaming : the input's display copy (7F xx = caret / control pairs)
        u32 len = 0; unsigned char b[64]; int k = 0; safe_read(in + 0x690, &len); if (len > 60) len = 60;
        if (rdblk(in + 0x3A0, b, sizeof(b))) for (u32 i = 0; i < len && b[i] && k < 16; ++i) {
            if (b[i] == 0x7F) { ++i; continue; }
            if (b[i] >= 0x20 && b[i] < 0x7F) t.rename[k++] = (char)b[i];
        }
        t.rename[k] = 0; t.renaming = chosen < 20 ? (int)chosen + 1 : 0;
    }
    t.open = true;
    static unsigned sig = ~0u; static int said = 0;           // the decision's inputs, on change (bounded) : the live proof of s.6
    const unsigned s2 = page * 1000003u + row * 7919u + (u32)cur * 131u + chosen * 17u + (valid_ptr(in) ? 1u : 0u);
    if (s2 != sig && said < 40) { sig = s2; ++said;
        windower::debug::log("NATIVEUI macro books : page %u row +0x68 %u, win cursor %d, chosen %u, rename %s '%s', current book %u ; row 0 '%s'",
            page, row, cur, chosen, valid_ptr(in) ? "ON" : "off", t.rename, book, t.title[0]); }
    g_mbk = t;
}

// ---- the EQUIPMENT SET list (mcres20) : handler +0x14 data (its +4 = the page's 20 records), +0x1C the rename input,
// +0x20 the row renamed, +0x24 the page (u8). Live 2026-11-25 (//aio esdump). ----
NativeEquipSets g_es;
const char* const ES_W[] = { "mcres20", 0 };
void equip_sets_poll(bool on, u32 mgr, u32 focusObj) {
    NativeEquipSets t; memset(&t, 0, sizeof(t));
    u32 o = 0, hd = 0, ob = 0, pg = 0;
    if (!on || !mgr || !(o = win_named(mgr, "mcres20")) || !safe_read(o + OBJ_HANDLER, &hd) || !valid_ptr(hd)
        || !safe_read(hd + 0x14, &ob) || !valid_ptr(ob) || !safe_read(ob + 4, &pg) || !valid_ptr(pg)) { g_es = t; return; }
    unsigned char page = 0; u32 in = 0, chosen = 0; short cur = 0, wh[2] = { 0, 0 };
    if (!rd8(hd + 0x24, page) || page > 9 || !safe_read(hd + 0x1C, &in) || !safe_read(hd + 0x20, &chosen) || !rd16(o + 0x4C, cur)
        || !rd16(o + OBJ_RECT, t.rx0) || !rd16(o + OBJ_RECT + 2, t.ry0) || !rd16(o + OBJ_RECT + 4, t.rx1) || !rd16(o + OBJ_RECT + 6, t.ry1)
        || !rdblk(mgr + 0x80, wh, 4)) { g_es = t; return; }
    t.uiW = wh[0]; t.uiH = wh[1];
    if (t.ry0 >= t.uiH) { t.ry0 = (short)(t.ry0 - HIDE_DY); t.ry1 = (short)(t.ry1 - HIDE_DY); }
    t.page = page; t.cursor = cur >= 1 && cur <= 22 ? cur : 0; t.focused = focusObj == o;
    for (int r = 0; r < 20; ++r) {
        unsigned char b[0x50]; if (!rdblk(pg + 4 + (u32)r * 0x50, b, sizeof(b))) { g_es = NativeEquipSets(); memset(&g_es, 0, sizeof(g_es)); return; }
        int k = 0; for (int j = 0; j < 15 && b[j]; ++j) t.name[r][k++] = (b[j] >= 0x20 && b[j] < 0x7F) ? (char)b[j] : '?';
        t.name[r][k] = 0;
        for (int s = 0; s < 16; ++s) { u32 v = 0; memcpy(&v, b + 0x10 + s * 4, 4); t.item[r][s] = (v & 3) == 1 ? (unsigned short)(v >> 16) : 0; t.keep[r][s] = (v & 3) == 2; }
    }
    if (valid_ptr(in)) {
        u32 len = 0; unsigned char b[64]; int k = 0; safe_read(in + 0x690, &len); if (len > 60) len = 60;
        if (rdblk(in + 0x3A0, b, sizeof(b))) for (u32 i = 0; i < len && b[i] && k < 16; ++i) { if (b[i] == 0x7F) { ++i; continue; } if (b[i] >= 0x20 && b[i] < 0x7F) t.rename[k++] = (char)b[i]; }
        t.rename[k] = 0; t.renaming = chosen < 20 ? (int)chosen + 1 : 0;
    }
    t.open = true;
    static unsigned sig = ~0u; static int said = 0;
    const unsigned s2 = (u32)page * 1000003u + (u32)cur * 131u + chosen * 17u + (valid_ptr(in) ? 1u : 0u);
    if (s2 != sig && said < 30) { sig = s2; ++said;
        windower::debug::log("NATIVEUI equip sets : page %u, cursor %d, rename %s (row %u '%s') ; row 0 '%s' main %u", page, cur, valid_ptr(in) ? "ON" : "off", chosen, t.rename, t.name[0], t.item[0][0]); }
    g_es = t;
}

// ---- Config's FILTER lists (cfilter / fxfilter) ----
NativeCfgFilter g_cff; bool g_cffOk = false;
u32 g_cfState = 0, g_fxTable = 0; int g_cfTries = 0; DWORD g_cfNext = 0;
typedef int (__thiscall* CfStateFn)(u32 self, int row);
bool cff_res() {
    if (g_cffOk) return true;
    const DWORD now = GetTickCount();
    if (g_cfTries && (int)(now - g_cfNext) < 0) return false;
    if (g_cfTries >= 12) return false;
    ++g_cfTries; g_cfNext = now + 5000;
    const u32 s = aob_masked("56 57 8B 7C 24 0C 8B F1 8A 04 BD ?? ?? ?? ?? 3C 33 75 ?? 8A 04 BD ?? ?? ?? ?? 84 C0 7D");   // FUN_054D9810 (Nov) : unique Nov + June
    const u32 d = aob_masked("8B 4E 18 8D 58 01 03 C8 6A 01 6A 01 8D 54 24 18 8D 3C 8D ?? ?? ?? ?? 8B 4E 08 53 52 E8");   // fxfilter's draw : its table at +0x13
    u32 t = 0;
    if (s && d && safe_read(d + 0x13, &t) && valid_ptr(t)) { g_cfState = s; g_fxTable = t; g_cffOk = true;
        windower::debug::log("NATIVEUI config filters resolved (try %d) : cfilter state FFXiMain+%X, fxfilter table FFXiMain+%X", g_cfTries, s - ffximain_base(), t - ffximain_base()); }
    else if (g_cfTries == 1 || g_cfTries == 12) windower::debug::log("NATIVEUI config filters NOT resolved (try %d : state %08X, fx draw %08X)%s", g_cfTries, s, d, g_cfTries == 12 ? " -- they stay the client's" : "");
    return g_cffOk;
}
static int cf_state_call(u32 hd, int row) { __try { return ((CfStateFn)g_cfState)(hd, row); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
void cfg_filter_poll(bool on, u32 mgr, u32 focusObj) {
    NativeCfgFilter t; memset(&t, 0, sizeof(t));
    if (!on || !mgr || !cff_res()) { g_cff = t; return; }
    u32 o = win_named(mgr, "cfilter"); const bool fx = !o; if (!o) o = win_named(mgr, "fxfilter");
    u32 hd = 0, cnt = 0, top = 0; short cur = 0, wh[2] = { 0, 0 };
    if (!o || !safe_read(o + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !safe_read(hd + 0x14, &cnt) || !safe_read(hd + 0x18, &top) || cnt > 200 || top > cnt
        || !rd16(o + 0x4C, cur) || !rd16(o + OBJ_RECT, t.rx0) || !rd16(o + OBJ_RECT + 2, t.ry0) || !rd16(o + OBJ_RECT + 4, t.rx1) || !rd16(o + OBJ_RECT + 6, t.ry1)
        || !rdblk(mgr + 0x80, wh, 4)) { g_cff = t; return; }
    t.uiW = wh[0]; t.uiH = wh[1];
    short wy = t.ry0; if (t.ry0 >= t.uiH) { t.ry0 = (short)(t.ry0 - HIDE_DY); t.ry1 = (short)(t.ry1 - HIDE_DY); }
    lstrcpynA(t.name, fx ? "fxfilter" : "cfilter", sizeof(t.name));
    t.count = (int)cnt; t.top = (int)top; t.cursor = cur >= 1 && cur <= 14 ? cur : 0; t.focused = focusObj == o;
    t.n = t.count - t.top < 14 ? t.count - t.top : 14;
    // the labels : the window's text runs of its last frame, top to bottom (one per row, x past the badge)
    const CapRun* R = 0; const int nr = text_capture(o, R);
    int idx[40], ni = 0;
    for (int j = 0; j < nr && ni < 40; ++j) if (R[j].x - (short)t.rx0 >= 40) idx[ni++] = j;
    for (int a = 1; a < ni; ++a) for (int b = a; b > 0 && R[idx[b]].y < R[idx[b - 1]].y; --b) { const int q = idx[b]; idx[b] = idx[b - 1]; idx[b - 1] = q; }
    if (ni < t.n) { g_cff = t; return; }                      // the capture is not there (yet) : the client's this frame
    for (int i = 0; i < t.n; ++i) {
        const char* s = R[idx[i]].s; int k = 0;
        for (int j = 0; s[j] && k < 62; ++j) {
            if (fx && s[j] == ' ' && s[j + 1] == ' ') { t.label[i][k++] = ' '; t.label[i][k++] = '>'; t.label[i][k++] = ' '; ++j; continue; }   // the arrow glyph the capture drops
            t.label[i][k++] = s[j];
        }
        t.label[i][k] = 0;
        int st = 0;
        if (fx) { unsigned char bit = 0; u32 v = 0; if (rd8(g_fxTable + (u32)(t.top + i) * 4, bit) && safe_read(hd + 0x30, &v)) st = bit < 32 && ((v >> bit) & 1) ? 1 : 0; }
        else { const int r = cf_state_call(hd, t.top + i); if (r < 0) { g_cff = t; g_cff.open = false; return; } st = r == 1 ? 1 : (r == 2 || r == 4) ? 2 : 0; }
        t.state[i] = (unsigned char)st;
    }
    (void)wy;
    t.open = true;
    static unsigned sig = ~0u; static int said = 0;
    unsigned s2 = (u32)t.top * 131u + (u32)t.cursor + (fx ? 7777u : 0u); for (int i = 0; i < t.n; ++i) s2 = s2 * 3u + t.state[i];
    if (s2 != sig && said < 30) { sig = s2; ++said; char b[64]; int o2 = 0; for (int i = 0; i < t.n && o2 < 60; ++i) b[o2++] = (char)('0' + t.state[i]); b[o2] = 0;
        windower::debug::log("NATIVEUI config filter '%s' : %d rows (top %d, cursor %d) states %s ; row 0 '%s'", t.name, t.count, t.top, t.cursor, b, t.label[0]); }
    g_cff = t;
}

// ---- the FRIEND LIST (`friend`, grids-re-2026-11-21 s.1b) : a TEXT LIST whose cells are sprites (the group header, the
// status) and texts (the PlayOnline name, the character, the zone). A sprite is told by its POINTER : the handler keeps
// the group headers at +0x90 + 4g and the status icons at +0x68 + 4k. A row with a cell it does not know : the client's ----
NativeFriends g_frl;
void friends_poll(bool on, u32 mgr, u32 focusObj) {
    NativeFriends t; memset(&t, 0, sizeof(t));
    TextList T; u32 rows = 0, spr[6], grp[5]; unsigned char col5[5];
    if (!on || !mgr || !tl_find(mgr, "friend", T) || !safe_read(T.h + 0x38, &rows) || (T.count > 0 && !valid_ptr(rows))
        || !rdblk(T.h + 0x68, spr, sizeof(spr)) || !rdblk(T.h + 0x90, grp, sizeof(grp)) || !rdblk(T.h + 0xA4, col5, sizeof(col5))) { g_frl = t; return; }
    t.count = T.count; t.top = T.top; t.uiW = T.uiW; t.uiH = T.uiH; t.rx0 = T.rx0; t.ry0 = T.ry0; t.rx1 = T.rx1; t.ry1 = T.ry1;
    t.cursor = T.cursor >= T.top ? T.cursor - T.top + 1 : 0; t.focused = focusObj == T.obj;
    auto text = [](u32 v, char* out, int cap) { out[0] = 0; char b[32]; if (!valid_ptr(v) || !rdblk(v, b, sizeof(b))) return;
        int o = 0; for (int j = 0; j < (int)sizeof(b) && b[j] && o < cap - 1; ++j) if ((unsigned char)b[j] >= 0x20 && (unsigned char)b[j] < 0x7F) out[o++] = b[j]; out[o] = 0; };
    int lastGroup = 0;
    for (int i = 0; i < T.vis && T.top + i < T.count && t.n < 16; ++i) {
        unsigned char r[0x54]; if (!rdblk(rows + (u32)(T.top + i) * 0x54, r, sizeof(r))) { g_frl = NativeFriends(); memset(&g_frl, 0, sizeof(g_frl)); return; }
        NativeFriendRow& w = t.row[t.n];
        for (int c = 0; c < 8; ++c) {
            const unsigned char ty = r[c]; if (!ty) continue;
            u32 v = 0; memcpy(&v, r + 0x28 + 4 * c, 4);
            if (ty == 0x20) { w.header = 1; w.group = 4; for (int g = 0; g < 5; ++g) if (v == grp[g]) w.group = (unsigned char)g; lastGroup = w.group; w.collapsed = col5[w.group] != 0; }
            else if (ty == 0x0E && c == 0) { w.status = 6; for (int k = 0; k < 6; ++k) if (v == spr[k]) { w.status = (unsigned char)k; break; } }
            else if (ty == 0x26) text(v, w.name, sizeof(w.name));
            else if (ty == 0x25) text(v, w.chr, sizeof(w.chr));
            else if (ty == 0x23 || ty == 0x24) { if (!w.header) text(v, w.zone, sizeof(w.zone)); }
            else if (ty == 0x0E) {}                                  // the job icon (sheet 5) : not shown
            else { static int said = 0; if (said < 4) { ++said; windower::debug::log("NATIVEUI friend list : row %d cell %d type %02X unknown -- the client's", T.top + i, c, ty); } g_frl = t; g_frl.open = false; return; }
        }
        if (!w.header) w.group = (unsigned char)lastGroup;
        ++t.n;
    }
    t.open = true;
    static unsigned sig = ~0u; static int said = 0;
    const unsigned s2 = (u32)t.count * 131u + (u32)t.top * 7u + (u32)t.cursor;
    if (s2 != sig && said < 20) { sig = s2; ++said;
        windower::debug::log("NATIVEUI friend list : %d rows (top %d, cursor %d) ; row 0 %s '%s' ; row 1 '%s' status %d zone '%s'", t.count, t.top, t.cursor,
                             t.row[0].header ? "header" : "friend", t.row[0].name, t.row[1].name, t.row[1].status, t.row[1].zone); }
    g_frl = t;
}

// ---- the ONLINE STATUS (olstat, grids-re s.1a) : the hand (+0x4C) and the status chosen (h+0x14, refreshed by the client
// every frame from the PlayOnline layer : 1 Online, 2 Away, 3 Invisible) ----
NativeOlstat g_ols;
void olstat_poll(bool on, u32 mgr, u32 focusObj) {
    NativeOlstat t; memset(&t, 0, sizeof(t));
    u32 o = 0, h = 0, v = 0; short cur = 0, wh[2] = { 0, 0 };
    if (!on || !mgr || !(o = win_named(mgr, "olstat")) || !safe_read(o + OBJ_HANDLER, &h) || !valid_ptr(h) || !safe_read(h + 0x14, &v) || !rd16(o + 0x4C, cur)
        || !rd16(o + OBJ_RECT, t.rx0) || !rd16(o + OBJ_RECT + 2, t.ry0) || !rd16(o + OBJ_RECT + 4, t.rx1) || !rd16(o + OBJ_RECT + 6, t.ry1) || !rdblk(mgr + 0x80, wh, 4)) { g_ols = t; return; }
    t.uiW = wh[0]; t.uiH = wh[1];
    if (t.ry0 >= t.uiH) { t.ry0 = (short)(t.ry0 - HIDE_DY); t.ry1 = (short)(t.ry1 - HIDE_DY); }
    t.current = v >= 1 && v <= 3 ? (int)v : 0; t.cursor = cur >= 1 && cur <= 3 ? cur : 0; t.focused = focusObj == o; t.open = true;
    static int sig = -1, said = 0; const int s2 = t.current * 10 + t.cursor;
    if (s2 != sig && said < 12) { sig = s2; ++said; windower::debug::log("NATIVEUI online status : current %d, hand %d", t.current, t.cursor); }
    g_ols = t;
}

// ---- the MAP (map-macro-re-2026-11-21.md s.1) : the mapframe handler H ; AioHUD draws the map, the client's goes whole
// (g_fullPark : every image / text of its draw HIDE_DY lower) -- only while this read succeeds (a failure gives it back) ----
NativeMap g_map;
// the record of the map SHOWN (its zone / floor : not always yours -- Change Map), cached by that key : the table walk is
// ~2000 guarded reads, and it was seen failing for one frame (2026-11-26 : the map0 -> mapv2 step read no record, the
// client's map came back over ours). A record found is kept until the key changes ; a miss is retried every 500 ms, never
// given up (rule 10), and said -- the first miss and the recovery
bool map_rec_for(unsigned zone, int sub, MapRecord& out) {
    static unsigned cz = ~0u; static int cs = -9, tries = 0; static MapRecord cr; static DWORD next = 0;
    const DWORD now = GetTickCount();
    if (zone != cz || sub != cs) { cz = zone; cs = sub; cr = MapRecord{}; tries = 0; next = now; }
    if (!cr.valid && (int)(now - next) >= 0) {
        MapRecord r; ++tries; next = now + 500;
        if (read_map_record(zone, sub, r) && r.valid) { cr = r; if (tries > 1) windower::debug::log("NATIVEUI map record zone %u sub %d found on try %d", zone, sub, tries); }
        else if (tries == 1 || tries % 20 == 0) windower::debug::log("NATIVEUI map record zone %u sub %d NOT found (try %d) -- retrying every 500 ms", zone, sub, tries);
    }
    out = cr; return cr.valid;
}
void map_poll(bool on, u32 mgr, u32 focusObj) {
    NativeMap t; memset(&t, 0, sizeof(t));
    u32 o = 0, H = 0; short wh[2] = { 0, 0 };
    // the zone map, else Region Info's world map : the SAME class (base FUN_0552F800 : view, icon groups, cursor)
    if (on && mgr && !(o = win_named(mgr, "mapframe")) && (o = win_named(mgr, "cnqframe")) != 0) t.kind = 1;
    if (!on || !mgr || !o || !safe_read(o + OBJ_HANDLER, &H) || !valid_ptr(H) || !rdblk(mgr + 0x80, wh, 4) || wh[0] <= 0 || wh[1] <= 0) { g_map = t; g_fullPark[0] = 0; return; }
    unsigned char b[0x110]; unsigned char pl[0x40]; unsigned char tail[8];
    if (!rdblk(H, b, sizeof(b)) || !rdblk(H + 0x674, pl, sizeof(pl)) || !rdblk(H + 0xA44, tail, sizeof(tail))) { g_map = t; g_fullPark[0] = 0; return; }
    auto S16 = [&](int off) { short v; memcpy(&v, b + off, 2); return v; };
    auto F32 = [&](int off) { float v; memcpy(&v, b + off, 4); return v; };
    t.uiW = wh[0]; t.uiH = wh[1];
    t.zone = (unsigned short)S16(0x100); t.sub = S16(0x102); t.mode = S16(0x104); t.page = S16(0x106);
    t.otherZone = b[0x10C] != 0; t.hasMap = tail[2] != 0;
    t.zoom = F32(0x58); t.scrollX = F32(0x24); t.scrollY = F32(0x28);
    t.imgX = (short)(S16(0x54) - S16(0x7C)); t.imgY = (short)(S16(0x56) - S16(0x7E));
    t.icoX = S16(0x6C); t.icoY = S16(0x6E);
    { unsigned short fd = 0; memcpy(&fd, b + 0xA6, 2); t.fade = fd > 255 ? 255 : fd; }
    if (!(t.zoom > 0.05f && t.zoom < 64.0f) || t.scrollX != t.scrollX || t.scrollY != t.scrollY) { g_map = t; g_fullPark[0] = 0; return; }
    int idx = 0; memcpy(&idx, b + 0xFC, 4);
    if (t.kind == 1) {   // Region Info (region-info-re s.4) : C+0x160 the mode -> its picture (static s16[4] 0x056C051C, both dumps)
        static const unsigned CNQ_FILE[4] = { 0x14C0u, 0xD0A8u, 0xD0C3u, 0xD141u };
        u32 md = 0; short hv = -1, cx = 0, cy = 0;
        if (!safe_read(H + 0x160, &md) || md > 3 || !rd16(H + 0x16C, hv)) { g_map = t; g_fullPark[0] = 0; return; }
        t.mode = (int)md; t.fileId = CNQ_FILE[md]; t.hasMap = true; t.hover = hv; t.otherZone = true;
        cx = S16(0x1C); cy = S16(0x1E); t.cursorMode = 100; t.cx = cx; t.cy = cy;   // the cursor (UI px), on the hovered marker when it snaps
        idx = -1;
    }
    MapRecord rec; const bool hasRec = t.kind == 0 && idx >= 0 && map_rec_for((unsigned)t.zone, t.sub, rec);
    if (hasRec && t.hasMap) t.fileId = rec.fileId;
    // the close : the client sets the index to -1 at once and fades its map out -- the same window keeps the file it
    // showed, so ours fades with it (the client's came back for its fade, 2026-11-26)
    { static u32 heldWin = 0; static unsigned heldFile = 0;
      if (t.fileId) { heldWin = o; heldFile = t.fileId; } else if (t.kind == 0 && idx < 0 && o == heldWin) t.fileId = heldFile; else heldWin = 0; }
    // the player + the tracked target (group *(H+0x98) x s8 H+0xA0) : the player's icon H+0x674 (map px +6 / +8, heading +0x14)
    const signed char ng = (signed char)b[0xA0];
    { unsigned short fl; memcpy(&fl, pl, 2); t.player = ng >= 1 && !t.otherZone && (fl & 0x80);
      memcpy(&t.px, pl + 6, 2); memcpy(&t.py, pl + 8, 2); memcpy(&t.heading, pl + 0x14, 4);
      memcpy(&fl, pl + 0x20, 2); t.target = ng >= 2 && (fl & 0x80); memcpy(&t.tx, pl + 0x26, 2); memcpy(&t.ty, pl + 0x28, 2); }
    // the markers / Wide Scan dots : *(H+0x94) x s16 H+0x7A (the client draws those with flag 0x01)
    u32 grp = 0; memcpy(&grp, b + 0x94, 4); const short ni = S16(0x7A);
    if (valid_ptr(grp) && ni > 0) {
        for (int i = 0; i < ni && i < NATIVE_MAP_ICONS && t.nIcons < NATIVE_MAP_ICONS; ++i) {
            unsigned char ic[0x20]; if (!rdblk(grp + (u32)i * 0x20, ic, sizeof(ic))) break;
            unsigned short fl; memcpy(&fl, ic, 2); if (!(fl & 0x01)) continue;
            t.iconIdx[t.nIcons] = (short)i; NativeMapIcon& I = t.icon[t.nIcons++];
            I.flags = fl; I.sprite = ic[2]; I.alpha = ic[5]; memcpy(&I.x, ic + 6, 2); memcpy(&I.y, ic + 8, 2); memcpy(&I.angle, ic + 0x14, 4);
            u32 lp = 0; memcpy(&lp, ic + 0x18, 4); I.label[0] = 0;
            if (!(fl & 0x08) && valid_ptr(lp)) { char tb[24]; if (rdblk(lp, tb, sizeof(tb))) { int k = 0; for (int j = 0; j < 23 && tb[j]; ++j) if ((unsigned char)tb[j] >= 0x20 && (unsigned char)tb[j] < 0x7F) I.label[k++] = tb[j]; I.label[k] = 0; } }
        }
    }
    if (t.kind == 0) { const short cm = S16(0x16); unsigned short nc = 0; memcpy(&nc, b + 0x74, 2);
      if (cm > 0 && cm < (short)nc) { t.cursorMode = cm; t.cx = (short)(S16(0x1C) + S16(0x18)); t.cy = (short)(S16(0x1E) + S16(0x1A)); } }
    if (t.player && hasRec) {
        const int col = ((t.px - rec.offX) - 16) / 32, row = 1 + ((t.py - rec.offY) - 16) / 32;
        if (col >= 0 && col < 26 && row > 0 && row < 100) sprintf(t.grid, "(%c-%d)", 'A' + col, row); }
    // the Markers list (mapv3, map-macro-re s.1.5) : row r of page p = icon / record p*10 + r. Own markers (page 0) : the
    // 10 records (an unused one has no name) ; event markers (1) : the used records ; party / alliance (2 / 3) : the icons
    // with a label. The row being renamed (an FsTextInput at mapv3+0x38, the row at +0x14) shows the live input
    if (const u32 lo = t.kind == 0 ? win_named(mgr, "mapv3") : 0) {
        u32 lh = 0; short cur = 0, r4[4];
        if (safe_read(lo + OBJ_HANDLER, &lh) && valid_ptr(lh) && rd16(lo + 0x4C, cur) && rdblk(lo + OBJ_RECT, r4, 8) && t.page >= 0 && t.page < 4) {
            t.lx0 = r4[0]; t.ly0 = r4[1]; t.lx1 = r4[2]; t.ly1 = r4[3];
            if (t.ly0 >= t.uiH) { t.ly0 = (short)(t.ly0 - HIDE_DY); t.ly1 = (short)(t.ly1 - HIDE_DY); }
            t.listCursor = cur >= 1 && cur <= 10 ? cur : 0; t.listFocused = focusObj == lo;
            bool ok = true;
            for (int r = 0; r < 10 && ok; ++r) {
                const int i = t.page * 10 + r; char nm[20] = ""; bool placed = false;
                unsigned char ic[0x20], rec[0x16];
                if (!rdblk(H + 0x174 + (u32)i * 0x20, ic, sizeof(ic)) || !rdblk(H + 0x6D4 + (u32)i * 0x16, rec, sizeof(rec))) { ok = false; break; }
                unsigned short fl; memcpy(&fl, ic, 2); placed = (fl & 0x80) != 0;
                const unsigned char* src = 0; unsigned char lb[20];
                if (t.page < 2) { if (rec[0x14]) src = rec + 4; }
                else { u32 lp = 0; memcpy(&lp, ic + 0x18, 4); if (valid_ptr(lp) && rdblk(lp, lb, sizeof(lb))) src = lb; }
                if (src) { int k = 0; for (int j = 0; j < 15 && src[j]; ++j) if (src[j] >= 0x20 && src[j] < 0x7F) nm[k++] = (char)src[j]; nm[k] = 0; }
                if (t.page >= 1 && !nm[0]) continue;              // events / party / alliance : the rows that exist
                lstrcpynA(t.listName[t.listN], nm, 20); t.listPlaced[t.listN] = placed; ++t.listN;
            }
            u32 in = 0; int rr = 0;
            if (ok && safe_read(lh + 0x38, &in) && valid_ptr(in) && safe_read(lh + 0x14, (u32*)&rr) && rr >= 0 && rr < 10) {
                u32 len = 0; unsigned char bb[64]; int k = 0; safe_read(in + 0x690, &len); if (len > 60) len = 60;
                if (rdblk(in + 0x3A0, bb, sizeof(bb))) for (u32 j = 0; j < len && bb[j] && k < 15; ++j) { if (bb[j] == 0x7F) { ++j; continue; } if (bb[j] >= 0x20 && bb[j] < 0x7F) t.renameText[k++] = (char)bb[j]; }
                t.renameText[k] = 0; t.renameRow = rr + 1;
            }
            t.listOpen = ok;
        }
    }
    t.v2Used = -1;
    if (const u32 vo = win_named(mgr, "mapv2")) { u32 vh = 0; unsigned char u = 0; if (safe_read(vo + OBJ_HANDLER, &vh) && valid_ptr(vh) && rd8(vh + 0x14, u)) t.v2Used = u ? 1 : 0; }
    t.open = true;
    static unsigned sig = ~0u; static int said = 0;
    const unsigned s2 = (u32)t.kind * 900007u + (u32)(t.hover + 1) * 613u + (u32)(t.v2Used + 1) * 50021u + (u32)t.listN * 31u + (u32)t.listCursor * 7u + (u32)t.renameRow * 101u + (u32)t.zone * 7919u + (u32)t.sub * 131u + (u32)t.mode * 17u + (u32)t.page * 3u + (u32)t.nIcons + (t.fileId << 8) + (u32)t.cursorMode * 991u;
    if (s2 != sig && said < 30) { sig = s2; ++said;
        windower::debug::log("NATIVEUI map (%s) : hover %d zone %d sub %d mode %d page %d file 0x%04X has %d other %d idx %d rec %d ; zoom %d/100 scroll %d,%d img %d,%d ico %d,%d ; player %d (%d,%d) target %d ; %d icon(s) ; cursor %d ; %s",
            t.kind ? "Region Info" : "zone", t.hover, t.zone, t.sub, t.mode, t.page, t.fileId, t.hasMap, t.otherZone, idx, hasRec ? 1 : 0, (int)(t.zoom * 100.0f), (int)t.scrollX, (int)t.scrollY, t.imgX, t.imgY, t.icoX, t.icoY,
            t.player, t.px, t.py, t.target, t.nIcons, t.cursorMode, t.grid);
        if (t.listOpen) windower::debug::log("NATIVEUI map markers list : page %d, %d row(s), cursor %d, rename %d '%s' ; row 1 '%s' placed %d", t.page, t.listN, t.listCursor, t.renameRow, t.renameText, t.listN ? t.listName[0] : "", t.listN ? t.listPlaced[0] : 0); }
    g_map = t;
    g_fullPark[0] = t.fileId ? o : 0;          // no image of ours (no record / key item) : the client's own stays
}

// ---- the macro EDITOR (macro-bar-re s.7) : E = *(Ctrl bar slot + 8) : +4 M, +0x0C row, +0x0D / +0x0E the Ctrl / Alt slot ;
// `macro` handler +0x1C typing, +0x20 the entry typed, +0x2C + i*4 line i's input, +0x44 the name's input ----
NativeMacroEdit g_med;
const char* const MED_W1[] = { "mcr1edlo", "mcr1edit", 0 };
const char* const MED_W2[] = { "mcr2edlo", "mcr2edit", 0 };
const char* const MED_WM[] = { "macro", 0 };
// raw macro bytes -> text : FD blocks spelled out {words}, other bytes kept when printable
static void med_text(const unsigned char* b, int n, char* out, int cap) {
    int o = 0;
    for (int i = 0; i < n && b[i] && o < cap - 1; ++i) {
        if (b[i] == 0xFD && i + 5 < n && b[i + 5] == 0xFD) {
            const char* w = chat_at_words(b[i + 1], ((unsigned)b[i + 3] << 8) | b[i + 4]);
            if (!w || !*w) w = "...";
            if (o < cap - 1) out[o++] = '{';
            for (; *w && o < cap - 2; ++w) if ((unsigned char)*w >= 0x20 && (unsigned char)*w < 0x7F) out[o++] = *w;
            if (o < cap - 1) out[o++] = '}';
            i += 5; continue;
        }
        if (b[i] == 0x7F) { ++i; continue; }                  // an input's caret / control pair
        if (b[i] >= 0x20 && b[i] < 0x7F) out[o++] = (char)b[i];
    }
    out[o] = 0;
}
static bool med_input(u32 in, char* out, int cap) {           // an input's display copy (+0x3A0, length +0x690)
    if (!valid_ptr(in)) return false;
    u32 len = 0; unsigned char b[160]; if (!safe_read(in + 0x690, &len)) return false; if (len > 150) len = 150;
    if (!rdblk(in + 0x3A0, b, sizeof(b))) return false;
    med_text(b, (int)len, out, cap); return true;
}
void macro_edit_poll(bool on, u32 mgr, u32 focusObj) {
    NativeMacroEdit t; memset(&t, 0, sizeof(t));
    u32 M = 0, E = 0, Ms = 0;
    if (!on || !mgr || !g_mcrOk || !safe_read(g_mcr.mSlot, &M) || !valid_ptr(M) || !safe_read(g_mcr.bar[0] + 8, &E) || !valid_ptr(E)
        || !safe_read(E + 4, &Ms) || Ms != M) { g_med = t; return; }
    short wh[2] = { 0, 0 }; if (!rdblk(mgr + 0x80, wh, 4)) { g_med = t; return; }
    t.uiW = wh[0]; t.uiH = wh[1];
    u32 o1 = 0, o2 = 0, om = 0;
    for (int i = 0; MED_W1[i] && !o1; ++i) o1 = win_named(mgr, MED_W1[i]);
    for (int i = 0; MED_W2[i] && !o2; ++i) o2 = win_named(mgr, MED_W2[i]);
    om = win_named(mgr, "macro");
    unsigned char e[0x10]; u32 book = 0, set2 = 0;
    if ((!o1 && !om) || !rdblk(E, e, sizeof(e)) || !safe_read(M + g_mcr.book, &book) || !safe_read(M + 0x1DB8, &set2) || book >= 40 || set2 >= 20) { g_med = t; return; }
    t.row = e[0x0C] == 2 ? 2 : 1; t.book = (int)book; t.set = (int)(set2 / 2);
    unsigned char bt[16]; int q = 0;
    if (rdblk(M + g_mcr.title + book * 16, bt, 16)) for (int j = 0; j < 15 && bt[j]; ++j) t.bookTitle[q++] = (bt[j] >= 0x20 && bt[j] < 0x7F) ? (char)bt[j] : '?';
    t.bookTitle[q] = 0;
    for (int kk = 0; kk < 20; ++kk) { unsigned char nb[9]; if (rdblk(M + 4 + (u32)kk * 0x17C + 0x172, nb, 9)) med_text(nb, 8, t.name[kk], 9); else t.name[kk][0] = 0; }
    if (o1) {
        short r[4]; short h1 = 0, h2 = 0;
        if (rdblk(o1 + OBJ_RECT, r, 8)) { t.px0 = r[0]; t.py0 = r[1]; t.px1 = r[2]; t.py1 = r[3]; if (t.py0 >= t.uiH) { t.py0 = (short)(t.py0 - HIDE_DY); t.py1 = (short)(t.py1 - HIDE_DY); } }
        if (rd16(o1 + 0x4C, h1) && h1 >= 1 && h1 <= 10) t.hand[0] = h1;
        if (o2 && rd16(o2 + 0x4C, h2) && h2 >= 1 && h2 <= 10) t.hand[1] = h2;
        t.pal = true; t.palFocused = focusObj == o1 || (o2 && focusObj == o2);
        if (o2 && focusObj == o2) t.row = 2; else if (focusObj == o1) t.row = 1;
    }
    if (om) {
        u32 hd = 0; short r[4], cur = 0;
        if (safe_read(om + OBJ_HANDLER, &hd) && valid_ptr(hd) && rdblk(om + OBJ_RECT, r, 8)) {
            t.ex0 = r[0]; t.ey0 = r[1]; t.ex1 = r[2]; t.ey1 = r[3]; if (t.ey0 >= t.uiH) { t.ey0 = (short)(t.ey0 - HIDE_DY); t.ey1 = (short)(t.ey1 - HIDE_DY); }
            const int slot = t.row == 2 ? e[0x0E] : e[0x0D];
            t.k = (t.row == 2 ? 10 : 0) + (slot < 10 ? slot : 0);
            if (rd16(om + 0x4C, cur) && cur >= 1 && cur <= 9) t.cursor = cur;
            const u32 base = M + 4 + (u32)t.k * 0x17C;
            unsigned char nb[9]; if (rdblk(base + 0x172, nb, 9)) med_text(nb, 8, t.ename, sizeof(t.ename));
            for (int i = 0; i < 6; ++i) { unsigned char lb[61]; if (rdblk(base + 4 + (u32)i * 0x3D, lb, 61)) med_text(lb, 60, t.line[i], sizeof(t.line[i])); else t.line[i][0] = 0; }
            unsigned char typing = 0; u32 ent = 0; rd8(hd + 0x1C, typing); safe_read(hd + 0x20, &ent);   // a BYTE : +0x1D.. hold other state (07 00 0A, live 2026-11-25)
            if (typing && ent >= 3 && ent <= 9) {                      // what is being typed replaces the stored text
                u32 in = 0;
                if (ent == 3) { if (safe_read(hd + 0x44, &in) && med_input(in, t.ename, sizeof(t.ename))) t.typing = 3; }
                else if (safe_read(hd + 0x2C + (ent - 4) * 4, &in) && med_input(in, t.line[ent - 4], sizeof(t.line[0]))) t.typing = (int)ent;
            }
            t.ed = true; t.edFocused = focusObj == om;
        }
    }
    static unsigned sig = ~0u; static int said = 0;
    const unsigned s2 = (t.pal ? 1u : 0u) + (t.ed ? 2u : 0u) + (u32)t.row * 4u + (u32)t.hand[0] * 16u + (u32)t.hand[1] * 256u + (u32)t.k * 4096u + (u32)t.cursor * 131072u + (u32)t.typing * 2097152u;
    if (s2 != sig && said < 40) { sig = s2; ++said;
        windower::debug::log("NATIVEUI macro edit : palette %d (focus %d, E row %u slots %u/%u, hands %d/%d) ; macro %d (k %d '%s', cursor %d, typing %d) line0 '%s'",
            t.pal, t.palFocused, e[0x0C], e[0x0D], e[0x0E], t.hand[0], t.hand[1], t.ed, t.k, t.ename, t.cursor, t.typing, t.line[0]); }
    g_med = t;
}

// ---- the CONNECTION box (netstat) -- docs/notes/netstat-re-2026-11-20.md ----
// NS_CREATE : the netstat handler's global ; NS_STATS : &P and the stats block (+0 recv, +4 sent, +8 score) ; NS_ROLL :
// the packet-gap field ; NS_ICON : the GM count's offset. Handler : +0x1C the mailbox count. Retried, logged, g_nsFail.
struct NsRes { u32 glob, pVar, stats, gap, gmOff; };
NsRes g_nsr; bool g_nsrOk = false; int g_nsrTries = 0; DWORD g_nsrNext = 0;
bool ns_res() {
    if (g_nsrOk) return true;
    const DWORD now = GetTickCount();
    if (g_nsrTries && (int)(now - g_nsrNext) < 0) return false;
    ++g_nsrTries; g_nsrNext = now + 5000;
    const u32 c = aob_masked("6A 7C E8 ?? ?? ?? ?? 8B F0 83 C4 04 3B F3 74 ?? 8D 4E 04 E8 ?? ?? ?? ?? 8D 4E ?? C7 06 ?? ?? ?? ?? 66 89 7E 0E 89 5E 08 C6 46 0C 01 E8 ?? ?? ?? ?? 8D 4E ?? E8 ?? ?? ?? ?? C7 06 ?? ?? ?? ?? C7 46 ?? 01 00 00 00 89 5E ?? 89 35 ?? ?? ?? ??");
    const u32 s = aob_masked("A1 ?? ?? ?? ?? 53 05 ?? ?? ?? ?? 55 50 E8 ?? ?? ?? ?? 50 8D 4C 24 ?? 68 ?? ?? ?? ?? 51 E8");
    const u32 r = aob_masked("68 B8 0B 00 00 6A 01 E8 ?? ?? ?? ?? 83 C4 08 84 C0 74 ?? 56 8B 74 24 08 68 B8 0B 00 00 8B 46 ?? 50 56 E8 ?? ?? ?? ?? 8B 4E ?? 68 B8 0B 00 00 51 56 E8 ?? ?? ?? ?? 33 C0 68 B8 0B 00 00 89 46 ?? 89 46 ?? 8B 15 ?? ?? ?? ?? 8B 82 ?? ?? ?? ??");
    const u32 i = aob_masked("E8 ?? ?? ?? ?? 25 FF FF 00 00 89 46 ?? 7E 0C C7 46 ?? 02 00 00 00 5F 5E C2 04 00 E8 ?? ?? ?? ?? 66 85 C0 74 0C C7 46 ?? 01 00 00 00");
    NsRes q = {}; u32 p2 = 0; unsigned char gm = 0;
    bool ok = c && s && r && i && safe_read(c + 0x4B, &q.glob) && safe_read(s + 0x01, &q.pVar) && safe_read(s + 0x07, &q.stats)
           && safe_read(r + 0x45, &p2) && safe_read(r + 0x4B, &q.gap) && rd8(i + 0x0C, gm);
    if (ok) { q.gmOff = gm; ok = valid_ptr(q.glob) && valid_ptr(q.pVar) && p2 == q.pVar && q.stats < 0x100000 && q.gap < 0x100000 && q.gmOff + 4 <= 0x7C; }
    if (ok) { g_nsr = q; g_nsrOk = true; g_nsFail = false;
        windower::debug::log("NATIVEUI connection box resolved (try %d) : netstat FFXiMain+%X, P FFXiMain+%X, stats +0x%X, packet gap +0x%X, GM +0x%X",
            g_nsrTries, q.glob - ffximain_base(), q.pVar - ffximain_base(), q.stats, q.gap, q.gmOff); }
    else {
        if (g_nsrTries == 3 && !g_nsFail) g_nsFail = true;
        if (g_nsrTries == 1 || g_nsrTries == 3 || g_nsrTries % 12 == 0)
            windower::debug::log("NATIVEUI connection box NOT resolved (try %d : create %d stats %d roll %d icon %d)%s", g_nsrTries, !!c, !!s, !!r, !!i, g_nsFail ? " -- the client's own is shown" : "");
    }
    return g_nsrOk;
}
// THE ZONE-IN LOADING ICONS (docs/notes/re-2026-11-25/zone-load-icons-and-compass.md ; live 2026-11-24 : steady mask
// 0x00601801, 18 bag bits). The client's own decider FUN_053C72C0 (LOADICON_DECIDE, unique in the Nov and June dumps)
// calls the mask getter (rel32 at +2) : `A1 [&P] 85 C0 75 01 C3 8B 80 [off] C3`. The offset MOVED with the August patch
// (0x3C35C -> 0x3C40C) : it is read from the getter, never hard-coded. Rule : bag icon while neither 0x1000 nor 0x800,
// sword icon while neither 0x200000 nor 0x800. Retried every 5 s, logged ; unresolved = loadOk false (nothing shown).
struct LdRes { u32 pVar, maskOff; };
LdRes g_ldr; bool g_ldrOk = false; int g_ldrTries = 0; DWORD g_ldrNext = 0;
bool ld_res() {
    if (g_ldrOk) return true;
    const DWORD now = GetTickCount();
    if (g_ldrTries && (int)(now - g_ldrNext) < 0) return false;
    ++g_ldrTries; g_ldrNext = now + 5000;
    const u32 a = aob_masked("53 E8 ?? ?? ?? ?? F6 C4 10 75 0E E8 ?? ?? ?? ?? F6 C4 08 75 04 32 DB EB 02 B3 01 8B 0D ?? ?? ?? ?? 85 C9 74 15 68 00 00 00 80 83 C1 20 E8");
    u32 rel = 0, p = 0, off = 0; unsigned char g[17] = { 0 };   // A1 [&P:4] 85 C0 75 01 C3 8B 80 [off:4] C3 = 17 bytes
    bool ok = a && safe_read(a + 2, &rel);
    const u32 fn = ok ? a + 6 + rel : 0;                   // the CALL at +1 : its target = next instruction (+6) + rel32
    ok = ok && rdblk(fn, g, sizeof(g)) && g[0] == 0xA1 && g[5] == 0x85 && g[6] == 0xC0 && g[7] == 0x75 && g[8] == 0x01 && g[9] == 0xC3
            && g[10] == 0x8B && g[11] == 0x80 && g[16] == 0xC3;
    if (ok) { memcpy(&p, g + 1, 4); memcpy(&off, g + 12, 4); ok = valid_ptr(p) && off > 0x1000 && off < 0x100000; }
    if (ok) {
        g_ldr.pVar = p; g_ldr.maskOff = off; g_ldrOk = true;
        windower::debug::log("NATIVEUI loading icons resolved (try %d) : *(FFXiMain+%X), mask +0x%X%s", g_ldrTries, p - ffximain_base(), off,
                             off == 0x3C40C ? "" : " -- MOVED since 2026-11-24 (was 0x3C40C)");
    } else if (g_ldrTries == 1 || g_ldrTries % 12 == 0)
        windower::debug::log("NATIVEUI loading icons NOT resolved (try %d : decider %s) -- the bag / equipment loading marks stay hidden", g_ldrTries, a ? "found, getter off" : "missing");
    return g_ldrOk;
}
void load_read(NativeNet& t) {
    t.loadOk = false; t.bagsLoading = t.gearLoading = false;
    if (!ld_res()) return;
    u32 P = 0, m = 0;
    if (!safe_read(g_ldr.pVar, &P) || !valid_ptr(P) || !safe_read(P + g_ldr.maskOff, &m)) return;
    t.loadOk = true;
    t.bagsLoading = !(m & 0x1800u);                     // neither 0x1000 nor 0x800
    t.gearLoading = !(m & 0x200800u);                   // neither 0x200000 nor 0x800
    static int was = -1; const int now = (t.bagsLoading ? 1 : 0) | (t.gearLoading ? 2 : 0);
    if (now != was) {                                   // every change, the success path too (rule 10) : the zone-in order
        windower::debug::log("NATIVEUI loading : bags %s, equipment %s (mask %08X)", t.bagsLoading ? "LOADING" : "ready", t.gearLoading ? "LOADING" : "ready", m);
        was = now;
    }
}
void net_poll(bool on) {
    if (!on || !ns_res()) { g_net.ok = false; return; }
    NativeNet t; memset(&t, 0, sizeof(t));
    u32 P = 0, N = 0, st[3] = { 0, 0, 0 }, gap = 0;
    if (!safe_read(g_nsr.pVar, &P) || !valid_ptr(P) || !rdblk(P + g_nsr.stats, st, sizeof(st))) { g_net.ok = false; return; }
    safe_read(P + g_nsr.gap, &gap);
    t.recvBps = st[0]; t.sentBps = st[1]; t.score = st[2] > 100 ? 100 : (int)st[2]; t.gapMs = gap;
    if (safe_read(g_nsr.glob, &N) && valid_ptr(N)) {
        u32 m = 0, g = 0;
        if (safe_read(N + 0x1C, &m) && m <= 200) t.mail = (int)m;
        if (safe_read(N + g_nsr.gmOff, &g) && g <= 999) t.gm = (int)g;
    }
    // THE PING (docs/notes/ping-re-2026-11-20.md, live 2026-11-20 : ~300 ms, 242..508, one sample per 400 ms). P : u16 +6 our
    // next seq, +0xA the server's ack of ours, u8 +0xC state (3 in game), u32 +0x41A0 the last send's time, +0x41A4 the last
    // receive's (the client's ms clock ; same offsets in both dumps). A receive acking our last datagram -> RTT = rx - tx.
    {
        static u32 lastRx = 0; static int ring[5] = { 0, 0, 0, 0, 0 }; static int nRing = 0, at = 0; static DWORD lastSample = 0;
        unsigned short seq = 0, ack = 0; unsigned char st = 0; u32 tx = 0, rx = 0;
        if (rd16(P + 6, *(short*)&seq) && rd16(P + 0xA, *(short*)&ack) && rd8(P + 0xC, st) && safe_read(P + 0x41A0, &tx) && safe_read(P + 0x41A4, &rx) && rx != lastRx) {
            const u32 d = rx - tx;
            if (st == 3 && (unsigned short)(seq - 1) == ack && d > 0 && d < 5000) { ring[at] = (int)d; at = (at + 1) % 5; if (nRing < 5) ++nRing; lastSample = GetTickCount(); }
            lastRx = rx;
        }
        if (nRing && GetTickCount() - lastSample < 10000) { int s = 0; for (int i = 0; i < nRing; ++i) s += ring[i]; t.pingMs = s / nRing; }
        else t.pingMs = -1;                                   // no sample for 10 s (a zone, a stall) : unknown, never a stale number
    }
    load_read(t);
    t.ok = true;
    static int lastBand = -1;
    const int band = t.score == 0 ? 0 : (t.score < 30 ? 1 : (t.score < 60 ? 2 : 3));
    if (band != lastBand) { windower::debug::log("NATIVEUI connection : score %d (band %d), gap %u ms, R %u S %u B/s, mail %d GM %d", t.score, band, t.gapMs, t.recvBps, t.sentBps, t.mail, t.gm); lastBand = band; }
    g_net = t;
}
}   // namespace
bool menu_event(u32 obj, int ev);                              // below : the client's own event entry (hover 9 / validate 5)
namespace {
// ---- the PLAYER TRADE (trade + gift) -- docs/notes/trade-re-2026-11-20.md (static + live 2026-11-20) ----
// P offsets from the client's own packet handlers (TR_OWN 0x025, TR_PEER 0x023, TR_STATE 0x022, TR_NAME : the own name
// MOVED between two client builds) ; the trade handler's offsets (+0x7C partner, +0xC0 / +0xC4 the states) are pinned by
// TR_PEERUI's fixed bytes -- its presence is the check. Retried, logged, g_trFail.
struct TrRes { u32 pVar, own, peer, state, name; };
TrRes g_trr; bool g_trrOk = false; int g_trrTries = 0; DWORD g_trrNext = 0;
bool tr_res() {
    if (g_trrOk) return true;
    const DWORD now = GetTickCount();
    if (g_trrTries && (int)(now - g_trrNext) < 0) return false;
    ++g_trrTries; g_trrNext = now + 5000;
    const u32 o = aob_masked("8B 44 24 0C 33 C9 56 8B 35 ?? ?? ?? ?? 8A 48 0A 8A 50 0B 88 94 CE ?? ?? ?? ?? 8B 35 ?? ?? ?? ?? 8B 50 04 33 C9 8A 48 0A 89 94 CE ?? ?? ?? ?? 66 8B 50 08 33 C9 5E 8A 48 0A A1 ?? ?? ?? ?? 66 89 94 C8 ?? ?? ?? ?? B0 01 C3");
    const u32 p = aob_masked("8B 54 24 04 53 55 8B 6C 24 14 56 33 DB 8A 45 0C 57 88 82 ?? ?? ?? ?? 33 C0 8A 45 0D 8D 0C 80 8D 04 48 66 8B 4D 0A 66 89 8C 82 ?? ?? ?? ?? 33 C0 8A 45 0D 05 ?? ?? 00 00 8D 0C 80 8D 04 48 8B 4D 04 89 0C 82");
    const u32 s = aob_masked("56 8B 74 24 10 8B 46 08 83 F8 09 0F 87 ?? ?? ?? ?? 33 C9 8A 88 ?? ?? ?? ?? FF 24 8D ?? ?? ?? ?? 8B 15 ?? ?? ?? ?? C7 82 ?? ?? ?? ?? 02 00 00 00 A1 ?? ?? ?? ?? C6 80 ?? ?? ?? ?? 01 8B 0D ?? ?? ?? ?? 8B 46 08 5E 89 81 ?? ?? ?? ??");
    const u32 n = aob_masked("A1 ?? ?? ?? ?? 85 C0 75 06 B8 ?? ?? ?? ?? C3 A1 ?? ?? ?? ?? 85 C0 75 06 B8 ?? ?? ?? ?? C3 05 ?? ?? ?? ?? C3");
    const u32 u = aob_masked("8B 44 24 04 66 8B 54 24 08 25 FF 00 00 00 66 89 94 C1 C8 00 00 00 8B 54 24 0C 89 94 C1 CC 00 00 00 B8 03 00 00 00 89 81 C4 00 00 00 89 81 C0 00 00 00 C2 0C 00");
    TrRes r = {}; u32 p2 = 0, p3 = 0;
    bool ok = o && p && s && n && u && safe_read(o + 0x09, &r.pVar) && safe_read(o + 0x2B, &r.own) && safe_read(p + 0x2A, &r.peer)
           && safe_read(s + 0x28, &r.state) && safe_read(n + 0x10, &p2) && safe_read(n + 0x1F, &r.name) && safe_read(o + 0x3A, &p3);
    if (ok) ok = valid_ptr(r.pVar) && p2 == r.pVar && p3 == r.pVar && r.state == r.own + 0x50 && r.own < 0x100000 && r.peer < 0x100000 && r.name < 0x100000;
    if (ok) { g_trr = r; g_trrOk = true; g_trFail = false;
        windower::debug::log("NATIVEUI trade resolved (try %d) : P FFXiMain+%X, own offer +0x%X, partner offer +0x%X, state +0x%X, own name +0x%X",
            g_trrTries, r.pVar - ffximain_base(), r.own, r.peer, r.state, r.name); }
    else {
        if (g_trrTries == 3 && !g_trFail) g_trFail = true;
        if (g_trrTries == 1 || g_trrTries == 3 || g_trrTries % 12 == 0)
            windower::debug::log("NATIVEUI trade NOT resolved (try %d : own %d peer %d state %d name %d ui %d)%s", g_trrTries, !!o, !!p, !!s, !!n, !!u, g_trFail ? " -- the client's own trade is shown" : "");
    }
    return g_trrOk;
}
u32 g_tradeObj = 0, g_qtyObj = 0, g_gilObj = 0, g_giftObj = 0;   // `trade` / itemctrl / moneyctr / gift window objects this frame (the drivers)
NativeTradeEnd g_trEnd = { 0, 0 };
void trade_poll(bool on, u32 mgr) {
    u32 focus = 0; { const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus); }
    NativeTrade& K = g_trade; g_tradeObj = g_qtyObj = g_gilObj = g_giftObj = 0;
    if (!on || !tr_res()) { K.open = false; return; }
    ensure_event_hook();                                          // the trade's lines (hk_menuevent)
    { u32 P0 = 0, st = 0, lt = 0;                             // the end state : every frame, the windows gone or not
      if (safe_read(g_trr.pVar, &P0) && valid_ptr(P0) && safe_read(P0 + g_trr.state, &st) && safe_read(P0 + g_trr.state + 4, &lt)) { g_trEnd.state = (int)st; g_trEnd.lastType = (int)lt; } }
    // `trade` (a player), else `handover` (an NPC : trade-re s.5 -- H+0x14 + s*4 = u16 id, u8 index, u8 count for s 1..8,
    // u32 gil H+0x3C, the NPC's index / id H+0x44 / +0x48 ; the same 11 entries, 9 OK, 10 Cancel, 11 the gil)
    u32 o = win_named(mgr, "trade"); bool npc = false;
    if (!o) { o = win_named(mgr, "handover"); npc = o != 0; }
    if (!o) { K.open = false; return; }
    u32 T = 0, P = 0, wh = 0;
    if (!safe_read(o + OBJ_HANDLER, &T) || !valid_ptr(T) || !safe_read(g_trr.pVar, &P) || !valid_ptr(P)) { K.open = false; return; }
    NativeTrade t; memset(&t, 0, sizeof(t));
    rdblk(P + g_trr.name, t.me, 16); t.me[16] = 0;
    for (int i = 0; i < 17 && t.me[i]; ++i) if ((unsigned char)t.me[i] < 0x20) t.me[i] = '?';
    if (npc) {
        unsigned char hb[0x4C];
        if (!rdblk(T, hb, sizeof(hb))) { K.open = false; return; }
        t.npc = true; t.own = 3; t.peer = 3;
        for (int s = 1; s <= 8; ++s) { unsigned short id = 0; memcpy(&id, hb + 0x14 + s * 4, 2); if (id && id != 0xFFFF && hb[0x14 + s * 4 + 3]) { t.mine[s].id = id; t.mine[s].count = hb[0x14 + s * 4 + 3]; } }
        u32 gil = 0; memcpy(&gil, hb + 0x3C, 4); if (gil) { t.mine[0].id = 0xFFFF; t.mine[0].count = gil; }
        u32 ni = 0; memcpy(&ni, hb + 0x44, 4); t.npcIndex = (int)ni;
    } else {
        u32 own = 0, peer = 0; safe_read(T + 0xC0, &own); safe_read(T + 0xC4, &peer); t.own = (int)own; t.peer = (int)peer;
        rdblk(T + 0x7C, t.partner, 32); t.partner[32] = 0;
        for (int i = 0; i < 33 && t.partner[i]; ++i) if ((unsigned char)t.partner[i] < 0x20) t.partner[i] = '?';
        unsigned char ob[9 * 8], pb[9 * 0x2C];
        if (!rdblk(P + g_trr.own, ob, sizeof(ob)) || !rdblk(P + g_trr.peer, pb, sizeof(pb))) { K.open = false; return; }
        for (int s = 0; s < 9; ++s) {
            u32 c = 0; unsigned short id = 0; memcpy(&c, ob + s * 8, 4); memcpy(&id, ob + s * 8 + 4, 2);
            if (c) { t.mine[s].count = c; t.mine[s].id = s == 0 ? 0xFFFF : id; }
            unsigned short pid = 0; u32 pc = 0; memcpy(&pid, pb + s * 0x2C, 2); memcpy(&pc, pb + s * 0x2C + 4, 4);
            if (s == 0) { t.theirs[0].count = pc; t.theirs[0].id = pc ? 0xFFFF : 0; }
            else if (pid && pid != 0xFFFF && pc) { t.theirs[s].id = pid; t.theirs[s].count = pc; }
        }
    }
    short cur = 0; rd16(o + 0x4C, cur); t.cursor = cur >= 1 && cur <= 11 ? cur : 0;
    if (!rd16(o + OBJ_RECT, t.rx0) || !rd16(o + OBJ_RECT + 2, t.ry0) || !rd16(o + OBJ_RECT + 4, t.rx1) || !rd16(o + OBJ_RECT + 6, t.ry1) || !safe_read(mgr + 0x80, &wh)) { K.open = false; return; }
    t.uiW = (short)(wh & 0xFFFF); t.uiH = (short)(wh >> 16);
    if (t.ry0 >= t.uiH) { t.ry0 = (short)(t.ry0 - HIDE_DY); t.ry1 = (short)(t.ry1 - HIDE_DY); }
    t.focused = focus == o;
    if (const u32 g = win_named(mgr, "gift")) {                // the partner's side : where the client stacks it
        if (rd16(g + OBJ_RECT, t.gx0) && rd16(g + OBJ_RECT + 2, t.gy0) && rd16(g + OBJ_RECT + 4, t.gx1) && rd16(g + OBJ_RECT + 6, t.gy1)) {
            if (t.gy0 >= t.uiH) { t.gy0 = (short)(t.gy0 - HIDE_DY); t.gy1 = (short)(t.gy1 - HIDE_DY); }
            t.giftUp = true;
            short gc = 0; rd16(g + 0x4C, gc); t.giftCursor = gc >= 1 && gc <= 8 ? gc : 0;
            t.giftFocused = focus == g; g_giftObj = g;
        }
    }
    if (const u32 q = win_named(mgr, "itemctrl")) {             // the quantity box (trade-re s.6 : handler +0x22 max, +0x23 value, s8)
        u32 h = 0; signed char mx = 0, v = 0;
        if (safe_read(q + OBJ_HANDLER, &h) && valid_ptr(h) && rd8(h + 0x22, *(unsigned char*)&mx) && rd8(h + 0x23, *(unsigned char*)&v)) { t.qtyUp = true; t.qtyMax = mx; t.qtyVal = v; g_qtyObj = q; }
    }
    if (const u32 m = win_named(mgr, "moneyctr")) {             // the gil box (+0x20 the digit's step, +0x24 max, +0x28 value)
        u32 h = 0;
        if (safe_read(m + OBJ_HANDLER, &h) && valid_ptr(h) && safe_read(h + 0x20, &t.gilDigit) && safe_read(h + 0x24, &t.gilMax) && safe_read(h + 0x28, &t.gilVal)) { t.gilUp = true; g_gilObj = m; }
    }
    { NativePanel P2;                                          // the three boxes' places
      if (t.qtyUp && panel_read(mgr, "itemctrl", P2)) { t.qx0 = P2.rx0; t.qy0 = P2.ry0; t.qx1 = P2.rx1; t.qy1 = P2.ry1; }
      if (t.gilUp && panel_read(mgr, "moneyctr", P2)) { t.mx0 = P2.rx0; t.my0 = P2.ry0; t.mx1 = P2.rx1; t.my1 = P2.ry1; }
      if (panel_read(mgr, "money", P2)) { t.moneyUp = true; t.wx0 = P2.rx0; t.wy0 = P2.ry0; t.wx1 = P2.rx1; t.wy1 = P2.ry1; }
      t.myGilOk = read_player_gil(t.myGil); }
    t.open = true; g_tradeObj = o;
    if (!K.open) {
        if (t.npc) windower::debug::log("NATIVEUI trade : an NPC trade (handover, NPC index %d) -- AioHUD draws it", t.npcIndex);
        else windower::debug::log("NATIVEUI trade : open with '%s' (states %d / %d) -- AioHUD draws it", t.partner, t.own, t.peer);
    }
    K = t;
}
}   // namespace
const NativeTrade& native_trade() { return g_trade; }
const NativeTradeEnd& native_trade_end() { return g_trEnd; }
bool native_trade_box_event(int box, int ev) {
    const u32 o = box == 0 ? g_qtyObj : g_gilObj;
    if (!g_trade.open || !o || ev < 1 || ev > 6) return false;
    if (ev == 5 && !wr16(o + 0x4C, 1)) return false;           // validate acts on entry 1 (the value)
    return menu_event(o, ev);
}
// ---- the YES / NO CONFIRMS (comyn class) -- docs/notes/dialogs-loot-inspect-re-2026-11-20.md s.1 ----
// The class's vtable from its constructor (DLG_CTOR +0x1F) : a window is a confirm when its handler carries it (the 8 names
// alone are not enough -- the check is the client's class). Retried, logged, g_dlgFail.
namespace {
u32 g_dlgVt = 0; bool g_dlgResOk = false; int g_dlgTries = 0; DWORD g_dlgNext = 0;
bool dlg_res() {
    if (g_dlgResOk) return true;
    const DWORD now = GetTickCount();
    if (g_dlgTries && (int)(now - g_dlgNext) < 0) return false;
    ++g_dlgTries; g_dlgNext = now + 5000;
    const u32 a = aob_masked("53 56 8B F1 8D 4E 04 E8 ?? ?? ?? ?? 33 DB 8B CE 66 C7 46 0E FF FF 89 5E 08 C6 46 0C 01 C7 06 ?? ?? ?? ?? 89 5E 34 E8 ?? ?? ?? ?? 8B 4C 24 0C 8D 46 20 8B 11 89 10");
    u32 vt = 0, lo = 0, hi = 0; image_range(lo, hi);
    if (a && safe_read(a + 0x1F, &vt) && lo && vt >= lo && vt < hi) { g_dlgVt = vt; g_dlgResOk = true; g_dlgFail = false;
        windower::debug::log("NATIVEUI confirms resolved (try %d) : the class vtable FFXiMain+%X", g_dlgTries, vt - ffximain_base()); }
    else {
        if (g_dlgTries == 3 && !g_dlgFail) g_dlgFail = true;
        if (g_dlgTries == 1 || g_dlgTries == 3 || g_dlgTries % 12 == 0)
            windower::debug::log("NATIVEUI confirms NOT resolved (try %d : pattern %s)%s", g_dlgTries, a ? "found, vtable off" : "missing", g_dlgFail ? " -- the client's own are shown" : "");
    }
    return g_dlgResOk;
}
// the question as the client keeps it : single-byte text with control codes (0x1E / 0x1F colour + 1 byte, 0x7F + 1 byte),
// newlines ; a Shift-JIS pair (a JP client) shows as '?'
void dlg_text(u32 p, char* out, int cap) {
    out[0] = 0; if (!p || !valid_ptr(p)) return;
    unsigned char b[0x200]; if (!rdblk(p, b, sizeof(b) - 1)) return; b[sizeof(b) - 1] = 0;
    int o = 0;
    for (int i = 0; b[i] && o < cap - 1; ++i) {
        const unsigned char c = b[i];
        if (c == 0x1E || c == 0x1F || c == 0x7F) { if (b[i + 1]) ++i; continue; }
        if (c == 0x0A) { out[o++] = '\n'; continue; }
        if (c < 0x20) continue;
        if ((c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC)) { if (b[i + 1]) ++i; out[o++] = '?'; continue; }
        out[o++] = c < 0x80 ? (char)c : '?';
    }
    out[o] = 0;
}
void dialog_poll(bool on, u32 mgr) {
    g_dlgObj = 0;
    if (!on || !dlg_res()) { g_dlg.open = false; return; }
    u32 focus = 0; { const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus); }
    u32 pick = 0, pickH = 0; const char* pickName = 0;
    for (const char* const* w = DIALOG_W; *w; ++w) {
        const u32 o = win_named(mgr, *w); if (!o) continue;
        u32 h = 0, vt = 0;
        if (!safe_read(o + OBJ_HANDLER, &h) || !valid_ptr(h) || !safe_read(h, &vt)) continue;
        if (vt != g_dlgVt) {
            // Config's confirms (confyn : FFXiMain+337D90, live 2026-11-25) are another class : the question is the top bar's
            // help line, the title its title ; entries 1 Yes / 2 No like the others
            if (!strcmp(*w, "confyn") && g_tb.ok && g_tb.help.text[0]) { if (!pick || o == focus) { pick = o; pickH = 0; pickName = *w; } if (o == focus) break; continue; }
            static int said = 0; if (said < 6) { ++said; windower::debug::log("NATIVEUI confirm '%s' : handler class FFXiMain+%X, not the confirm class -- NOT read", *w, vt - ffximain_base()); }
            continue; }
        u32 cb = 0; safe_read(h + 0x14, &cb); if (!cb) continue;                       // no question pending : closing
        if (!pick || o == focus) { pick = o; pickH = h; pickName = *w; }
        if (o == focus) break;
    }
    if (!pick) { if (g_dlg.open) windower::debug::log("NATIVEUI confirm : closed"); g_dlg.open = false; return; }
    NativeDialog d; memset(&d, 0, sizeof(d));
    lstrcpynA(d.name, pickName, sizeof(d.name));
    if (pickH) {
        u32 q = 0, t = 0; safe_read(pickH + 0x1C, &q); safe_read(pickH + 0x34, &t);
        dlg_text(q, d.text, sizeof(d.text)); dlg_text(t, d.title, sizeof(d.title));
        unsigned char cok = 0, hold = 0; rd8(pickH + 0x39, cok); rd8(pickH + 0x40, hold); d.cancelOk = cok != 0; d.hold = hold != 0;
    } else { lstrcpynA(d.text, g_tb.help.text, sizeof(d.text)); lstrcpynA(d.title, g_tb.title.text, sizeof(d.title)); d.cancelOk = true; }   // confyn
    short cur = 0; rd16(pick + 0x4C, cur); d.cursor = cur == 1 || cur == 2 ? cur : 2;
    u32 wh = 0;
    if (!rd16(pick + OBJ_RECT, d.rx0) || !rd16(pick + OBJ_RECT + 2, d.ry0) || !rd16(pick + OBJ_RECT + 4, d.rx1) || !rd16(pick + OBJ_RECT + 6, d.ry1) || !safe_read(mgr + 0x80, &wh)) { g_dlg.open = false; return; }
    d.uiW = (short)(wh & 0xFFFF); d.uiH = (short)(wh >> 16);
    if (d.ry0 >= d.uiH) { d.ry0 = (short)(d.ry0 - HIDE_DY); d.ry1 = (short)(d.ry1 - HIDE_DY); }
    d.focused = pick == focus; d.open = true; g_dlgObj = pick;
    if (!g_dlg.open || strcmp(g_dlg.text, d.text)) windower::debug::log("NATIVEUI confirm '%s' : \"%s\" (title '%s', cursor %d, escape %d, hold %d) -- AioHUD draws it", d.name, d.text, d.title, d.cursor, (int)d.cancelOk, (int)d.hold);
    g_dlg = d;
}
}   // namespace
const NativeDialog& native_dialog() { return g_dlg; }
bool native_dialog_hover(int entry) {
    if (!g_dlg.open || !g_dlg.focused || !g_dlgObj || (entry != 1 && entry != 2)) return false;
    if (!wr16(g_dlgObj + 0x4C, (short)entry)) return false;
    return menu_event(g_dlgObj, 9);
}
bool native_dialog_pick(int entry) {
    if (!g_dlg.open || !g_dlg.focused || !g_dlgObj || (entry != 1 && entry != 2)) return false;
    short cur = 0; rd16(g_dlgObj + 0x4C, cur);
    if (cur != entry && !native_dialog_hover(entry)) return false;
    return menu_event(g_dlgObj, 5);
}
bool native_trade_keep_own() {
    if (!g_trade.open || !g_trade.giftFocused || !g_giftObj) return false;
    return menu_event(g_giftObj, 8);                            // the client's own "switch window" : the focus back on `trade`
}
bool native_trade_set_gil(unsigned v) {
    if (!g_trade.open || !g_gilObj) return false;
    u32 h = 0, mx = 0;
    if (!safe_read(g_gilObj + OBJ_HANDLER, &h) || !valid_ptr(h) || !safe_read(h + 0x24, &mx)) return false;
    if (mx && v > mx) v = mx;                                  // never above what the client allows (0 = its own rule)
    __try { *(u32*)(h + 0x28) = v; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}
bool native_trade_hover(int entry) {
    if (!g_trade.open || !g_trade.focused || !g_tradeObj || entry < 1 || entry > 11) return false;
    if (!wr16(g_tradeObj + 0x4C, (short)entry)) return false;
    return menu_event(g_tradeObj, 9);
}
bool native_trade_pick(int entry) {
    if (!g_trade.open || !g_trade.focused || !g_tradeObj || entry < 1 || entry > 11) return false;
    short cur = 0; rd16(g_tradeObj + 0x4C, cur);
    if (cur != entry && !native_trade_hover(entry)) return false;
    return menu_event(g_tradeObj, 5);
}
const NativeNet& native_net() { return g_net; }
// the buff window's place : the open `buff`, its rect less the park (read each frame while NU_BUFF is on)
NativeBuffWin g_bw;   // (g_bwObj / g_bwH : defined with the event hook, above)
// ---- the NPC SHOP (docs/notes/shops-re-2026-11-20.md ; live 2026-11-21 : 0x03E +4 = the row count, 0x03C 12-B records,
// `shop` count +0x20 / top +0x1E / visible +0x18 = 10, rows +0x38 rebuilt every update, itemctrl +0x22 max / +0x23 value) ----
void shop_poll(bool on, u32 mgr) {
    NativeShop S; memset(&S, 0, sizeof(S)); S.cursor = -1;
    if (!on || !mgr) { g_shop = S; g_shopMainUp = false; g_shopUp = false; return; }
    g_shopUp = false;
    u32 focus = 0; { const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focus); }
    // the owner : the entry menu that is up (present = the born-park rule, even before it reads)
    static const int OWN[3] = { 1, 2, 4 };
    static const char* const ONAME[5] = { "none", "an NPC vendor", "a guild", "someone's bazaar", "your bazaar" };
    NativeEntryMenu m; memset(&m, 0, sizeof(m)); u32 mo = 0; int er = -1;
    for (int i = 0; i < 3 && !mo; ++i) { er = entry_read(SHOP_OWNER_W[i], m, &mo); if (mo) S.owner = OWN[i]; }
    g_shopMainUp = mo != 0;
    S.mainOpen = er == 1 && mo;
    TextList T; const bool listUp = tl_find(mgr, "shop", T);
    if (!mo && listUp) S.owner = 3;                                 // the list alone : someone's bazaar (opened from /check)
    static int saidM = 0; static int wasM = -1;
    const int stM = S.owner * 4 + (mo ? (S.mainOpen ? 2 : 1) : 0);
    if (stM != wasM && saidM < 20) { ++saidM; wasM = stM;
        windower::debug::log("NATIVEUI shop : %s%s", ONAME[S.owner], !mo ? (S.owner == 3 ? " -- its list, AioHUD draws it" : " (no shop)") : S.mainOpen ? " -- its menu is up, AioHUD draws it" : " -- its menu UNREADABLE (entry_read) : nothing drawn for it"); }
    { static int bad = 0; born_guard(mo != 0, S.mainOpen, bad, g_shopNot, "shop menu"); }
    if (!S.owner || (mo && !S.mainOpen)) { if (!S.owner) g_shop = S; else { S.owner = 0; g_shop = S; } return; }
    if (S.mainOpen) {
        S.mainFocused = focus == mo; S.mainCursor = m.cursor; S.mx0 = m.rx0; S.my0 = m.ry0; S.uiW = m.uiW; S.uiH = m.uiH;
        while (S.uiH > 0 && S.my0 >= S.uiH) S.my0 = (short)(S.my0 - HIDE_DY);
    }
    { unsigned g = 0; S.gilOk = read_player_gil(g); S.gil = g; }
    if (listUp) {
        u32 rows = 0;
        if (safe_read(T.h + 0x38, &rows) && (T.count == 0 || valid_ptr(rows))) {
            S.n = T.count; S.top = T.top; S.vis = T.vis > 16 ? 16 : T.vis; S.cursor = T.cursor;
            S.rx0 = T.rx0; S.ry0 = T.ry0; S.uiW = T.uiW; S.uiH = T.uiH;
            S.sell = (S.owner == 1 || S.owner == 2) && m.cursor == 2;
            bool ok = true; unsigned char r0[0x54] = { 0 };
            for (int i = 0; i < S.vis && S.top + i < S.n && ok; ++i) {
                unsigned char r[0x54]; if (!rdblk(rows + (u32)(S.top + i) * 0x54, r, sizeof(r))) { ok = false; break; }
                if (!i) memcpy(r0, r, sizeof(r0));
                NativeItemRow& w = S.row[i];
                w.itemId = 0; w.itemCount = 0; w.itemCol = 0x80808080u; w.tempRow = false; w.hasPrice = false; w.price = -1; w.priceCol = 0;
                S.tax[i] = -1;
                bool nameSeen = false;
                for (int c = 0; c < 8; ++c) {                            // the cells by their TYPE (shops-re s.2 - s.6)
                    const unsigned char t = r[c]; u32 v = 0, col = 0; memcpy(&v, r + 0x28 + 4 * c, 4); memcpy(&col, r + 0x08 + 4 * c, 4);
                    if (t == 0x15 || t == 0x16) { short id = 0; if (valid_ptr(v)) { if (!rd16(v, id)) id = 0; } else id = (short)(v & 0xFFFF); w.itemId = (unsigned short)id; }
                    else if ((t == 1 || t == 0x19) && !nameSeen) { nameSeen = true; w.itemCol = col; if (t == 0x19 && !w.itemId && v && !valid_ptr(v)) w.itemId = (unsigned short)(v & 0xFFFF); }
                    else if (t == 10 || t == 0xB) { w.hasPrice = true; w.price = v ? (int)(v - 1) : -1; w.priceCol = col; }
                    else if (t == 0xC) { S.tax[i] = v ? (int)(v - 1) : -1; if (S.tax[i] >= 0) S.anyTax = true; }
                    else if (t == 7) { w.itemCount = (int)(v > 9999 ? 9999 : v); if (v > 1) S.anyCount = true; }
                }
                if (!w.hasPrice) { w.hasPrice = true; w.price = -2; }    // a row without a price (your bazaar : not on sale ; a guild's header row)
            }
            S.open = ok; S.focused = focus == T.obj;
            static int saidL = 0; static int wasN = -1, wasK = -1;
            const int k = S.owner * 4 + (int)S.sell * 2;
            if (ok && (S.n != wasN || k != wasK) && saidL < 24) { ++saidL; wasN = S.n; wasK = k;
                u32 rec = 0, v[4]; memcpy(&rec, r0 + 0x48, 4); for (int c = 0; c < 4; ++c) memcpy(&v[c], r0 + 0x28 + 4 * c, 4);
                windower::debug::log("NATIVEUI shop : %s, %s list, %d rows (top %d, vis %d, cursor %d) -- row 0 : types %02X %02X %02X %02X %02X, values %08X %08X %08X %08X -> item %u, name colour %08X, price %d, tax %d, count %d, record %08X ; gil %u%s",
                    ONAME[S.owner], S.owner == 4 ? "SET-PRICES" : S.sell ? "SELL" : "BUY", S.n, S.top, S.vis, S.cursor, r0[0], r0[1], r0[2], r0[3], r0[4], v[0], v[1], v[2], v[3],
                    S.row[0].itemId, S.row[0].itemCol, S.row[0].price, S.tax[0], S.row[0].itemCount, rec, S.gil, S.gilOk ? "" : " (gil UNREADABLE)"); }
            if (!ok) { static int saidF = 0; if (saidF < 6) { ++saidF; windower::debug::log("NATIVEUI shop : a row UNREADABLE (%d rows, top %d) -- the list is not drawn this frame", S.n, S.top); } }
        }
    }
    if (S.open) { NativeItems q; memset(&q, 0, sizeof(q)); qty_read(mgr, focus, q); S.qtyOk = q.qtyOk; S.qtyFocused = q.qtyFocused; S.qtyVal = q.qtyVal; S.qtyMax = q.qtyMax; }
    // your bazaar -> Set prices -> a row : the unit price (moneyctr, the auction's box : +0x20 the edited digit's step, +0x24 max,
    // +0x28 value). Ours under the list -- the client's was drawn UNDER our list (2026-11-26 : the price unseen while typed)
    if (S.open && S.owner == 4) if (const u32 m = win_named(mgr, "moneyctr")) { u32 h = 0;
        if (safe_read(m + OBJ_HANDLER, &h) && valid_ptr(h) && safe_read(h + 0x20, &S.priceDigit) && safe_read(h + 0x24, &S.priceMax) && safe_read(h + 0x28, &S.priceVal) && S.priceVal <= S.priceMax) { S.priceUp = true; S.priceFocused = focus == m; }
        static int saidP = 0; static bool wasP = false;
        if (S.priceUp != wasP && saidP < 12) { ++saidP; wasP = S.priceUp; windower::debug::log("NATIVEUI shop : your bazaar's price box %s (value %u, max %u, digit %u)", S.priceUp ? "read, AioHUD draws it" : "UNREADABLE -- the client's shows", S.priceVal, S.priceMax, S.priceDigit); } }
    g_shopUp = S.open;
    g_shop = S;
}
// ---- CHECK (`inspect`) : dialogs-loot-inspect-re s.6 ----
static void insp_str(u32 at, char* out, int cap) {          // the client's text, ASCII kept (a SJIS "?" glyph -> '?')
    unsigned char b[64]; const int n = cap - 1 < 63 ? cap - 1 : 63;
    out[0] = 0; if (!rdblk(at, b, (unsigned)n)) return;
    int o = 0;
    for (int i = 0; i < n && b[i]; ++i) {
        if (b[i] >= 0x20 && b[i] < 0x7F) out[o++] = (char)b[i];
        else if (b[i] >= 0x81 && i + 1 < n) { out[o++] = '?'; ++i; }
    }
    out[o] = 0;
}
void inspect_poll(bool on, u32 mgr) {
    NativeInspect I; memset(&I, 0, sizeof(I));
    g_inspUp = false;
    if (!on || !mgr) { g_insp = I; return; }
    const u32 o = win_named(mgr, "inspect");
    if (!o) { g_insp = I; g_inspNot = false; return; }
    u32 focus = 0; { const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focus); }
    u32 hd = 0; signed char mode = 0; short cur = 0;
    bool ok = safe_read(o + OBJ_HANDLER, &hd) && valid_ptr(hd) && rd8(hd + 0x14F, *(unsigned char*)&mode) && rd16(o + 0x4C, cur)
              && rd16(o + OBJ_RECT, I.rx0) && rd16(o + OBJ_RECT + 2, I.ry0);
    u32 wh = 0; if (ok && safe_read(mgr + 0x80, &wh)) { I.uiW = (short)(wh & 0xFFFF); I.uiH = (short)(wh >> 16); } else ok = false;
    if (ok && (I.uiW < 320 || I.uiH < 240 || I.uiW > 8000 || I.uiH > 8000)) ok = false;
    if (ok && mode != -1) { ok = false; g_inspNot = true; }        // the Mog House mannequin : the client's, at once
    { static int bad = 0; born_guard(true, ok || g_inspNot, bad, g_inspNot, "check (inspect)"); }
    unsigned char ids[32];
    if (ok && !rdblk(hd + 0x78, ids, sizeof(ids))) ok = false;
    static int said = 0; static int was = -1;
    if ((int)ok != was && said < 12) { ++said; was = (int)ok;
        windower::debug::log("NATIVEUI check : inspect %s (mode %d, handler %08X)", ok ? "read -- AioHUD draws it" : "NOT read (a mannequin, or unreadable) : the client's", (int)mode, hd); }
    if (!ok) { g_insp = I; return; }
    while (I.ry0 >= I.uiH) I.ry0 = (short)(I.ry0 - HIDE_DY);
    for (int s = 0; s < 16; ++s) memcpy(&I.id[s], ids + 2 * s, 2);
    insp_str(hd + 0xD8, I.name, sizeof(I.name)); insp_str(hd + 0xF0, I.jobs, sizeof(I.jobs)); insp_str(hd + 0x120, I.ls, sizeof(I.ls));
    if (!I.name[0] && g_insp.open && g_insp.name[0]) {   // a frame where the client rebuilds its texts : keep the last
        memcpy(I.name, g_insp.name, sizeof(I.name)); memcpy(I.jobs, g_insp.jobs, sizeof(I.jobs)); memcpy(I.ls, g_insp.ls, sizeof(I.ls)); }
    // the LINKSHELL item + its colour : the check's metadata M = P + 0x19D28, valid iff P + 0x19D24 & 0x80 (CHK_META,
    // the same in the June and November dumps) : M+0x1A u16 the LS item, M+0x18 u16 the colour (R, G, B nibbles) ; the
    // client tints the icon (v * 0xD + 0x38) per channel
    if (tr_res()) {
        u32 P0 = 0; unsigned char fl = 0; unsigned short it = 0, col = 0;
        if (safe_read(g_trr.pVar, &P0) && valid_ptr(P0) && rd8(P0 + 0x19D24, fl) && (fl & 0x80)
            && rd16(P0 + 0x19D28 + 0x1A, *(short*)&it) && rd16(P0 + 0x19D28 + 0x18, *(short*)&col) && it >= 513 && it <= 515) {
            const unsigned r = (col & 0xF) * 0xD + 0x38, g = ((col >> 4) & 0xF) * 0xD + 0x38, b = ((col >> 8) & 0xF) * 0xD + 0x38;
            I.lsItem = it; I.lsArgb = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    I.cursor = cur >= 1 && cur <= 17 ? cur : 0;
    { const int st = entry_state(o, 17); I.waresOk = st >= 0 && st != 5; }
    {   NativeComment K;                                            // the target's comment (mode 1)
        if (comment_read(mgr, focus, K) && K.cmMode == 1) { I.cmOpen = true; memcpy(I.cmText, K.cmText, sizeof(I.cmText)); } }
    I.focused = focus == o; I.open = true;
    static int saidD = 0; static char wasN[28] = "";
    if (strcmp(wasN, I.name) && saidD < 12) { ++saidD; lstrcpynA(wasN, I.name, sizeof(wasN));
        windower::debug::log("NATIVEUI check : '%s' -- '%s' ; LS '%s' (item %u, tint %08X) ; main %u head %u body %u ; View wares %s (state %d) ; comment %s",
            I.name, I.jobs, I.ls, I.lsItem, I.lsArgb, I.id[0], I.id[4], I.id[5], I.waresOk ? "usable" : "grey", entry_state(o, 17), I.cmOpen ? "up" : "none"); }
    g_insp = I; g_inspUp = true;
}
// ---- TREASURE (`loot` / `lootope` / `lnowin`) : dialogs-loot-inspect-re s.5 ----
void loot_poll(bool on, u32 mgr) {
    NativeLoot X; memset(&X, 0, sizeof(X)); X.cursor = -1;
    g_lootUp = false;
    if (!on || !mgr) { g_loot = X; return; }
    const u32 o = win_named(mgr, "loot");
    if (!o) { g_loot = X; { static int bad = 0; born_guard(false, false, bad, g_lootNot, "treasure (loot)"); } return; }
    u32 focus = 0; { const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focus); }
    u32 hd = 0; short cur = 0, cnt = 0; unsigned char rows[10 * 0x20];
    bool ok = safe_read(o + OBJ_HANDLER, &hd) && valid_ptr(hd) && rd16(hd + 0x15C, cnt) && cnt >= 0 && cnt <= 10 && rd16(o + 0x4C, cur)
              && rdblk(hd + 0x1C, rows, sizeof(rows)) && rd16(o + OBJ_RECT, X.rx0) && rd16(o + OBJ_RECT + 2, X.ry0);
    u32 wh = 0; if (ok && safe_read(mgr + 0x80, &wh)) { X.uiW = (short)(wh & 0xFFFF); X.uiH = (short)(wh >> 16); } else ok = false;
    if (ok && (X.uiW < 320 || X.uiH < 240 || X.uiW > 8000 || X.uiH > 8000)) ok = false;
    if (ok) for (int r = 0; r < cnt; ++r) {
        const unsigned char* b = rows + r * 0x20; NativeLootRow& w = X.row[r];
        memcpy(&w.item, b, 2); w.qty = b[2]; memcpy(&w.ownLot, b + 4, 2); memcpy(&w.pool, b + 6, 2);
        int j = 0; for (; j < 15 && b[0xC + j] >= 0x20 && b[0xC + j] < 0x7F; ++j) w.lotter[j] = (char)b[0xC + j]; w.lotter[j] = 0;
        memcpy(&w.hiLot, b + 0x1C, 2);
        if (!w.item || w.pool > 9) ok = false;
    }
    static int said = 0; static int wasN = -1;
    if ((ok ? cnt : -1) != wasN && said < 16) { ++said; wasN = ok ? cnt : -1;
        if (ok && cnt) windower::debug::log("NATIVEUI treasure : %d row(s) -- AioHUD draws them ; row 0 : item %u x%d, your lot %d, pool %u, best '%s' %u", cnt, X.row[0].item, X.row[0].qty, X.row[0].ownLot, X.row[0].pool, X.row[0].lotter, X.row[0].hiLot);
        else windower::debug::log("NATIVEUI treasure : %s", ok ? "no row" : "the list UNREADABLE -- the client's"); }
    { static int bad = 0; born_guard(true, ok, bad, g_lootNot, "treasure (loot)"); }
    if (!ok) { g_loot = X; return; }
    while (X.ry0 >= X.uiH) X.ry0 = (short)(X.ry0 - HIDE_DY);
    X.n = cnt; X.cursor = cur >= 1 && cur <= cnt ? cur - 1 : -1; X.focused = focus == o; X.open = true;
    {   NativeEntryMenu m; u32 mo = 0;                              // Lot / Pass
        if (entry_read(LOOTOPE_W, m, &mo) == 1 && mo) {
            X.opeOpen = true; X.opeFocused = focus == mo; X.opeCursor = m.cursor;
            X.opeLotOk = true; for (int i = 0; i < m.n; ++i) if (m.entry[i] == 1 && m.state[i] == 5) X.opeLotOk = false;
        } }
    {   const u32 ao = win_named(mgr, "lnowin"); X.allOpen = ao != 0; X.allFocused = ao && focus == ao; }
    static int saidO = 0; static int wasO = -1;
    const int stO = (int)X.opeOpen * 4 + (int)X.opeLotOk * 2 + (int)X.allFocused;
    if (stO != wasO && saidO < 20) { ++saidO; wasO = stO;
        windower::debug::log("NATIVEUI treasure : Lot / Pass %s%s, Pass all %s%s", X.opeOpen ? "open" : "closed", X.opeOpen ? (X.opeLotOk ? " (Lot usable)" : " (Lot grey)") : "", X.allOpen ? "up" : "absent", X.allFocused ? " (focused)" : ""); }
    g_loot = X; g_lootUp = true;
}
void mog_poll(bool on, u32 mgr) {
    NativeMogMenus M; memset(&M, 0, sizeof(M)); bool unread = false;
    if (on && mgr) for (int w = 0; MOG_W[w] && M.n < MOG_MENUS; ++w) {
        const char* one[2] = { MOG_W[w], 0 };
        NativeEntryMenu m; u32 o = 0;
        const int er = entry_read(one, m, &o);
        if (er == 1 && o && !strcmp(MOG_W[w], "mogdoor")) {          // the door (live 2026-11-21) : its FIRST page only (handler +0x18 page,
            u32 h = 0; unsigned char pg = 0xFF;                       // +0x15 the result, +0x1A floors allowed) -- entries 1..4 ; the zone page stays the client's
            if (!safe_read(o + OBJ_HANDLER, &h) || !valid_ptr(h) || !rd8(h + 0x18, pg)) continue;
            if (pg != 0) {                                            // the ZONE page (docs/notes/mogdoor-re-2026-11-21.md) : h+0x1C -> u16 zone
                u32 lp = 0; signed char cnt = 0; unsigned char garden = 0;  // ids, 0-ended ; s8 h+0x16 the count ; h+0x19 Mog Garden allowed
                unsigned short ids[9] = { 0 };
                const bool lok = safe_read(h + 0x1C, &lp) && valid_ptr(lp) && rd8(h + 0x16, *(unsigned char*)&cnt) && rd8(h + 0x19, garden)
                                 && cnt >= 1 && cnt <= 8 && rdblk(lp, ids, (unsigned)(cnt + 1) * 2) && ids[cnt] == 0;
                bool idsOk = lok; for (int i = 0; idsOk && i < cnt; ++i) if (!ids[i] || ids[i] >= 0x400) idsOk = false;
                static int saidZ = 0; static int wasZ = -2;
                if ((idsOk ? cnt : -1) != wasZ && saidZ < 10) { ++saidZ; wasZ = idsOk ? cnt : -1;
                    windower::debug::log("NATIVEUI mog door : the zone page -- %s %d zone(s) : %u %u %u %u %u, Mog Garden %s", idsOk ? "AioHUD draws" : "UNREADABLE (the client's) :", cnt, ids[0], ids[1], ids[2], ids[3], ids[4], garden ? "allowed" : "locked"); }
                if (!idsOk) continue;
                int k = 0;
                for (int i = 0; i < cnt && k < 32; ++i) {               // entry i + 1 = zone i ; the client's name + "." ; a locked Garden grey
                    int at = -1; for (int j = 0; j < m.n; ++j) if (m.entry[j] == i + 1) at = j;
                    m.entry[k] = (unsigned char)(i + 1); m.state[k] = (ids[i] == 280 && !garden) ? 5 : (at >= 0 ? m.state[at] : 0);
                    const char* zn = zone_name(ids[i]); _snprintf(m.label[k], sizeof(m.label[k]), "%s.", zn && zn[0] ? zn : "?"); m.label[k][sizeof(m.label[k]) - 1] = 0;
                    ++k;
                }
                m.n = k;
            } else {                                                  // the first page : entries 1..4
                int k = 0; for (int i = 0; i < m.n; ++i) if (m.entry[i] >= 1 && m.entry[i] <= 4) { m.entry[k] = m.entry[i]; m.state[k] = m.state[i]; memcpy(m.label[k], m.label[i], sizeof(m.label[k])); ++k; }
                m.n = k; if (k != 4) continue;
            }
        }
        if (er == 1 && o) { while (m.uiH > 0 && m.ry0 >= m.uiH) { m.ry0 = (short)(m.ry0 - HIDE_DY); m.ry1 = (short)(m.ry1 - HIDE_DY); } M.m[M.n++] = m; }
        else if (o) unread = true;
    }
    { static int bad = 0; born_guard(M.n > 0 || unread, !unread, bad, g_mogNot, "mog house menu"); }
    g_mogPostUp = false; for (int i = 0; i < M.n; ++i) if (!strcmp(M.m[i].name, "mogpost")) g_mogPostUp = true;
    for (int i = 0; i < M.n; ++i) if (!strcmp(M.m[i].name, "myroom")) {
        static char wasSt[40] = ""; static int saidSt = 0; char st[40]; int o = 0;
        for (int j = 0; j < M.m[i].n && o < 36; ++j) o += _snprintf(st + o, sizeof(st) - o, "%d:%d ", M.m[i].entry[j], M.m[i].state[j]);
        st[o] = 0;
        if (strcmp(st, wasSt) && saidSt < 20) { ++saidSt; lstrcpynA(wasSt, st, sizeof(wasSt)); windower::debug::log("NATIVEUI mog house : the moogle's entries (entry:state) %s", st); }
    }
    static int said = 0; static int was = -1;
    if (M.n != was && said < 30) { ++said; was = M.n;
        char l[80] = ""; int p = 0; for (int i = 0; i < M.n; ++i) p += _snprintf(l + p, sizeof(l) - p, "%s%s", i ? ", " : "", M.m[i].name);
        windower::debug::log("NATIVEUI mog house : %d menu(s) AioHUD draws%s%s", M.n, M.n ? " : " : "", l); }
    g_mog = M;
}
// ---- the DELIVERY BOX : the slots' place in P from DLV_SLOT (storage-delivery-re s.9 : the same in the June and November
// dumps) -- bounded retry, logged ; P from the trade's resolver ----
u32 g_dlvSend = 0, g_dlvRecv = 0; bool g_dlvOk = false; int g_dlvTries = 0; DWORD g_dlvNext = 0;
bool dlv_res() {
    if (g_dlvOk) return true;
    const DWORD now = GetTickCount();
    if (g_dlvTries && (int)(now - g_dlvNext) < 0) return false;
    ++g_dlvTries; g_dlvNext = now + 5000;
    const u32 a = aob_masked("8B 54 24 04 33 C0 85 D2 56 74 ?? 8B 4C 24 10 85 C9 7C ?? 83 F9 08 7D ?? 8B 74 24 0C 4E 74 ?? 4E 75 ?? 8D 84 C9 ?? ?? ?? ?? 5E 8D 04 C2 C3 8D 0C C9 8D 84 CA ?? ?? ?? ??");
    u32 q = 0, r = 0;
    const bool ok = a && safe_read(a + 0x25, &q) && safe_read(a + 0x34, &r) && q * 8 < r && r - q * 8 == 0x24C && r < 0x100000;
    if (ok) { g_dlvSend = q * 8; g_dlvRecv = r; g_dlvOk = true; windower::debug::log("NATIVEUI delivery resolved (try %d) : send slots P+0x%X, receive slots P+0x%X", g_dlvTries, g_dlvSend, g_dlvRecv); }
    else if (g_dlvTries == 1 || g_dlvTries == 3 || g_dlvTries % 12 == 0) windower::debug::log("NATIVEUI delivery NOT resolved (try %d : aob %d) -- the client's own boxes stay", g_dlvTries, !!a);
    return g_dlvOk;
}
void jobsel_poll(bool on, u32 mgr) {
    NativeJobSel J; memset(&J, 0, sizeof(J));
    if (!on || !mgr) { g_js = J; return; }
    NativeEntryMenu m; u32 o = 0;
    const int er = entry_read(JOBSEL_W, m, &o);
    const bool ok = er == 1 && o && jobs_read(J.jobs) && J.jobs.ok;
    { static int bad = 0; born_guard(o != 0, ok, bad, g_jsNot, "change jobs (jobcselu)"); }
    if (!ok) { g_js = J; return; }
    for (int i = 0; i < m.n; ++i) if (m.entry[i] >= 1 && m.entry[i] <= 22) J.grey[m.entry[i]] = m.state[i] == 5;
    J.cursor = m.cursor; J.focused = m.focused; J.rx0 = m.rx0; J.ry0 = m.ry0; J.uiW = m.uiW; J.uiH = m.uiH;
    while (J.uiH > 0 && J.ry0 >= J.uiH) J.ry0 = (short)(J.ry0 - HIDE_DY);
    { const char* one[2] = { "jobchang", 0 }; NativeEntryMenu c; if (entry_read(one, c, 0) == 1) J.sub = c.cursor == 2; }
    J.open = true;
    static int said = 0; static int was = -1;                       // the entry -> job check : the client's help line names it
    if (J.cursor != was && said < 30) { ++said; was = J.cursor;
        const NativeTopBar& TB = native_topbar();
        windower::debug::log("NATIVEUI change jobs : %s job, entry %d (%s) grey %d ; the client's help '%s' ; main %d sub %d",
            J.sub ? "SUPPORT" : "MAIN", J.cursor, J.cursor >= 1 && J.cursor <= 22 ? job_abbr(J.cursor) : "?", J.cursor >= 1 && J.cursor <= 22 ? (int)J.grey[J.cursor] : -1,
            TB.ok ? TB.help.text : "?", J.jobs.mjob, J.jobs.sjob); }
    g_js = J;
}
void room_poll(bool on, u32 mgr) {
    NativeRoomList R; memset(&R, 0, sizeof(R)); R.cursor = -1;
    if (!on || !mgr) { g_room = R; return; }
    TextList T; const bool up = tl_find(mgr, "roomlist", T);
    bool ok = up; u32 rows = 0;
    if (ok && (!safe_read(T.h + 0x38, &rows) || (T.count > 0 && !valid_ptr(rows)))) ok = false;
    if (ok) {
        R.n = T.count; R.top = T.top; R.vis = T.vis > 8 ? 8 : T.vis; R.cursor = T.cursor; R.rx0 = T.rx0; R.ry0 = T.ry0; R.ry1 = T.ry1; R.uiW = T.uiW; R.uiH = T.uiH;
        unsigned char r0[0x54] = { 0 };
        for (int i = 0; i < R.vis && R.top + i < R.n && ok; ++i) {
            unsigned char r[0x54]; if (!rdblk(rows + (u32)(R.top + i) * 0x54, r, sizeof(r))) { ok = false; break; }
            if (!i) memcpy(r0, r, sizeof(r0));
            for (int c = 0; c < 8 && !R.label[i][0]; ++c) {
                u32 v = 0; memcpy(&v, r + 0x28 + 4 * c, 4);
                if ((r[c] == 1 || r[c] == 3) && valid_ptr(v)) { char t[48]; if (rdblk(v, t, sizeof(t))) { t[47] = 0; int o = 0; for (int j = 0; j < 47 && t[j]; ++j) if ((unsigned char)t[j] >= 0x20 && (unsigned char)t[j] < 0x7F) R.label[i][o++] = t[j]; R.label[i][o] = 0; } }   // type 3 : live 2026-11-21
            }
            if (!R.label[i][0]) ok = false;                         // a row without a text : not this reader's
        }
        static int said = 0; static int wasN = -1;
        if (R.n != wasN && said < 10) { ++said; wasN = R.n;
            u32 v[4]; for (int c = 0; c < 4; ++c) memcpy(&v[c], r0 + 0x28 + 4 * c, 4);
            windower::debug::log("NATIVEUI remodel : roomlist %d rows (cursor %d) -- row 0 types %02X %02X %02X %02X values %08X %08X %08X %08X -> '%s'%s",
                R.n, R.cursor, r0[0], r0[1], r0[2], r0[3], v[0], v[1], v[2], v[3], R.label[0], ok ? " -- AioHUD draws it" : " -- NOT read : the client's");
            if (!ok && valid_ptr(v[0])) {                            // what the text cell points at, raw (the format to learn)
                unsigned char b[48] = { 0 }; rdblk(v[0], b, sizeof(b)); char hx[48 * 3 + 1]; int o = 0;
                for (int j = 0; j < 48; ++j) o += sprintf(hx + o, "%02X%s", b[j], (j % 4 == 3) ? " " : "");
                windower::debug::log("NATIVEUI remodel : row 0's cell 0 points at %s", hx); } }
    }
    { static int bad = 0; born_guard(up, ok, bad, g_roomNot, "remodel (roomlist)"); }
    if (!ok) { g_room = R; g_room.open = false; return; }
    while (R.uiH > 0 && R.ry0 >= R.uiH) { R.ry0 = (short)(R.ry0 - HIDE_DY); R.ry1 = (short)(R.ry1 - HIDE_DY); }
    u32 focus = 0; { const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focus); }
    R.focused = focus == T.obj; R.open = true;
    g_room = R;
}
// ---- the AUCTION HOUSE (native-windows.md s.18) ----
// entry k's HELP line, from the window definition (def +0x04 -> 0x14 B records, +0x08 the text ; def +0x18 u16 the count ;
// live 2026-11-21 : aucweapo 15 + its back entry, aucmater 8 + 1)
static void def_help(u32 obj, int k, char* out, int cap) {
    out[0] = 0; u32 def = 0, arr = 0, lp = 0; unsigned short cnt = 0;
    if (!safe_read(obj + OBJ_DEF, &def) || !valid_ptr(def) || !safe_read(def + 0x04, &arr) || !rd16(def + 0x18, *(short*)&cnt)) return;
    if (!valid_ptr(arr) || k < 1 || k > cnt || cnt > 64 || !safe_read(arr + (u32)(k - 1) * 0x14 + 0x08, &lp) || !valid_ptr(lp)) return;
    char t[128]; if (!rdblk(lp, t, sizeof(t) - 1)) { int n = 0; for (; n < cap - 1; ++n) { unsigned char b = 0; if (!rd8(lp + (u32)n, b) || !b) break; out[n] = (b >= 0x20 && b < 0x7F) ? (char)b : '?'; } out[n] = 0; return; }
    t[127] = 0; int o = 0; for (int j = 0; t[j] && o < cap - 1; ++j) { const unsigned char b = (unsigned char)t[j]; out[o++] = (b >= 0x20 && b < 0x7F) ? (char)b : '?'; }
    out[o] = 0;
}
static void auc_text(u32 at, char* out, int cap) {        // a cell's text : printable ASCII, up to cap - 1
    out[0] = 0; char t[24]; if (!valid_ptr(at) || !rdblk(at, t, sizeof(t))) return;
    int o = 0; for (int j = 0; j < (int)sizeof(t) && t[j] && o < cap - 1; ++j) if ((unsigned char)t[j] >= 0x20 && (unsigned char)t[j] < 0x7F) out[o++] = t[j];
    out[o] = 0;
}
static bool auc_items(u32 h, int top, int vis, int cnt, NativeItemRow* out) {   // auclist's rows
    u32 rows = 0; if (!safe_read(h + 0x38, &rows) || (cnt > 0 && !valid_ptr(rows))) return false;
    for (int i = 0; i < vis && top + i < cnt; ++i) {
        unsigned char r[0x54]; if (!rdblk(rows + (u32)(top + i) * 0x54, r, sizeof(r))) return false;
        NativeItemRow& w = out[i]; memset(&w, 0, sizeof(w)); w.itemCol = 0x80808080u;
        for (int c = 0; c < 8; ++c) {
            u32 v = 0; memcpy(&v, r + 0x28 + 4 * c, 4);
            if (r[c] == 0x15 || r[c] == 0x1A) { if (!w.itemId) { short id = 0; if (valid_ptr(v)) { if (!rd16(v, id)) id = 0; } else id = (short)(v & 0xFFFF); w.itemId = (unsigned short)id; } }
            else if (r[c] == 9) w.itemCount = (int)(v > 9999 ? 9999 : v);
            // Sales status (auction-re 4b) : col 3 the PRICE (type 0xA, value price + 1), col 1 the name (0x19) in the
            // status colour (green on auction, gold sold, orange returned, grey otherwise), col 2 the stack size
            else if (r[c] == 0xA || r[c] == 0xB) { w.hasPrice = true; w.price = v ? (int)(v - 1) : -2; }
            else if (r[c] == 0x19) { u32 col = 0; memcpy(&col, r + 0x08 + 4 * c, 4); if (col) w.itemCol = col; }
            else if (r[c] == 7) { if (!w.itemCount) w.itemCount = (int)(v > 9999 ? 9999 : v); }
        }
        if (!w.itemId) return false;                                   // a row without its item : not the layout measured
    }
    return true;
}
void auc_poll(bool on, u32 mgr) {
    NativeAuction A; memset(&A, 0, sizeof(A)); A.cursor = A.hcursor = A.invCursor = -1;
    if (!on || !mgr || !win_named(mgr, "auc1")) { g_auc = A; g_aucUp = false; g_aucNot = false; return; }
    g_aucUp = true; A.up = true;
    u32 focus = 0; { const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focus); }
    u32 wh = 0; if (safe_read(mgr + 0x80, &wh)) { A.uiW = (short)(wh & 0xFFFF); A.uiH = (short)(wh >> 16); }
    if (A.uiW < 320 || A.uiH < 240 || A.uiW > 8000 || A.uiH > 8000) { g_auc = A; g_auc.up = false; return; }
    // the menus open : the deepest (by tier ; the later listed on a tie), and the category one
    char deep[9] = ""; int dt = -1; u32 deepObj = 0;
    {   u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
        for (int g = 0; valid_ptr(node) && g < 400; ++g) {
            u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
            safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
            if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && rd8(o + OBJ_CLOSING, cl) && !cl && auc_menu_name(nm)) {
                const int t = auc_tier(nm);
                if (t >= dt) { dt = t; memcpy(deep, nm, 9); deepObj = o; }
                if (t == 2) { short c = 0; if (rd16(o + 0x4C, c)) { memcpy(A.cat, nm, 9); A.catEntry = c; def_help(o, c, A.catHelp, sizeof(A.catHelp)); } }
                if (!strcmp(nm, "auc1")) { short c = 0; if (rd16(o + 0x4C, c)) { A.sell = c == 2; A.status = c == 3; } }
            }
            node = next;
        }
    }
    bool menuBad = false;
    if (deep[0]) {
        const char* one[2] = { deep, 0 }; u32 mo = 0;
        if (entry_read(one, A.menu, &mo) == 1 && mo) {
            A.menuOpen = true; while (A.menu.ry0 >= A.uiH) { A.menu.ry0 = (short)(A.menu.ry0 - HIDE_DY); A.menu.ry1 = (short)(A.menu.ry1 - HIDE_DY); }
            for (int i = 0; i < A.menu.n && i < 16; ++i) def_help(mo, A.menu.entry[i], A.help[i], sizeof(A.help[i]));
            static char saidN[24][9]; static int nSaid = 0;               // each menu's help lines, logged once (the labels' source)
            bool seen = false; for (int j = 0; j < nSaid; ++j) if (!strcmp(saidN[j], deep)) seen = true;
            if (!seen && nSaid < 24) { memcpy(saidN[nSaid++], deep, 9);
                char b2[900]; int bo = 0; b2[0] = 0;
                for (int i = 0; i < A.menu.n && i < 16 && bo < 860; ++i) bo += _snprintf(b2 + bo, sizeof(b2) - bo, " %d='%s'", A.menu.entry[i], A.help[i]);
                windower::debug::log("NATIVEUI auction : menu '%s' (%d entries) :%s", deep, A.menu.n, b2); }
        } else menuBad = true;
    }
    // the item list
    TextList T; bool listBad = false;
    if (tl_find(mgr, "auclist", T)) {
        A.n = T.count; A.top = T.top; A.vis = T.vis > 16 ? 16 : T.vis; A.cursor = T.cursor; A.lx0 = T.rx0; A.ly0 = T.ry0;
        if (auc_items(T.h, A.top, A.vis, A.n, A.row)) { A.listOpen = true; A.listFocused = focus == T.obj; } else listBad = true;
    }
    // the price history
    bool histBad = false;
    if (tl_find(mgr, "auchisto", T)) {
        A.hn = T.count > 10 ? 10 : T.count; A.htop = T.top; A.hvis = T.vis > 10 ? 10 : T.vis; A.hcursor = T.cursor; A.hx0 = T.rx0; A.hy0 = T.ry0;
        u32 rows = 0; bool ok = safe_read(T.h + 0x38, &rows) && (A.hn == 0 || valid_ptr(rows));
        for (int i = 0; ok && i < A.hn; ++i) {
            unsigned char r[0x54]; if (!rdblk(rows + (u32)i * 0x54, r, sizeof(r))) { ok = false; break; }
            NativeAucHist& w = A.hist[i]; memset(&w, 0, sizeof(w)); w.price = -1; int texts = 0;
            for (int c = 0; c < 8; ++c) {
                u32 v = 0; memcpy(&v, r + 0x28 + 4 * c, 4);
                if (r[c] == 4) w.date = v;
                else if (r[c] == 0x22) { auc_text(v, texts == 0 ? w.seller : w.buyer, 16); ++texts; }
                else if (r[c] == 0xA || r[c] == 0xB) w.price = v ? (int)(v - 1) : -1;
            }
            // (an item never sold : 10 blank rows -- live 2026-11-21 ; shown empty, not a failure)
        }
        if (ok) { A.histOpen = true; A.histFocused = focus == T.obj; } else histBad = true;
    }
    // the price typed (Bid, Sell)
    if (const u32 m = win_named(mgr, "moneyctr")) { u32 h = 0;
        if (safe_read(m + OBJ_HANDLER, &h) && valid_ptr(h) && safe_read(h + 0x20, &A.priceDigit) && safe_read(h + 0x24, &A.priceMax) && safe_read(h + 0x28, &A.priceVal) && A.priceVal <= A.priceMax) { A.priceUp = true; A.priceFocused = focus == m; } }
    // Sell : your inventory
    bool invBad = false;
    if (tl_find(mgr, "inventor", T)) {
        u32 rows = 0; A.invN = T.count; A.invTop = T.top; A.invVis = T.vis > 16 ? 16 : T.vis; A.invCursor = T.cursor; A.ix0 = T.rx0; A.iy0 = T.ry0;
        bool ok = safe_read(T.h + 0x38, &rows) && (T.count == 0 || valid_ptr(rows));
        for (int i = 0; ok && i < A.invVis && A.invTop + i < A.invN; ++i) {
            unsigned char r[0x54]; if (!rdblk(rows + (u32)(A.invTop + i) * 0x54, r, sizeof(r))) { ok = false; break; }
            u32 id = 0, cnt = 0, col = 0; memcpy(&id, r + 0x2C, 4); memcpy(&cnt, r + 0x30, 4); memcpy(&col, r + 0x0C, 4);
            NativeItemRow& w = A.invRow[i]; memset(&w, 0, sizeof(w));
            w.itemId = (unsigned short)(id & 0xFFFF); w.itemCount = (int)(cnt > 9999 ? 9999 : cnt); w.itemCol = col;
        }
        if (ok) { A.invOpen = true; A.invFocused = focus == T.obj; } else invBad = true;
    }
    { unsigned g = 0; A.gilOk = read_player_gil(g); A.gil = g; }
    // rule 10 : a window born parked that cannot be read gives the client's back (30 frames), logged
    { static int bad = 0; born_guard(true, !(menuBad || listBad || histBad || invBad), bad, g_aucNot, "auction house"); }
    static int said = 0; static unsigned was = 0xFFFFFFFF;
    const unsigned st = (unsigned)A.menuOpen | (unsigned)A.menuUnknown << 1 | (unsigned)A.listOpen << 2 | (unsigned)A.histOpen << 3 | (unsigned)A.priceUp << 4 | (unsigned)A.invOpen << 5
                      | (unsigned)menuBad << 6 | (unsigned)listBad << 7 | (unsigned)histBad << 8 | (unsigned)invBad << 9 | (unsigned)g_aucNot << 10;
    if (st != was && said < 40) { ++said; was = st;
        windower::debug::log("NATIVEUI auction : menu %s%s, list %s (%d rows, item %u x%d), history %s (%d : '%s' -> '%s' %d G, date %u), price %s (%u / %u), inventory %s%s",
            A.menuOpen ? A.menu.name : A.menuUnknown ? deep : "-", menuBad ? " UNREADABLE" : A.menuUnknown ? " (no labels : the client's)" : "",
            A.listOpen ? "read" : listBad ? "UNREADABLE" : "-", A.n, A.row[0].itemId, A.row[0].itemCount,
            A.histOpen ? "read" : histBad ? "UNREADABLE" : "-", A.hn, A.hist[0].seller, A.hist[0].buyer, A.hist[0].price, A.hist[0].date,
            A.priceUp ? "up" : "-", A.priceVal, A.priceMax, A.invOpen ? "read" : invBad ? "UNREADABLE" : "-", g_aucNot ? " -- GIVEN BACK to the client" : " -- AioHUD draws it"); }
    if (g_aucNot) { A.menuOpen = A.listOpen = A.histOpen = A.priceUp = A.invOpen = false; }
    g_auc = A;
}

void dlv_poll(bool on, u32 mgr) {
    NativeDelivery D; memset(&D, 0, sizeof(D));
    if (!on || !mgr) { g_dlv = D; g_dlvUp = false; return; }
    const u32 p1 = win_named(mgr, "post1"), dv = p1 ? 0 : win_named(mgr, "delivery");
    if (!p1 && !dv) { g_dlv = D; g_dlvUp = false; return; }
    u32 focus = 0; { const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focus); }
    u32 P0 = 0;
    bool ok = dlv_res() && tr_res() && safe_read(g_trr.pVar, &P0) && valid_ptr(P0);
    const u32 base = P0 + (p1 ? g_dlvRecv : g_dlvSend);
    for (int i = 0; ok && i < 8; ++i) {
        unsigned char b[0x2C]; if (!rdblk(base + (u32)i * 0x48, b, sizeof(b))) { ok = false; break; }
        NativeDlvSlot& w = D.slot[i];
        memcpy(&w.state, b, 4); memcpy(&w.item, b + 0x20, 2); memcpy(&w.count, b + 0x28, 4);
        int j = 0; for (; j < 16 && b[4 + j] >= 0x20 && b[4 + j] < 0x7F; ++j) w.name[j] = (char)b[4 + j]; w.name[j] = 0;
        if (!w.state) { w.item = 0; w.count = 0; }
    }
    const u32 bo = p1 ? p1 : dv; short cur = 0;
    if (ok && (!rd16(bo + 0x4C, cur) || !rd16(bo + OBJ_RECT, D.rx0) || !rd16(bo + OBJ_RECT + 2, D.ry0))) ok = false;
    u32 wh = 0; if (ok && safe_read(mgr + 0x80, &wh)) { D.uiW = (short)(wh & 0xFFFF); D.uiH = (short)(wh >> 16); } else ok = false;
    if (ok && (D.uiW < 320 || D.uiH < 240 || D.uiW > 8000 || D.uiH > 8000)) ok = false;
    bool typing = false;
    if (ok && dv) {                                                 // the send box : its state, the recipient ; stringdl
        u32 h = 0; short st = 0;
        if (safe_read(dv + OBJ_HANDLER, &h) && valid_ptr(h) && rd16(h + 0x1B4, st)) {
            D.sendState = st; char r[33]; if (rdblk(h + 0x1C6, r, 32)) { r[32] = 0; int j = 0; for (; j < 32 && r[j] >= 0x20 && r[j] < 0x7F; ++j) D.recipient[j] = r[j]; D.recipient[j] = 0; }
        } else ok = false;
        const u32 so = win_named(mgr, "stringdl");
        if (ok && so) {
            u32 sh = 0; unsigned char md = 0, ty = 0;
            if (safe_read(so + OBJ_HANDLER, &sh) && valid_ptr(sh) && rd8(sh + 0x14, md) && rd8(sh + 0x164, ty)) {
                D.strMode = md; typing = ty != 0;
                u32 in = 0; unsigned char act = 0;                  // the FsTextInput (+0x160) : active +0x694, length +0x690, text +0x3A0
                if (safe_read(sh + 0x160, &in) && valid_ptr(in) && rd8(in + 0x694, act)) {
                    u32 len = 0; safe_read(in + 0x690, &len); if (len > 0x168) len = 0x168;
                    if (rdblk(in + 0x3A0, D.live, len)) { D.liveN = (int)len; D.typing = act == 1; }   // after Enter : the text stays, inactive
                }
                char t[33]; if (rdblk(sh + 0x58, t, 32)) { t[32] = 0; int j = 0; for (; j < 32 && t[j] >= 0x20 && t[j] < 0x7F; ++j) D.typed[j] = t[j]; D.typed[j] = 0; }
            }
        }
    }
    {   NativeEntryMenu m; u32 mo = 0;                              // post2 / stringdl
        if (ok && entry_read(p1 ? POST2_W : STRDL_W, m, &mo) == 1 && mo) {
            D.subOpen = true; D.subFocused = focus == mo; D.subCursor = m.cursor;
            for (int i = 0; i < m.n; ++i) if (m.entry[i] >= 1 && m.entry[i] <= 3) D.subGrey[m.entry[i]] = m.state[i] == 5;
            short sy = 0; rd16(mo + OBJ_RECT, D.sx0); rd16(mo + OBJ_RECT + 2, sy); D.sy0 = sy;
            while (D.sy0 >= D.uiH) D.sy0 = (short)(D.sy0 - HIDE_DY);
        }
    }
    while (ok && D.ry0 >= D.uiH) D.ry0 = (short)(D.ry0 - HIDE_DY);
    {   TextList T; u32 rows = 0;                                   // the inventory beside the box
        if (ok && tl_find(mgr, "inventor", T) && safe_read(T.h + 0x38, &rows) && (T.count == 0 || valid_ptr(rows))) {
            D.invN = T.count; D.invTop = T.top; D.invVis = T.vis > 16 ? 16 : T.vis; D.invCursor = T.cursor; D.ix0 = T.rx0; D.iy0 = T.ry0;
            bool rok = true;
            for (int i = 0; i < D.invVis && D.invTop + i < D.invN; ++i) {
                unsigned char r[0x54]; if (!rdblk(rows + (u32)(D.invTop + i) * 0x54, r, sizeof(r))) { rok = false; break; }
                u32 id = 0, cnt = 0, col = 0; memcpy(&id, r + 0x2C, 4); memcpy(&cnt, r + 0x30, 4); memcpy(&col, r + 0x0C, 4);
                NativeItemRow& w = D.invRow[i];
                w.itemId = (unsigned short)(id & 0xFFFF); w.itemCount = (int)(cnt > 9999 ? 9999 : cnt); w.itemCol = col; w.tempRow = false; w.hasPrice = false;
            }
            D.invOpen = rok; D.invFocused = rok && focus == T.obj;
        }
    }
    static int said = 0; static int was = -1;
    const int st = ok ? (p1 ? 1 : 2) * 2 + (int)typing : 0;
    if (st != was && said < 20) { ++said; was = st;
        windower::debug::log("NATIVEUI delivery : %s%s ; slot 0 state %u item %u x%u '%s' ; send state %d, recipient '%s', stringdl mode %d typed '%s'",
            !ok ? "a box is up but UNREADABLE -- the client's" : p1 ? "RECEIVE box -- AioHUD draws it" : "SEND box -- AioHUD draws it", typing ? (D.typing ? " (the name is being typed : AioHUD shows the line)" : " (typed, its line UNREADABLE : the client's box)") : "",
            D.slot[0].state, D.slot[0].item, D.slot[0].count, D.slot[0].name, D.sendState, D.recipient, D.strMode, D.typed); }
    if (typing && !D.typing) ok = false;                            // typing, its line unread : the client's box meanwhile
    if (ok) {                                                       // the gil to send, a stack's count : the client's boxes, read
        if (const u32 m = win_named(mgr, "moneyctr")) { u32 h = 0;
            if (safe_read(m + OBJ_HANDLER, &h) && valid_ptr(h) && safe_read(h + 0x20, &D.gilDigit) && safe_read(h + 0x24, &D.gilMax) && safe_read(h + 0x28, &D.gilVal) && D.gilVal <= D.gilMax) D.gilUp = true; }
        if (const u32 q = win_named(mgr, "itemctrl")) { u32 h = 0; unsigned char mx = 0, v = 0;
            if (safe_read(q + OBJ_HANDLER, &h) && valid_ptr(h) && rd8(h + 0x22, mx) && rd8(h + 0x23, v) && mx >= 1 && v <= mx) { D.qtyUp = true; D.qtyMax = mx; D.qtyVal = v; } }
    }
    if (!ok) { g_dlv = D; g_dlv.box = 0; g_dlvUp = false; return; }
    D.box = p1 ? 1 : 2; D.focused = focus == bo; D.cursor = cur;
    g_dlv = D; g_dlvUp = true;
}
bool entry_hover(const char* const* W, int entry);
bool entry_pick(const char* const* W, int entry);
// ---- the GENERIC engine (step 1, 2026-11-21) : the census + the one-column entry menus ----
// never the generic engine's : the HUD's own windows, and every window a module reads (parked by name, or a module's
// helper window) -- a module that gives one back (rule 10) gives it to the CLIENT, not to the generic engine
static const char* const GEN_SKIP[] = { "titlewin", "helpwind", "logwindo", "logwin2", "partywin", "netstat", "buff", "targetwi", "fulllog", "cnqframe",
    "shop", "shopbuy", "shopsell", "shopmain", "guildsho", "bazaar", "auclist", "auchisto", "inventor", "iteminfo", "itemxinf", "money", "moneyctr", "itemctrl",
    "bank", "equip", "inspect", "comment", "loot", "lootope", "lnowin", "post1", "post2", "delivery", "stringdl", "roomlist", "fep", "query", "evitem", "gift",
    "trade", "handover", "playermo", "mcr1long", "mcr2long", "mcrselec", "mcr1edit", "mcr2edit", "macro", "mcres20", "mcresed", "cfilter", "fxfilter", "friend", "titlehan", "olstat", "mcr1edlo", "mcr2edlo", "rem4line", "rem4li2", "comyn",
    "cmbhlst", "tskill1", "cmbhwin",   // Synthesis (its module ; 2026-11-22 : the panel engine drew its History a second time, misplaced)
    "mapv3", "mapframe",               // the map (its module, map_poll)
    "meritcat", "bluehelp", "meritinf", // Merit Points (its module ; 2026-11-27 : learned while the module read it, its rows drawn a
                                       // second time over the module's list -- "Select the category..." on every row)
    "link5", "link6", "link12",        // Linkshell (its module ; 2026-11-25 : link5 is born before g_ls reads it -- the panel engine learned it and
                                       // drew the items a second time, over the module's box)
    0 };
bool gen_skip_name(const char* n) { return in_list(n, GEN_SKIP); }
static bool gen_candidate(const char* nm, int hide) {
    int dx = 0, dy = 0; desired_offset(nm, 0, 0, 0, hide, 0, 0, dx, dy);
    if (dy == HIDE_DY && !gen_learned(nm)) return false;              // a rule parks it : someone's (the learned rule is ours)
    if (in_list(nm, GEN_SKIP) || auc_menu_name(nm) || !strncmp(nm, "auc", 3)) return false;
    for (int i = 0; i < g_genRefusedN; ++i) if (!strcmp(g_genRefused[i], nm)) return false;   // refused this session : the client's, for good (no ping-pong)
    const char* const* L[] = { PARTY_W, ALLY_W, CHAT_W, HELP_W, COST_W, NET_W, BUFF_W, MACRO_W, TRADE_W, DIALOG_W, INPUT_W, NPC_W, MAIN_W, MAIN_SUB_W, MAIN_SORT_W, MAIN_YN_W,
                               ACT_SUB_W, ACT_LIST_W, MOG_W, JOBSEL_W };
    for (size_t i = 0; i < sizeof(L) / sizeof(L[0]); ++i) if (in_list(nm, L[i])) return false;
    return true;
}
// the entry children's columns (distinct left edges, 4 px apart) among the laid-out rows
static int gen_columns(u32 obj) {
    short xs[8]; int nx = 0; u32 cn = 0; safe_read(obj + 0x14, &cn);
    for (int g = 0; valid_ptr(cn) && g < 64; ++g) {
        u32 cnext = 0, ch = 0; unsigned char cdead = 0; short type = -1; safe_read(cn, &cnext); safe_read(cn + 0x10, &ch); rd8(cn + 0x14, cdead);
        if (valid_ptr(ch) && !cdead && rd16(ch, type) && type == 1) {
            u32 st = 0; short r[4] = { 0 };
            if (safe_read(ch + 0x10, &st) && rd16(ch + 0x32, r[0]) && rd16(ch + 0x34, r[1]) && rd16(ch + 0x36, r[2]) && rd16(ch + 0x38, r[3]) && !(st & 0x10) && r[2] - r[0] >= 24 && r[3] > r[1]) {
                bool seen = false; for (int i = 0; i < nx; ++i) if (abs(xs[i] - r[0]) <= 4) seen = true;
                if (!seen && nx < 8) xs[nx++] = r[0];
            }
        }
        cn = cnext;
    }
    return nx;
}
// a generic TEXT LIST : its page, each row by its cell types ; false (the client's) when a row has nothing known
static bool gen_list_read(u32 mgr, const char* nm, u32 focus, NativeGenMenus& G) {
    TextList T; if (!tl_find(mgr, nm, T)) return false;
    u32 rows = 0; if (!safe_read(T.h + 0x38, &rows) || (T.count > 0 && !valid_ptr(rows))) return false;
    NativeGenMenus::Row R[16]; memset(R, 0, sizeof(R));
    const int vis = T.vis > 16 ? 16 : T.vis; bool anyP = false, anyC = false, anyI = false;
    for (int i = 0; i < vis && T.top + i < T.count; ++i) {
        unsigned char r[0x54]; if (!rdblk(rows + (u32)(T.top + i) * 0x54, r, sizeof(r))) return false;
        NativeGenMenus::Row& w = R[i]; w.count = -1; w.price = -1; bool known = false;
        for (int c = 0; c < 8; ++c) {
            const unsigned char t = r[c]; if (!t) continue;
            u32 v = 0, col = 0; memcpy(&v, r + 0x28 + 4 * c, 4); memcpy(&col, r + 0x08 + 4 * c, 4);
            if (t == 0x15 || t == 0x16 || ((t == 0x1A || t == 0x19) && !valid_ptr(v))) {
                if (!w.item) { short id = 0; if (valid_ptr(v)) { if (!rd16(v, id)) id = 0; } else id = (short)(v & 0xFFFF); w.item = (unsigned short)id; }
                if (w.item) { known = true; anyI = true; if (!w.col) w.col = col; }
            } else if (t == 0x20 && i == 0 && T.top == 0) { known = true;   // a header row's sprite (the column titles : msglist)
            } else if ((t == 1 || t == 3 || t == 0x19 || t == 0x22 || t == 0x25 || t == 0x26) && valid_ptr(v) && !w.text[0]) {
                char b[44]; if (rdblk(v, b, sizeof(b) - 1)) { b[43] = 0; int o = 0; for (int j = 0; b[j] && o < 43; ++j) if ((unsigned char)b[j] >= 0x20 && (unsigned char)b[j] < 0x7F) w.text[o++] = b[j]; w.text[o] = 0; }
                if (w.text[0]) { known = true; if (!w.col) w.col = col; }
            } else if (t == 7 || t == 9) { w.count = (int)(v > 99999 ? 99999 : v); known = true; if (v > 1) anyC = true; }
            else if (t == 0xA || t == 0xB) { if (v) { w.price = (int)(v - 1); anyP = true; } known = true; }
            else if (t == 4) { w.date = v; known = true; }
        }
        if (!known) return false;
    }
    G.list = true; G.listFocused = focus == T.obj; memcpy(G.listName, nm, 9);
    G.ln = T.count; G.ltop = T.top; G.lvis = vis; G.lcursor = T.cursor; G.lx0 = T.rx0; G.ly0 = T.ry0; G.lx1 = T.rx1; G.ly1 = T.ry1; G.uiW = T.uiW; G.uiH = T.uiH;
    memcpy(G.lrow, R, sizeof(R)); G.anyPrice = anyP; G.anyCount = anyC; G.anyItem = anyI;
    return true;
}
// ---- Config's screens : the SETTINGS STORE (config-screens-re-2026-11-21.md s.0) ----
// CFG = the global behind "8B 0D [CFG] 85 C9 74 0B ..." (the getter FUN_054D4E20 and its neighbour : 2 hits, one
// operand) ; slot(id) = *(CFG + 4) + id * 0x2C : +4 the id (the check), +8 the VALUE, +0x18 min, +0x1C max.
static u32 aob_first(const char* pat, u32* operandOut, int at) {   // the FIRST hit's u32 operand at +at, when every hit agrees
    unsigned char P[64]; bool W[64]; int n = 0;
    for (const char* q = pat; *q && n < 64; ) {
        while (*q == ' ') ++q; if (!*q) break;
        if (q[0] == '?') { W[n] = true; P[n++] = 0; q += 2; continue; }
        unsigned v = 0; for (int i = 0; i < 2; ++i) { const char ch = q[i]; v = v * 16 + (unsigned)(ch <= '9' ? ch - '0' : (ch | 0x20) - 'a' + 10); }
        W[n] = false; P[n++] = (unsigned char)v; q += 2;
    }
    u32 lo = 0, hi = 0; image_range(lo, hi); if (!lo || n < 8) return 0;
    int hits = 0; u32 op = 0, first = 0;
    __try {
        for (const unsigned char* q = (const unsigned char*)lo; q + n < (const unsigned char*)hi; ++q) {
            if (q[0] != P[0]) continue;
            int i = 1; for (; i < n; ++i) if (!W[i] && q[i] != P[i]) break;
            if (i != n) continue;
            const u32 o = *(const u32*)(q + at);
            if (!hits) { op = o; first = (u32)q; } else if (o != op) return 0;   // two different operands : not the store
            if (++hits > 4) break;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    if (operandOut) *operandOut = op;
    return hits ? first : 0;
}
static bool cfg_setting(int id, int& v, int* mn = 0, int* mx = 0) {
    static u32 var = 0; static int tries = 0; static DWORD next = 0;
    if (!var) {
        if (tries >= 5 || (tries && (int)(GetTickCount() - next) < 0)) return false;
        ++tries; next = GetTickCount() + 5000; u32 op = 0;
        aob_first("8B 0D ?? ?? ?? ?? 85 C9 74 0B 8B 44 24 04 50 E8 ?? ?? ?? ?? C3", &op, 2);
        windower::debug::log("NATIVEUI config store %s (try %d) : %08X", valid_ptr(op) ? "found" : "NOT found -- Config's screens stay the client's", tries, op);
        if (!valid_ptr(op)) return false;
        var = op;
    }
    u32 c = 0, arr = 0; int sid = -1;
    if (!safe_read(var, &c) || !valid_ptr(c) || !safe_read(c + 4, &arr) || !valid_ptr(arr) || id < 0 || id >= 0xD0) return false;
    const u32 sl = arr + (u32)id * 0x2C;
    if (!safe_read(sl + 4, (u32*)&sid) || sid != id || !safe_read(sl + 8, (u32*)&v)) return false;
    if (mn) safe_read(sl + 0x18, (u32*)mn); if (mx) safe_read(sl + 0x1C, (u32*)mx);
    return true;
}
// the client's rule per screen : kind 1 PAIR (v == 0 -> a, else b), 2 TRIPLE (0 -> a, 1 -> b, else c), 3 SLIDER (entry
// a, lo..hi), 4 BIT (setting's bit `lo` set -> a, else b), 5 WAY (entry a + v), 6 DISC (conf4 auto-disconnect : v / 10 + 2,
// 9 when off)
struct CfgRule { const char* win; unsigned char kind, a, b, c; short id, lo, hi; };
static const CfgRule CFG_RULES[] = {
    { "conf2win", 1, 1, 2, 0, 7, 0, 0 }, { "conf2win", 3, 3, 0, 0, 9, 0, 100 }, { "conf2win", 3, 4, 0, 0, 10, 0, 100 },
    { "conf2win", 3, 5, 0, 0, 0x37, 0, 100 }, { "conf2win", 3, 6, 0, 0, 0x38, 0, 100 }, { "conf2win", 3, 7, 0, 0, 0x39, 0, 100 },
    { "conf2win", 1, 9, 8, 0, 0x9A, 0, 0 }, { "conf2win", 1, 10, 11, 0, 0xCA, 0, 0 },
    { "conf3win", 2, 1, 2, 5, 0x13, 0, 0 }, { "conf3win", 2, 7, 8, 6, 0x3A, 0, 0 }, { "conf3win", 1, 10, 9, 0, 0x3B, 0, 0 },
    { "conf3win", 3, 11, 0, 0, 0x3C, 25, 50 }, { "conf3win", 4, 12, 13, 0, 0x99, 2, 0 }, { "conf3win", 1, 14, 15, 0, 0xA5, 0, 0 },
    { "conf6win", 3, 1, 0, 0, 0x3E, 0, 25 }, { "conf6win", 1, 2, 3, 0, 0x3F, 0, 0 }, { "conf6win", 3, 4, 0, 0, 0x40, 0, 3 },
    { "conf6win", 2, 5, 6, 11, 0x42, 0, 0 }, { "conf6win", 3, 7, 0, 0, 0x43, 0, 5 }, { "conf6win", 1, 12, 13, 0, 0x9D, 0, 0 }, { "conf6win", 1, 14, 15, 0, 0x9E, 0, 0 },
    { "conf12wi", 1, 1, 2, 0, 0xBE, 0, 0 }, { "conf12wi", 1, 3, 4, 0, 0xBF, 0, 0 }, { "conf12wi", 1, 6, 5, 0, 0xC0, 0, 0 },
    { "conf12wi", 4, 8, 7, 0, 0x99, 7, 0 }, { "conf12wi", 1, 10, 9, 0, 0xC2, 0, 0 }, { "conf12wi", 1, 12, 11, 0, 0xC3, 0, 0 }, { "conf12wi", 4, 14, 13, 0, 0x99, 6, 0 },
    { "conf13wi", 2, 1, 2, 3, 0xC9, 0, 0 }, { "conf13wi", 2, 6, 4, 5, 0xCE, 0, 0 },
    { "conf7", 1, 1, 2, 0, 0x90, 0, 0 }, { "conf7", 1, 3, 4, 0, 0x8F, 0, 0 }, { "conf7", 1, 5, 6, 0, 0x91, 0, 0 }, { "conf7", 1, 7, 8, 0, 0x8C, 0, 0 },
    { "conf7", 1, 9, 10, 0, 0x8B, 0, 0 }, { "conf7", 1, 11, 12, 0, 0x8E, 0, 0 }, { "conf7", 1, 13, 14, 0, 0x8D, 0, 0 },
    { "conf4", 1, 1, 2, 0, 0x18, 0, 0 }, { "conf4", 6, 3, 9, 0, 0x41, 0, 0 },
    { "conf5win", 2, 3, 1, 2, 0xB4, 0, 0 }, { "conf5win", 2, 6, 4, 5, 0xB5, 0, 0 }, { "conf5win", 5, 7, 14, 0, 0x12, 0, 7 }, { "conf5win", 1, 15, 16, 0, 0xA4, 0, 0 },
    { "conf5w1", 1, 1, 2, 0, 0x0E, 0, 0 }, { "conf5w1", 3, 3, 0, 0, 0x0F, 0, 20 }, { "conf5w1", 3, 4, 0, 0, 0x10, 0, 20 }, { "conf5w1", 3, 5, 0, 0, 0x9C, 0, 100 }, { "conf5w1", 3, 6, 0, 0, 0x11, 3, 30 },
    { "conf5w2", 1, 1, 2, 0, 0xB6, 0, 0 }, { "conf5w2", 3, 3, 0, 0, 0xB7, 0, 20 }, { "conf5w2", 3, 4, 0, 0, 0xB8, 0, 20 }, { "conf5w2", 3, 5, 0, 0, 0xC5, 0, 100 }, { "conf5w2", 3, 6, 0, 0, 0xC6, 3, 30 },
};
static bool cfg_screen(const char* nm) { for (size_t i = 0; i < sizeof(CFG_RULES) / sizeof(CFG_RULES[0]); ++i) if (!strcmp(CFG_RULES[i].win, nm)) return true; return false; }
// the chosen / slider values of a Config screen's shown rows ; false when a setting does not read (the client's)
static bool cfg_values(const char* nm, const NativeEntryMenu& m, NativeGenMenus& G) {
    static const char* const ASPECT[6] = { "(4:3)", "(15:9)", "(15:10)", "(16:9)", "(16:10)", "(5:4)" };
    for (int i = 0; i < 32; ++i) { G.gchosen[i] = -1; G.gfrac[i] = -1.0f; G.gval[i] = -1; G.gvalText[i][0] = 0; }
    auto row = [&](int e) { for (int i = 0; i < m.n && i < 32; ++i) if (m.entry[i] == e) return i; return -1; };
    for (size_t r = 0; r < sizeof(CFG_RULES) / sizeof(CFG_RULES[0]); ++r) {
        const CfgRule& R = CFG_RULES[r]; if (strcmp(R.win, nm)) continue;
        int v = 0; if (!cfg_setting(R.id, v)) return false;
        auto mark = [&](int chosenEntry, int e0, int e1, int e2) { const int es[3] = { e0, e1, e2 }; for (int q = 0; q < 3; ++q) { const int i = es[q] ? row(es[q]) : -1; if (i >= 0) G.gchosen[i] = es[q] == chosenEntry ? 1 : 0; } };
        if (R.kind == 1) mark(v == 0 ? R.a : R.b, R.a, R.b, 0);
        else if (R.kind == 2) mark(v == 0 ? R.a : v == 1 ? R.b : R.c, R.a, R.b, R.c);
        else if (R.kind == 4) mark(((v >> R.lo) & 1) ? R.a : R.b, R.a, R.b, 0);
        else if (R.kind == 3) { const int i = row(R.a); if (i >= 0) { const int span = R.hi - R.lo; float f = span > 0 ? (float)(v - R.lo) / (float)span : 0.0f; if (f < 0.0f) f = 0.0f; if (f > 1.0f) f = 1.0f;
            G.gfrac[i] = f; G.gval[i] = v; if (!strcmp(nm, "conf6win") && R.a == 7 && v >= 0 && v <= 5) lstrcpynA(G.gvalText[i], ASPECT[v], sizeof(G.gvalText[i])); } }
        else if (R.kind == 5) { for (int e = R.a; e <= R.b; ++e) { const int i = row(e); if (i >= 0) G.gchosen[i] = (e == R.a + v) ? 1 : 0; } }
        else if (R.kind == 6) { int ce = v <= 0 ? 9 : v / 10 + 2; if (ce < 3 || ce > 9) ce = 9; for (int e = R.a; e <= R.b; ++e) { const int i = row(e); if (i >= 0) G.gchosen[i] = e == ce ? 1 : 0; } }
    }
    return true;
}
// the GRID families drawn at the client's layout (step 3 : Config's screens)
static bool gen_grid_family(const char* nm) { return cfg_screen(nm); }   // Config's screens with their values mapped (config-screens-re s.3) ; the list screens stay the client's
// a grid's entries : the laid-out children's rects (in the window) by entry index, matched to the read menu's rows
static bool gen_grid_read(u32 o, const NativeEntryMenu& m, NativeGenMenus& G) {
    short rx[33], ry[33], rw[33], rh[33]; bool have[33]; memset(have, 0, sizeof(have));
    u32 cn = 0; safe_read(o + 0x14, &cn); int k = 0;
    for (int g = 0; valid_ptr(cn) && g < 64 && k < 32; ++g) {
        u32 cnext = 0, ch = 0; unsigned char cdead = 0; short type = -1; safe_read(cn, &cnext); safe_read(cn + 0x10, &ch); rd8(cn + 0x14, cdead);
        if (valid_ptr(ch) && !cdead && rd16(ch, type) && type == 1) {
            ++k; short r[4] = { 0 };
            if (k <= 32) { u32 st = 0; safe_read(ch + 0x10, &st); G.gst[k - 1] = st; }
            if (rd16(ch + 0x32, r[0]) && rd16(ch + 0x34, r[1]) && rd16(ch + 0x36, r[2]) && rd16(ch + 0x38, r[3])) { rx[k] = r[0]; ry[k] = r[1]; rw[k] = (short)(r[2] - r[0]); rh[k] = (short)(r[3] - r[1]); have[k] = true; }
        }
        cn = cnext;
    }
    for (int i = 0; i < m.n && i < 32; ++i) { const int e = m.entry[i]; if (e < 1 || e > 32 || !have[e]) return false; G.gx[i] = rx[e]; G.gy[i] = ry[e]; G.gw[i] = rw[e]; G.gh[i] = rh[e]; }
    {   static char seen[8][9]; static int nSeen = 0; bool known = false;     // GRIDPROBE (dev) : each grid's entries once
        for (int q = 0; q < nSeen; ++q) if (!strcmp(seen[q], m.name)) known = true;
        if (!known && nSeen < 8) { memcpy(seen[nSeen++], m.name, 9); char b[900]; int bo = 0;
            for (int i = 0; i < m.n && i < 32 && bo < 860; ++i) bo += _snprintf(b + bo, sizeof(b) - bo, " e%d %d,%d %dx%d st%X sh%d", m.entry[i], G.gx[i], G.gy[i], G.gw[i], G.gh[i], m.state[i], m.sheet[i]);
            windower::debug::log("GRIDPROBE '%s' :%s", m.name, b); } }
    return true;
}
static u32 handler_global_of(const char* name8);   // below : the client's name -> handler registry
// the PANEL lists (cfilter & co : checkboxes the capture does not see -- the client's)
static const char* const PANEL_SKIP[] = { "textcol2", 0 };   // the sample : textcol1's title (cfg_badges)
// an UNNAMED window as a PANEL from the text capture : its runs of the last frame + its entries' rects. false (the client's)
// when the capture is off / stale, fewer than 2 runs, or no entry holds a text (a list drawn another way : mapv3)
static bool gen_panel_read(u32 o, const NativeEntryMenu& m, NativeGenMenus::Panel& P) {
    for (int i = 0; PANEL_SKIP[i]; ++i) if (!strncmp(m.name, PANEL_SKIP[i], strlen(PANEL_SKIP[i]))) return false;
    // the last good read of each open panel : the client stops drawing a window another one covers (quest00 under its
    // list, live 2026-11-21) -- its content stays what it last wrote, while the window is open
    static struct { u32 o; NativeGenMenus::Panel P; } cache[4]; static int cacheNext = 0;
    const CapRun* R = 0; const int nr = text_capture(o, R);
    if (nr < 2) {
        for (int i = 0; i < 4; ++i) if (cache[i].o == o && !strcmp(cache[i].P.name, m.name)) {
            P = cache[i].P; P.cursor = m.cursor; P.rx0 = m.rx0; P.ry0 = m.ry0; P.rx1 = m.rx1; P.ry1 = m.ry1; P.uiW = m.uiW; P.uiH = m.uiH; return true; }
        return false;
    }
    short wx = 0, wy = 0; if (!rd16(o + OBJ_RECT, wx) || !rd16(o + OBJ_RECT + 2, wy)) return false;
    memset(&P, 0, sizeof(P));
    u32 cn = 0; safe_read(o + 0x14, &cn); int k = 0;
    for (int g = 0; valid_ptr(cn) && g < 64 && k < 32; ++g) {
        u32 cnext = 0, ch = 0; unsigned char cdead = 0; short type = -1; safe_read(cn, &cnext); safe_read(cn + 0x10, &ch); rd8(cn + 0x14, cdead);
        if (valid_ptr(ch) && !cdead && rd16(ch, type) && type == 1) { short r[4] = { 0 }; u32 st = 0; safe_read(ch + 0x10, &st);
            if (rd16(ch + 0x32, r[0]) && rd16(ch + 0x34, r[1]) && rd16(ch + 0x36, r[2]) && rd16(ch + 0x38, r[3])) {
                P.entry[P.n] = (unsigned char)(k + 1); P.st[P.n] = st; P.ex0[P.n] = r[0]; P.ey0[P.n] = r[1]; P.ex1[P.n] = r[2]; P.ey1[P.n] = r[3]; ++P.n; } ++k; }
        cn = cnext;
    }
    for (int j = 0; j < nr && j < 40; ++j) { NativeGenMenus::Panel::Run& U = P.run[P.nr++]; U.x = (short)(R[j].x - wx); int ry = R[j].y - wy;
        if (ry < -HIDE_DY / 2) ry += HIDE_DY; else if (ry > HIDE_DY / 2) ry -= HIDE_DY;   // some texts keep the origin cached before the park (quest00's rows, live 2026-11-21)
        U.y = (short)ry; U.col = R[j].col; memcpy(U.s, R[j].s, sizeof(U.s)); }
    // which run is which entry's : the client does NOT always write a row inside its entry's rect (quest00 : "Current" at
    // y 13, its entry at 31-49, live 2026-11-21). The rows' texts are the leftmost text of their line in the entries'
    // column, top to bottom : as many as the shown entries -> one each in order ; one more -> the top one is the title ;
    // otherwise the nearest entry by y (within 20 px)
    {   int ve[32], nv = 0; short minX = 32767;
        for (int e = 0; e < P.n; ++e) if (P.st[e] != 0x10) { ve[nv++] = e; if (P.ex0[e] < minX) minX = P.ex0[e]; }
        for (int a = 1; a < nv; ++a) for (int b2 = a; b2 > 0 && P.ey0[ve[b2]] < P.ey0[ve[b2 - 1]]; --b2) { const int t = ve[b2]; ve[b2] = ve[b2 - 1]; ve[b2 - 1] = t; }
        int cand[40], nc = 0;
        for (int j = 0; j < P.nr; ++j) { const NativeGenMenus::Panel::Run& U = P.run[j]; if (U.x < minX - 2 || (U.col & 0x01000000u)) continue;
            bool leftmost = true; for (int q = 0; q < P.nr; ++q) if (q != j && abs(P.run[q].y - U.y) <= 6 && P.run[q].x < U.x) leftmost = false;
            if (leftmost) cand[nc++] = j; }
        for (int a = 1; a < nc; ++a) for (int b2 = a; b2 > 0 && P.run[cand[b2]].y < P.run[cand[b2 - 1]].y; --b2) { const int t = cand[b2]; cand[b2] = cand[b2 - 1]; cand[b2 - 1] = t; }
        P.titleRun = -2;
        if (nv && (nc == nv || nc == nv + 1)) {
            const int off = nc - nv; P.titleRun = off ? cand[0] : -1;
            for (int i = 0; i < nv; ++i) P.run[cand[i + off]].ent = P.entry[ve[i]];
        } else for (int j = 0; j < P.nr; ++j) { NativeGenMenus::Panel::Run& U = P.run[j]; if (U.x < minX - 2 || (U.col & 0x01000000u)) continue;
            int best = -1, bd = 21; for (int i = 0; i < nv; ++i) { const int d = abs(U.y - (P.ey0[ve[i]] + P.ey1[ve[i]]) / 2); if (d < bd) { bd = d; best = ve[i]; } }
            if (best >= 0) U.ent = P.entry[best]; }
        // a value beside a row (same line, to its right) is that row's ; a right-aligned value on the line just under a row
        // too (the RoE objectives' "77/200", live 2026-11-21)
        for (int j = 0; j < P.nr; ++j) if (!P.run[j].ent) for (int q = 0; q < P.nr; ++q) if (P.run[q].ent && abs(P.run[q].y - P.run[j].y) <= 6 && P.run[q].x < P.run[j].x) { P.run[j].ent = P.run[q].ent; break; }
        for (int j = 0; j < P.nr; ++j) if (!P.run[j].ent && (P.run[j].col & 0x01000000u)) {
            int best = -1, bd = 23; for (int q = 0; q < P.nr; ++q) if (P.run[q].ent && !(P.run[q].col & 0x01000000u)) { const int d = P.run[j].y - P.run[q].y; if (d > 6 && d < bd) { bd = d; best = q; } }
            if (best >= 0) P.run[j].ent = P.run[best].ent; }
        bool any = false; for (int j = 0; j < P.nr; ++j) if (P.run[j].ent) any = true;
        if (!any) return false;
    }
    P.lcount = -1;
    {   static u32 refF5 = 0; if (!refF5) { const u32 hg = handler_global_of("quest00"); u32 hh = 0, vt = 0; if (hg && safe_read(hg, &hh) && valid_ptr(hh) && safe_read(hh, &vt) && valid_ptr(vt)) safe_read(vt + 0x14, &refF5); }
        u32 hh = 0, vt = 0, f5 = 0, c = 0, t = 0, v = 0, cu = 0;
        if (refF5 && safe_read(o + OBJ_HANDLER, &hh) && valid_ptr(hh) && safe_read(hh, &vt) && valid_ptr(vt) && safe_read(vt + 0x14, &f5) && f5 == refF5
            && safe_read(hh + 0x40, &c) && safe_read(hh + 0x38, &t) && safe_read(hh + 0x48, &v) && safe_read(hh + 0x30, &cu) && c < 1000 && t <= c && v < 64) {
            P.lcount = (int)c; P.ltop = (int)t; P.lvis = (int)v; P.lcur = (int)cu; }
    }
    memcpy(P.name, m.name, 9); P.cursor = m.cursor; P.rx0 = m.rx0; P.ry0 = m.ry0; P.rx1 = m.rx1; P.ry1 = m.ry1; P.uiW = m.uiW; P.uiH = m.uiH;
    {   // PANELPROBE (dev, 2026-11-21) : on a cursor change, the cursor id, each entry child (order, +0x3A, rect), the pink run
        static char pn[9] = ""; static int pc = -99, said = 0;
        if ((strcmp(pn, m.name) || pc != m.cursor) && said < 80) { ++said; memcpy(pn, m.name, 9); pc = m.cursor;
            char b[900]; int bo = 0; b[0] = 0; u32 c2 = 0; safe_read(o + 0x14, &c2); int kk = 0;
            for (int g = 0; valid_ptr(c2) && g < 64 && bo < 820; ++g) { u32 nx = 0, ch = 0; unsigned char dd = 0; short ty = -1; safe_read(c2, &nx); safe_read(c2 + 0x10, &ch); rd8(c2 + 0x14, dd);
                if (valid_ptr(ch) && !dd && rd16(ch, ty) && ty == 1) { short id = 0, r0 = 0, r1 = 0, r2 = 0, r3 = 0; u32 st = 0; rd16(ch + 0x3A, id); rd16(ch + 0x32, r0); rd16(ch + 0x34, r1); rd16(ch + 0x36, r2); rd16(ch + 0x38, r3); safe_read(ch + 0x10, &st);
                    bo += _snprintf(b + bo, sizeof(b) - bo, " [k%d id%d %d,%d-%d,%d s%X]", ++kk, id, r0, r1, r2, r3, st); }
                c2 = nx; }
            const char* pk = ""; for (int j = 0; j < P.nr; ++j) if ((P.run[j].col & 0xFFFFFF) == 0x803040) { pk = P.run[j].s; break; }
            windower::debug::log("PANELPROBE '%s' cursor %d (pink '%s') children :%s", m.name, m.cursor, pk, b); }
    }
    {   int c = -1; for (int i = 0; i < 4; ++i) if (cache[i].o == o) c = i; if (c < 0) { c = cacheNext; cacheNext = (cacheNext + 1) & 3; }
        cache[c].o = o; cache[c].P = P; }
    return true;
}
// ---- the RGB editor (textcol3) : read while open ; false values = the client's window (never a half-read editor)
const NativeRgbEdit& native_rgb_edit() { return g_rgbEd; }
const NativeGauges& native_gauges() { return g_gauges; }
static void gauges_poll(bool on, u32 mgr) {
    NativeGauges G; memset(&G, 0, sizeof(G)); G.castPct = g_gauges.castPct;
    u32 wh = 0;
    if (on && mgr && safe_read(mgr + 0x80, &wh)) {
        G.uiW = (short)(wh & 0xFFFF); G.uiH = (short)(wh >> 16);
        if (G.uiW >= 320 && G.uiH >= 240 && G.uiW <= 8000 && G.uiH <= 8000) {
            const char* names[2] = { "casttime", "gaugewin" };
            for (int w = 0; w < 2; ++w) { const u32 o = win_named(mgr, names[w]); if (!o) continue;
                short r[4] = { 0 }; if (!rd16(o + OBJ_RECT, r[0]) || !rd16(o + OBJ_RECT + 2, r[1]) || !rd16(o + OBJ_RECT + 4, r[2]) || !rd16(o + OBJ_RECT + 6, r[3])) continue;
                while (r[1] >= G.uiH) { r[1] = (short)(r[1] - HIDE_DY); r[3] = (short)(r[3] - HIDE_DY); }
                G.rx0 = r[0]; G.ry0 = r[1]; G.rx1 = r[2]; G.ry1 = r[3];
                if (w == 0) { G.cast = true; const CapRun* R = 0; const int nr = text_capture(o, R);
                    for (int j = 0; j < nr; ++j) { const char* t = R[j].s; while (*t && (*t < '0' || *t > '9')) ++t; if (*t) { const int v = atoi(t); if (v >= 0 && v <= 100) G.castPct = v; break; } } }
                else G.gauge = true; }
        }
    }
    if (!G.cast) G.castPct = 0;
    // the DECISION, once per change (2026-11-28, Gab : the client's gauges hidden, ours never drawn -- and no "gauges" line
    // in his whole session) : is the poll on at all, does the manager give a UI size, is either window there
    {   static int s_st = -1;
        const int st = !on ? 0 : !mgr ? 1 : !(G.uiW >= 320 && G.uiH >= 240 && G.uiW <= 8000 && G.uiH <= 8000) ? 2 : 3;
        if (st != s_st) { s_st = st;
            static const char* W[4] = { "off (Game UI : the party box is not AioHUD's, or nothing to do)", "on, NO window manager", "on, the UI size is out of range", "on, watching 'casttime' / 'gaugewin'" };
            windower::debug::log("NATIVEUI gauges poll : %s (ui %dx%d)", W[st], (int)G.uiW, (int)G.uiH); } }
    static bool wasC = false, wasG = false;
    if (G.cast != wasC || G.gauge != wasG) { wasC = G.cast; wasG = G.gauge; windower::debug::log("NATIVEUI gauges : cast %d (%d pct), HP/MP/TP %d -- AioHUD draws them", G.cast ? 1 : 0, G.castPct, G.gauge ? 1 : 0); }
    g_gauges = G;
}
static void rgb_poll(bool on, u32 mgr) {
    NativeRgbEdit E; memset(&E, 0, sizeof(E));
    if (on && mgr && win_named(mgr, "textcol3")) {
        const char* one[2] = { "textcol3", 0 }; NativeEntryMenu m; u32 o = 0, hd = 0, ch = 0; unsigned char c[3] = { 0 };
        if (entry_read(one, m, &o) == 1 && valid_ptr(o) && safe_read(o + OBJ_HANDLER, &hd) && valid_ptr(hd) && rdblk(hd + 0x3C, c, 3) && safe_read(hd + 0x14, &ch) && ch <= 3
            && m.uiW >= 320 && m.uiH >= 240) {
            u32 focus = 0; const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focus);
            E.open = true; E.focused = focus == o; E.cursor = m.cursor; E.held = (int)ch; for (int i = 0; i < 3; ++i) E.rgb[i] = c[i];
            E.rx0 = m.rx0; E.ry0 = m.ry0; E.rx1 = m.rx1; E.ry1 = m.ry1; E.uiW = m.uiW; E.uiH = m.uiH;
            while (E.ry0 >= E.uiH) { E.ry0 = (short)(E.ry0 - HIDE_DY); E.ry1 = (short)(E.ry1 - HIDE_DY); }
            lstrcpynA(E.title, g_tcTitle, sizeof(E.title));               // the row's title, read while the list was alone
        }
        static int said = 0; if (said < 3) { ++said; windower::debug::log("NATIVEUI RGB editor : %s (R %d G %d B %d, cursor %d)", E.open ? "read -- AioHUD draws it" : "NOT read -- the client's", E.rgb[0], E.rgb[1], E.rgb[2], E.cursor); }
    }
    g_rgbEd = E;
}
// ---- Config's LIST screens as panels (2026-11-28, docs/notes/config-screens-re-2026-11-21.md s.3 : Log Settings, Font Colors) : the rows are the
// captured texts (the panel reader) ; each entry's STATE is read from the screen's handler here -- false (the client's
// window) when a screen of this family does not read, never a list without its states
static bool cfg_badges(u32 mgr, u32 o, NativeGenMenus::Panel& P) {
    const char* nm = P.name;
    const bool ls = !strcmp(nm, "conf11s"), t1 = !strcmp(nm, "textcol1"), t3 = !strcmp(nm, "textcol3");   // (cfilter / fxfilter : their own module)
    if (!ls && !t1 && !t3) return true;                                // not one of them : nothing to add
    u32 hd = 0; if (!safe_read(o + OBJ_HANDLER, &hd) || !valid_ptr(hd)) return false;
    const u32 ON = 0xFF9CE27Au, OFFC = 0xFF7D8A9Cu;
    auto put = [&](int e, const char* w, unsigned c) { if (e >= 1 && e <= 32) { lstrcpynA(P.badge[e - 1], w, sizeof(P.badge[0])); P.bcol[e - 1] = c; } };
    static int said[3] = { 0 }; const int si = ls ? 0 : t1 ? 1 : 2;
    bool ok = false;
    if (ls) {                                                          // conf11s : 14 rows {label, bit} ; window 1 / 2's 64-bit mask
        u32 tab = 0, win = 0, m0 = 0, m1 = 0;
        if (safe_read(hd + 0x3C, &tab) && valid_ptr(tab) && safe_read(hd + 0x34, &win) && win <= 1
            && safe_read(hd + (win ? 0x2C : 0x24), &m0) && safe_read(hd + (win ? 0x30 : 0x28), &m1)) {
            ok = true;
            for (int r = 0; r < 14; ++r) { int lab = 0; u32 bit = 0; if (!safe_read(tab + r * 8, (u32*)&lab) || !safe_read(tab + r * 8 + 4, &bit)) { ok = false; break; }
                if (lab == -1) continue; if (bit > 63) { ok = false; break; }
                const bool on = bit < 32 ? ((m0 >> bit) & 1) : ((m1 >> (bit - 32)) & 1);
                put(r + 1, on ? "ON" : "OFF", on ? ON : OFFC); }
            if (ok) _snprintf(P.ttl, sizeof(P.ttl), "%s %d", "Log Settings : Window", (int)win + 1);
            // its rows' texts by HEIGHT to entries 1..14 : the window arrows (15 / 16, at the top) caught the first row
            // (measured 2026-11-28 : r0 'HP/MP others recover' y20 -> e15 y8)
            if (ok) for (int j = 0; j < P.nr; ++j) { int best = 0, bd = 7;
                for (int i = 0; i < P.n; ++i) if (P.entry[i] >= 1 && P.entry[i] <= 14) { const int d = abs(P.run[j].y - P.ey0[i]); if (d < bd) { bd = d; best = P.entry[i]; } }
                P.run[j].ent = (unsigned char)best; }
        }
    } else if (t1) {                                                   // textcol1 : 16-B rows {label, sample, colour copy, setting id}
        u32 tab = 0, top = 0, cnt = 0;
        if (safe_read(hd + 0x18, &tab) && valid_ptr(tab) && safe_read(hd + 0x28, &top) && safe_read(hd + 0x2C, &cnt) && cnt <= 32 && top <= cnt) {
            ok = true;
            for (int e = 1; e <= 11; ++e) { const u32 r = top + (u32)e - 1; if (r >= cnt) break;
                u32 copy = 0, id = 0; if (!safe_read(tab + r * 16 + 8, &copy) || !safe_read(tab + r * 16 + 12, &id)) { ok = false; break; }
                int v = 0; const u32 col = (id < 0xD0 && cfg_setting((int)id, v)) ? (u32)v : copy;
                put(e, "Abc", 0xFF000000u | (col & 0x00FFFFFFu)); }
            // the title + sample : textcol2's own texts (that window stays parked with this one)
            if (const u32 o2 = win_named(mgr, "textcol2")) { const CapRun* R = 0; const int nr = text_capture(o2, R); if (nr >= 1 && !g_rgbEd.open) { const char* t = R[0].s; while (*t == '>' || *t == ' ') ++t; lstrcpynA(g_tcTitle, t, sizeof(g_tcTitle)); } }   // (the client's ">>" pointer off)
            lstrcpynA(P.ttl, g_tcTitle, sizeof(P.ttl));
        }
    } else if (t3) {                                                   // textcol3 : the RGB editor -- R / G / B (0..255), OK, Cancel
        unsigned char rgb[3] = { 0 };
        if (rdblk(hd + 0x3C, rgb, 3)) { ok = true; char v[8];
            for (int c = 0; c < 3; ++c) { sprintf(v, "%d", rgb[c]); put(c + 1, v, c == 0 ? 0xFFFF8A8Au : c == 1 ? 0xFF8AE28Au : 0xFF8AB4FFu); }
            _snprintf(P.ttl, sizeof(P.ttl), "%s", "Color"); }
    }
    if (said[si] < 2) { ++said[si]; windower::debug::log("NATIVEUI config list '%s' : states %s -- %s", nm, ok ? "read" : "NOT read", ok ? "AioHUD draws it" : "the client's"); }
    {   static int saidM = 0;                                          // the mapping, measured (bounded) : entries' ids / y, runs' entry / y
        if (ok && saidM < 6) { ++saidM; char b[900]; int bo = 0;
            for (int i = 0; i < P.n && bo < 400; ++i) bo += _snprintf(b + bo, sizeof(b) - bo, " e%d y%d s%X", P.entry[i], P.ey0[i], P.st[i]);
            bo += _snprintf(b + bo, sizeof(b) - bo, " |");
            for (int j = 0; j < P.nr && bo < 860; ++j) bo += _snprintf(b + bo, sizeof(b) - bo, " r%d:e%d y%d", j, P.run[j].ent, P.run[j].y);
            windower::debug::log("NATIVEUI config list '%s' map :%s", nm, b); } }
    return ok;
}
// CAPPROBE (dev, 2026-11-21) : a window's captured runs + its entry rects, once per window name -- the attribution checked live
static void cap_probe(u32 o, const char* nm, const NativeEntryMenu& m) {
    static char seen[24][9]; static int seenN[24], seenK[24], nSeen = 0;
    const CapRun* R = 0; const int nr = text_capture(o, R); if (nr <= 0) return;
    int q = -1; for (int i = 0; i < nSeen; ++i) if (!strcmp(seen[i], nm)) q = i;
    if (q >= 0 && (nr <= seenN[q] || seenK[q] >= 3)) return;
    if (q < 0) { if (nSeen >= 24) return; q = nSeen++; memcpy(seen[q], nm, 9); seenK[q] = 0; }
    seenN[q] = nr; ++seenK[q];
    short wx = 0, wy = 0; rd16(o + OBJ_RECT, wx); rd16(o + OBJ_RECT + 2, wy);
    char b[1500]; int bo = 0; b[0] = 0;
    for (int j = 0; j < nr && bo < 1400; ++j) bo += _snprintf(b + bo, sizeof(b) - bo, " [%d,%d %08X '%s']", R[j].x - wx, R[j].y - wy, R[j].col, R[j].s);
    windower::debug::log("CAPPROBE '%s' win %d,%d, %d entries, %d runs :%s", nm, wx, wy, m.n, nr, b);
}
static void miss_read(u32 o, u32 focusObj);   // below (Missions as data)
static void journal_read(u32 o, u32 focusObj);   // below (the journal as data)
extern NativeJournal g_jrn;
extern NativeMissions g_miss;
void gen_poll(bool on, u32 mgr, int hide) {
    NativeGenMenus G; memset(&G, 0, sizeof(G));
    if (!on || !mgr) { g_gen = G; return; }
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) { g_gen = G; return; }
    const int uiH = (short)(wh >> 16); if (uiH < 240 || uiH > 8000) { g_gen = G; return; }
    static char seen[160][9]; static int nSeen = 0, lines = 0; bool missSeen = false, jrSeen = false;
    u32 focusObj = 0; { const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focusObj); }
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9]; short r[4] = { 0 };
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (dead || !valid_ptr(o) || !safe_read(o + OBJ_DEF, &def) || !valid_ptr(def) || !rdname(def, nm) || !rd8(o + OBJ_CLOSING, cl) || cl || !nm[0]) { node = next; continue; }
        if (!gen_candidate(nm, hide) || !rd16(o + OBJ_RECT + 2, r[1])) { node = next; continue; }
        bool wasOurs = gen_learned(nm) || (g_gen.grid && !strcmp(g_gen.gm.name, nm)) || (g_gen.list && !strcmp(g_gen.listName, nm));   // parked by US (last frame, or at birth) : still ours
        for (int i = 0; i < g_gen.n; ++i) if (!strcmp(g_gen.m[i].name, nm)) wasOurs = true;
        for (int i = 0; i < g_gen.np; ++i) if (!strcmp(g_gen.p[i].name, nm)) wasOurs = true;
        if (r[1] >= uiH + HIDE_DY / 2 && !wasOurs) { node = next; continue; }   // parked by its parent (not by us) : not shown
        // classify
        const char* one[2] = { nm, 0 }; NativeEntryMenu m; u32 mo = 0;
        const int er = entry_read(one, m, &mo);
        int cls = 0; int cols = 0; bool named = false; char help[16][72]; memset(help, 0, sizeof(help));
        if (er == 1 && mo == o && m.n >= 1) {
            cols = gen_columns(o); named = true;
            for (int i = 0; i < m.n && i < 16; ++i) { def_help(o, m.entry[i], help[i], sizeof(help[i])); if (!m.label[i][0] && !help[i][0]) named = false; }
            cls = (cols == 1 && named && m.n <= 16) ? 1 : 2;              // 1 : drawn ; 2 : an entry window kept the client's
            cap_probe(o, nm, m);
            if (!strcmp(nm, "miss00")) { missSeen = true; miss_read(o, focusObj); }
            if (!strcmp(nm, "quest01")) { jrSeen = true; journal_read(o, focusObj); }   // the journal : the whole list as data (journal_draw when verified)   // Missions : the whole list as data (drawn by missions_draw when verified)
            // unnamed entries that ARE a text list's rows (msglist, 2026-11-26 : "an entry menu with unnamed entries") : the list reader
            { TextList T2; if (cls == 2 && !named && tl_find(mgr, nm, T2)) cls = 3; }
            if (cls == 2 && !named && !gen_grid_family(nm) && G.np < 2 && gen_panel_read(o, m, G.p[G.np]) && cfg_badges(mgr, o, G.p[G.np])) {   // a PANEL from the text capture
                NativeGenMenus::Panel& P = G.p[G.np++]; P.focused = focusObj == o;
                while (P.ry0 >= uiH) { P.ry0 = (short)(P.ry0 - HIDE_DY); P.ry1 = (short)(P.ry1 - HIDE_DY); }
                cls = 5; }
        } else { TextList T; cls = tl_find(mgr, nm, T) ? 3 : 4; }       // 3 : a TEXT LIST (step 2) ; 4 : another window
        bool known = false; for (int i = 0; i < nSeen; ++i) if (!strcmp(seen[i], nm)) known = true;
        if (!known && lines < 200) {                                     // the CENSUS : each window once, with what it is
            if (nSeen < 160) memcpy(seen[nSeen++], nm, 9);
            short rr[4] = { 0 }; for (int k = 0; k < 4; ++k) rd16(o + OBJ_RECT + 2 * k, rr[k]);
            char b[900]; int bo = 0; b[0] = 0;
            if (cls <= 2) for (int i = 0; i < m.n && i < 16 && bo < 840; ++i) bo += _snprintf(b + bo, sizeof(b) - bo, " %d:'%s'/'%s'", m.entry[i], m.label[i], help[i]);
            else if (cls == 3) { TextList T; if (tl_find(mgr, nm, T)) { u32 rows = 0; unsigned char rw[0x54] = { 0 };
                if (safe_read(T.h + 0x38, &rows) && T.count > 0 && valid_ptr(rows)) rdblk(rows, rw, sizeof(rw));
                bo += _snprintf(b, sizeof(b), " count %d vis %d ; row 0 cell types %02X %02X %02X %02X %02X %02X %02X %02X", T.count, T.vis, rw[0], rw[1], rw[2], rw[3], rw[4], rw[5], rw[6], rw[7]); } }
            ++lines;
            windower::debug::log("NATIVEUI generic : '%s' rect %d,%d-%d,%d -- %s%s", nm, rr[0], rr[1], rr[2], rr[3],
                cls == 1 ? "an entry menu : AioHUD draws it ;" : cls == 2 ? (gen_grid_family(nm) ? "a GRID : AioHUD draws it at the client's layout ;" : cols != 1 ? "an entry GRID (not one column) : the client's ;" : "an entry menu with unnamed entries : the client's ;")
                : cls == 3 ? "a TEXT LIST : read by its cell types ;" : cls == 5 ? "a PANEL (the text capture) : AioHUD draws it at the client's layout ;" : "another kind : the client's", b);
        }
        if (cls == 1 && G.n < GEN_MENUS) {
            while (m.ry0 >= uiH) { m.ry0 = (short)(m.ry0 - HIDE_DY); m.ry1 = (short)(m.ry1 - HIDE_DY); }
            memcpy(G.help[G.n], help, sizeof(G.help[G.n])); G.m[G.n++] = m;
        }
        bool drawnNow = cls == 1 || cls == 5;
        // a list a MODULE draws (the search results : Party / Unity / Search / Linkshell) is not ours twice (2026-11-27,
        // the UI audit : the generic list drew an empty box over Party's member list while it loaded)
        const bool modList = g_search.open && !strcmp(nm, g_search.ctx == 2 ? "levelsyn" : g_search.ctx == 4 ? "link12" : "scresult");
        if (cls == 3 && !modList && (!G.list || focusObj == o) && gen_list_read(mgr, nm, focusObj, G)) drawnNow = true;
        if (cls == 2 && gen_grid_family(nm) && (!G.grid || focusObj == o) && gen_grid_read(o, m, G) && cfg_values(nm, m, G)) {
            while (m.ry0 >= uiH) { m.ry0 = (short)(m.ry0 - HIDE_DY); m.ry1 = (short)(m.ry1 - HIDE_DY); }
            G.grid = true; G.gridFocused = focusObj == o; G.gm = m; drawnNow = true;
            static char sN[9] = ""; static char sSt[200] = ""; static int said = 0;    // the states, logged on change : which one marks the CHOSEN option
            char st[200]; int so = 0; for (int i = 0; i < m.n && i < 16 && so < 190; ++i) so += _snprintf(st + so, sizeof(st) - so, " %d:%X", m.entry[i], G.gst[m.entry[i] - 1]); st[so < 199 ? so : 199] = 0;
            if ((strcmp(sN, nm) || strcmp(sSt, st)) && said < 60) { ++said; memcpy(sN, nm, 9); lstrcpynA(sSt, st, sizeof(sSt));
                windower::debug::log("NATIVEUI generic : grid '%s' (cursor %d) -- entry states %s ; entry 1 at %d,%d %dx%d", nm, m.cursor, st, G.gx[0], G.gy[0], G.gw[0], G.gh[0]); }
        }
        // learn what is drawn ; a learned window present and not drawn for 5 s : refused (rule 10)
        {   static char badN[8][9]; static DWORD badMs[8];                  // (5 s, not 30 polls : a list that loads its rows, live 2026-11-21)
            if (drawnNow) { gen_learn(nm); for (int q = 0; q < 8; ++q) if (!strcmp(badN[q], nm)) badMs[q] = 0; }
            else if (gen_learned(nm)) { int q = 0; while (q < 8 && strcmp(badN[q], nm) && badN[q][0]) ++q; if (q == 8) q = 0;
                const DWORD t = GetTickCount();
                if (strcmp(badN[q], nm)) { memcpy(badN[q], nm, 9); badMs[q] = 0; }
                if (!badMs[q]) badMs[q] = t; else if (t - badMs[q] >= 5000) { gen_refuse(nm); badMs[q] = 0; } }
        }
        node = next;
    }
    if (!missSeen) g_miss.open = g_miss.ok = false;
    if (!jrSeen) g_jrn.open = g_jrn.ok = false;
    g_gen = G; g_genListUp = G.list && G.anyItem;
    {   static char was[9] = ""; static int said = 0;                     // the generic list : which one, logged on change
        if (strcmp(was, G.list ? G.listName : "") && said < 30) { ++said; lstrcpynA(was, G.list ? G.listName : "", 9);
            if (G.list) windower::debug::log("NATIVEUI generic : list '%s' -- AioHUD draws it (%d rows ; row 0 item %u text '%s' count %d price %d)", G.listName, G.ln, G.lrow[0].item, G.lrow[0].text, G.lrow[0].count, G.lrow[0].price); } }
}
const NativeGenMenus& native_gen_menus() { return g_gen; }

// ---- the client's NAME -> HANDLER registry (FUN_0549F240's table : { char name[0x20] ; u32 &handler_global ; 8 B }) ----
static u32 handler_global_of(const char* name8) {
    static u32 table = 0; static int tries = 0; static DWORD next = 0;
    if (!table) {
        if (tries >= 20 || (int)(GetTickCount() - next) < 0) return 0;
        ++tries; next = GetTickCount() + 5000;
        const u32 a = aob_masked("A0 ?? ?? ?? ?? 53 56 57 33 FF 84 C0 74 ?? 8B 5C 24 10 B8 ?? ?? ?? ?? 8B F0 6A 10 53 50 E8 ?? ?? ?? ?? 83 C4 0C 85 C0 74 ?? 8A 4E 2C 83 C6 2C");
        u32 t1 = 0, t2 = 0;
        if (!a || !safe_read(a + 1, &t1) || !safe_read(a + 0x13, &t2) || t1 != t2 || !valid_ptr(t1)) {
            if (tries == 1 || tries == 20) windower::debug::log("NATIVEUI window registry : not found (try %d)%s", tries, tries == 20 ? " -- giving up" : "");
            return 0;
        }
        table = t1; windower::debug::log("NATIVEUI window registry found (try %d)", tries);
    }
    char want[17]; memset(want, ' ', 16); want[16] = 0; memcpy(want, "menu", 4);
    for (int i = 0; i < 8 && name8[i]; ++i) want[8 + i] = name8[i];
    for (int i = 0; i < 400; ++i) {
        char nm[17] = { 0 }; if (!rdblk(table + i * 0x2C, (unsigned char*)nm, 16) || !nm[0]) return 0;
        if (!memcmp(nm, want, 16)) { u32 g = 0; return safe_read(table + i * 0x2C + 0x20, &g) && valid_ptr(g) ? g : 0; }
    }
    return 0;
}
// ---- MISSIONS as data. Category c's name table : T = &miss00's handler global - 0x8E8 + c * 0x94 (Nov RVAs 0x668C48 /
// 0x669530, the same .data block) ; its title : *(&global - 0x3C + c * 4). NOT trusted : a decoded name must equal the
// client's own text this frame (the capture) before AioHUD draws the list from them.
NativeMissions g_miss;
static bool miss_name(u32 hg, int cat, int idx, char* out, int cap, signed char& depth) {
    out[0] = 0; depth = 0; if (cat < 0 || cat > 14 || idx < 0) return false;
    const u32 T = hg - 0x8E8 + (u32)cat * 0x94; u32 cnt = 0, arr = 0, base = 0, off = 0;
    if (!safe_read(T + 0x0C, &cnt) || cnt > 4000 || (u32)idx >= cnt || !safe_read(T + 0x18, &arr) || !valid_ptr(arr)
        || !safe_read(T + 0x1C, &base) || !safe_read(arr + idx * 4, &off)) return false;
    char raw[96] = { 0 }; if (!rdblk(base + off, (unsigned char*)raw, sizeof(raw) - 1)) return false;
    const char* p = raw; while (*p == '_' && depth < 8) { ++p; ++depth; }
    cap_clean(p, 0, out, cap); return out[0] != 0;
}
// a d_msg entry's field k (type 0 = text) -- the mission DATs' records are [id, name, orders]
static const char* dmsg_field(Dmsg& D, unsigned i, unsigned k) {
    if (!dmsg_ready(D) || i >= D.n) return 0;
    const unsigned char* body = D.buf + D.hs; const unsigned blen = D.size - D.hs;
    unsigned base = 0, len = 0;
    if (D.toc) { if ((unsigned long long)i * 8 + 8 > blen) return 0; unsigned off = 0; memcpy(&off, body + i * 8, 4); memcpy(&len, body + i * 8 + 4, 4); base = D.toc + off; }
    else { base = i * D.esz; len = D.esz; }
    if (base >= blen || len < 12 || len > blen - base) return 0;
    const unsigned char* e = body + base; unsigned cnt = 0; memcpy(&cnt, e, 4);
    if (k >= cnt || 4 + k * 8 + 8 > len) return 0;
    unsigned fo = 0, ft = 0; memcpy(&fo, e + 4 + k * 8, 4); memcpy(&ft, e + 8 + k * 8, 4);
    if (ft != 0 || fo + 0x1C >= len) return 0;
    for (unsigned q = fo + 0x1C; q < len; ++q) if (!e[q]) return (const char*)e + fo + 0x1C;
    return 0;
}
// the mission DATs (EN), by miss00 category (quest-lists-re-2026-11-21.md section 6) ; other languages : the name only
static Dmsg g_mdm[15] = {
    { 55715 }, { 55716 }, { 55717 }, { 55718 }, { 55719 }, { 55720 }, { 55721 }, { 55724 }, { 55723 }, { 55738 }, { 55741 }, { 55742 }, { 55735 }, { 55736 }, { 55737 } };
// the client's text -> plain : 0x0A a line break, its 2-byte escapes (0x1E / 0x1F / 0x7F + a byte) dropped, the rest printable
static void miss_text(const char* s, char* out, int cap) {
    int o = 0; const unsigned char* p = (const unsigned char*)s;
    while (p && *p && o < cap - 1) {
        const unsigned char c = *p;
        if ((c == 0x1E || c == 0x1F || c == 0x7F) && p[1]) { p += 2; continue; }
        if (c == 0x0A) { if (o && out[o - 1] != '\n') out[o++] = '\n'; ++p; continue; }
        if (c >= 0x20 && c < 0x7F) out[o++] = (char)c;
        else if (c >= 0x80 && c != 0x81 && c != 0x85) out[o++] = (char)c;   // a Latin-1 accent passes ; a SJIS lead byte (JP) is never this file
        ++p;
    }
    out[o] = 0;
}
static void miss_read(u32 o, u32 focusObj) {
    NativeMissions M; memset(&M, 0, sizeof(M));
    static int bad = 0, said = 0; static bool verified = false;
    u32 h = 0, hv = 0; const u32 hg = handler_global_of("miss00");
    if (!safe_read(o + OBJ_HANDLER, &h) || !valid_ptr(h) || !hg || !safe_read(hg, &hv) || hv != h) { g_miss = M; return; }
    u32 st = 0, cat = 0, rows = 0, cnt = 0, top = 0, cur = 0, vis = 0;
    safe_read(h + 0x64, &st); safe_read(h + 0x6C, &cat); safe_read(h + 0x20, &rows); safe_read(h + 0x40, &cnt);
    safe_read(h + 0x38, &top); safe_read(h + 0x30, &cur); safe_read(h + 0x48, &vis);
    M.open = true; M.focused = focusObj == o; M.state = (int)st; M.cat = (int)cat;
    if (st == 2 && cat <= 14 && valid_ptr(rows) && cnt <= 200 && cur < cnt) {   // the DETAIL page : the validated row's mission
        u32 v = 0; safe_read(rows + cur * 8, &v); M.detailValue = (int)v; M.detailCurrent = cur == 1;
        signed char d = 0; if ((int)v >= 0) miss_name(hg, (int)cat, (int)v, M.dName, sizeof(M.dName), d);
        { u32 tp = 0; if (safe_read(hg - 0x3C + cat * 4, &tp) && valid_ptr(tp)) { char raw[64] = { 0 }; rdblk(tp, (unsigned char*)raw, 63); cap_clean(raw, 0, M.title, sizeof(M.title)); } }
        const char* t = native_client_lang() == 1 && (int)v >= 0 ? dmsg_field(g_mdm[cat], v, 2) : 0;
        if (t) miss_text(t, M.dDesc, sizeof(M.dDesc));
        const CapRun* R = 0; const int nr = text_capture(o, R);
        for (int j = 0; j < nr && !M.detailOk; ++j) if (M.dName[0] && !strcmp(M.dName, R[j].s)) M.detailOk = true;
        {   static int lv = -9, lcat = -1; static bool lok = false; static int n = 0;
            if ((lv != (int)v || lcat != (int)cat || lok != M.detailOk) && n < 40) { ++n; lv = (int)v; lcat = (int)cat; lok = M.detailOk;
                windower::debug::log("NATIVEUI missions detail : cat %d value %d '%s' (%s), orders %d chars (DAT %u%s) -- %s", (int)cat, (int)v, M.dName,
                    M.detailCurrent ? "current" : "completed", lstrlenA(M.dDesc), g_mdm[cat].id, g_mdm[cat].ok ? "" : " not read", M.detailOk ? "verified : AioHUD draws it" : nr ? "name NOT in the client's text" : "no capture yet"); } }
        g_miss = M; return;
    }
    if (st != 1 || cat > 14 || !valid_ptr(rows) || cnt < 3 || cnt > 200 || top > cnt || cur >= cnt) { g_miss = M; return; }
    M.count = (int)cnt; M.top = (int)top; M.cursor = (int)cur; M.vis = (int)vis;
    for (int i = 0; i < M.count; ++i) {
        u32 v = 0; safe_read(rows + i * 8, &v); M.row[i].value = (int)v;
        if ((int)v >= 0) miss_name(hg, (int)cat, (int)v, M.row[i].name, sizeof(M.row[i].name), M.row[i].depth);
    }
    { u32 tp = 0; if (safe_read(hg - 0x3C + cat * 4, &tp) && valid_ptr(tp)) { char raw[64] = { 0 }; rdblk(tp, (unsigned char*)raw, 63); cap_clean(raw, 0, M.title, sizeof(M.title)); } }
    const bool shape = M.row[0].value == -1 && M.row[2].value == -2;
    // the self-check + the client's own words for the headers / the empty lines (what it draws this frame)
    const CapRun* R = 0; const int nr = text_capture(o, R); bool match = false;
    for (int j = 0; j < nr; ++j) {
        for (int i = 0; i < M.count && !match; ++i) if (M.row[i].name[0] && !strcmp(M.row[i].name, R[j].s)) match = true;
        const int L = lstrlenA(R[j].s);
        if (L && R[j].s[L - 1] == ':') { if (!M.hCur[0]) lstrcpynA(M.hCur, R[j].s, sizeof(M.hCur)); else if (!M.hDone[0]) lstrcpynA(M.hDone, R[j].s, sizeof(M.hDone)); }
    }
    for (int i = 0; i < M.count; ++i) if (M.row[i].value < -2 && !M.row[i].name[0])
        for (int j = 0; j < nr; ++j) if (!strncmp(R[j].s, "No ", 3) || !strncmp(R[j].s, "Aucun", 5)) { lstrcpynA(M.row[i].name, R[j].s, sizeof(M.row[i].name)); break; }
    if (match) verified = true;
    M.ok = shape && verified;
    if (!M.ok && shape && nr > 0 && ++bad == 120 && said < 30) { ++said;
        windower::debug::log("NATIVEUI missions : the decoded names never matched the client's text (cat %d, row 3 '%s') -- the panel stays the capture's", M.cat, M.count > 3 ? M.row[3].name : ""); }
    {   static int lastCat = -1, lastCnt = -1; static bool lastOk = false;           // logged on a change of category / size / verdict
        if ((lastCat != M.cat || lastCnt != M.count || lastOk != M.ok) && said < 30) { ++said; lastCat = M.cat; lastCnt = M.count; lastOk = M.ok;
            windower::debug::log("NATIVEUI missions : cat %d '%s', %d rows (top %d, vis %d, cursor %d), current %d '%s', row 3 %d '%s' depth %d -- %s",
                M.cat, M.title, M.count, M.top, M.vis, M.cursor, M.row[1].value, M.row[1].name, M.count > 3 ? M.row[3].value : 0, M.count > 3 ? M.row[3].name : "",
                M.count > 3 ? M.row[3].depth : 0, M.ok ? "verified : AioHUD draws the whole list" : shape ? "NOT verified yet" : "unexpected rows : the capture's panel"); } }
    g_miss = M;
}
const NativeMissions& native_missions() { return g_miss; }

// ---- the JOURNAL : quest01 read as DATA (docs/notes/quest-lists-re-2026-11-21.md) ----
// Its handler H (registry "quest01") : mode +0x68 (0 current quests, 1 completed quests, 2 RoE current, 3 RoE objective
// list, 4 Vana'Bout), +0x64 0 list / 1 detail, +0x6C the quest area, rows +0x20 {u32 value ; u8} x count +0x40 (the WHOLE
// list), cursor +0x30, top +0x38, page +0x48 ; the RoE navigator +0x70 : depth u8 +0x8B, category stack u16 +0x7C[5].
// Quests : the area's name table Q (QNAME), the current / completed bitfields (QCUR / QDONE). RoE : the 64 accepted slots
// + their progress, the completion bitfield, the flags (ROE64) ; the names / rewards from the objective & category DATs.
// ok only once a decoded name equals one the client draws (the self-check), as Missions.
NativeJournal g_jrn;
namespace {
struct JrAnchors { u32 q0, qcur, qdone, roeA, roeFlags; bool ok; int tries; DWORD next; };
JrAnchors g_ja = { 0, 0, 0, 0, 0, false, 0, 0 };
bool jr_anchors() {
    if (g_ja.ok) return true;
    if (g_ja.tries >= 20 || (g_ja.tries && (int)(GetTickCount() - g_ja.next) < 0)) return false;
    ++g_ja.tries; g_ja.next = GetTickCount() + 5000;
    const u32 qn = aob_masked("8B 44 24 08 50 8B 44 24 08 8D 0C C0 8D 14 88 8D 0C 95 ?? ?? ?? ?? E8 ?? ?? ?? ?? 80 38 2B 75 01");
    const u32 qc = aob_masked("51 56 8B F1 8D 4C 24 0C 57 8B 46 6C 8B 7C 24 10 51 8D 54 24 0C 8D 0C C0 52 68 00 01 00 00 50 8D 14 88 57 8D 0C 95 ?? ?? ?? ?? E8 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 8B 4C 24 1C 8B 44 24 24 83 C4 14 85 04 8D ?? ?? ?? ??");
    const u32 qd = aob_masked("51 8B 41 6C 8D 4C 24 00 8D 54 24 08 51 8B 4C 24 0C 52 8D 14 C0 68 00 01 00 00 50 51 8D 04 90 8D 0C 85 ?? ?? ?? ?? E8 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 8B 4C 24 1C 8B 04 8D ?? ?? ?? ??");
    const u32 ra = aob_masked("8B 4C 24 0C B8 ?? ?? ?? ?? 83 C1 04 8B 11 83 C1 04 89 10 83 C0 04 3D ?? ?? ?? ?? 7C EF 8B 15 ?? ?? ?? ?? A1 ?? ?? ?? ?? 83 CA 02 85 C0 89 15 ?? ?? ?? ?? 74 02 FF D0");
    u32 q0 = 0, q0b = 0, cur = 0, done = 0, A = 0, Aend = 0, fl = 0;
    if (qn) safe_read(qn + 0x12, &q0);
    if (qc) { safe_read(qc + 0x26, &q0b); safe_read(qc + 0x43, &cur); }
    if (qd) safe_read(qd + 0x38, &done);
    if (ra) { safe_read(ra + 0x05, &A); safe_read(ra + 0x17, &Aend); safe_read(ra + 0x1F, &fl); }
    const bool okQ = valid_ptr(q0) && q0 == q0b && valid_ptr(cur) && done == cur + 0x160;   // the note's cross-checks
    const bool okR = valid_ptr(A) && Aend == A + 0x100 && valid_ptr(fl);
    if (okQ) { g_ja.q0 = q0; g_ja.qcur = cur; g_ja.qdone = done; }
    if (okR) { g_ja.roeA = A; g_ja.roeFlags = fl; }
    g_ja.ok = okQ && okR;
    if (g_ja.ok || g_ja.tries == 1 || g_ja.tries == 20)
        windower::debug::log("NATIVEUI journal anchors %s (try %d) : quests %s (name %08X, bits %08X), RoE %s%s", g_ja.ok ? "found" : "NOT found", g_ja.tries,
                             okQ ? "ok" : "MISSING", q0, cur, okR ? "ok" : "MISSING", !g_ja.ok && g_ja.tries == 20 ? " -- giving up : the journal stays the capture's panel" : "");
    return g_ja.ok;
}
// a record of an item-style DAT (RoE objectives / categories) : 0x1400 bytes at (id - lo) * 0x1400, each byte rotl 3
struct JrDat { unsigned fid; FILE* f; };
JrDat g_jd[2] = { { 0, 0 }, { 0, 0 } };
bool jr_record(int which, unsigned fid, unsigned idx, unsigned char* out) {
    JrDat& D = g_jd[which];
    if (D.fid != fid) { if (D.f) fclose(D.f); D.f = 0; D.fid = fid;
        char p[MAX_PATH]; if (dat_resolve_path(fid, p, sizeof(p))) D.f = fopen(p, "rb");
        windower::debug::log("NATIVEUI journal : RoE %s DAT %u %s", which ? "category" : "objective", fid, D.f ? "open" : "NOT opened -- names from the capture only"); }
    if (!D.f || fseek(D.f, (long)(idx * 0x1400u), SEEK_SET) || fread(out, 1, 0x1400, D.f) != 0x1400) return false;
    for (int i = 0; i < 0x1400; ++i) out[i] = (unsigned char)((out[i] << 3) | (out[i] >> 5));
    return true;
}
// string k of a record's string block (u32 count, count x {u32 offset, u32 type}, text at block + offset + 0x1C)
bool jr_str(const unsigned char* R, int block, int k, char* out, int cap) {
    out[0] = 0; u32 cnt = *(const u32*)(R + block); if (cnt > 16 || k < 0 || (u32)k >= cnt) return false;
    const u32 off = *(const u32*)(R + block + 4 + k * 8); if (block + off + 0x1C >= 0x1400) return false;
    char raw[200]; int n = 0; const unsigned char* t = R + block + off + 0x1C;
    while (n < 199 && block + off + 0x1C + n < 0x1400 && t[n]) { raw[n] = (char)t[n]; ++n; } raw[n] = 0;
    cap_clean(raw, n, out, cap); return out[0] != 0;
}
// the per-id cache : objectives 0xE000..0xEFFF, categories 0xF200..0xF5FF (read once each)
struct JrObj { unsigned char st; char name[60]; char desc[240]; int req, sparks, exp, cap, acc; bool rep; };   // st 0 unread, 1 ok, 2 failed
struct JrCat { unsigned char st; char name[48]; int n; int nk; unsigned short kid[28]; };   // kid : the children's ids (+0x08, 20 B each)
JrObj g_jo[4096]; JrCat g_jc[1024]; int g_jLang = -1; int g_jBudget = 0;
const JrObj* jr_obj(unsigned id) {
    if (id < 0xE000 || id > 0xEFFF) return 0;
    const int lang = native_client_lang(); if (lang < 0 || lang > 3) return 0;
    if (lang != g_jLang) { memset(g_jo, 0, sizeof(g_jo)); memset(g_jc, 0, sizeof(g_jc)); g_jLang = lang; }
    JrObj& O = g_jo[id - 0xE000]; if (O.st) return O.st == 1 ? &O : 0;
    if (g_jBudget <= 0) return 0; --g_jBudget;
    static const unsigned FID[4] = { 55552, 55672, 55792, 56212 }; static const int NAME[4] = { 1, 0, 8, 5 }, DESC[4] = { 2, 4, 9, 6 };
    static unsigned char R[0x1400];
    O.st = 2;
    if (!jr_record(0, FID[lang], id - 0xE000, R) || *(const u32*)R != id) return 0;
    O.rep = *(const u32*)(R + 8) != 0; O.req = *(const int*)(R + 0x0C); O.sparks = *(const int*)(R + 0x10); O.exp = *(const int*)(R + 0x14); O.cap = *(const int*)(R + 0x18); O.acc = *(const int*)(R + 0x1C);
    if (!jr_str(R, 0x20, NAME[lang], O.name, sizeof(O.name))) return 0;
    jr_str(R, 0x20, DESC[lang], O.desc, sizeof(O.desc));
    O.st = 1; return &O;
}
const JrCat* jr_cat(unsigned id) {
    if (id < 0xF200 || id > 0xF5FF) return 0;
    const int lang = native_client_lang(); if (lang < 0 || lang > 3) return 0;
    if (lang != g_jLang) { memset(g_jo, 0, sizeof(g_jo)); memset(g_jc, 0, sizeof(g_jc)); g_jLang = lang; }
    JrCat& Cc = g_jc[id - 0xF200]; if (Cc.st) return Cc.st == 1 ? &Cc : 0;
    if (g_jBudget <= 0) return 0; --g_jBudget;
    static const unsigned FID[4] = { 55553, 55673, 55793, 56213 };
    static unsigned char R[0x1400];
    Cc.st = 2;
    if (!jr_record(1, FID[lang], id - 0xF200, R) || *(const u32*)R != id) return 0;
    Cc.n = *(const unsigned short*)(R + 4);
    Cc.nk = 0; for (int i = 0; i < Cc.n && i < 28 && 8 + i * 20 + 2 <= 0x238; ++i) Cc.kid[Cc.nk++] = *(const unsigned short*)(R + 8 + i * 20);
    if (!jr_str(R, 0x238, 0, Cc.name, sizeof(Cc.name))) return 0;
    Cc.st = 1; return &Cc;
}
// a category's objectives, done / total, its sub-categories included (the DAT's tree + the live done bitfield) ;
// false while a record is not read yet (the per-poll budget) -- the caller then shows no tally this frame
bool jr_tally(unsigned id, const unsigned char* doneBits, int lvl, int& done, int& total) {
    if (lvl > 6) return true;
    const JrCat* K = jr_cat(id); if (!K) return false;
    bool all = true;
    for (int i = 0; i < K->nk; ++i) { const unsigned c = K->kid[i];
        if (c >= 0xF200 && c <= 0xF5FF) { if (c != id && !jr_tally(c, doneBits, lvl + 1, done, total)) all = false; }
        else if (c > 0xE000 && c <= 0xEFFF) { const unsigned n = c - 0xE000; ++total; if ((doneBits[n >> 3] >> (n & 7)) & 1) ++done; } }
    return all;
}
} // namespace

static void journal_read(u32 o, u32 focusObj) {
    static NativeJournal J; memset(&J, 0, sizeof(J)); g_jBudget = 80;
    static bool verified[5] = { false }; static int said = 0;
    u32 h = 0, hv = 0; const u32 hg = handler_global_of("quest01");
    if (!safe_read(o + OBJ_HANDLER, &h) || !valid_ptr(h) || !hg || !safe_read(hg, &hv) || hv != h || !jr_anchors()) { g_jrn = J; return; }
    u32 mode = 0, sub = 0, area = 0, rows = 0, cnt = 0, top = 0, cur = 0, vis = 0;
    safe_read(h + 0x68, &mode); safe_read(h + 0x64, &sub); safe_read(h + 0x6C, &area); safe_read(h + 0x20, &rows);
    safe_read(h + 0x40, &cnt); safe_read(h + 0x38, &top); safe_read(h + 0x30, &cur); safe_read(h + 0x48, &vis);
    J.open = true; J.focused = focusObj == o; J.mode = (int)mode; J.sub = (int)sub; J.area = (int)area;
    if (mode > 4 || sub != 0 || !valid_ptr(rows) || cnt > 400 || top > cnt || (cnt && cur >= cnt)) { g_jrn = J; return; }
    J.count = (int)cnt; J.top = (int)top; J.cursor = (int)cur; J.vis = (int)vis;
    if (mode == 3) { unsigned char d = 0; rd8(h + 0x8B, d); J.depth = d > 4 ? 4 : d;
        for (int i = 0; i <= J.depth; ++i) { unsigned short c = 0; rd16(h + 0x7C + 2 * i, (short&)c); const JrCat* K = jr_cat(c); lstrcpynA(J.crumb[i], K ? K->name : "", sizeof(J.crumb[i])); } }
    u32 A[64] = { 0 }; u32 flags = 0; const bool roe = mode >= 2;
    if (roe) { rdblk(g_ja.roeA, (unsigned char*)A, sizeof(A)); safe_read(g_ja.roeFlags, &flags); J.accepted = 0; for (int k = 0; k < 30; ++k) if (A[k] & 0xFFF) ++J.accepted; }
    static unsigned char doneBits[0x200]; const bool bitsOk = mode == 3 && rdblk(g_ja.roeA + 0x100, doneBits, sizeof(doneBits));   // the completion bitfield, once
    for (int k = 0; k < J.count && k < 400; ++k) {
        NativeJournal::Row& R = J.row[k]; u32 v = 0; safe_read(rows + k * 8, &v); R.value = (int)v;
        if (!roe) {                                                         // a quest : its name, done / current, repeatable
            const u32 Q = g_ja.q0 + area * 0x94; u32 n = 0, arr = 0, base = 0, off = 0, qids = 0;
            if (area > 10 || !safe_read(Q + 0x0C, &n) || v >= n || !safe_read(Q + 0x18, &arr) || !valid_ptr(arr) || !safe_read(Q + 0x1C, &base) || !safe_read(arr + v * 4, &off)) continue;
            char raw[96] = { 0 }; rdblk(base + off, (unsigned char*)raw, 95);
            const char* p = raw; if (*p == '+') { R.repeatable = true; ++p; }
            cap_clean(p, 0, R.name, sizeof(R.name));
            unsigned short qid = 0; if (safe_read(Q + 8, &qids) && valid_ptr(qids)) rd16(qids + v * 2, (short&)qid);
            u32 b = qid + area * 0x100;
            if (qid >= 0x40F && qid <= 0x415) b = 9 * 0x100 + 0x27 + (qid - 0x40F); else if (qid >= 0x417 && qid <= 0x419) b = 9 * 0x100 + 0x2F + (qid - 0x417);
            u32 wd = 0, wc = 0; safe_read(g_ja.qdone + (b >> 5) * 4, &wd); safe_read(g_ja.qcur + (b >> 5) * 4, &wc);
            R.done = (wd >> (b & 31)) & 1; R.current = ((wc >> (b & 31)) & 1) && (R.repeatable || !R.done);
        } else if (v >= 0xF200 && v <= 0xF5FF) {                           // a category (the objective list's tree)
            R.category = true; const JrCat* K = jr_cat(v); if (K) { lstrcpynA(R.name, K->name, sizeof(R.name)); R.children = K->n; }
            if (K && bitsOk) { int d = 0, t = 0; R.tallyOk = jr_tally(v, doneBits, 0, d, t); R.objDone = d; R.objTotal = t; }
        } else if (v >= 0xE000 && v <= 0xEFFF) {                           // an objective : the DAT's record + the live state
            const JrObj* O = jr_obj(v); if (O) { lstrcpynA(R.name, O->name, sizeof(R.name)); R.required = O->req; R.sparks = O->sparks; R.exp = O->exp; R.cap = O->cap; R.acc = O->acc; R.repeatable = O->rep; }
            for (int s2 = 0; s2 < 64; ++s2) if ((A[s2] & 0xFFF) == (v & 0xFFF) && (s2 < 30 || s2 >= 42)) { R.accepted = s2 < 30 || s2 == 63 || s2 == 42; R.progress = (int)(A[s2] >> 12); if (s2 == 63 || s2 == 42) R.special = true; break; }
            u32 w = 0; const u32 n = v - 0xE000; if (safe_read(g_ja.roeA + 0x100 + (n >> 3), &w)) R.done = (w & 0xFF) >> (n & 7) & 1;
            R.ready = R.accepted && R.required > 0 && R.progress >= R.required;
            R.locked = R.done && !R.repeatable;
        }
    }
    if (bitsOk) { unsigned short c = 0; rd16(h + 0x7C + 2 * J.depth, (short&)c); if (c >= 0xF200 && c <= 0xF5FF) { int d = 0, t = 0; J.catOk = jr_tally(c, doneBits, 0, d, t); J.catDone = d; J.catTotal = t; } }   // after the rows (their names first, the budget)
    // the self-check (per mode) : a decoded name equals one the client draws ; the title the client draws, kept
    const CapRun* Rr = 0; const int nr = text_capture(o, Rr); bool match = false; int topY = 9999;
    for (int j = 0; j < nr; ++j) {
        if (Rr[j].y < topY && !(Rr[j].col & 0x01000000u)) { topY = Rr[j].y; lstrcpynA(J.title, Rr[j].s, sizeof(J.title)); }
        for (int k = 0; k < J.count && !match; ++k) if (J.row[k].name[0] && !strcmp(J.row[k].name, Rr[j].s)) match = true;
    }
    if (match) verified[mode] = true;
    J.ok = verified[mode] && (J.count == 0 || J.row[J.cursor].name[0]);
    {   static int lm = -1, lc = -1, la = -1; static bool lok = false;
        if ((lm != J.mode || lc != J.count || la != J.area || lok != J.ok) && said < 40) { ++said; lm = J.mode; lc = J.count; la = J.area; lok = J.ok;
            windower::debug::log("NATIVEUI journal : mode %d area %d depth %d, %d rows (top %d, vis %d, cursor %d), row 0 %X '%s' (done %d cur %d prog %d/%d) -- %s",
                J.mode, J.area, J.depth, J.count, J.top, J.vis, J.cursor, J.count ? J.row[0].value : 0, J.count ? J.row[0].name : "", J.count ? J.row[0].done : 0,
                J.count ? J.row[0].current : 0, J.count ? J.row[0].progress : 0, J.count ? J.row[0].required : 0,
                J.ok ? "verified : AioHUD draws the whole list" : nr ? "NOT verified yet (no decoded name in the client's text)" : "no capture yet"); } }
    if (J.mode == 3) {   // the tallies : once per category, once complete (or a line saying it is not, after the reads)
        static int lcat = -1; static bool lok = false; static int nsaid = 0; unsigned short c = 0; rd16(h + 0x7C + 2 * J.depth, (short&)c);
        if ((c != lcat || J.catOk != lok) && nsaid < 40) { lcat = c; lok = J.catOk; ++nsaid;
            char b[400]; int bo = 0;
            for (int k = 0; k < J.count && k < 12 && bo < 340; ++k) if (J.row[k].category) bo += _snprintf(b + bo, sizeof(b) - bo, " [%s %d/%d%s]", J.row[k].name, J.row[k].objDone, J.row[k].objTotal, J.row[k].tallyOk ? "" : " partial");
            b[bo < 0 ? 0 : (bo > 399 ? 399 : bo)] = 0;
            windower::debug::log("NATIVEUI journal tally : category %X '%s' %d/%d%s, rows :%s", c, J.crumb[J.depth], J.catDone, J.catTotal, J.catOk ? "" : " (partial, records still loading)", b); } }
    g_jrn = J;
}
const NativeJournal& native_journal() { return g_jrn; }
const char* native_journal_desc(unsigned id) { if (id < 0xE000 || id > 0xEFFF) return ""; const JrObj& O = g_jo[id - 0xE000]; return O.st == 1 ? O.desc : ""; }


// ---- KEY ITEMS as data (evitem with H+0x88 == 0 && H+0x89 == 0 ; docs/notes/key-items-re-2026-11-22.md) ----
// H+0x90 the state (0 loading, 1 the categories, 2 a category's items, 3 an item's description) ; rows +0x20 : a category
// row's value = its HEADER record's index in the key item table T (d_msg LANG 0x3F, in memory) -- a header ('-' + the
// name) CLOSES its group : the records after the previous header ; an item row's value -> {s16 w, s16 h, i32 index}. The
// owned / seen bitfields (0x055 mirror) by id ; "new" = owned and never examined. Description : the DAT, by language.
// ok only once a decoded name equals one the client draws (the self-check), as Missions.
NativeKeyItems g_key;
namespace {
struct KiAnchors { u32 T, owned, seen, ready; bool ok; int tries; DWORD next; };
KiAnchors g_ka = { 0, 0, 0, 0, false, 0, 0 };
bool ki_anchors() {
    if (g_ka.ok) return true;
    const DWORD now = GetTickCount();
    if (g_ka.tries >= 20 || (g_ka.tries && (int)(now - g_ka.next) < 0)) return false;
    ++g_ka.tries; g_ka.next = now + 5000;
    const u32 lg = aob_masked("66 8B 86 84 00 00 00 C1 E0 04 8D 48 10 81 F9 80 00 00 00 0F 87 ?? ?? ?? ?? 53 57 8D 56 44 8D 04 85 ?? ?? ?? ?? BF 10 00 00 00 8B 4A C0 BB 01 00 00 00 89 88 00 FE FF FF 8A 8E 84 00 00 00 D3 E3 8B 0D ?? ?? ?? ?? 81 E1 FF FF 00 00");
    const u32 rd = aob_masked("66 83 3D ?? ?? ?? ?? 00 5F 5B 75 1D 8A 8E 84 00 00 00 BA 01 00 00 00 D3 E2 66 C7 05 ?? ?? ?? ?? 01 00 66 09 15 ?? ?? ?? ??");
    const u32 cl = aob_masked("57 B9 82 01 00 00 33 C0 BF ?? ?? ?? ?? F3 AB 5F C3");
    const u32 ct = aob_masked("8B F1 E8 ?? ?? ?? ?? 8B C8 E8 ?? ?? ?? ?? 8B CE 8B E8 E8 ?? ?? ?? ?? 6A 08 6A 00 55 6A 00 8B CE E8 ?? ?? ?? ?? 33 FF 33 DB 85 ED C7 46 1C ?? ?? ?? ?? C7 46 58 01 00 00 00");
    u32 seen = 0, mask = 0, ready = 0, mask2 = 0, owned = 0, T = 0, guard = 0;
    if (lg) { safe_read(lg + 0x21, &seen); safe_read(lg + 0x42, &mask); }
    if (rd) { safe_read(rd + 0x03, &ready); safe_read(rd + 0x25, &mask2); }
    if (cl) safe_read(cl + 0x09, &owned);
    if (ct) { u32 rel = 0; if (safe_read(ct + 3, &rel)) { const u32 g = ct + 7 + rel; safe_read(g + 0x0F, &T); safe_read(g + 0x02, &guard); } }
    // the note's cross-checks : OWNED = SEEN - 0x200 (two anchors), the received mask twice, the getter's guard = T + 0x8C
    g_ka.ok = valid_ptr(seen) && owned == seen - 0x200 && mask && mask == mask2 && valid_ptr(ready) && valid_ptr(T) && guard == T + 0x8C;
    if (g_ka.ok) { g_ka.T = T; g_ka.owned = owned; g_ka.seen = seen; g_ka.ready = ready; }
    if (g_ka.ok || g_ka.tries == 1 || g_ka.tries == 20)
        windower::debug::log("NATIVEUI key items anchors %s (try %d) : table %08X owned %08X seen %08X ready %08X (log %X ready %X clear %X cats %X, guard %08X)%s",
            g_ka.ok ? "found" : "NOT found", g_ka.tries, T, owned, seen, ready, lg, rd, cl, ct, guard,
            !g_ka.ok && g_ka.tries == 20 ? " -- giving up : Key Items stay the client's window" : "");
    return g_ka.ok;
}
// a record's display name (the table's string pool) ; false past the table
bool ki_name(int i, char* out, int cap) {
    out[0] = 0; u32 cnt = 0, arr = 0, base = 0, off = 0; const u32 T = g_ka.T;
    if (i < 0 || !safe_read(T + 8, &cnt) || (u32)i >= cnt || !safe_read(T + 0x14, &arr) || !valid_ptr(arr) || !safe_read(T + 0x18, &base) || !safe_read(arr + (u32)i * 4, &off)) return false;
    char raw[96] = { 0 }; if (!rdblk(base + off, (unsigned char*)raw, sizeof(raw) - 1)) return false;
    cap_clean(raw, 0, out, cap); return out[0] != 0;
}
// the table : its ids (all), its headers (the categories) -- read once per table (a language change rebuilds T)
struct KiTable { u32 T; int n; unsigned short id[4096]; int nh; int h[32]; char hname[32][48]; bool ok; };
KiTable g_kt;
bool ki_table() {
    u32 n = 0, ids = 0; const u32 T = g_ka.T;
    if (!safe_read(T, &n) || n == 0 || n > 4096 || !safe_read(T + 4, &ids) || !valid_ptr(ids)) return false;
    if (g_kt.ok && g_kt.T == T && g_kt.n == (int)n) return true;
    KiTable& K = g_kt; K.ok = false; K.T = T; K.n = (int)n; K.nh = 0;
    if (!rdblk(ids, (unsigned char*)K.id, n * 2)) return false;
    u32 cnt = 0, arr = 0, base = 0; if (!safe_read(T + 8, &cnt) || !safe_read(T + 0x14, &arr) || !valid_ptr(arr) || !safe_read(T + 0x18, &base)) return false;
    for (u32 i = 0; i < n && i < cnt && K.nh < 32; ++i) { u32 off = 0; unsigned char c0 = 0;
        if (!safe_read(arr + i * 4, &off) || !rd8(base + off, c0)) return false;
        if (c0 == '-') { char nm[64]; ki_name((int)i, nm, sizeof(nm)); K.h[K.nh] = (int)i; lstrcpynA(K.hname[K.nh], nm[0] == '-' ? nm + 1 : nm, sizeof(K.hname[0])); ++K.nh; } }
    K.ok = K.nh > 0;
    windower::debug::log("NATIVEUI key items table : %u records, %d categories%s%s", n, K.nh, K.nh ? ", first '" : "", K.nh ? K.hname[0] : "");
    return K.ok;
}
inline bool ki_bit(const u32* bits, unsigned id) { return id < 4096 && ((bits[id >> 5] >> (id & 31)) & 1); }
static Dmsg g_kdm[4] = { { 55585 }, { 55705 }, { 55825 }, { 56245 } };   // the key item DATs JP / EN / DE / FR ; the description's field below
}   // namespace
void key_read(u32 o, u32 focusObj) {
    static NativeKeyItems K; memset(&K, 0, sizeof(K));
    static bool verified = false; static int said = 0;
    u32 h = 0; unsigned char m88 = 0xFF, m89 = 0xFF;
    if (!o || !safe_read(o + OBJ_HANDLER, &h) || !valid_ptr(h) || !rd8(h + 0x88, m88) || !rd8(h + 0x89, m89) || m88 != 0 || m89 != 0) { g_key = K; return; }
    u32 st = 0, rows = 0, cnt = 0, top = 0, cur = 0, vis = 0, saved = 0;
    safe_read(h + 0x90, &st); safe_read(h + 0x20, &rows); safe_read(h + 0x40, &cnt); safe_read(h + 0x38, &top); safe_read(h + 0x30, &cur); safe_read(h + 0x48, &vis); safe_read(h + 0x74, &saved);
    K.open = true; K.focused = focusObj == o; K.state = (int)st;
    { u32 wh = 0; const u32 mg = manager(); if (mg && safe_read(mg + 0x80, &wh)) { K.uiW = (short)(wh & 0xFFFF); K.uiH = (short)(wh >> 16); }
      rd16(o + OBJ_RECT, K.rx0); rd16(o + OBJ_RECT + 2, K.ry0); while (K.uiH > 0 && K.ry0 >= K.uiH) K.ry0 = (short)(K.ry0 - HIDE_DY); }
    if (!ki_anchors() || !ki_table()) { g_key = K; return; }
    unsigned short ready = 0; rd16(g_ka.ready, (short&)ready);
    if (!ready || st < 1 || st > 3 || cnt > 800 || top > cnt || (cnt && (cur >= cnt || !valid_ptr(rows)))) { g_key = K; return; }
    static u32 own[128], seen[128];
    if (!rdblk(g_ka.owned, (unsigned char*)own, sizeof(own)) || !rdblk(g_ka.seen, (unsigned char*)seen, sizeof(seen))) { g_key = K; return; }
    const KiTable& T = g_kt;
    K.count = (int)cnt; K.top = (int)top; K.cursor = (int)cur; K.vis = (int)vis; K.cat = st == 1 ? -1 : (int)saved;
    for (int c = 0; c < T.nh; ++c) {   // every category's tally (the whole table : the header's group)
        const int lo = c ? T.h[c - 1] + 1 : 0;
        for (int i = lo; i < T.h[c]; ++i) { const unsigned id = T.id[i]; if (!id) continue; ++K.totalAll;
            if (ki_bit(own, id)) { ++K.ownedAll; if (!ki_bit(seen, id)) ++K.newAll; } } }
    for (int k = 0; k < K.count; ++k) {
        NativeKeyItems::Row& R = K.row[k]; u32 v = 0; if (!safe_read(rows + (u32)k * 8, &v)) continue;
        if (st == 1) {                                                     // a category : its header ; its tallies
            R.category = true; R.index = (int)v;
            int c = 0; while (c < T.nh && T.h[c] != (int)v) ++c;
            if (c == T.nh) continue;
            R.cat = c; lstrcpynA(R.name, T.hname[c], sizeof(R.name));
            const int lo = c ? T.h[c - 1] + 1 : 0;
            for (int i = lo; i < T.h[c]; ++i) { const unsigned id = T.id[i]; if (!id) continue; ++R.total;
                if (ki_bit(own, id)) { ++R.owned; if (!ki_bit(seen, id)) ++R.fresh; } }
        } else {                                                           // an item : {w, h, index}
            u32 idx = 0; if (!valid_ptr(v) || !safe_read(v + 4, &idx) || (int)idx < 0 || (int)idx >= T.n) continue;
            R.index = (int)idx; R.id = T.id[idx]; ki_name((int)idx, R.name, sizeof(R.name));
            R.owned = ki_bit(own, R.id) ? 1 : 0; R.isNew = R.owned && !ki_bit(seen, R.id);
        }
    }
    if (st != 1 && (int)saved >= 0 && (int)saved < T.nh) { lstrcpynA(K.title, T.hname[saved], sizeof(K.title)); K.catColour = (int)saved; }
    // the cursor item's description (the DAT, the client's language)
    if (st != 1 && K.count && K.row[K.cursor].name[0]) {
        static const int FIELD[4] = { 2, 6, 8, 10 }; const int lang = native_client_lang();
        if (lang >= 0 && lang <= 3) { const char* t = dmsg_field(g_kdm[lang], (unsigned)K.row[K.cursor].index, (unsigned)FIELD[lang]); if (t) miss_text(t, K.desc, sizeof(K.desc)); }
    }
    {   // the question on an item never examined (evitem01, over the list) : its words (the client's), its cursor
        static const char* const W[] = { "evitem01", 0 }; NativeEntryMenu q; u32 qo = 0;
        if (entry_read(W, q, &qo) == 1 && qo) { K.ask = true; K.askFocused = q.focused; K.askCursor = q.cursor;
            const CapRun* Q = 0; const int nq = text_capture(qo, Q); int topY = 9999;
            for (int j = 0; j < nq; ++j) if (Q[j].y < topY && lstrcmpA(Q[j].s, "Yes") && lstrcmpA(Q[j].s, "No")) { topY = Q[j].y; lstrcpynA(K.askText, Q[j].s, sizeof(K.askText)); }
            if (!K.askText[0] && K.count) _snprintf(K.askText, sizeof(K.askText) - 1, "Examine %s?", K.row[K.cursor].name); } }
    // the self-check : a decoded name equals the client's own text (any case : the client capitalises its first letter)
    const CapRun* Rr = 0; const int nr = text_capture(o, Rr); bool match = false;
    for (int j = 0; j < nr && !match; ++j) for (int k = 0; k < K.count && !match; ++k) if (K.row[k].name[0] && !lstrcmpiA(K.row[k].name, Rr[j].s)) match = true;
    if (match) verified = true;
    K.ok = verified && (K.count == 0 || K.row[K.cursor].name[0]);
    {   static int ls = -1, lc = -1, lcat = -2; static bool lok = false;
        if ((ls != (int)st || lc != K.count || lcat != K.cat || lok != K.ok) && said < 40) { ++said; ls = (int)st; lc = K.count; lcat = K.cat; lok = K.ok;
            windower::debug::log("NATIVEUI key items : state %d, category %d '%s', %d rows (top %d, vis %d, cursor %d), row 0 %d id %u '%s' (%d/%d, %d new), all %d/%d, %d new, desc %d chars -- %s",
                (int)st, K.cat, K.title, K.count, K.top, K.vis, K.cursor, K.count ? K.row[0].index : 0, K.count ? K.row[0].id : 0, K.count ? K.row[0].name : "",
                K.count ? K.row[0].owned : 0, K.count ? K.row[0].total : 0, K.count ? K.row[0].fresh : 0, K.ownedAll, K.totalAll, K.newAll, lstrlenA(K.desc),
                K.ok ? "verified : AioHUD draws it" : nr ? "NOT verified yet (no decoded name in the client's text)" : "no capture yet"); } }
    g_key = K;
}
const NativeKeyItems& native_key_items() { return g_key; }
bool native_key_hover(int entry) { if (!g_key.ok) return false; static const char* const W[] = { "evitem", 0 }; return entry_hover(W, entry); }
bool native_key_pick(int entry) { if (!g_key.ok) return false; static const char* const W[] = { "evitem", 0 }; return entry_pick(W, entry); }
bool native_key_ask_hover(int entry) { if (!g_key.ok) return false; static const char* const W[] = { "evitem01", 0 }; return entry_hover(W, entry); }
bool native_key_ask_pick(int entry) { if (!g_key.ok) return false; static const char* const W[] = { "evitem01", 0 }; return entry_pick(W, entry); }

static bool gen_panel_named(const char* name) { for (int i = 0; name && i < g_gen.np; ++i) if (!strcmp(g_gen.p[i].name, name)) return true; return false; }
bool native_gen_hover(const char* name, int entry) { if (gen_panel_named(name)) { const char* one[2] = { name, 0 }; return entry_hover(one, entry); }
    if (name && g_gen.grid && !strcmp(g_gen.gm.name, name)) { const char* one[2] = { name, 0 }; return entry_hover(one, entry); }
    for (int i = 0; name && i < g_gen.n; ++i) if (!strcmp(g_gen.m[i].name, name)) { const char* one[2] = { name, 0 }; return entry_hover(one, entry); } return false; }
bool native_gen_pick(const char* name, int entry) { if (gen_panel_named(name)) { const char* one[2] = { name, 0 }; return entry_pick(one, entry); }
    if (name && g_gen.grid && !strcmp(g_gen.gm.name, name)) { const char* one[2] = { name, 0 }; return entry_pick(one, entry); }
    for (int i = 0; name && i < g_gen.n; ++i) if (!strcmp(g_gen.m[i].name, name)) { const char* one[2] = { name, 0 }; return entry_pick(one, entry); } return false; }

void buffwin_poll(bool on, u32 mgr) {
    if (!on || !mgr) { g_bw.open = false; g_bwObj = g_bwH = 0; return; }
    NativeBuffWin B; memset(&B, 0, sizeof(B));
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) { g_bw.open = false; return; }
    B.uiW = (short)(wh & 0xFFFF); B.uiH = (short)(wh >> 16);
    if (B.uiW < 320 || B.uiH < 240 || B.uiW > 8000 || B.uiH > 8000) { g_bw.open = false; return; }
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 400 && !B.open; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "buff") && rd8(o + OBJ_CLOSING, cl) && !cl
            && rd16(o + OBJ_RECT, B.rx0) && rd16(o + OBJ_RECT + 2, B.ry0) && rd16(o + OBJ_RECT + 4, B.rx1) && rd16(o + OBJ_RECT + 6, B.ry1)) {
            while (B.ry0 >= B.uiH + HIDE_DY / 2) { B.ry0 = (short)(B.ry0 - HIDE_DY); B.ry1 = (short)(B.ry1 - HIDE_DY); }
            B.open = true;
            // THE CURSOR : the focus on `buff` (X / numpad +), the index at handler+0x30, the count at +0x40
            u32 focus = 0; { const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focus); }
            u32 hd = 0, cu = 0, cn = 0;
            g_bwObj = o; g_bwH = 0;
            if (safe_read(o + OBJ_HANDLER, &hd) && valid_ptr(hd) && safe_read(hd + 0x30, &cu) && safe_read(hd + 0x40, &cn) && cn <= 32) {
                g_bwH = hd; B.count = (int)cn;
                B.focused = focus == o; B.cursor = (B.focused && cu < cn) ? (int)cu : -1;
            } else B.cursor = -1;
            static int saidC = 0; static int wasC = -2;
            if (B.cursor != wasC && saidC < 30) { ++saidC; wasC = B.cursor; windower::debug::log("NATIVEUI buff cursor : %d of %d%s", B.cursor, B.count, B.focused ? "" : " (no focus)"); }
        }
        node = next;
    }
    static int said = 0; static int was = -1;
    if ((int)B.open != was && said < 6) { ++said; was = (int)B.open;
        windower::debug::log("NATIVEUI buff icons : %s (%d,%d -> %d,%d, UI %dx%d)", B.open ? "window up -- AioHUD draws the icons" : "window gone", B.rx0, B.ry0, B.rx1, B.ry1, B.uiW, B.uiH); }
    g_bw = B;
}
const NativeBuffWin& native_buffwin() { return g_bw; }
// the mouse : the client's cursor moved by its own field (+0x34 the previous one, as its own move leaves it), then
// validate through its event entry -- the client decides (a buff that cannot be cancelled stays). Logged, bounded.
bool native_buff_hover(int idx) {
    if (!g_bw.open || !g_bw.focused || !g_bwObj || !g_bwH || idx < 0 || idx >= g_bw.count) return false;
    u32 cu = 0; if (!safe_read(g_bwH + 0x30, &cu)) return false;
    if ((int)cu == idx) return true;
    bool ok = true;
    const int n = g_bw.count;
    __try { *(volatile u32*)(g_bwH + 0x30) = (u32)((idx + n - 1) % n); }   // just before it : the client's RIGHT lands on it
    __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) return false;
    g_bwInner = true; const bool ev = menu_event(g_bwObj, 3); g_bwInner = false;
    if (!ev) { __try { *(volatile u32*)(g_bwH + 0x30) = (u32)idx; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
    g_bw.cursor = idx;
    return true;
}
void native_buff_set_order(const int* order, int n) {
    if (!order || n < 0 || n > 32) { g_bwOrdN = 0; return; }
    for (int i = 0; i < n; ++i) g_bwOrd[i] = order[i];
    g_bwOrdN = n; g_bwOrdMs = GetTickCount();
}
bool native_buff_pick(int idx) {
    if (!native_buff_hover(idx)) return false;
    const bool ok = menu_event(g_bwObj, 5);
    static int said = 0; if (said < 12) { ++said; windower::debug::log("NATIVEUI buff click : index %d of %d -> validate %s", idx, g_bw.count, ok ? "sent" : "FAILED"); }
    return ok;
}
const NativeTopBar& native_topbar() { return g_tb; }
const NativeMacro& native_macro() { return g_mc; }
const NativeMacroBooks& native_macro_books() { return g_mbk; }
unsigned native_manager() { return manager(); }
const NativePlates& native_plates() { return g_plates; }
void native_plates_drawn() { g_platesTake = !g_platesBoth; }   // comparison : the client's stay
void native_plates_set_drawer(PlatePassDrawer fn) { g_passDrawer = fn; }
int g_plFontSel = -1; unsigned g_plFontMs = 0;
void native_plates_font(int step) {
    if (step == -1000) g_plFontSel = -1; else if (step >= 1000) g_plFontSel = step - 1000; else g_plFontSel = (g_plFontSel < 0 ? 0 : g_plFontSel) + step;
    g_plFontMs = GetTickCount(); }
int native_plates_font_sel(unsigned& changedMs) { changedMs = g_plFontMs; return g_plFontSel; }
bool native_plates_in_pass() { return g_hkNames.on && g_passDrawer && g_platesWant && !g_platesBoth && (int)(GetTickCount() - g_passMs) < 500; }
void native_plates_want(int on) { g_platesDev = on; g_platesWant = on != 0; g_platesBoth = on == 2; windower::debug::log("NATIVEUI name plates : AioHUD's %s", on == 2 ? "ON + the client's (comparison : ours drawn under theirs)" : on ? "ON (the client's skipped)" : "off (the client's)"); }
void native_plates_probe() {
    windower::debug::log("PLATES %d this frame (hooked %d)", g_plates.n, g_plates.ok ? 1 : 0);
    for (int i = 0; i < g_plates.n && i < 24; ++i) { const NativePlate& P = g_plates.p[i]; char t[80]; int o = 0;
        for (int j = 0; P.text[j] && o < 76; ++j) o += (P.text[j] >= 0x20 && P.text[j] < 0x7F) ? (t[o] = (char)P.text[j], 1) : _snprintf(t + o, 80 - o, "<%02X>", P.text[j]);
        t[o < 80 ? o : 79] = 0;
        windower::debug::log("PLATES %2d actor %08X pos %d %d %d w%d/100 size %d/1000 col %08X tint %08X line2 %02X '%s'", i, P.actor, (int)P.pos[0], (int)P.pos[1], (int)P.pos[2], (int)(P.pos[3] * 100.0f), (int)(P.size * 1000.0f), P.colour, P.tint, P.line2[0], t); } }
void native_draw_probe(int on) { g_drawProbe = on; windower::debug::log("DRAWPROBE %s", on ? "on : each caller of a text / sprite draw outside a window, once" : "off"); }
bool native_any_hover(const char* name, int entry) { const char* one[2] = { name, 0 }; return entry_hover(one, entry); }
bool native_ui_window_open(const char* name) { const u32 m = manager(); return m && win_named(m, name) != 0; }
unsigned native_win_named(unsigned mgr, const char* want) { return win_named(mgr, want); }
const NativeMacroEdit& native_macro_edit() { return g_med; }
const NativeEquipSets& native_equip_sets() { return g_es; }
const NativeCfgFilter& native_cfg_filter() { return g_cff; }
const NativeMap& native_map() { return g_map; }
const NativeFriends& native_friends() { return g_frl; }
// ---- the WORN pieces' SIGNATURES (a crafted item's maker : Gab 2026-11-27, "son Stikini") : extdata bytes 12.., 6 bits
// a char, left to right (Windower's extdata.lua tools.sig) ; refreshed at 4 Hz while Equipment is open
static unsigned short g_wsId[16]; static char g_wsSig[16][20]; static DWORD g_wsAt = 0; static bool g_wsOk = false;
static void sig_decode(const unsigned char ext[24], char* out, int cap) {
    static const char M[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz{";
    int o = 0; out[0] = 0; if (!ext[12]) return;
    for (int i = 0; i + 6 <= 96 && o < cap - 1; i += 6) {
        int v = 0; for (int b = 0; b < 6; ++b) { const int bit = i + b; v = (v << 1) | ((ext[12 + bit / 8] >> (7 - bit % 8)) & 1); }
        if (v < 1 || v > 63) break;
        out[o++] = M[v - 1];
    }
    out[o] = 0;
}
void worn_sig_refresh() {
    const DWORD now = GetTickCount(); if (g_wsAt && now - g_wsAt < 250) return; g_wsAt = now;
    unsigned short ids[16]; unsigned char ext[16][24];
    g_wsOk = read_equipment_ext(ids, ext);
    for (int s2 = 0; s2 < 16; ++s2) { g_wsId[s2] = g_wsOk ? ids[s2] : 0; if (g_wsOk && ids[s2]) sig_decode(ext[s2], g_wsSig[s2], sizeof(g_wsSig[s2])); else g_wsSig[s2][0] = 0; }
    static int said = 0; if (said < 3) { ++said; int n = 0; for (int s2 = 0; s2 < 16; ++s2) if (g_wsSig[s2][0]) ++n;
        windower::debug::log("NATIVEUI worn signatures : %s, %d signed piece(s)", g_wsOk ? "read" : "NOT read (the container not ready)", n); }
}
// ... and any item the card shows (the inventory, the safes, a wardrobe) : asked by the UI, read by the poller (one frame
// later), kept per id (8 entries) -- a miss (not found / not ready) is asked again after 2 s (rule 10)
static unsigned g_sigAsk = 0;
static struct { unsigned id; char sig[20]; DWORD at; bool ok; } g_sigC[8]; static int g_sigNext = 0;
void sig_resolve() {
    if (!g_sigAsk) return;
    const unsigned id = g_sigAsk; g_sigAsk = 0;
    unsigned char e[24]; const bool ok = find_item_ext(id, e);
    int slot = -1; for (int i = 0; i < 8; ++i) if (g_sigC[i].id == id) slot = i;
    if (slot < 0) { slot = g_sigNext; g_sigNext = (g_sigNext + 1) % 8; }
    g_sigC[slot].id = id; g_sigC[slot].ok = ok; g_sigC[slot].at = GetTickCount();
    if (ok) sig_decode(e, g_sigC[slot].sig, sizeof(g_sigC[slot].sig)); else g_sigC[slot].sig[0] = 0;
    static int said = 0; if (said < 6) { ++said; windower::debug::log("NATIVEUI signature of item %u : %s%s", id, !ok ? "NOT FOUND (asked again later)" : g_sigC[slot].sig[0] ? g_sigC[slot].sig : "none (not signed)", ""); }
}
const char* native_item_signature(unsigned id) {
    if (!id) return 0;
    if (g_wsOk) for (int s2 = 0; s2 < 16; ++s2) if (g_wsId[s2] == id && g_wsSig[s2][0]) return g_wsSig[s2];   // worn
    for (int i = 0; i < 8; ++i) if (g_sigC[i].id == id) {
        if (!g_sigC[i].ok && GetTickCount() - g_sigC[i].at > 2000) g_sigAsk = id;   // a miss : asked again
        return g_sigC[i].sig[0] ? g_sigC[i].sig : 0; }
    g_sigAsk = id;                                                       // not asked yet : the poller reads it next frame
    return 0;
}
const ItemExtra* native_item_extra(unsigned id) { for (int c = 0; c < 2; ++c) if (id && g_iix[c].id == id) return &g_iix[c]; return 0; }
unsigned native_item_extra_live() { return g_iix[0].id; }   // the item the client's own card shows (0 : none)
// the client's ability table ids (0..0x1FF weapon skills, 0x200.. job abilities, 0x600..0x6FF job traits) : d_msg 55701
// the name, 55733 the description -- abilities-re-2026-11-19.md (all 124 traits / 626 abilities checked against it)
const char* native_ability_text(unsigned id, bool desc) { return dmsg_str(g_dm[desc ? 5 : 4], id); }
const char* native_merit_text(int index, bool desc) { return index < 0 ? 0 : dmsg_str(g_dm[3], (unsigned)(2 * index + (desc ? 1 : 0))); }
const char* native_faith_text(int id, bool desc) { return id < 0 ? 0 : dmsg_str(g_dm[2], (unsigned)(2 * id + (desc ? 1 : 0))); }
const char* native_jp_text(int kind, int id, bool desc, int job) {
    if (id < 0) return 0;
    if (kind == 0 || kind == 1) return dmsg_str(g_dm[0], (unsigned)(2 * id + (desc ? 1 : 0)));          // a job, a category
    if (kind == 2 && job >= 1 && job <= 22 && id < 256) return dmsg_str(g_dm[1], (unsigned)(2 * ((job - 1) * 256 + id) + (desc ? 1 : 0)));
    return 0;
}
const NativeEntryMenu& native_scoption() { return g_scopt; }
const NativeCurrencies& native_currencies() { return g_cur; }
const NativeChatInfo& native_chat_info() { return g_chat; }
const NativeList& native_list() { return g_list; }

u32 aob_masked(const char* pat);   // below : a masked, unique AOB in FFXiMain
// ---- the spell list : FUN_0556DD40's global (the spell slots), by signature ----
u32 g_spellSlotsVar = 0; int g_slTries = 0; DWORD g_slNext = 0;
bool spell_slots_res() {
    if (g_spellSlotsVar) return true;
    const DWORD now = GetTickCount();
    if (g_slTries && (int)(now - g_slNext) < 0) return false;          // retried every 5 s, never given up
    ++g_slTries; g_slNext = now + 5000;
    const u32 at = aob_masked("8B 44 24 04 85 C0 7C 0F 3B 41 44 7D 0A 8B 49 20 8D 04 C1 85 C0 75 06 83 C8 FF C2 04 00 8B 10 8B 0D ?? ?? ?? ?? 33 C0 66 8B 84 51 80 00 00 00 C2");
    if (at && safe_read(at + 33, &g_spellSlotsVar)) windower::debug::log("NATIVEUI spell list mapper found (try %d)", g_slTries);
    else { g_spellSlotsVar = 0; if (g_slTries == 1 || g_slTries % 12 == 0) windower::debug::log("NATIVEUI spell list mapper NOT found (try %d)", g_slTries); }
    return g_spellSlotsVar != 0;
}
// ---- the ability list : FUN_05565730's global (the ability slots), by signature -- the same code, +0x160 ----
u32 g_abilSlotsVar = 0; int g_alTries = 0; DWORD g_alNext = 0;
bool abil_slots_res() {
    if (g_abilSlotsVar) return true;
    const DWORD now = GetTickCount();
    if (g_alTries && (int)(now - g_alNext) < 0) return false;          // retried every 5 s, never given up
    ++g_alTries; g_alNext = now + 5000;
    const u32 at = aob_masked("8B 44 24 04 85 C0 7C 0F 3B 41 44 7D 0A 8B 49 20 8D 04 C1 85 C0 75 06 83 C8 FF C2 04 00 8B 10 8B 0D ?? ?? ?? ?? 33 C0 66 8B 84 51 60 01 00 00 C2");
    if (at && safe_read(at + 33, &g_abilSlotsVar)) windower::debug::log("NATIVEUI ability list mapper found (try %d)", g_alTries);
    else { g_abilSlotsVar = 0; if (g_alTries == 1 || g_alTries % 12 == 0) windower::debug::log("NATIVEUI ability list mapper NOT found (try %d)", g_alTries); }
    return g_abilSlotsVar != 0;
}
// The client's MOUNT list (Abilities -> Mount, "mount") : the magic / ability list class (handler +0x40 count, +0x38 top,
// +0x48 rows shown, +0x30 cursor, +0x20 8-byte items) -- but an item's int0 is the MOUNT ID itself (res/mounts.lua),
// no slot table between. Live capture 2026-11-17 : 16 mounts, 12 rows, items 1 2 3 4 5 6 7 8 A D E F..., the cursor
// 0..F and the top 0 -> 4 as the list scrolled (docs/game-data/native-windows.md).
int mount_read(u32 obj, u32 focus, NativeList& L) {
    L.kind = 2;
    u32 hd = 0, items = 0; int n = 0, top = 0, vis = 0, cur = 0, cap = 0;
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !safe_read(hd + 0x40, (u32*)&n) || !safe_read(hd + 0x38, (u32*)&top)
        || !safe_read(hd + 0x48, (u32*)&vis) || !safe_read(hd + 0x30, (u32*)&cur) || !safe_read(hd + 0x44, (u32*)&cap)
        || !safe_read(hd + 0x20, &items)) return 0;
    if (n < 0 || n > 256 || vis < 1 || vis > 32 || top < 0 || cap < n || (n > 0 && !valid_ptr(items))) return 0;
    L.n = n; L.top = top; L.vis = vis; L.cursor = cur;
    for (int i = 0; i < n && i < 512; ++i) {
        u32 id = 0; if (!safe_read(items + (u32)i * 8, &id) || id > 255) return 0;
        L.all[L.allN++] = (unsigned short)id;
        if (i >= top && i < top + vis) L.id[L.rows++] = (unsigned short)id;
    }
    L.focused = focus == obj;
    L.open = true;
    return 1;
}

// The ITEMS list -- `inventor` opened from the ACTION menu (Items : the usable ones, the client's own filter). The same
// window serves the main menu's inventory, the equipment screen and trades : those are never read here (only while
// playermo is open) and never parked (they are not born under a parked parent). Live captures 2026-11-17
// (WINPROBE / INVPROBE 1-3) and 2026-11-18 (INVLOG, the whole list by name, both boxes side by side -- "j'ai voulu
// manger miso ramen +1 ca utilise abdhals seal" : the page top was read 2 rows high and the list 4 rows short) :
//   h+0x38 -> the rows, 0x54 bytes each : +0x2C the item id (u16), +0x30 the count, +0x28 its container entry ;
//   h+0x20 = (the page top's max << 16) | the count of rows -- 0x000C0016 : 22 rows, top 0..12 with 10 shown ;
//   h+0x24 = (?? << 16) | the cursor's row IN THE PAGE (1-based, 1..10) -- its high word (18 of those 22) is NOT the count ;
//   h+0x18 = (page top << 16) | rows shown -- 0 at the list's top ;
//   h+0x1C = (the same top << 16) | its end. No submenu : picking an item opens the target cursor (as a spell).
int inv_read(u32 focus, NativeList& L) {
    const u32 mgr = manager(); if (!mgr) return -1;
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node); u32 obj = 0;
    for (int g = 0; valid_ptr(node) && g < 400 && !obj; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "inventor")
            && rd8(o + OBJ_CLOSING, cl) && !cl) obj = o;
        node = next;
    }
    if (!obj) return -1;
    u32 hd = 0, rows = 0, h18 = 0, h20 = 0, h24 = 0;
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !safe_read(hd + 0x18, &h18) || !safe_read(hd + 0x20, &h20)
        || !safe_read(hd + 0x24, &h24) || !safe_read(hd + 0x38, &rows)) return 0;
    // opened from the MAIN menu (handler +0x90 == 1 ; the action menu stays open, dimmed, under it) : items_read's, not this
    { unsigned char fromMain = 0; if (rd8(hd + 0x90, fromMain) && fromMain == 1) return -1; }
    const int n = (int)(h20 & 0xFFFF), vis = (int)(h18 & 0xFFFF), curInPage = (int)(h24 & 0xFFFF);
    if (n < 0 || n > 80 || vis < 1 || vis > 32 || (n > 0 && !valid_ptr(rows))) return 0;
    int top = (int)(h18 >> 16); const int maxTop = n > vis ? n - vis : 0;
    if (top < 0) top = 0; if (top > maxTop) top = maxTop;
    memset(&L, 0, sizeof(L));
    L.kind = 3; L.n = n; L.top = top; L.vis = vis; L.cursor = curInPage >= 1 ? top + curInPage - 1 : -1;
    for (int i = 0; i < n; ++i) {
        u32 id = 0, cnt = 0;
        if (!safe_read(rows + (u32)i * 0x54 + 0x2C, &id) || !safe_read(rows + (u32)i * 0x54 + 0x30, &cnt)) return 0;
        id &= 0xFFFF; if (!id) return 0;
        L.all[L.allN++] = (unsigned short)id;
        if (i >= top && i < top + vis && L.rows < 32) { L.id[L.rows] = (unsigned short)id; L.cnt[L.rows] = (unsigned short)(cnt > 9999 ? 9999 : cnt); ++L.rows; }
    }
    L.focused = focus == obj;
    L.open = true;
    return 1;
}

// -1 none open, 0 unreadable, 1 read
int list_read(NativeList& L) {
    memset(&L, 0, sizeof(L));
    const u32 mgr = manager(); if (!mgr) return -1;
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    u32 obj = 0; int kind = 0;
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0;
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        char nm[9];
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && in_list(nm, ACT_LIST_W)
            && rd8(o + OBJ_CLOSING, cl) && !cl) { obj = o; kind = !strcmp(nm, "magic") ? 0 : !strcmp(nm, "ability") ? 1 : 2; break; }
        node = next;
    }
    if (!obj) return -1;
    if (kind == 2) return mount_read(obj, focus, L);          // the same list class, its rows hold the mount id itself
    if (!(kind ? abil_slots_res() : spell_slots_res())) return 0;
    const u32 slotsVar = kind ? g_abilSlotsVar : g_spellSlotsVar, slotsOff = kind ? 0x160u : 0x80u;
    L.kind = kind;
    u32 hd = 0, items = 0, slots = 0; int n = 0, top = 0, vis = 0, cur = 0, cap = 0;
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !safe_read(hd + 0x40, (u32*)&n) || !safe_read(hd + 0x38, (u32*)&top)
        || !safe_read(hd + 0x48, (u32*)&vis) || !safe_read(hd + 0x30, (u32*)&cur) || !safe_read(hd + 0x44, (u32*)&cap)
        || !safe_read(hd + 0x20, &items) || !safe_read(slotsVar, &slots)) return 0;
    if (n < 0 || n > 2048 || vis < 1 || vis > 32 || top < 0 || cap < n || !valid_ptr(slots)) return 0;
    L.n = n; L.top = top; L.vis = vis; L.cursor = cur;
    // MANUAL SORT (the main menu's Magic -> X -> Manual Sort ; live capture MSORT 2026-11-18) : h+0x6C = 0 off, 1 on,
    // 2 a spell HELD ; h+0x70 = the held one's index in the list -- validating another row puts it ABOVE that row
    { u32 mode = 0, hi = 0; L.held = -1;
      const u32 mo = kind ? 0x68u : 0x6Cu;                  // the ABILITY list : +0x68 / +0x6C (abilities-re 2026-11-19)
      if (safe_read(hd + mo, &mode) && mode == 2 && safe_read(hd + mo + 4, &hi) && (int)hi >= 0 && (int)hi < n) L.held = (int)hi; }
    if (n > 0 && !valid_ptr(items)) return 0;
    for (int i = 0; i < vis && top + i < n; ++i) {
        u32 slot = 0; short id = 0;
        if (!safe_read(items + (u32)(top + i) * 8, &slot) || slot > 4096 || !rd16(slots + slotsOff + slot * 2, id)) return 0;
        L.id[i] = (unsigned short)id; ++L.rows;
    }
    // the whole list, read again only when it CHANGES (another category, a spell learned) -- not every frame
    static u32 cItems = 0; static int cN = -1, cKind = -1; static unsigned short cAll[512]; static int cAllN = 0;
    if (items != cItems || n != cN || kind != cKind) {
        cAllN = 0;
        for (int i = 0; i < n && i < 512; ++i) {
            u32 slot = 0; short id = 0;
            if (!safe_read(items + (u32)i * 8, &slot) || slot > 4096 || !rd16(slots + slotsOff + slot * 2, id)) { cAllN = 0; break; }
            cAll[cAllN++] = (unsigned short)id;
        }
        cItems = items; cKind = kind; cN = cAllN || !n ? n : -1;   // a failed walk is retried next frame
    }
    L.allN = cAllN; memcpy(L.all, cAll, sizeof(unsigned short) * (size_t)cAllN);
    L.focused = focus == obj;
    L.open = true;
    return 1;
}

// ---- the Chat submenu's extras : found by SIGNATURE (masked AOB), globals read from the code's own operands ----
// A pattern is "8B 15 ?? ?? ..." ; unique in FFXiMain's image or nothing.
int native_client_lang() {
    static u32 var = 0; static int tries = 0; static DWORD next = 0;
    if (!var) {
        if (tries >= 5 || (tries && (int)(GetTickCount() - next) < 0)) return -1;
        ++tries; next = GetTickCount() + 5000;
        const u32 a = aob_masked("A3 ?? ?? ?? ?? A1 ?? ?? ?? ?? 8A 50 18 8B 48 08");
        if (a) safe_read(a + 6, &var);
        windower::debug::log("NATIVEUI client language object %s (try %d) : %08X", valid_ptr(var) ? "found" : "NOT found -- menu labels stay text", tries, var);
        if (!valid_ptr(var)) { var = 0; return -1; }
    }
    u32 p = 0; int l = -1; unsigned char f = 0;
    if (!safe_read(var, &p) || !valid_ptr(p) || !safe_read(p + 8, (u32*)&l) || !rd8(p + 0x18, f)) return -1;
    if ((f & 0x80) && (l == 2 || l == 3)) l = 1;                        // (the client : DE / FR with this flag -> EN)
    return l >= 0 && l <= 3 ? l : -1;
}
u32 aob_masked(const char* pat) {
    unsigned char P[96]; bool W[96]; int n = 0;
    for (const char* q = pat; *q && n < 96; ) {
        while (*q == ' ') ++q; if (!*q) break;
        if (q[0] == '?') { W[n] = true; P[n++] = 0; q += 2; continue; }
        unsigned v = 0; for (int i = 0; i < 2; ++i) { const char ch = q[i]; v = v * 16 + (unsigned)(ch <= '9' ? ch - '0' : (ch | 0x20) - 'a' + 10); }
        W[n] = false; P[n++] = (unsigned char)v; q += 2;
    }
    u32 lo = 0, hi = 0; image_range(lo, hi); if (!lo || n < 8) return 0;
    return relay_aware_find(lo, hi, P, W, n);   // relay-aware : see aob_unique
}
struct ChatRes { u32 invPtrVar, tellPtrVar, unityFlag, unityId, decode, str; };
ChatRes g_cr = { 0, 0, 0, 0, 0, 0 }; bool g_crOk = false; int g_crTries = 0; DWORD g_crNext = 0;
bool chat_res() {
    if (g_crOk) return true;
    const DWORD now = GetTickCount();
    if (g_crTries && (int)(now - g_crNext) < 0) return false;          // retried every 5 s, never given up
    ++g_crTries; g_crNext = now + 5000;
    const u32 ls = aob_masked("8B 15 ?? ?? ?? ?? 56 85 D2 74 44 8B 74 24 14 81 E6 FF 00 00 00 8A 8C 16 08 98 00 00 84 C9 74 2F 33 C0 81 E1 FF 00 00 00 8A 84 16 0F 98 00 00");
    const u32 un = aob_masked("8A 0D ?? ?? ?? ?? 33 C0 F6 C1 01 74 05 A1 ?? ?? ?? ?? C3 90 90 90 90 90 90 90 90 90 90 90 90 90 E8 DB FF FF FF 24 1F");
    const u32 te = aob_masked("53 56 57 8B 7C 24 10 8B F1 66 01 7E 14 66 8B 46 14 66 3D FD FF 7E 69 8A 5C 24 14 0F BF C0 83 F8 FE 74 40 83 F8 FF 74 2E 8B 0D ?? ?? ?? ?? 3B 81 88 00 00 00");
    const u32 de = aob_masked("8B 44 24 04 50 6A 15 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 C4 0C B8 ?? ?? ?? ?? C3");
    const u32 st = aob_masked("56 57 8B 7C 24 0C 33 F6 39 3C F5 ?? ?? ?? ?? 74 14 46 83 FE 1C 72 F1 8B 04 BD ?? ?? ?? ?? 85 C0");
    if (ls && un && te && de && st && safe_read(ls + 2, &g_cr.invPtrVar) && safe_read(un + 2, &g_cr.unityFlag)
        && safe_read(un + 14, &g_cr.unityId) && safe_read(te + 42, &g_cr.tellPtrVar)) {
        g_cr.decode = de; g_cr.str = st; g_crOk = true;
        windower::debug::log("NATIVEUI chat submenu extras resolved (try %d)", g_crTries);
    } else if (g_crTries == 1 || g_crTries % 12 == 0)
        windower::debug::log("NATIVEUI chat submenu extras NOT resolved (try %d : ls %d unity %d tell %d decode %d text %d)", g_crTries, !!ls, !!un, !!te, !!de, !!st);
    return g_crOk;
}
// ---- the Profile's MENTOR and MONSTROSITY : read where the client's own panel reads them (Ghidra 2026-11-18, the
// profile handler's draw FUN_05488F90 ; docs/game-data/native-windows.md). Found by SIGNATURE, every address taken from
// the code's own operands -- the block moved between the June and November clients -- and adopted only when the
// relations held in both clients hold : prestige = rank + 8, gate = rank - 4 + 0x1C0, the gate getter's exact bytes.
//   rank      (u32 @rankVar >> 2) & 3, named by the client's table (0 "Gla", 1 "CG", 2 "HCG") -- packet 0x063 order 3 +0x0C
//   prestige  u16 @presVar -- packet 0x063 order 3 +0x14 ;  gate byte @gateVar : 0 = the client draws no Monstrosity
//   mentor    byte *( *mentorPtrVar + mentorOff ) -- packet 0x01B +0x65 (0 none, else the flag)
// Bounded retry (every 5 s, logged at the first try and every minute), never given up (rule 10).
struct MonRes { u32 rankVar, presVar, gateVar, nameTbl, mentorPtrVar, mentorOff; };
MonRes g_mon; bool g_monOk = false, g_mentorOk = false; int g_monTries = 0; DWORD g_monNext = 0;
bool mon_res() {
    if (g_monOk && g_mentorOk) return true;
    const DWORD now = GetTickCount();
    if (g_monTries && (int)(now - g_monNext) < 0) return g_monOk || g_mentorOk;
    ++g_monTries; g_monNext = now + 5000;
    if (!g_monOk) {
        const u32 a = aob_masked("E8 ?? ?? ?? ?? 84 C0 0F 84 ?? ?? ?? ?? A1 ?? ?? ?? ?? C1 E8 02 83 E0 03 7C ?? 83 F8 02 7F ?? 8B 04 85 ?? ?? ?? ??");
        const u32 b = aob_masked("83 C4 1C 8B 15 ?? ?? ?? ?? 8D 44 24 ?? 81 E2 FF FF 00 00 52 68 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 66 8B 56 16 66 8B 46 14");
        u32 rel = 0, rk = 0, tbl = 0, pr = 0, gate = 0;
        if (a && b && safe_read(a + 1, &rel) && safe_read(a + 0x0E, &rk) && safe_read(a + 0x22, &tbl) && safe_read(b + 5, &pr)) {
            const u32 fn = a + 5 + rel;                      // the gate getter : A0 <imm32> 84 C0 0F 95 C0 C3
            unsigned char op[11] = { 0 }; bool fnOk = true;
            for (int i = 0; i < 11 && fnOk; ++i) fnOk = rd8(fn + (u32)i, op[i]);
            if (fnOk && op[0] == 0xA0 && op[5] == 0x84 && op[6] == 0xC0 && op[7] == 0x0F && op[8] == 0x95 && op[9] == 0xC0 && op[10] == 0xC3) memcpy(&gate, op + 1, 4);
            if (gate && pr == rk + 8 && gate == rk - 4 + 0x1C0 && valid_ptr(tbl)) {
                g_mon.rankVar = rk; g_mon.presVar = pr; g_mon.gateVar = gate; g_mon.nameTbl = tbl; g_monOk = true;
                windower::debug::log("NATIVEUI profile Monstrosity resolved (try %d) : rank FFXiMain+%X, prestige +%X, gate +%X", g_monTries, rk - ffximain_base(), pr - ffximain_base(), gate - ffximain_base());
            }
        }
        if (!g_monOk && (g_monTries == 1 || g_monTries % 12 == 0))
            windower::debug::log("NATIVEUI profile Monstrosity NOT resolved (try %d : draw %d prestige %d)", g_monTries, !!a, !!b);
    }
    if (!g_mentorOk) {
        const u32 d = aob_masked("A1 ?? ?? ?? ?? 83 C4 1C 8A 80 ?? ?? ?? ?? 84 C0 76");
        u32 pv = 0, off = 0;
        if (d && safe_read(d + 1, &pv) && safe_read(d + 0x0A, &off) && valid_ptr(pv) && off > 0 && off < 0x100000) {
            g_mon.mentorPtrVar = pv; g_mon.mentorOff = off; g_mentorOk = true;
            windower::debug::log("NATIVEUI profile Mentor resolved (try %d) : *(FFXiMain+%X) + 0x%X", g_monTries, pv - ffximain_base(), off);
        } else if (g_monTries == 1 || g_monTries % 12 == 0)
            windower::debug::log("NATIVEUI profile Mentor NOT resolved (try %d : found %d)", g_monTries, !!d);
    }
    return g_monOk || g_mentorOk;
}
void mon_read(NativeProfile& P) {
    P.mentor = -1; P.monOk = false; P.gladName[0] = 0; P.prestige = 0;
    if (!mon_res()) return;
    if (g_mentorOk) {
        u32 pl = 0; unsigned char m = 0;
        if (safe_read(g_mon.mentorPtrVar, &pl) && valid_ptr(pl) && rd8(pl + g_mon.mentorOff, m) && m <= 3) P.mentor = m;
    }
    if (g_monOk) {
        unsigned char gate = 0; u32 rk = 0; short pr = 0;
        if (rd8(g_mon.gateVar, gate) && gate && safe_read(g_mon.rankVar, &rk) && rd16(g_mon.presVar, pr)) {
            const u32 r = (rk >> 2) & 3; u32 sp = 0;
            if (r <= 2 && safe_read(g_mon.nameTbl + r * 4, &sp) && valid_ptr(sp)) {
                int n = 0; for (; n < 7; ++n) { unsigned char c = 0; if (!rd8(sp + (u32)n, c) || c < 0x20 || c >= 0x7F) break; P.gladName[n] = (char)c; }
                P.gladName[n] = 0;
                P.prestige = (unsigned short)pr; P.monOk = n > 0;
            }
        }
    }
}
// ---- the CLIENT CLOCK (ffxi_now_tick, party_state.cpp) : the client's own "now" is one tiny function
//   E8 <getter> 03 05 <OFF> C3                 now = sec() + *OFF          (FFXiMain+0x103910 June, +0x103B30 Nov)
// its getter is a CALL x ; JMP y stub whose target is  A1 <PTR> 8B 40 0C C3   sec = (*PTR)->+0x0C
// and its float twin right after adds the same <OFF> again. The two addresses were COMPILE-TIME constants from the
// 2026-07-20 client : 0 references to either in the November client (Ghidra 2026-11-28), so for months the timers ran
// on the PC clock again, silently. Found by this signature instead -- unique in the June AND November dumps, decoding
// the old constants from June and 0x493FC0 / 0x4E1CA8 from November -- adopted only when the stub and the getter have
// their exact shape and both <OFF> operands agree. Bounded retry (every 5 s), logged at the first try and every minute.
static u32 g_clkPtrRva = 0, g_clkOffRva = 0; static bool g_clkOk = false; static int g_clkTries = 0; static DWORD g_clkNext = 0;
bool client_clock_rvas(u32& ptrRva, u32& offRva) {
    if (!g_clkOk) {
        const DWORD now = GetTickCount();
        if (g_clkTries && (int)(now - g_clkNext) < 0) return false;
        ++g_clkTries; g_clkNext = now + 5000;
        const u32 a = aob_masked("E8 ?? ?? ?? ?? 03 05 ?? ?? ?? ?? C3 90 90 90 90 83 EC 08 E8 ?? ?? ?? ?? 89 44 24 00 C7 44 24 04 00 00 00 00 "
                                 "DF 6C 24 00 D8 0D ?? ?? ?? ?? D8 05 ?? ?? ?? ?? E8 ?? ?? ?? ?? 03 05 ?? ?? ?? ?? 83 C4 08 C3");
        const u32 base = ffximain_base();
        u32 off1 = 0, off2 = 0, rel1 = 0, rel2 = 0, ptr = 0; unsigned char s0 = 0, s5 = 0, g[9] = { 0 }; bool gOk = true;
        if (a && base && safe_read(a + 7, &off1) && safe_read(a + 0x3B, &off2) && off1 == off2 && off1 > base && safe_read(a + 1, &rel1)) {
            const u32 t1 = a + 5 + rel1;                                    // the getter stub : CALL x ; JMP y
            if (rd8(t1, s0) && s0 == 0xE8 && rd8(t1 + 5, s5) && s5 == 0xE9 && safe_read(t1 + 6, &rel2)) {
                const u32 t2 = t1 + 10 + rel2;                              // mov eax,[PTR] ; mov eax,[eax+0C] ; ret
                for (int i = 0; i < 9 && gOk; ++i) gOk = rd8(t2 + (u32)i, g[i]);
                if (gOk && g[0] == 0xA1 && g[5] == 0x8B && g[6] == 0x40 && g[7] == 0x0C && g[8] == 0xC3) {
                    memcpy(&ptr, g + 1, 4);
                    if (ptr > base) { g_clkPtrRva = ptr - base; g_clkOffRva = off1 - base; g_clkOk = true; }
                }
            }
        }
        if (g_clkOk)
            windower::debug::log("CLOCK client clock resolved (try %d) : clock ptr FFXiMain+%X, server offset FFXiMain+%X", g_clkTries, g_clkPtrRva, g_clkOffRva);
        else if (g_clkTries == 1 || g_clkTries % 12 == 0)
            windower::debug::log("CLOCK client clock NOT resolved (try %d : fn %d off 0x%X/0x%X) -- the built-in seeds stay in use", g_clkTries, !!a, off1, off2);
        if (!g_clkOk) return false;
    }
    ptrRva = g_clkPtrRva; offRva = g_clkOffRva; return true;
}
// ---- ENCUMBRANCE : the u32 the client's 0x01B handler (FUN_05430A80) stores from packet +0x60, in the same player
// object as the mentor byte (Ghidra 2026-11-28, docs/game-data/player/encumbrance-flags.md). The handler's own bytes :
//   8B 48 60 (ecx = pkt[0x60]) 8D 70 6C  89 8A <ENC>  8A 48 64  88 8A <+0x64 byte>  8A 48 65  88 8A <MENTOR>
// unique in the June AND November clients ; ENC = MENTOR + 5 in both (0x40DF0 / 0x40EA0). Adopted only when the
// handler's MENTOR operand is the very offset the profile draw reads (mon_res, the pointer it reads it through) and
// ENC = MENTOR + 5 -- so the object, the field and the pointer are tied together. Why it exists : 0x01B comes on a login
// or a job change, NOT on a zone, so after a plugin reload the locked-slot crosses were blank until the next job change.
// Bounded retry (every 5 s via mon_res, logged at the first try and every minute), never given up (rule 10).
u32 g_encOff = 0; bool g_encOk = false; int g_encTries = 0; DWORD g_encNext = 0;
static bool enc_res() {
    if (g_encOk) return true;
    const DWORD now = GetTickCount();
    if (g_encTries && (int)(now - g_encNext) < 0) return false;
    ++g_encTries; g_encNext = now + 5000;
    mon_res();
    const u32 h = aob_masked("8B 48 60 8D 70 6C 89 8A ?? ?? ?? ?? 8A 48 64 88 8A ?? ?? ?? ?? 8A 48 65 88 8A ?? ?? ?? ??");
    u32 enc = 0, men = 0;
    if (h && g_mentorOk && safe_read(h + 8, &enc) && safe_read(h + 0x1A, &men) && men == g_mon.mentorOff && enc == men + 5) {
        g_encOff = enc; g_encOk = true;
        windower::debug::log("NATIVEUI encumbrance resolved (try %d) : *(FFXiMain+%X) + 0x%X", g_encTries, g_mon.mentorPtrVar - ffximain_base(), enc);
    } else if (g_encTries == 1 || g_encTries % 12 == 0)
        windower::debug::log("NATIVEUI encumbrance NOT resolved (try %d : handler %d mentor %d enc 0x%X mentorOp 0x%X)", g_encTries, !!h, g_mentorOk ? 1 : 0, enc, men);
    return g_encOk;
}
bool read_encumbrance_mem(unsigned& out) {
    if (!enc_res()) return false;
    u32 pl = 0, v = 0;
    if (!safe_read(g_mon.mentorPtrVar, &pl) || !valid_ptr(pl) || !safe_read(pl + g_encOff, &v)) return false;
    out = v; return true;
}
// ---- Status -> Job / Master Levels : the client's player object P = *(&P), what its 0x01B handler keeps (Ghidra
// 2026-11-18, docs/notes/job-levels-re-2026-11-18.md section 5) -- every offset from the code's own operands, adopted
// only when the cross-checks of both clients hold : the same &P in A and B, ML = mastered + 4, levels = block + 0x44.
//   block (raw 0x01B from +0x04) : main job +4, sub job +7, unlocked mask u32 +8 (bit 0 = the support job, ignored)
//   levels P + lvOff + j (24) ; mastered mask u32 P + masOff ; master levels P + mlOff + j
struct JobsRes { u32 pVar, blockOff, lvOff, masOff, mlOff; };
JobsRes g_jr; bool g_jrOk = false; int g_jrTries = 0; DWORD g_jrNext = 0;
bool jobs_res() {
    if (g_jrOk) return true;
    const DWORD now = GetTickCount();
    if (g_jrTries && (int)(now - g_jrNext) < 0) return false;
    ++g_jrTries; g_jrNext = now + 5000;
    const u32 a = aob_masked("A1 ?? ?? ?? ?? 85 C0 75 01 C3 05 ?? ?? ?? ?? C3 8B 0D ?? ?? ?? ?? 85 C9 74 ?? 8B 44 24 04 3C 10 73 ?? 25 FF 00 00 00 8A 84 08 ?? ?? ?? ?? C3 3C 18 73 ?? 25 FF 00 00 00 8A 84 08 ?? ?? ?? ?? C3");
    const u32 b = aob_masked("8B 0D ?? ?? ?? ?? 85 C9 74 ?? 8B 44 24 04 3C 18 73 ?? 25 FF 00 00 00 8A 84 08 ?? ?? ?? ?? C3 32 C0 C3");
    const u32 c = aob_masked("8B 15 ?? ?? ?? ?? 85 D2 74 ?? 8A 4C 24 04 80 F9 18 73 ?? B8 01 00 00 00 D3 E0 23 82 ?? ?? ?? ?? F7 D8");
    u32 pA = 0, blk = 0, lv = 0, pB = 0, ml = 0, mas = 0;
    if (a && b && c && safe_read(a + 0x01, &pA) && safe_read(a + 0x0B, &blk) && safe_read(a + 0x3B, &lv)
        && safe_read(b + 0x02, &pB) && safe_read(b + 0x1A, &ml) && safe_read(c + 0x1C, &mas)
        && pA == pB && ml == mas + 4 && lv == blk + 0x44 && valid_ptr(pA) && blk < 0x100000) {
        g_jr.pVar = pA; g_jr.blockOff = blk; g_jr.lvOff = lv; g_jr.masOff = mas; g_jr.mlOff = ml; g_jrOk = true;
        windower::debug::log("NATIVEUI job levels resolved (try %d) : *(FFXiMain+%X), block +0x%X, levels +0x%X, mastered +0x%X, ML +0x%X", g_jrTries, pA - ffximain_base(), blk, lv, mas, ml);
    } else if (g_jrTries == 1 || g_jrTries % 12 == 0)
        windower::debug::log("NATIVEUI job levels NOT resolved (try %d : A %d B %d C %d)", g_jrTries, !!a, !!b, !!c);
    return g_jrOk;
}
bool jobs_read(NativeJobs& J) {
    memset(&J, 0, sizeof(J));
    if (!jobs_res()) return false;
    u32 P = 0; if (!safe_read(g_jr.pVar, &P) || !valid_ptr(P)) return false;
    unsigned char mj = 0, sj = 0;
    if (!rd8(P + g_jr.blockOff + 4, mj) || !rd8(P + g_jr.blockOff + 7, sj) || !safe_read(P + g_jr.blockOff + 8, &J.unlocked)
        || !safe_read(P + g_jr.masOff, &J.mastered)) return false;
    for (int j = 1; j <= 22; ++j) {
        if (!rd8(P + g_jr.lvOff + (u32)j, J.lvl[j]) || !rd8(P + g_jr.mlOff + (u32)j, J.ml[j])) return false;
        if (J.lvl[j] > 99 || J.ml[j] > 50) return false;
    }
    J.mjob = mj; J.sjob = sj;
    // the client's own override : once the stats are in, the MAIN job's level and ML come from the 0x061 mirror
    if (g_persData.ok && g_persData.mjob >= 1 && g_persData.mjob <= 22) {
        J.mjob = g_persData.mjob; J.sjob = g_persData.sjob;
        J.lvl[J.mjob] = (unsigned char)g_persData.mlvl; J.ml[J.mjob] = (unsigned char)g_persData.ml;
    }
    J.ok = J.mjob >= 1 && J.mjob <= 22 && J.lvl[J.mjob] >= 1;
    return J.ok;
}
// keep printable bytes only (names are ASCII ; the client's text may carry control codes)
void copy_name(char* dst, int cap, const char* src) {
    int n = 0;
    __try { for (; src && src[n] && n < cap - 1; ++n) dst[n] = ((unsigned char)src[n] >= 0x20 && (unsigned char)src[n] < 0x7F) ? src[n] : ' '; }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    dst[n] = 0;
}
typedef const char* (__cdecl* DecodeFn)(const unsigned char* src);
typedef const char* (__cdecl* TextFn)(int table, int id);
void chat_info_read(u32 obj) {
    NativeChatInfo c; memset(&c, 0, sizeof(c)); c.tellSel = -3;
    if (!chat_res()) { g_chat = c; return; }
    // Tell : the handler's choice, the tell history
    u32 hd = 0; short sel = -3;
    if (safe_read(obj + OBJ_HANDLER, &hd) && valid_ptr(hd)) rd16(hd + 0x14, sel);
    c.tellSel = sel;
    u32 tg = 0;
    if (safe_read(g_cr.tellPtrVar, &tg) && valid_ptr(tg)) {
        char nm[17] = { 0 };
        if (sel == -2) { __try { memcpy(nm, (const void*)(tg + 0x10E), 16); } __except (EXCEPTION_EXECUTE_HANDLER) { nm[0] = 0; } }
        else if (sel >= 0) {
            u32 cnt = 0;
            if (safe_read(tg + 0x88, &cnt) && cnt > 0 && cnt < 64) { const int i = sel >= (int)cnt ? (int)cnt - 1 : sel;
                __try { memcpy(nm, (const void*)(tg + 0x8C + i * 0x10), 16); } __except (EXCEPTION_EXECUTE_HANDLER) { nm[0] = 0; } }
        }
        copy_name(c.tell, sizeof(c.tell), nm);
    }
    // Linkshell 1 / 2 : the item worn in that slot, its colour, its shell's name (the client's own decoder)
    u32 inv = 0;
    if (ls_res() && safe_read(g_cr.invPtrVar, &inv) && valid_ptr(inv)) for (int k = 0; k < 2; ++k) {
        unsigned char idx = 0, bag = 0;
        if (!rd8(inv + g_lsr.idx + (k + 1), idx) || !idx || !rd8(inv + g_lsr.bag + (k + 1), bag)) continue;
        const u32 rec = inv + ((u32)bag * 0x51 + idx) * 0x2C + g_lsr.items;
        short id = 0; if (!rd16(rec, id) || id < 513 || id > 515) continue;
        const u32 ext = rec + 0x10;
        unsigned char b6 = 0, b7 = 0; rd8(ext + 6, b6); rd8(ext + 7, b7);
        const unsigned w6 = (unsigned)b6 | ((unsigned)b7 << 8);
        unsigned r = (w6 & 0xF) * 0xD + 0x38, g = ((w6 >> 4) & 0xF) * 0xD + 0x38, b = (b7 & 0xF) * 0xD + 0x38;   // half-intensity, as drawn
        r = r * 2 > 255 ? 255 : r * 2; g = g * 2 > 255 ? 255 : g * 2; b = b * 2 > 255 ? 255 : b * 2;
        c.lsItem[k] = id; c.lsArgb[k] = 0xFF000000u | (r << 16) | (g << 8) | b;
        const char* name = 0;
        __try { name = ((DecodeFn)g_cr.decode)((const unsigned char*)(ext + 9)); } __except (EXCEPTION_EXECUTE_HANDLER) { name = 0; }
        copy_name(c.ls[k], sizeof(c.ls[k]), name);
    }
    // Unity : the leader's name from the client's text table
    unsigned char fl = 0; u32 uid = 0;
    if (rd8(g_cr.unityFlag, fl) && (fl & 1) && safe_read(g_cr.unityId, &uid)) {
        uid &= 0x1F; if (uid > 0xB) uid = 0;
        c.unityId = (int)uid;
        if (uid) {
            const char* t = 0;
            __try { t = ((TextFn)g_cr.str)(0xC, 0x1A2 + (int)uid); } __except (EXCEPTION_EXECUTE_HANDLER) { t = 0; }
            copy_name(c.unity, sizeof(c.unity), t);
        }
    }
    c.ok = true;
    g_chat = c;
}

// ---- the client's menu EVENT function (FUN_054596F0 on the 2026-11-15 client) ----
// thiscall(menu object, event) ret 4 : 1-4 arrows, 5 validate, 6 cancel, 9 "the cursor was set" (the mouse), ...
typedef int (__thiscall* MenuEventFn)(u32 obj, int ev);
u32 g_menuEvent = 0; DWORD g_menuEventNext = 0; int g_menuEventTries = 0;
u32 menu_event_fn() {
    if (g_menuEvent) return g_menuEvent;
    const DWORD now = GetTickCount();
    if (g_menuEventTries && (int)(now - g_menuEventNext) < 0) return 0;    // a miss : retried every 5 s, never given up
    ++g_menuEventTries; g_menuEventNext = now + 5000;
    static const unsigned char SIG[21] = { 0x51, 0x55, 0x56, 0x8B, 0xF1, 0x57, 0x83, 0x7E, 0x10, 0x0E, 0x75, 0x09,
                                           0x5F, 0x5E, 0x33, 0xC0, 0x5D, 0x59, 0xC2, 0x04, 0x00 };
    const u32 at = aob_unique(SIG, 21, 0, 0);
    if (at) { g_menuEvent = at; windower::debug::log("NATIVEUI menu event function found : FFXiMain+0x%X (try %d)", at - ffximain_base(), g_menuEventTries); }
    else if (g_menuEventTries == 1 || g_menuEventTries % 12 == 0) windower::debug::log("NATIVEUI menu event function NOT found (try %d) -- the menu keeps working by keyboard / gamepad", g_menuEventTries);
    return g_menuEvent;
}
bool menu_event(u32 obj, int ev) {
    const u32 fn = menu_event_fn(); if (!fn) return false;
    __try { ((MenuEventFn)fn)(obj, ev); }
    __except (EXCEPTION_EXECUTE_HANDLER) { windower::debug::log("NATIVEUI menu event %d faulted", ev); return false; }
    return true;
}
// the menu, read NOW (not last frame's) : open, focused (no submenu on top), the row in range
u32 act_live_obj(int row) {
    NativeMenu m; u32 obj = 0;
    if (act_read(m, &obj) != 1 || !m.focused || row < 1 || row > m.n) return 0;
    return obj;
}

bool native_action_hover(int row) {
    const u32 obj = act_live_obj(row); if (!obj) return false;
    if (!wr16(obj + 0x4C, (short)row)) return false;
    return menu_event(obj, 9);
}
// the submenu, read NOW : open, focused, that entry shown and not refused
u32 sub_live_obj(int entry) {
    NativeEntryMenu m; u32 obj = 0;
    if (sub_read(m, &obj) != 1 || !m.focused) return 0;
    for (int i = 0; i < m.n; ++i) if (m.entry[i] == entry) return m.state[i] == 5 ? 0 : obj;
    return 0;
}
bool native_sub_hover(int entry) {
    const u32 obj = sub_live_obj(entry); if (!obj) return false;
    if (!wr16(obj + 0x4C, (short)entry)) return false;
    return menu_event(obj, 9);
}
bool native_sub_pick(int entry) {
    const u32 obj = sub_live_obj(entry); if (!obj) return false;
    short cur = 0; rd16(obj + 0x4C, cur);
    if (cur != entry && !native_sub_hover(entry)) return false;
    return menu_event(obj, 5);
}

// the main menu, read NOW : open, focused, that entry shown
u32 main_live_obj(int entry) {
    NativeEntryMenu m; u32 obj = 0;
    if (main_read(m, &obj) != 1 || !m.focused) return 0;
    for (int i = 0; i < m.n; ++i) if (m.entry[i] == entry) return obj;
    return 0;
}
bool native_main_hover(int entry) {
    const u32 obj = main_live_obj(entry); if (!obj) return false;
    if (!wr16(obj + 0x4C, (short)entry)) return false;
    return menu_event(obj, 9);
}
bool native_main_pick(int entry) {
    const u32 obj = main_live_obj(entry); if (!obj) return false;
    short cur = 0; rd16(obj + 0x4C, cur);
    if (cur != entry && !native_main_hover(entry)) return false;
    return menu_event(obj, 5);
}
// an entry menu named in W, read NOW : open, focused, that entry shown and not refused
u32 entry_live_obj(const char* const* W, int entry) {
    NativeEntryMenu m; u32 obj = 0;
    if (entry_read(W, m, &obj) != 1 || !m.focused) return 0;
    for (int i = 0; i < m.n; ++i) if (m.entry[i] == entry) return m.state[i] == 5 ? 0 : obj;
    return 0;
}
bool entry_hover(const char* const* W, int entry) {
    const u32 obj = entry_live_obj(W, entry); if (!obj) return false;
    if (!wr16(obj + 0x4C, (short)entry)) return false;
    return menu_event(obj, 9);
}
bool entry_pick(const char* const* W, int entry) {
    const u32 obj = entry_live_obj(W, entry); if (!obj) return false;
    short cur = 0; rd16(obj + 0x4C, cur);
    if (cur != entry && !entry_hover(W, entry)) return false;
    return menu_event(obj, 5);
}
bool native_main_sub_hover(int entry) { return entry_hover(MAIN_SUB_W, entry); }
bool native_unity_info_hover(int entry) { return entry_hover(QUEST_W, entry); }
bool native_unity_info_pick(int entry) { return entry_pick(QUEST_W, entry); }
bool native_scoption_hover(int entry) { return entry_hover(SCOPT_W, entry); }
static const char* const* shop_owner_w() { return g_shop.owner == 1 ? SHOPMAIN_W : g_shop.owner == 2 ? GUILDSHO_W : g_shop.owner == 4 ? BAZAAR_W : 0; }
bool native_shopmain_hover(int entry) { const char* const* W = shop_owner_w(); return g_shop.mainOpen && W && entry_hover(W, entry); }
bool native_shopmain_pick(int entry) { const char* const* W = shop_owner_w(); return g_shop.mainOpen && W && entry_pick(W, entry); }
const NativeShop& native_shop() { return g_shop; }
const NativeInspect& native_inspect() { return g_insp; }
const NativeLoot& native_loot() { return g_loot; }
const NativeMogMenus& native_mog_menus() { return g_mog; }
const NativeDelivery& native_delivery() { return g_dlv; }
const NativeJobSel& native_jobsel() { return g_js; }
const NativeRoomList& native_roomlist() { return g_room; }
const NativeAuction& native_auction() { return g_auc; }
bool native_auc_hover(const char* name, int entry) { if (!name || !g_auc.up || !auc_menu_name(name)) return false; const char* one[2] = { name, 0 }; return entry_hover(one, entry); }
bool native_auc_pick(const char* name, int entry) { if (!name || !g_auc.up || !auc_menu_name(name)) return false; const char* one[2] = { name, 0 }; return entry_pick(one, entry); }
bool native_jobsel_hover(int entry) { return g_js.open && entry_hover(JOBSEL_W, entry); }
bool native_jobsel_pick(int entry) { return g_js.open && entry_pick(JOBSEL_W, entry); }
bool native_dlv_hover(int entry) { return g_dlv.box && entry_hover(g_dlv.box == 1 ? POST1_W : DELIV_W, entry); }
bool native_dlv_pick(int entry) { return g_dlv.box && entry_pick(g_dlv.box == 1 ? POST1_W : DELIV_W, entry); }
bool native_dlvsub_hover(int entry) { return g_dlv.box && g_dlv.subOpen && entry_hover(g_dlv.box == 1 ? POST2_W : STRDL_W, entry); }
bool native_dlvsub_pick(int entry) { return g_dlv.box && g_dlv.subOpen && entry_pick(g_dlv.box == 1 ? POST2_W : STRDL_W, entry); }
bool native_mog_hover(const char* name, int entry) { if (!name || !in_list(name, MOG_W)) return false; const char* one[2] = { name, 0 }; return entry_hover(one, entry); }
bool native_mog_pick(const char* name, int entry) { if (!name || !in_list(name, MOG_W)) return false; const char* one[2] = { name, 0 }; return entry_pick(one, entry); }
bool native_loot_hover(int row) { return g_loot.open && entry_hover(LOOT_W, row + 1); }
bool native_loot_pick(int row) { return g_loot.open && entry_pick(LOOT_W, row + 1); }
bool native_lootope_hover(int entry) { return g_loot.opeOpen && entry_hover(LOOTOPE_W, entry); }
bool native_lootope_pick(int entry) { return g_loot.opeOpen && entry_pick(LOOTOPE_W, entry); }
bool native_lootall_pick() {
    if (!g_loot.allOpen) return false;
    if (g_loot.allFocused) return entry_pick(LNOWIN_W, 1);
    const u32 mgr = manager(); const u32 lo = mgr ? win_named(mgr, "loot") : 0;
    return lo && g_loot.focused && menu_event(lo, 8);                 // loot's event 8 : the focus to Pass all (validate next)
}
bool native_macro_edit_hover(int bar, int entry) { return (bar == 2 ? g_med.ed : g_med.pal) && entry_hover(bar == 0 ? MED_W1 : bar == 1 ? MED_W2 : MED_WM, entry); }
bool native_macro_edit_pick(int bar, int entry) { return (bar == 2 ? g_med.ed : g_med.pal) && entry_pick(bar == 0 ? MED_W1 : bar == 1 ? MED_W2 : MED_WM, entry); }
bool native_cfg_filter_hover(int entry) { const char* one[2] = { g_cff.name, 0 }; return g_cff.open && entry_hover(one, entry); }
bool native_cfg_filter_pick(int entry) { const char* one[2] = { g_cff.name, 0 }; return g_cff.open && entry_pick(one, entry); }
const NativeOlstat& native_olstat() { return g_ols; }
bool native_olstat_hover(int entry) { const char* one[2] = { "olstat", 0 }; return g_ols.open && entry_hover(one, entry); }
bool native_olstat_pick(int entry) { const char* one[2] = { "olstat", 0 }; return g_ols.open && entry_pick(one, entry); }
bool native_friends_hover(int row) { const char* one[2] = { "friend", 0 }; return g_frl.open && entry_hover(one, row); }
bool native_friends_pick(int row) { const char* one[2] = { "friend", 0 }; return g_frl.open && entry_pick(one, row); }
bool native_map_list_hover(int row) { const char* one[2] = { "mapv3", 0 }; return g_map.listOpen && entry_hover(one, row); }
bool native_map_list_pick(int row) { const char* one[2] = { "mapv3", 0 }; return g_map.listOpen && entry_pick(one, row); }
bool native_equip_sets_hover(int entry) { return g_es.open && entry_hover(ES_W, entry); }
bool native_equip_sets_pick(int entry) { return g_es.open && entry_pick(ES_W, entry); }
bool native_macro_books_hover(int entry) { return g_mbk.open && entry_hover(MBOOK_W, entry); }
bool native_macro_books_pick(int entry) { return g_mbk.open && entry_pick(MBOOK_W, entry); }
bool native_inspect_hover(int entry) { return g_insp.open && entry_hover(INSPECT_W, entry); }
bool native_inspect_pick(int entry) { return g_insp.open && entry_pick(INSPECT_W, entry); }
bool native_scoption_pick(int entry) { return entry_pick(SCOPT_W, entry); }
// a text list's row : its page scrolled first (codes 0x16 / 0x17, one row each -- bounded), then the hand on it (9),
// then validated (5) when asked. The list must have the focus.
bool textlist_goto(const char* name, int row, bool pick) {
    const u32 mgr = manager(); if (!mgr) return false;
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    TextList T; if (!tl_find(mgr, name, T) || T.obj != focus || row < 0 || row >= T.count) return false;
    for (int g = 0; g < 32 && (row < T.top || row >= T.top + T.vis); ++g) {
        const int was = T.top;
        if (!menu_event(T.obj, row < T.top ? 0x16 : 0x17)) return false;
        if (!tl_find(mgr, name, T) || T.top == was) return false;          // it did not scroll : stop
    }
    if (row < T.top || row >= T.top + T.vis) return false;
    const short ent = (short)(row - T.top + 1);
    short cur = 0; rd16(T.obj + 0x4C, cur);
    if (cur != ent) { if (!wr16(T.obj + 0x4C, ent) || !menu_event(T.obj, 9)) return false; }
    return pick ? menu_event(T.obj, 5) : true;
}
bool native_textlist_hover(const char* name, int row) { return textlist_goto(name, row, false); }
// an LS item's colour from its extdata (+6 low R, high G ; +7 low B ; 0..15), as the client draws it (x13 + 0x38).
// Checked 2026-11-26 against the client's own pearl : Inertia is BLUE (45 5F 86) -- the entity's plate tint (+0x1D4) holds
// the same colour as 0x00BBGGRR (86 5F 45), the plates swap it
unsigned ls_rgb(const unsigned char* ext) {
    const unsigned r = ext[6] & 15, g = ext[6] >> 4, b = ext[7] & 15;
    return 0xFF000000u | ((r * 13 + 0x38) << 16) | ((g * 13 + 0x38) << 8) | (b * 13 + 0x38);
}
// the LS name packed in the extdata (+9 : 6-bit chars, 1..26 a-z, 27..52 A-Z, 0x3E space ; 0 / 0x3F / any other code
// ends it, as the client's decoder FUN_0542D790 ; up to 20 -- the last one's second byte would be ext[0x18] : 0)
void ls_name(const unsigned char* ext, char* out, int cap) {
    int o = 0;
    for (int i = 0; i < 20 && o < cap - 1; ++i) {
        const int bit = i * 6, by = 9 + bit / 8, sh = bit % 8;
        const unsigned v = ((unsigned)ext[by] << 8 | (by + 1 < 0x18 ? (unsigned)ext[by + 1] : 0u)) >> (10 - sh) & 0x3F;
        if (!v || (v > 52 && v != 0x3E)) break;
        out[o++] = v <= 26 ? (char)('a' + v - 1) : v <= 52 ? (char)('A' + v - 27) : ' ';
    }
    out[o] = 0;
}
bool ls_item(u32 P, int container, int index, unsigned short& id, unsigned char* ext) {
    if (!g_lsrOk || container < 0 || container > 17 || index < 0 || index > 80) return false;
    const u32 it = P + g_lsr.items + (u32)(container * 0x51 + index) * 0x2C;
    return rd16(it, *(short*)&id) && rdblk(it + 0x10, ext, 0x18);
}
bool ls_equipped(int n, unsigned& lsId, unsigned& rgb, char* name, int cap) {
    lsId = 0; rgb = 0; if (cap) name[0] = 0;
    if (n < 1 || n > 2 || !ls_res()) return false;
    u32 P = 0; unsigned char ix = 0, ct = 0, ext[0x18]; unsigned short id = 0;
    if (!safe_read(g_lsr.pVar, &P) || !valid_ptr(P) || !rd8(P + g_lsr.idx + (u32)n, ix) || !rd8(P + g_lsr.bag + (u32)n, ct) || !ix) return false;
    if (!ls_item(P, ct, ix, id, ext) || !id) return false;
    memcpy(&lsId, ext, 4); rgb = ls_rgb(ext); ls_name(ext, name, cap);
    return true;
}
bool ls_read(u32 mgr, u32 focus, NativeLinkshell& L) {
    memset(&L, 0, sizeof(L)); L.cursor = -1;
    TextList T; if (!tl_find(mgr, "link5", T)) return false;
    u32 rows = 0; if (!safe_read(T.h + 0x38, &rows) || (T.count > 0 && !valid_ptr(rows))) return false;
    L.n = T.count; L.top = T.top; L.vis = T.vis > 16 ? 16 : T.vis; L.cursor = T.cursor;
    L.rx0 = T.rx0; L.ry0 = T.ry0; L.rx1 = T.rx1; L.ry1 = T.ry1; L.uiW = T.uiW; L.uiH = T.uiH;
    u32 P = 0; const bool pOk = ls_res() && safe_read(g_lsr.pVar, &P) && valid_ptr(P);
    unsigned char eq[2][2] = { { 0, 0 }, { 0, 0 } };
    if (pOk) for (int n = 1; n <= 2; ++n) { rd8(P + g_lsr.idx + (u32)n, eq[n - 1][0]); rd8(P + g_lsr.bag + (u32)n, eq[n - 1][1]); }
    for (int i = 0; i < L.vis && L.top + i < L.n; ++i) {
        u32 rec = 0, col = 0;
        if (!safe_read(rows + (u32)(L.top + i) * 0x54 + 0x48, &rec) || !safe_read(rows + (u32)(L.top + i) * 0x54 + 0x0C, &col)) return false;
        NativeLsRow& r = L.row[i]; r.col = col;
        unsigned char b[0x18];
        if (!valid_ptr(rec) || !rdblk(rec, b, 0x17)) continue;
        r.kind = b[2];
        int k = 0; for (; k < 20 && b[3 + k]; ++k) r.lsName[k] = (b[3 + k] >= 0x20 && b[3 + k] < 0x7F) ? (char)b[3 + k] : '?'; r.lsName[k] = 0;
        unsigned char ext[0x18]; unsigned short id = 0;
        if (pOk && ls_item(P, b[1], b[0], id, ext)) { r.itemId = id; r.rgb = ls_rgb(ext); if (!r.lsName[0]) ls_name(ext, r.lsName, sizeof(r.lsName)); }
        for (int n = 0; n < 2; ++n) if (b[0] && eq[n][0] == b[0] && eq[n][1] == b[1]) r.slot = (unsigned char)(n + 1);
    }
    static int said = 0;
    if (said < 6) { ++said; windower::debug::log("NATIVEUI linkshell : link5 %d rows (top %d, cursor %d) ; row 0 : item %u kind %d slot %d '%s' rgb %06X colour %08X", L.n, L.top, L.cursor,
        L.row[0].itemId, L.row[0].kind, L.row[0].slot, L.row[0].lsName, L.row[0].rgb & 0xFFFFFF, L.row[0].col); }
    L.focused = focus == T.obj; L.open = true;
    return true;
}
bool comment_read(u32 mgr, u32 focus, NativeComment& K) {
    memset(&K, 0, sizeof(K));
    const u32 o = win_named(mgr, "comment"); if (!o) return false;
    u32 h = 0; unsigned char b[0x20];
    if (!safe_read(o + OBJ_HANDLER, &h) || !valid_ptr(h) || !rdblk(h, b, sizeof(b))) return false;
    K.cmMode = b[0x16]; K.cmGenre = b[0x17]; K.cmLine = (signed char)b[0x14];
    if (K.cmMode > 6) return false;
    for (int i = 0; i < 3; ++i) {
        unsigned char t[0x29]; if (!rdblk(h + 0x1A + (u32)K.cmMode * 0x7B + (u32)i * 0x29, t, sizeof(t))) return false;
        memcpy(K.cmText[i], t, 0x28); K.cmText[i][0x28] = 0;
    }
    u32 in = 0; unsigned char act = 0;
    if (safe_read(h + 0x378, &in) && valid_ptr(in) && rd8(in + 0x694, act) && act == 1) {
        u32 len = 0; safe_read(in + 0x690, &len); if (len > 0x168) len = 0x168;
        if (rdblk(in + 0x3A0, K.cmLive, len)) { K.cmLiveN = (int)len; K.typing = true; }
    }
    if (!rd16(o + OBJ_RECT, K.rx0) || !rd16(o + OBJ_RECT + 2, K.ry0) || !rd16(o + OBJ_RECT + 4, K.rx1) || !rd16(o + OBJ_RECT + 6, K.ry1)) return false;
    u32 wh = 0; if (!safe_read(mgr + 0x80, &wh)) return false;
    K.uiW = (short)(wh & 0xFFFF); K.uiH = (short)(wh >> 16);
    if (K.uiW < 320 || K.uiH < 240 || K.uiW > 8000 || K.uiH > 8000) return false;
    if (K.ry0 >= K.uiH) { K.ry0 = (short)(K.ry0 - HIDE_DY); K.ry1 = (short)(K.ry1 - HIDE_DY); }
    K.focused = focus == o; K.open = true;
    return true;
}
// tskill1's entries : the hand on it (9), then validated (5) ; tskill1 must have the focus, a refused entry is not picked
bool synth_goto(int entry, bool pick) {
    const u32 mgr = manager(); if (!mgr || entry < 1 || entry > 10) return false;
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    const u32 to = win_named(mgr, "tskill1"); if (!to || to != focus) return false;
    if (entry_state(to, entry) == 5) return false;
    short cur = 0; rd16(to + 0x4C, cur);
    if (cur != entry && (!wr16(to + 0x4C, (short)entry) || !menu_event(to, 9))) return false;
    return pick ? menu_event(to, 5) : true;
}
bool native_synth_grid_hover(int entry) { return synth_goto(entry, false); }
bool native_synth_grid_pick(int entry) { return synth_goto(entry, true); }
// a Celestite list's row : the other list handed the focus first (code 8 switches them), then its row
bool cel_goto(int list, int row, bool pick) {
    const u32 mgr = manager(); if (!mgr) return false;
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    const char* want = list ? "fe_inven" : "fe_equip"; const char* other = list ? "fe_equip" : "fe_inven";
    TextList T; if (!tl_find(mgr, want, T)) return false;
    if (T.obj != focus) {
        TextList O; if (!tl_find(mgr, other, O) || O.obj != focus || !menu_event(O.obj, 8)) return false;
    }
    return textlist_goto(want, row, pick);
}
bool native_celestite_hover(int list, int row) { return cel_goto(list, row, false); }
// the equipment grid : its cell (entry 1..16) under the hand (9), validated (5) -- the grid must have the focus
bool equip_goto(int entry, bool pick) {
    const u32 mgr = manager(); if (!mgr || entry < 1 || entry > 16) return false;
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node); u32 obj = 0;
    for (int g = 0; valid_ptr(node) && g < 400 && !obj; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "equip") && rd8(o + OBJ_CLOSING, cl) && !cl) obj = o;
        node = next;
    }
    if (!obj) obj = win_named(mgr, "mcresed");                          // the equipment set's grid : the same entries
    if (!obj || obj != focus) return false;
    short cur = 0; rd16(obj + 0x4C, cur);
    if (cur != entry) { if (!wr16(obj + 0x4C, (short)entry) || !menu_event(obj, 9)) return false; }
    return pick ? menu_event(obj, 5) : true;
}
bool native_equip_hover(int entry) { return equip_goto(entry, false); }
bool native_equip_pick(int entry) { return equip_goto(entry, true); }
bool native_celestite_pick(int list, int row) { return cel_goto(list, row, true); }
bool native_jp_cat_tab(int dir) {                          // codes 3 / 4 : the client's left / right (its tabs)
    const u32 mgr = manager(); if (!mgr) return false;
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    TextList T; if (!tl_find(mgr, "jbpcat", T) || T.obj != focus) return false;
    return menu_event(T.obj, dir < 0 ? 3 : 4);
}
bool native_textlist_pick(const char* name, int row) { return textlist_goto(name, row, true); }
bool native_main_sub_pick(int entry) { return entry_pick(MAIN_SUB_W, entry); }
bool native_main_sort_hover(int entry) { return entry_hover(MAIN_SORT_W, entry); }
bool native_main_sort_pick(int entry) { return entry_pick(MAIN_SORT_W, entry); }
bool native_main_yn_hover(int entry) { return entry_hover(MAIN_YN_W, entry); }
bool native_main_yn_pick(int entry) { return entry_pick(MAIN_YN_W, entry); }

bool native_action_pick(int row) {
    const u32 obj = act_live_obj(row); if (!obj) return false;
    short cur = 0; rd16(obj + 0x4C, cur);
    if (cur != row && !native_action_hover(row)) return false;
    return menu_event(obj, 5);
}

// ---- the EXPANDED log "fulllog" : open, focus, its tab and scroll (native_ui.h) ----
NativeFullLog g_full = { false, false, 0, 0, 0, -1 };
const NativeFullLog& native_fulllog() { return g_full; }
static void fulllog_read(u32 mgr) {
    NativeFullLog F = { false, false, 0, 0, 0, 0, -1 };   // (logFocus -1 : none)
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    {   // WHICH window holds the focus : its name (the small log windows light AioHUD's boxes up)
        char fn[9] = { 0 }; u32 def = 0;
        if (valid_ptr(focus) && safe_read(focus + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, fn)) {
            if (!strcmp(fn, "logwindo")) F.logFocus = 0; else if (!strcmp(fn, "logwin2")) F.logFocus = 1;
        } else fn[0] = 0;
        // Closing the EXPANDED log hands the focus back to the small one (fulllog -> logwindo ; one more cancel -> none,
        // measured 2026-11-16). For the player that cancel CLOSED the chat : no highlight until it is selected anew.
        static bool fromFull = false; static char prevFn[9] = { 0 };
        if (strcmp(fn, prevFn)) { fromFull = F.logFocus >= 0 && !strcmp(prevFn, "fulllog"); lstrcpynA(prevFn, fn, sizeof(prevFn)); }
        if (fromFull) F.logFocus = -1;
        static char last[9] = { 1 }; static int said = 0;   // every change, bounded (a menu-heavy session must not flood)
        if (strcmp(fn, last) && said < 300) { ++said; lstrcpynA(last, fn, sizeof(last)); windower::debug::log("NATIVEUI focus -> '%s'", fn[0] ? fn : "(none)"); }
    }
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "fulllog")
            && rd8(o + OBJ_CLOSING, cl) && !cl) {
            u32 hd = 0; int tab = 0, back = 0, top = 0;
            if (safe_read(o + OBJ_HANDLER, &hd) && valid_ptr(hd) && safe_read(hd + 0x54, (u32*)&tab) && safe_read(hd + 0x20, (u32*)&back)
                && safe_read(hd + 0x1C, (u32*)&top) && tab >= 0 && tab <= 10 && back >= 0 && back < 100000) {
                F.open = true; F.focused = focus == o; F.tab = tab; F.back = back; F.top = top;
                { int lr = 0; if (safe_read(hd + 0x58, (u32*)&lr) && lr > 0 && lr < 200 && top >= 0 && top <= lr) F.last = lr; }   // the page's last row
            }
            break;
        }
        node = next;
    }
    static bool was = false;
    if (F.open != was) { was = F.open; windower::debug::log("NATIVEUI expanded log %s (tab %d)", F.open ? "opened" : "closed", F.tab); }
    g_full = F;
}

// ---- the NPC windows (NU_NPC) : dialogue rem4line / rem4li2 and answers query (native_ui.h) ----
const NativeNpc& native_npc() { return g_npc; }
namespace {
// glyphs -> ASCII : one u16 per character, code = ASCII - 0x20 ; >= 0x5F a control (dropped). Returns false on a fault.
bool npc_glyphs(u32 p, int n, char* out, int cap, unsigned short* ctl = 0) {
    out[0] = 0; if (n < 0 || n > 0x102) return false;
    unsigned short g[0x102];
    __try { memcpy(g, (const void*)p, (size_t)n * 2); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    int o = 0, nc = 0;
    for (int i = 0; i < n && o < cap - 1; ++i) {
        if (g[i] < 0x5F) out[o++] = (char)(g[i] + 0x20);
        else if (ctl && nc < 4) ctl[nc++] = g[i];
    }
    while (o > 0 && out[o - 1] == ' ') --o;
    out[o] = 0;
    // a bracket pair that only held a control glyph (a reward list's mark, 0x9C / 0xB9 : live 2026-11-21, "il y a () en
    // debut de tous les items") : dropped with the space after it
    for (int i = 0; out[i] && out[i + 1]; ) {
        if ((out[i] == '(' && out[i + 1] == ')') || (out[i] == '{' && out[i + 1] == '}') || (out[i] == '[' && out[i + 1] == ']')) {
            const int cut = out[i + 2] == ' ' ? 3 : 2; memmove(out + i, out + i + cut, strlen(out + i + cut) + 1);
        } else ++i;
    }
    return true;
}
// the open, not closing object of one of these windows (0 none)
u32 open_obj(u32 mgr, const char* const* names, char* nameOut = 0) {
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, o = 0, def = 0; unsigned char dead = 0, cl = 0; char nm[9];
        safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &o); rd8(node + 0x14, dead);
        if (!dead && valid_ptr(o) && safe_read(o + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && in_list(nm, names)
            && rd8(o + OBJ_CLOSING, cl) && !cl) { if (nameOut) memcpy(nameOut, nm, 9); return o; }
        node = next;
    }
    return 0;
}
const char* const NPC_TALK_W[] = { "rem4line", "rem4li2", 0 };
const char* const NPC_QUERY_W[] = { "query", 0 };
// the dialogue : -1 none shown, 0 unreadable, 1 read. Handler : +0x24 lines held, +0x58 the first shown (list node),
// a line value : +0x04 glyphs, +0x208 u16 their count (the leading controls counted).
int npc_talk_read(u32 mgr, NativeNpc& N) {
    const u32 obj = open_obj(mgr, NPC_TALK_W); if (!obj) return -1;
    u32 hd = 0, cnt = 0, node = 0;
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !safe_read(hd + 0x24, &cnt) || !safe_read(hd + 0x58, &node)) return 0;
    if (cnt == 0 || cnt > 4096 || !node) return -1;                  // open between two pages : nothing to show
    for (int g = 0; N.nLines < 4 && valid_ptr(node) && g < 16; ++g) {
        u32 val = 0, next = 0; unsigned char dead = 0; short len = 0;
        if (!safe_read(node + NODE_VAL, &val) || !safe_read(node + NODE_NEXT, &next) || !rd8(node + 0x14, dead)) return 0;
        if (!dead && valid_ptr(val)) {
            unsigned short g0 = 0;
            if (!rd16(val + 0x208, len) || len < 0 || len > 0x102 || !rd16(val + 4, (short&)g0)) return 0;
            if (!npc_glyphs(val + 4, len, N.line[N.nLines], sizeof(N.line[0]))) return 0;
            N.lead[N.nLines] = g0 == 0xFEFF;
            if (N.line[N.nLines][0]) ++N.nLines;
        }
        node = next;
    }
    N.talk = N.nLines > 0;
    return N.talk ? 1 : -1;
}
// the answers : -1 none, 0 unreadable, 1 read. Handler : +0x14 the choice list (+0x24 count), +0x30 selected, +0x32 top,
// +0x36 / +0x38 the question's length / glyphs ; a choice value : +0x04 glyphs, +0x106 u8 their count.
int npc_query_read(u32 mgr, NativeNpc& N, u32* objOut = 0) {
    if (objOut) *objOut = 0;
    const u32 obj = open_obj(mgr, NPC_QUERY_W); if (!obj) return -1;
    u32 hd = 0, cnt = 0, node = 0; short sel = 0, top = 0, qn = 0;
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !safe_read(hd + 0x24, &cnt) || !safe_read(hd + 0x14, &node)
        || !rd16(hd + 0x30, sel) || !rd16(hd + 0x32, top) || !rd16(hd + 0x36, qn)) return 0;
    if (cnt == 0) return -1;                                          // answered, closing
    if (cnt > 64 || sel < 0 || top < 0 || qn < 0 || qn > 0x100) return 0;
    if (!npc_glyphs(hd + 0x38, qn, N.question, sizeof(N.question))) return 0;
    for (int g = 0; N.n < 32 && valid_ptr(node) && g < 80; ++g) {
        u32 val = 0, next = 0; unsigned char dead = 0, len = 0;
        if (!safe_read(node + NODE_VAL, &val) || !safe_read(node + NODE_NEXT, &next) || !rd8(node + 0x14, dead)) return 0;
        if (!dead && valid_ptr(val)) {
            if (!rd8(val + 0x106, len) || len > 0x7E || !npc_glyphs(val + 4, len, N.choice[N.n], sizeof(N.choice[0]), N.ctl[N.n])) return 0;
            ++N.n;
        }
        node = next;
    }
    if (N.n < 1) return 0;
    N.sel = sel; N.top = top;
    {   // the item description opened WITH the answers (a shop list) : the item it shows
        static const char* const II[] = { "iteminfo", 0 };
        const u32 io = open_obj(mgr, II); u32 ih = 0; short id = 0;
        if (io && safe_read(io + OBJ_HANDLER, &ih) && valid_ptr(ih) && rd16(ih + 0x24, id)) N.itemId = (unsigned short)id;
    }
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    N.queryFocused = focus == obj;
    N.query = true;
    if (objOut) *objOut = obj;
    return 1;
}
void npc_poll(bool on) {
    if (!on) { memset(&g_npc, 0, sizeof(g_npc)); g_npcBad = 0; g_npcFail = false; return; }
    const u32 mgr = manager();
    static NativeNpc N; memset(&N, 0, sizeof(N));
    const int rt = mgr ? npc_talk_read(mgr, N) : -1;
    const int rq = mgr ? npc_query_read(mgr, N) : -1;
    if (rt == 0) { N.talk = false; N.nLines = 0; }
    if (rq == 0) { N.query = false; N.n = 0; }
    g_npc = N;
    const DWORD now = GetTickCount();
    if (rt == 0 || rq == 0) {   // shown by the client but not readable : never leave the player without its NPC text
        if (++g_npcBad == 3 && !g_npcFail) { g_npcFail = true; windower::debug::log("NATIVEUI NPC windows : unreadable (talk %d, query %d) -- the client's own are shown", rt, rq); }
        g_npcGoodSince = 0;
        g_npc.fail = g_npcFail;
        return;
    }
    g_npcBad = 0;
    if (g_npcFail && (rt == 1 || rq == 1)) {
        if (!g_npcGoodSince) g_npcGoodSince = now;
        else if (now - g_npcGoodSince >= 5000) { g_npcFail = false; windower::debug::log("NATIVEUI NPC windows : read again -- AioHUD's back"); }
    }
    g_npc.fail = g_npcFail;                                   // during the 5 s recovery the client's are still the ones shown
    static bool wasT = false, wasQ = false;   // the success path, logged (rule 10) : one line per open
    if (N.talk != wasT) { wasT = N.talk; if (N.talk) windower::debug::log("NATIVEUI NPC dialogue : %d line(s), first '%.60s'", N.nLines, N.line[0]); }
    if (N.query != wasQ) {
        wasQ = N.query;
        if (N.query) {
            windower::debug::log("NATIVEUI NPC question '%.60s' : %d choice(s)", N.question, N.n);
            // the control glyphs of each answer (the client's colours, being mapped 2026-11-17) : only answers that carry some
            for (int i = 0; i < N.n && i < 32; ++i) if (N.ctl[i][0])
                windower::debug::log("NATIVEUI NPC   answer %d '%.40s' controls %04X %04X %04X %04X", i, N.choice[i], N.ctl[i][0], N.ctl[i][1], N.ctl[i][2], N.ctl[i][3]);
        }
    }
}
// the answers, read NOW, open and driven by the player
u32 npc_live_query(NativeNpc& N) {
    const u32 mgr = manager(); if (!mgr) return 0;
    memset(&N, 0, sizeof(N)); u32 obj = 0;
    if (npc_query_read(mgr, N, &obj) != 1 || !N.queryFocused) return 0;
    return obj;
}
} // namespace

bool native_npc_hover(int choice) {
    NativeNpc N; const u32 obj = npc_live_query(N);
    if (!obj || choice < 0 || choice >= N.n) return false;
    if (N.sel == choice) return true;
    if (choice >= N.top && choice < N.top + 3) {                     // on the client's page : its mouse hover (event 9)
        if (!wr16(obj + 0x4C, (short)(choice - N.top + 1))) return false;
        return menu_event(obj, 9);
    }
    // off its page : step there with the arrows (1 down, 2 up), the client scrolling as it does for the keys
    for (int g = 0; g < 40 && N.sel != choice; ++g) {
        if (!menu_event(obj, choice > N.sel ? 1 : 2)) return false;
        NativeNpc M; if (npc_live_query(M) != obj) return false;
        if (M.sel == N.sel) return false;                             // the client did not move : stop, never loop
        N = M;
    }
    return N.sel == choice;
}
bool native_npc_pick(int choice) {
    if (!native_npc_hover(choice)) return false;
    NativeNpc N; const u32 obj = npc_live_query(N);
    if (!obj || N.sel != choice || choice < N.top || choice >= N.top + 3) return false;
    if (!wr16(obj + 0x4C, (short)(choice - N.top + 1))) return false;   // validate reads the row : selected = top + row - 1
    return menu_event(obj, 5);
}
void native_npc_box(float x, float y, float w, float h, bool card) {
    g_npcBoxR[0] = x; g_npcBoxR[1] = y; g_npcBoxR[2] = w; g_npcBoxR[3] = h; g_npcCard = card && w > 0.0f;
    if (w > 0.0f) g_npcBoxMs = GetTickCount();
}
bool native_npc_next() {
    const u32 mgr = manager(); if (!mgr) return false;
    const u32 obj = open_obj(mgr, NPC_TALK_W); if (!obj) return false;
    return menu_event(obj, 5);
}

// ---- the auto-translate picker `fep` (native_ui.h ; live 2026-11-17, //aio feplog) ----
const NativeFep& native_fep() { return g_fep; }
void native_fep_drawn() { g_fepDrawnMs = GetTickCount(); }
namespace {
const char* const FEP_W[] = { "fep", 0 };
// cp932 bytes -> UTF-8 (the client's text : ASCII, its 【】 brackets, Japanese on a JP client)
void fep_utf8(const unsigned char* s, int n, char* out, int cap) {
    out[0] = 0; if (n <= 0) return;
    wchar_t w[200]; const int wn = MultiByteToWideChar(932, 0, (const char*)s, n, w, 199);
    if (wn <= 0) return;
    const int o = WideCharToMultiByte(CP_UTF8, 0, w, wn, out, cap - 1, 0, 0);
    out[o > 0 ? o : 0] = 0;
}
// -1 not open, 0 open but unreadable, 1 read. objOut : the open object.
int fep_read(u32 mgr, NativeFep& F, u32* objOut = 0) {
    if (objOut) *objOut = 0;
    const u32 obj = open_obj(mgr, FEP_W); if (!obj) return -1;
    u32 hd = 0, back = 0, in = 0, cnt = 0, sel = 0, items = 0; unsigned char on = 0, ext = 0;
    if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !safe_read(hd + 0x08, &back) || back != obj) return 0;
    if (!safe_read(hd + 0x14, &in) || !valid_ptr(in) || !rd8(in + 0x8C81, on)) return 0;
    g_fepIn = in;                                                    // the input system : read alone while the window is shut
    if (!on) return -1;                                               // validated / escaped : closing
    if (!safe_read(in + 0x8C84, &sel) || !safe_read(hd + 0x1C, &cnt) || !rd8(hd + 0x21F8, ext)) return 0;
    if (cnt == 0) return -1;
    if (cnt > 4096 || sel >= cnt) return 0;
    if (ext) { if (!safe_read(hd + 0x21E8, &items) || !valid_ptr(items)) return 0; } else items = hd + 0x20;
    F.count = (int)cnt; F.sel = (int)sel; F.top = (F.sel / 7) * 7;
    F.rows = F.count - F.top < 7 ? F.count - F.top : 7;
    { const u32 pa = ffximain_base() ? ffximain_base() + 0x663F10 : 0; unsigned char t[40] = { 0 };   // 0x059A3F10 - 0x05340000
      if (pa) { __try { memcpy(t, (const void*)pa, 39); } __except (EXCEPTION_EXECUTE_HANDLER) { t[0] = 0; } }
      int n = 0; while (n < 39 && t[n] >= 0x20 && t[n] < 0x7F) ++n;
      memcpy(F.prefix, t, (size_t)n); F.prefix[n] = 0; }
    // the TOP level, nothing typed : every row is a category (live 2026-11-17 : 43 "Key Items" / 44 "Items" carry
    // neither the brackets nor a category id -- they open the item search)
    u32 path = 1; safe_read(in + 0xEC2C, &path);
    const bool allCats = path == 0 && !F.prefix[0];
    for (int i = 0; i < F.rows; ++i) {
        const u32 it = items + (u32)(F.top + i) * 0x10; u32 tp = 0, len = 0, id = 0;
        if (!safe_read(it + 4, &tp) || !safe_read(it + 8, &len) || !safe_read(it + 0xC, &id) || !valid_ptr(tp) || len > 190) return 0;
        unsigned char b[192] = { 0 };
        __try { memcpy(b, (const void*)tp, len); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
        int a = (int)len, sb = -1;                                    // the main part ; the greyed part after 0x06 / a NUL
        for (int j = 0; j < (int)len; ++j) if (b[j] == 0x06 || b[j] == 0) { a = j; sb = j + 1; break; }
        const unsigned char* m = b; int mn = a;
        if (mn >= 4 && m[0] == 0x81 && m[1] == 0x79 && m[mn - 2] == 0x81 && m[mn - 1] == 0x7A) { F.cat[i] = true; m += 2; mn -= 4; }
        // 〔Key Items〕 (id 00000213) / 〔Items〕 (00000207) : the item searches, in the other brackets (live 2026-11-17)
        else if (mn >= 4 && m[0] == 0x81 && m[1] == 0x6B && m[mn - 2] == 0x81 && m[mn - 1] == 0x6C) { F.cat[i] = true; m += 2; mn -= 4; }
        // the auto-translate id (lang, 02, category, index) : index 0 = the CATEGORY itself (live : 00010202 Greetings ..
        // 00150202 ; a phrase 0C020202). The last two of the list (43 / 44, 2026-11-17) carry 〔〕, handled above.
        if (!F.cat[i] && (allCats || ((id & 0xFFFF) == 0x0202 && (id >> 24) == 0 && ((id >> 16) & 0xFF) != 0))) {
            F.cat[i] = true;
            static int said = 0;
            if (said < 8) { ++said; char hx[100]; int o = 0; for (int j = 0; j < (int)len && j < 30; ++j) o += _snprintf(hx + o, sizeof(hx) - o, "%02X", b[j]);
                            windower::debug::log("NATIVEUI auto-translate picker : category %08X without brackets, %u byte(s) %s", id, len, hx); }
        }
        fep_utf8(m, mn, F.row[i], sizeof(F.row[0]));
        if (sb >= 0 && sb < (int)len) fep_utf8(b + sb, (int)len - sb, F.sub[i], sizeof(F.sub[0]));
    }
    u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
    F.focused = focus == obj;
    F.open = true;
    if (objOut) *objOut = obj;
    return 1;
}
void fep_poll(bool on) {
    if (!on) { memset(&g_fep, 0, sizeof(g_fep)); return; }
    const u32 mgr = manager();
    static NativeFep F; memset(&F, 0, sizeof(F));
    const int r = mgr ? fep_read(mgr, F) : -1;
    if (r == 0) {                                                     // shown by the client, not readable : the client's own
        memset(&F, 0, sizeof(F)); F.fail = true;
        if (g_fepBadLog < 20) { ++g_fepBadLog; windower::debug::log("NATIVEUI auto-translate picker : unreadable -- the client's own is brought back"); }
    }
    static bool was = false;
    if (F.open != was) { was = F.open; if (F.open) windower::debug::log("NATIVEUI auto-translate picker : %d row(s), prefix '%s', first '%.40s'%s", F.count, F.prefix, F.row[0], F.cat[0] ? " (categories)" : ""); }
    if (F.open) F.picking = true;
    else if (g_fepIn) { unsigned char on2 = 0; F.picking = valid_ptr(g_fepIn) && rd8(g_fepIn + 0x8C81, on2) && on2 != 0; }
    g_fep = F;
}
u32 fep_live(NativeFep& F) {
    const u32 mgr = manager(); if (!mgr) return 0;
    memset(&F, 0, sizeof(F)); u32 obj = 0;
    if (fep_read(mgr, F, &obj) != 1 || !F.focused) return 0;
    return obj;
}
} // namespace
bool native_fep_hover(int idx) {
    NativeFep F; const u32 obj = fep_live(F);
    if (!obj || idx < F.top || idx >= F.top + F.rows) return false;
    if (F.sel == idx) return true;
    if (!wr16(obj + 0x4C, (short)(idx - F.top + 2))) return false;  // the client's rows are 2..8 (1 = its counter)
    return menu_event(obj, 9);
}
bool native_fep_pick(int idx) {
    if (!native_fep_hover(idx)) return false;
    NativeFep F; const u32 obj = fep_live(F);
    if (!obj || F.sel != idx) return false;
    return menu_event(obj, 5);
}
bool native_fep_step(int d) {
    NativeFep F; const u32 obj = fep_live(F);
    return obj && menu_event(obj, d > 0 ? 1 : 2);
}

static int g_uiW = 0, g_uiH = 0;   // the client's UI screen (manager+0x80), 0 = not read yet
bool native_ui_size(int& w, int& h) { w = g_uiW; h = g_uiH; return g_uiW > 0 && g_uiH > 0; }
void native_ui_tick(bool inWorld) {
    const UiConfig& c = ui_config();
    g_full.open = false; g_full.logFocus = -1;             // read again below this frame, or not open (never stale)
    if (!(inWorld && (c.nuHide & NU_ACT))) { g_act.open = false; g_sub.open = false; g_list.open = false; }   // never a stale menu once the option is off / logged out
    if (!(inWorld && (c.nuHide & NU_NPC))) { g_npc.talk = false; g_npc.query = false; }
    if (!(inWorld && (c.nuHide & NU_MAIN))) { g_mainM.open = false; g_mainSub.open = false; g_mainSort.open = false; g_mainNative = false; }
    // only while a character is in the world : the title, login and char-select menus are the client's own business
    const bool docking = c.chDock && c.chShow[0] && (c.chDock == 2 || c.chDockRect[2] > 0.0f);   // the game's input line : under / inside AioHUD's chat box
    const bool wanted = inWorld && (c.nuHide != 0 || c.nuMenuDx != 0 || c.nuMenuDy != 0 || docking || c.plShow || c.partyShow || c.allyShow);   // party / alliance : the game's windows follow AioHUD's boxes   // plShow : the names alone (audit 2026-11-26 : they never polled without another window)
    // A crashed session's undo file must be honoured even when nothing is configured any more -- otherwise the
    // early-out below would never resolve, and the records it names would stay shifted until the client restarts.
    static int pendingRecovery = -1;
    if (pendingRecovery < 0) {
        const aio::undo::Hooks h = { undo_alive, nullptr, nullptr, nullptr };
        pendingRecovery = aio::undo::pending(undo_dir(), (unsigned)GetCurrentProcessId(), h) ? 1 : 0;
    }
    if (pendingRecovery == 1 && g_recovered) pendingRecovery = 0;
    if (!wanted && !g_anyApplied && pendingRecovery == 0) {   // the normal case for most players : two compares
        const bool configured = c.nuHide != 0 || c.nuMenuDx != 0 || c.nuMenuDy != 0 || c.partyShow || c.allyShow;
        const char* why = configured ? "waiting : no character logged in (title / char-select stay native)" : "not needed (nothing hidden or moved)";
        if (g_lastSig != 0 || strcmp(g_why, why)) { g_lastSig = 0; lstrcpynA(g_why, why, sizeof(g_why)); }
        return;
    }
    if (!resolve()) { g_mainM.open = false; g_mainSub.open = false; g_mainSort.open = false; g_mainNative = false; g_act.open = false; g_sub.open = false; g_list.open = false; g_npc.talk = false; g_npc.query = false; g_fep.open = false; g_tb.ok = false; g_mc.ok = false; g_mc.open = 0; g_net.ok = false; g_trade.open = false; g_dlg.open = false; return; }        // (resolve() runs the crash recovery once, when it succeeds)
    {   u32 wh = 0; const u32 mg = manager();   // the UI screen, once a tick (the menus' text follows its scale)
        if (mg && safe_read(mg + 0x80, &wh)) { const int uw = (short)(wh & 0xFFFF), uh = (short)(wh >> 16);
            if (uw >= 320 && uh >= 240 && uw <= 8000 && uh <= 8000 && (uw != g_uiW || uh != g_uiH)) {
                g_uiW = uw; g_uiH = uh; windower::debug::log("NATIVEUI UI screen %dx%d (the menus' text follows its scale)", uw, uh); } } }
    if (inWorld) fulllog_read(manager()); else g_full.open = false;   // the expanded log : AioHUD's Discussion box unfolds
    act_poll(wanted && (c.nuHide & NU_ACT));
    main_poll(wanted && (c.nuHide & NU_MAIN));
    {   // Mog House -> Layout -> Mog Safe / Mog Safe 2 : the furnishings to place are the client's `inventor` list, opened
        // with the focus left on `bankmenu` (or a rmlo* step) and no main menu -- main_poll never read it, the game's own
        // list showed (2026-11-27). Read as the Items list ; drawn by the Items drawer (NU_MAIN) with a "Furnishings" title.
        // Both switches : the Mog House's (NU_NPC, whose flow this is) and Items' (NU_MAIN, whose drawer draws it).
        static bool lay = false;
        if (lay) { lay = false; g_items.open = false; g_items.layout = false; }   // re-read every frame : never a stale list
        if (wanted && (c.nuHide & NU_MAIN) && (c.nuHide & NU_NPC) && !g_items.open && !g_mainM.open) {
            u32 focus = 0; const u32 fp = aio::fm_addr(aio::FM_MENU_PTR); if (fp) safe_read(fp, &focus);
            char fn[9] = { 0 }; u32 def = 0;
            if (!(valid_ptr(focus) && safe_read(focus + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, fn))) fn[0] = 0;
            // the FLOW, not one window : the focus passes rmlo* -> bankmenu -> the list itself (`inventor`, measured live
            // 2026-11-27) ; a focus anywhere else ends it, so another flow's `inventor` (trade, delivery...) is never taken
            static bool inLayout = false;
            if (!strcmp(fn, "bankmenu") || !strncmp(fn, "rmlo", 4)) inLayout = true;
            else if (strcmp(fn, "inventor") && strcmp(fn, "iteminfo")) inLayout = false;
            const bool layFocus = inLayout;
            if (layFocus && items_read(manager(), focus, g_items, true) && !g_items.binMode && !g_items.synMode && !g_items.viewBag) {
                g_items.layout = true; g_items.focused = true; lay = true;
                static int said = 0; if (said < 6) { ++said; windower::debug::log("NATIVEUI layout : the furnishings list (inventor, focus '%s') read -- AioHUD draws it (%d rows, top %d, cursor %d)", fn, g_items.itN, g_items.itTop, g_items.itCursor); }
            } else if (g_items.open && !lay) { g_items.open = false; }   // a partial read : the client's list stays
        }
    }
    if (wanted) item_extra_poll(manager()); else g_iix[0].id = g_iix[1].id = 0;   // the item cards' page 2
    npc_poll(wanted && (c.nuHide & NU_NPC));
    topbar_poll(wanted && (c.nuHide & NU_HELP));          // the top bar (menu name + help) : AioHUD's own
    macro_poll(wanted && (c.nuHide & NU_MACRO), manager());   // the Ctrl / Alt macro bar : AioHUD's own
    { u32 focus = 0; const u32 fp = fm_addr(FM_MENU_PTR); if (fp) safe_read(fp, &focus);
      macro_books_poll(wanted && (c.nuHide & NU_MAIN) && mc_res(), manager(), focus);     // MacroPalette's book list
      macro_edit_poll(wanted && (c.nuHide & NU_MAIN) && mc_res(), manager(), focus);     // ... and its editor
      equip_sets_poll(wanted && (c.nuHide & NU_MAIN), manager(), focus);                 // ... and the equipment sets
      cfg_filter_poll(wanted && (c.nuHide & NU_NPC), manager(), focus);                  // Config's filter lists
      map_poll(wanted && (c.nuHide & NU_MAIN), manager(), focus);
      friends_poll(wanted && (c.nuHide & NU_MAIN), manager(), focus);
      plates_poll();                                                                      // the name plates (one frame)
      olstat_poll(wanted && (c.nuHide & NU_MAIN), manager(), focus); }                            // the map (its whole-screen draw)
    net_poll(wanted && (c.nuHide & NU_NET));                                              // the connection box (netstat) : AioHUD's own
    buffwin_poll(wanted && (c.nuHide & NU_BUFF), manager());   // your buff icons : AioHUD's own, where the client puts them
    if (wanted && (eff_hide(c) & NU_BUFF)) ensure_event_hook();   // the buff cursor's left / right walk AioHUD's order
    trade_poll(wanted && (c.nuHide & NU_TRADE), manager());   // the player trade : AioHUD's own
    dialog_poll(wanted && (c.nuHide & NU_DIALOG), manager());  // the Yes / No confirms : AioHUD's own
    shop_poll(wanted && (c.nuHide & NU_NPC), manager());       // the NPC shop : Buy / Sell, its list, the quantity
    inspect_poll(wanted && (c.nuHide & NU_ACT), manager());    // a player's Check : AioHUD's own
    loot_poll(wanted && (c.nuHide & NU_ACT), manager());       // Treasure : the list, Lot / Pass, Pass all
    mog_poll(wanted && (c.nuHide & NU_NPC), manager());        // the Mog House's menus : AioHUD's own
    dlv_poll(wanted && (c.nuHide & NU_NPC), manager());        // the delivery box : AioHUD's own (not while the name is typed)
    jobsel_poll(wanted && (c.nuHide & NU_NPC), manager());     // Change Jobs : the job grid
    room_poll(wanted && (c.nuHide & NU_NPC), manager());       // Remodel : the styles
    auc_poll(wanted && (c.nuHide & NU_NPC), manager());        // the auction house : its menus, lists, the price
    if (wanted && (c.nuHide & NU_NPC)) ensure_text_capture();     // the unnamed lists' rows (hk_txcore & co)
    gen_poll(wanted && (c.nuHide & NU_NPC), manager(), eff_hide(c));   // the generic engine : the census, the plain menus
    rgb_poll(wanted && (c.nuHide & NU_NPC), manager());                  // Font Colors' RGB editor
    gauges_poll(wanted && (eff_hide(c) & NU_PARTY), manager());        // the cast / HP-MP-TP gauges (redrawn) ; eff_hide : NU_PARTY FOLLOWS partyShow since 1.1.4, the stored bit is stale
    if (wanted) sig_resolve();                                           // the item a card asked about : its maker (any bag)
    if (wanted) { const int lg = native_client_lang(); if (lg >= 0) menu_dat_load(lg); }   // the menus' image labels (the client's DAT)
    if (wanted && (c.nuHide & NU_NPC)) { static int gLog[GEN_MENUS] = { 0 }, glLog = 0; for (int i = 0; i < g_gen.n; ++i) park_named(manager(), g_gen.m[i].name, gLog[i], "generic -> a menu");
        if (g_gen.list) park_named(manager(), g_gen.listName, glLog, "generic -> a list");
        static int thLog2 = 0; if (g_gen.list && !strcmp(g_gen.listName, "msglist")) park_named(manager(), "titlehan", thLog2, "Messages -> its header");
        static int ggLog = 0; if (g_gen.grid) park_named(manager(), g_gen.gm.name, ggLog, "generic -> a grid");
        static int gpLog[2] = { 0 }; for (int i = 0; i < g_gen.np; ++i) park_named(manager(), g_gen.p[i].name, gpLog[i], "generic -> a panel");
        static int rgbLog = 0; if (g_rgbEd.open) park_named(manager(), "textcol3", rgbLog, "Font Colors -> the RGB editor");
        static int tc2Log = 0; for (int i = 0; i < g_gen.np; ++i) if (!strcmp(g_gen.p[i].name, "textcol1")) park_named(manager(), "textcol2", tc2Log, "Font Colors -> its sample (textcol1's title)"); }
    if (wanted && (c.nuHide & NU_NPC) && g_auc.up && !g_aucNot) {
        static int a1 = 0, a2 = 0, a3 = 0, a4 = 0, a5 = 0, a6 = 0;
        if (g_auc.menuOpen) park_named(manager(), g_auc.menu.name, a1, "Auction -> a menu");
        if (g_auc.listOpen) park_named(manager(), "auclist", a2, "Auction -> the list");
        if (g_auc.histOpen) park_named(manager(), "auchisto", a3, "Auction -> the price history");
        if (g_auc.priceUp) { park_named(manager(), "moneyctr", a4, "Auction -> the price"); park_named(manager(), "money", a5, "Auction -> Current Gil"); }
        if (g_auc.invOpen) park_named(manager(), "inventor", a6, "Auction -> your items");
    }
    if (wanted && (c.nuHide & NU_NPC) && g_room.open) { static int rmLog = 0; park_named(manager(), "roomlist", rmLog, "Remodel -> the styles"); }
    if (wanted && (c.nuHide & NU_NPC) && g_js.open) { static int jsLog = 0; park_named(manager(), "jobcselu", jsLog, "Change Jobs -> the jobs"); }
    if (wanted && (c.nuHide & NU_NPC) && g_dlv.box) {
        static int d1 = 0, d2 = 0, d3 = 0, d4 = 0, d5 = 0;
        park_named(manager(), g_dlv.box == 1 ? "post1" : "delivery", d1, "Delivery box -> the slots");
        park_named(manager(), g_dlv.box == 1 ? "post2" : "stringdl", d2, "Delivery box -> the actions / the recipient");
        park_named(manager(), "iteminfo", d3, "Delivery box -> the item card");
        park_named(manager(), "money", d4, "Delivery box -> Current Gil");
        park_named(manager(), "inventor", d5, "Delivery box -> the inventory");
        static int d6 = 0, d7 = 0;
        if (g_dlv.gilUp) park_named(manager(), "moneyctr", d6, "Delivery box -> the gil to send");
        if (g_dlv.qtyUp) park_named(manager(), "itemctrl", d7, "Delivery box -> the count");
    }
    if (wanted && (c.nuHide & NU_NPC)) {
        static int mgLog[8] = { 0 };
        for (int i = 0; i < g_mog.n; ++i) { int w = 0; while (MOG_W[w] && strcmp(MOG_W[w], g_mog.m[i].name)) ++w; if (MOG_W[w]) park_named(manager(), MOG_W[w], mgLog[w & 7], "Mog House -> a menu"); }
    }
    if (wanted && (c.nuHide & NU_ACT) && g_loot.open) {
        static int lLog = 0, oLog = 0, aLog = 0, cLog = 0;
        park_named(manager(), "loot", lLog, "Treasure -> the list");
        park_named(manager(), "lootope", oLog, "Treasure -> Lot / Pass");
        park_named(manager(), "lnowin", aLog, "Treasure -> Pass all");
        park_named(manager(), "iteminfo", cLog, "Treasure -> the item card");
    }
    if (wanted && (c.nuHide & NU_ACT) && g_insp.open) {
        static int inLog = 0, icLog = 0, ccLog = 0;
        park_named(manager(), "inspect", inLog, "Check -> the grid");
        park_named(manager(), "iteminfo", icLog, "Check -> the item card");
        park_named(manager(), "comment", ccLog, "Check -> the comment");
    }
    if (wanted && (c.nuHide & NU_NPC) && g_shop.owner) {
        static int smLog = 0, slLog = 0, sqLog = 0, siLog = 0, sgLog = 0, ggLog = 0, bzLog = 0;
        if (g_shop.owner == 1) park_named(manager(), "shopmain", smLog, "Shop -> Buy / Sell");
        if (g_shop.owner == 2) park_named(manager(), "guildsho", ggLog, "Guild shop -> Buy / Sell");
        if (g_shop.owner == 4) park_named(manager(), "bazaar", bzLog, "Your bazaar -> Set prices / Comment");
        if (g_shop.open) {
            park_named(manager(), "shop", slLog, "Shop -> the list");
            park_named(manager(), "iteminfo", siLog, "Shop -> the item card");
            park_named(manager(), "money", sgLog, "Shop -> Current Gil");
            if (g_shop.qtyOk) park_named(manager(), "itemctrl", sqLog, "Shop -> the quantity");
        }
    }
    if (wanted && (eff_hide(c) & NU_DIALOG)) ensure_event_hook();   // the confirms' left / right (the same event hook as the trade)
    if (wanted && (eff_hide(c) & NU_TRADE) && g_trade.open) {   // ... and the boxes it opens : AioHUD draws them (the user 2026-11-20 : they still popped)
        static int tgLog = 0, tqLog = 0, tiLog = 0;
        park_named(manager(), "moneyctr", tgLog, "Trade -> the gil");
        park_named(manager(), "itemctrl", tqLog, "Trade -> the quantity");
        park_named(manager(), "iteminfo", tiLog, "Trade -> the item card");
        static int tmLog = 0; park_named(manager(), "money", tmLog, "Trade -> Current Gil");
    }
    fep_poll(wanted && docking);                        // the input line in AioHUD's box : its auto-translate picker too
    // the HIDDEN HUD-like windows, EVERY frame (not only in the once-a-second walk below) : the client re-places some on
    // its own -- partywin at each member who joins (y 1176 -> 1156 -> 1136 ...), shown up to a second before the walk
    // put it back (2026-11-17, "quand quelqu'un pop dans la party ca la fait pop une seconde"). heal_hud only acts on a
    // window shown where it should be hidden (or the reverse) : on a quiet frame it is one walk of the open list.
    if (wanted && g_anyApplied && (eff_hide(c) & (NU_PARTY | NU_ALLY | NU_CHAT | NU_HELP | NU_COST | NU_NET | NU_BUFF))) heal_hud(manager());   // eff_hide : party / alliance follow their boxes (the stored bits are stale since 1.1.4)
    if (wanted && (c.nuHide & NU_ACT)) inv_park(manager());          // the Items list : the client's own window out of the way
    if (wanted && (c.nuHide & NU_MAIN)) yn_park(manager());          // Auto-sort's Yes / No (from the spell list's sort options)
    if (wanted && (eff_hide(c) & (NU_ACT | NU_NPC | NU_MAIN))) rescue_children(manager(), eff_hide(c));
    if (!wanted && !g_anyApplied) return;                  // recovery done, nothing configured
    const int sig = wanted ? config_sig(c) : 0;
    const DWORD now = GetTickCount();
    if (sig != g_lastSig || (int)(now - g_nextWalk) >= 0) {   // on a change at once, otherwise once a second
        g_lastSig = sig; g_nextWalk = now + 1000;           // (new definitions load lazily ; a relog rewrites records)
        apply(!wanted);
    }
}

// Every relay is switched off by now : wait (bounded) for a call still inside one of our handlers, and say how it went.
void relay_drain() {
    const DWORD t0 = GetTickCount();
    const int left = relay_wait_idle(200);
    if (left) windower::debug::log("NATIVEUI shutdown : %d call(s) STILL inside a hook handler after %u ms -- the unload goes on", left, (unsigned)(GetTickCount() - t0));
    else      windower::debug::log("NATIVEUI shutdown : no call in flight in a hook handler (checked in %u ms)", (unsigned)(GetTickCount() - t0));
}
// apply(true) in a guard of its own : a fault in the restore must not skip the hooks' removal that follows it.
bool apply_restore_guarded() { __try { apply(true); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void native_ui_shutdown() {
    // the d_msg text files kept for the session (Job Points, abilities) : nothing freed them at the unload (2026-11-23)
    for (Dmsg& D : g_dm) { if (D.buf) dat_free_file(D.buf); D.buf = 0; D.ok = false; D.tries = 0; }
    text_capture_off();       // the text capture : ALWAYS off at an unload (its relays back to the original)
    hook_off(g_hkNames); hook_off(g_hkPlate1); hook_off(g_hkPlate2); g_platesTake = false; g_passOurs = false; g_passDrawer = 0;   // the name plates : ALWAYS off at an unload -- their relays
                              // back to the client's code (2026-11-26 : forgotten here, the next name drawn jumped into the
                              // unloaded DLL and the client crashed)
    hook_off(g_hkEvent);      // the trade's lines : ALWAYS off at an unload
    if (!g_anyApplied && !g_hkMove.on) { relay_drain(); return; }
    // records back, open windows back by their delta, undo file deleted. Its own guard : before, a fault here
    // jumped straight to the caller's silent __except and skipped hook_remove -- the move-to JMP then outlived the DLL.
    const bool restoreRan = apply_restore_guarded();
    hook_remove();            // ALWAYS, whatever the restore did
    relay_drain();            // and nothing of this DLL may still be running inside a hook when it is let go (R1)
    if (!restoreRan) { windower::debug::log("NATIVEUI shutdown : the restore THREW (SEH) -- hooks removed anyway ; the undo file stays, the next load puts the windows back"); return; }
    // SAY WHAT HAPPENED, not what was meant to : apply() returns early when no manager is proven, and this line used to
    // claim a restore that never ran (the windows then stayed parked until the next load's recovery).
    if (g_anyApplied) windower::debug::log("NATIVEUI shutdown : restore FAILED (no proven menu manager) -- the client's windows stay moved ; the undo file stays, the next load puts them back");
    else              windower::debug::log("NATIVEUI shutdown : every native window restored");
}
// The live-menu slot's structural proof, for fm's candidate sweep : the FOCUSED-menu slot lives inside the menu
// manager, so a real one sits MGR_BEFORE_MENU_SLOT after a definition list of real menus. A decoy slot cannot.
bool native_ui_slot_in_manager(u32 slot) { return slot > MGR_BEFORE_MENU_SLOT && manager_ok(slot - MGR_BEFORE_MENU_SLOT); }

// The client's chat INPUT text, read the way its own draw reads it (FUN_054F95A0, inline handler vtable slot 4) :
// (*(handler+0x1C))->vtbl[4](buf, 0x168) on an "FsTextInput" object, thiscall, returns the length. The text carries
// the caret as 7F FF, a leading 7F FE, auto-translate as 7F 69 .. 7F 64, a Tab candidate as 7F 66 .. (live
// 2026-11-15). The getter and its vtable must sit in FFXiMain's image, or nothing is called.
typedef int (__thiscall* FsGetTextFn)(u32 self, char* buf, int cap);
int native_input_read(char* buf, int cap, int* mode) {
    if (!buf || cap < 2) return -2;
    buf[0] = 0; if (mode) *mode = -1;
    const u32 mgr = manager(); if (!mgr) return -1;
    u32 lo = 0, hi = 0; image_range(lo, hi); if (!lo) return -2;
    u32 node = 0; safe_read(mgr + MGR_OPEN_LIST, &node);
    for (int g = 0; valid_ptr(node) && g < 400; ++g) {
        u32 next = 0, obj = 0, def = 0; safe_read(node + NODE_NEXT, &next); safe_read(node + NODE_VAL, &obj);
        char nm[9]; unsigned char cl = 1;
        if (valid_ptr(obj) && safe_read(obj + OBJ_DEF, &def) && valid_ptr(def) && rdname(def, nm) && !strcmp(nm, "inline")
            && rd8(obj + OBJ_CLOSING, cl) && !cl) {
            u32 hd = 0, ti = 0, vt = 0, fn = 0;
            if (!safe_read(obj + OBJ_HANDLER, &hd) || !valid_ptr(hd) || !safe_read(hd + 0x1C, &ti) || !valid_ptr(ti)
                || !safe_read(ti, &vt) || vt < lo || vt >= hi || !safe_read(vt + 0x10, &fn) || fn < lo || fn >= hi) return -2;
            int n = -2;
            __try { n = ((FsGetTextFn)fn)(ti, buf, cap - 1); } __except (EXCEPTION_EXECUTE_HANDLER) { n = -2; }
            if (n < 0 || n >= cap) { buf[0] = 0; return -2; }
            buf[n] = 0;
            if (mode) { u32 m = 0; *mode = (safe_read(hd + 0x2C, &m) && m < 256) ? (int)m : -1; }
            return n;
        }
        node = next;
    }
    return -1;   // the input line is not open
}

int native_ui_report(char out[][160], int maxOut) {
    int n = 0;
    const UiConfig& c = ui_config();
    if (n < maxOut) { _snprintf(out[n], 160, "native windows : hide mask %d, menus offset %d,%d, %s", c.nuHide, c.nuMenuDx, c.nuMenuDy,
                                g_anyApplied ? "ACTIVE" : "nothing applied"); out[n][159] = 0; ++n; }
    if (n < maxOut && g_why[0]) { _snprintf(out[n], 160, "native windows : %s", g_why); out[n][159] = 0; ++n; }
    if (n < maxOut && (g_setter || g_moveto)) { _snprintf(out[n], 160, "native windows : setter %s, move-to %s, hook %s, %d records tracked",
                                g_setter ? "found" : "missing", g_moveto ? "found" : "missing", g_hkMove.on ? "ON" : "off", g_eN); out[n][159] = 0; ++n; }
    return n;
}


// ---- the CLIENT's own chat log, replayed into AioHUD's history at load (2026-11-16 : "au reload les chats sont vides,
// recupere les messages du vrai chat") -- docs/game-data/chat-log.md "The client's log store".
// The client keeps every log line twice : on disk, FFXI\TEMP\<character>\<window>_<page>.log, a ring of 20 pages of
// 50 lines (u16 offsets[50], then the records), and the page being filled in memory, in the SAME layout. A record is
// "mode,flags,..,seq,..,len,..,cont,<raw text>\0" : 21 hex fields, the 1st the chat mode, the 21st 01 = a continuation
// of the message above (the client wraps at its window width ; it starts with 1E 01 81 40, an indent), the last piece
// ends with 7F 31. The fulllog draw (FUN_05479420) holds the view : MOV ECX,[view] -> view+0x64044 = the reader,
// reader+4 = the page in memory, reader+0xC = the store (+0x54 pages written, +0x58 ring start, +0x5C window number).
// Measured live on two clients 2026-11-16 : the store's ring start lands on the oldest file, the memory page carries
// the lines written after the last full page.
namespace {
u32 g_logViewVar = 0;
u32 log_view_var() {
    if (g_logViewVar) return g_logViewVar;
    const u32 at = aob_masked("83 EC 0C 53 55 56 8B F1 57 33 ED 8B 46 54 89 6C 24 14 50 E8 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 7E 20 83 CB FF 66 3B C3");
    if (!at || !safe_read(at + 26, &g_logViewVar)) g_logViewVar = 0;
    return g_logViewVar;
}
// one message, re-joined from the client's wrapped pieces
struct SeedMsg { char t[1500]; int n, mode, hhmm; bool open; };
int g_seedMsgs = 0;
int hexv(const char* p, int n) {
    int v = 0;
    for (int i = 0; i < n; ++i) {
        const int c = p[i] | 0x20;
        v = v * 16 + (p[i] >= '0' && p[i] <= '9' ? p[i] - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : 0);
    }
    return v;
}
void seed_flush(SeedMsg& m) {
    if (!m.open) return;
    while (m.n >= 2 && (unsigned char)m.t[m.n - 2] == 0x7F && m.t[m.n - 1] == '1') m.n -= 2;   // the end marker
    m.t[m.n] = 0;
    if (m.n > 0) { chat_seed_line(m.t, m.mode, m.hhmm); ++g_seedMsgs; }
    m.open = false; m.n = 0;
}
// one record (`len` bytes) -> the message being built
void seed_record(SeedMsg& m, const char* r, int len) {
    int i = 0, commas = 0, f20 = -1;
    for (; i < len && commas < 21; ++i) if (r[i] == ',') { ++commas; if (commas == 20) f20 = i + 1; }
    if (commas < 21 || f20 < 0) return;                          // not a record
    const int mode = hexv(r, 2), cont = hexv(r + f20, 2);
    const char* t = r + i; int tn = len - i;
    if (!cont || !m.open) {
        seed_flush(m);
        m.open = true; m.n = 0; m.mode = mode; m.hhmm = -1;
        for (int k = 0; k + 6 < tn && k < 16; ++k) {               // its time : "[hh:mm" past the colour codes
            const unsigned char c = (unsigned char)t[k];
            if (c == 0x1E || c == 0x1F) { ++k; continue; }
            if (c == '[' && t[k + 3] == ':') m.hhmm = ((t[k + 1] - '0') * 10 + (t[k + 2] - '0')) * 100 + (t[k + 4] - '0') * 10 + (t[k + 5] - '0');
            break;
        }
    } else if (tn >= 4 && (unsigned char)t[0] == 0x1E && (unsigned char)t[2] == 0x81 && (unsigned char)t[3] == 0x40) { t += 4; tn -= 4; }   // the wrap indent
    for (int k = 0; k < tn && m.n < (int)sizeof(m.t) - 1; ++k) m.t[m.n++] = t[k];
}
// a page = u16 offsets[50] + the records (offsets from the records' start)
int seed_page(SeedMsg& m, const unsigned char* recs, int used, const short* offs, int count) {
    int n = 0;
    for (int k = 0; k < count && k < 50; ++k) {
        const int o = offs[k]; if (o < 0 || o >= used) break;
        int e = o; while (e < used && recs[e]) ++e;
        seed_record(m, (const char*)recs + o, e - o); ++n;
    }
    return n;
}
// a page file : its lines into `m`, or (firstSeq) only the line number of its first record ; -1 unreadable
// How the page files open. Measured 2026-11-17 : CreateFileA on the real, existing path failed with error 3 (path not
// found) inside the game process for all 20 pages, while the same call from another process opened them -- a file
// hook in the process (the Sandbox plugin redirects the FFXI folder) rewrites the ANSI path. The "\\?\" wide form
// bypasses the path rewriting ; the first way that works is kept for the rest of the load, and logged once.
int g_openWay = -1;                                            // -1 not yet known, 0 ANSI, 1 wide "\\?\"
HANDLE open_page(const char* path) {
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE h = INVALID_HANDLE_VALUE;
    if (g_openWay != 1) {
        h = CreateFileA(path, GENERIC_READ, share, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
        if (h != INVALID_HANDLE_VALUE) { if (g_openWay < 0) { g_openWay = 0; windower::debug::log("CHATSEED pages open by their path"); } return h; }
    }
    if (g_openWay != 0) {
        const DWORD errA = GetLastError();
        wchar_t w[MAX_PATH + 8] = L"\\\\?\\";
        if (MultiByteToWideChar(CP_ACP, 0, path, -1, w + 4, MAX_PATH)) {
            h = CreateFileW(w, GENERIC_READ, share, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
            if (h != INVALID_HANDLE_VALUE) { if (g_openWay < 0) { g_openWay = 1; windower::debug::log("CHATSEED pages open by the wide \\\\?\\ path (the ANSI one failed, error %u)", (unsigned)errA); } return h; }
        }
        SetLastError(errA);
    }
    return INVALID_HANDLE_VALUE;
}
int seed_file(SeedMsg& m, const char* path, unsigned* firstSeq) {
    HANDLE h = open_page(path);
    if (h == INVALID_HANDLE_VALUE) return -1;
    static unsigned char buf[65536]; DWORD got = 0;
    const BOOL ok = ReadFile(h, buf, sizeof(buf) - 1, &got, 0); CloseHandle(h);
    if (!ok || got <= 100) return -1;
    short offs[50]; memcpy(offs, buf, 100);
    if (firstSeq) {
        *firstSeq = 0;
        const char* r = (const char*)buf + 100 + (offs[0] > 0 ? offs[0] : 0); int c = 0, i = 0;
        for (; i < 80 && c < 5 && 100 + i < (int)got; ++i) if (r[i] == ',') ++c;
        if (c == 5) *firstSeq = (unsigned)hexv(r + i, 8);
        return 0;
    }
    return seed_page(m, buf + 100, (int)got - 100, offs, 50);
}
} // namespace

void chat_backlog_tick(const char* charName) {
    // 0 waiting (live lines held), 2 waited 20 s without a character (live lines released, STILL watching),
    // 1 done (once per load). Until 2026-11-23 the 20 s expiry was final : a cold start where the login took longer
    // than that (the title screen, the character select) never replayed the client's log at all -- rule 10.
    static int state = 0; static DWORD t0 = 0;
    if (state == 1) return;
    const DWORD now = GetTickCount(); if (!t0) t0 = now;
    if (!charName || !charName[0]) {                             // not logged in yet : the live lines wait, bounded
        if (state == 0 && (int)(now - t0) > 20000) {
            state = 2; chat_seed_end(false);
            windower::debug::log("CHATSEED no character after 20 s : live lines shown meanwhile, the backlog comes at the login");
        }
        return;
    }
    if (state == 2) {                                            // the late login : start the boxes over from the client's log
        chat_seed_restart();
        windower::debug::log("CHATSEED character '%s' after %u s : the backlog now (the lines shown meanwhile are in it)", charName, (unsigned)((now - t0) / 1000));
    }
    state = 1;
    char dir[MAX_PATH] = { 0 };
    {   HMODULE fm = GetModuleHandleA("FFXiMain.dll");
        if (fm && GetModuleFileNameA(fm, dir, MAX_PATH)) { char* sl = strrchr(dir, '\\'); if (sl) sl[1] = 0; else dir[0] = 0; } else dir[0] = 0; }
    if (!dir[0]) { chat_seed_end(false); windower::debug::log("CHATSEED FFXiMain path unknown : live lines only"); return; }
    // the store, from memory : which file is the oldest, how many are written, and the page being filled
    int nPages = -1, start = 0, win = 1, memCount = 0, memUsed = 0;
    static unsigned char memBuf[0x10000]; short memOffs[50];
    {   u32 var = log_view_var(), view = 0, rdr = 0, page = 0, store = 0, buf = 0; unsigned char np = 0, cnt = 0; short used = 0;
        if (var && safe_read(var, &view) && valid_ptr(view) && safe_read(view + 0x64044, &rdr) && valid_ptr(rdr)
            && safe_read(rdr + 4, &page) && valid_ptr(page) && safe_read(rdr + 0xC, &store) && valid_ptr(store)
            && rd8(store + 0x54, np) && safe_read(store + 0x58, (u32*)&start) && safe_read(store + 0x5C, (u32*)&win)
            && np <= 20 && start >= 0 && (win == 1 || win == 2)
            && rd8(page + 0xC8, cnt) && cnt <= 50 && safe_read(page + 0xCC, &buf) && rd16(page + 0xD8, used)) {
            nPages = np;
            bool ok = true;
            __try { memcpy(memOffs, (const void*)page, 100); if (cnt && used > 0 && valid_ptr(buf)) memcpy(memBuf, (const void*)buf, (unsigned short)used); }
            __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
            if (ok) { memCount = cnt; memUsed = (unsigned short)used; }
        }
    }
    char base[MAX_PATH]; _snprintf(base, MAX_PATH, "%sTEMP\\%s\\", dir, charName); base[MAX_PATH - 1] = 0;
    SeedMsg* m = (SeedMsg*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SeedMsg));
    if (!m) { chat_seed_end(false); return; }
    g_seedMsgs = 0; int files = 0, lines = 0;
    char path[MAX_PATH];
    bool byOrder = false;
    if (nPages >= 0) {                                           // the client's own order : oldest file first
        for (int p = 0; p < nPages; ++p) {
            _snprintf(path, MAX_PATH, "%s%d_%d.log", base, win, (start + p) % 20); path[MAX_PATH - 1] = 0;
            const int n = seed_file(*m, path, 0);
            if (n >= 0) { ++files; lines += n; }
            else if (p == 0) windower::debug::log("CHATSEED cannot read '%s' (error %u ; store : %d pages, start %d, window %d)", path, (unsigned)GetLastError(), nPages, start, win);
        }
    }
    if (files == 0) {                                            // no store, or its order read nothing : the files, by their first line number
        byOrder = true;
        unsigned seq[20]; int idx[20], nf = 0;
        for (int k = 0; k < 20; ++k) {
            _snprintf(path, MAX_PATH, "%s1_%d.log", base, k); path[MAX_PATH - 1] = 0;
            unsigned sq = 0;
            if (seed_file(*m, path, &sq) == 0) { int j = nf++; while (j > 0 && seq[j - 1] > sq) { seq[j] = seq[j - 1]; idx[j] = idx[j - 1]; --j; } seq[j] = sq; idx[j] = k; }
        }
        for (int j = 0; j < nf; ++j) {
            _snprintf(path, MAX_PATH, "%s1_%d.log", base, idx[j]); path[MAX_PATH - 1] = 0;
            const int n = seed_file(*m, path, 0); if (n >= 0) { ++files; lines += n; }
        }
        if (!nf) windower::debug::log("CHATSEED no page file under '%s' (error %u)", base, (unsigned)GetLastError());
    }
    lines += seed_page(*m, memBuf, memUsed, memOffs, memCount);   // then the newest lines : the page in memory
    seed_flush(*m);
    HeapFree(GetProcessHeap(), 0, m);
    chat_seed_end(g_seedMsgs > 0);
    windower::debug::log("CHATSEED %s : %d messages (%d lines : %d page files%s, %d in memory ; store %d pages, start %d) in %u ms", charName, g_seedMsgs, lines, files,
                         byOrder ? (nPages >= 0 ? " BY LINE NUMBER, the store order read nothing" : " BY LINE NUMBER, store not found") : "", memCount, nPages, start,
                         (unsigned)(GetTickCount() - now));
}

// ---- Region Info : the server's answers (capture stage -- docs/notes/region-info-re-2026-11-19.md) ----
void native_region_packet(int id, const unsigned char* b) {
    const int len = (b[1] & 0xFE) * 2;                                  // the header's size, in 4-byte words
    if (len < 8 || len > 0x100) { windower::debug::log("RGPKT 0x%03X refused : size %d", id, len); return; }
    int type = -1;
    if (id == 0x05E) { if (len < (int)sizeof(g_rg.conq)) { windower::debug::log("RGPKT 0x05E refused : %d bytes", len); return; } memcpy(g_rg.conq, b, sizeof(g_rg.conq)); g_rg.conqOk = true; }
    else if (id == 0x071) {
        type = b[4];
        if (type == 2 && len >= (int)sizeof(g_rg.camp)) {
            memcpy(g_rg.camp, b, sizeof(g_rg.camp)); g_rg.campOk = true;   // both halves carry the same header
            const int s = b[9];                                              // then up to 13 area records from pkt+0x30
            for (int k = 0; k < 13 && s + k < 26 && 0x30 + 12 * (k + 1) <= len; ++k) { memcpy(g_rg.campArea[s + k], b + 0x30 + 12 * k, 12); g_rg.campAreaOk[s + k] = true; }
        }
        else if (type == 3 && len >= (int)sizeof(g_rg.colo)) { memcpy(g_rg.colo, b, sizeof(g_rg.colo)); g_rg.coloOk = true; }
    }
    else return;
    // the capture : the first few of each kind in full (the meanings left open in the note), then nothing
    static int said[5] = {};
    const int kind = id == 0x05E ? 0 : (type >= 1 && type <= 3 ? type : 4);
    if (said[kind] >= 3) return;
    if (++said[kind] == 3) windower::debug::log("RGPKT 0x%03X type %d : 3 captured -- no more of this kind logged", id, type);
    windower::debug::log("RGPKT 0x%03X%s%d : %d bytes", id, type >= 0 ? " type " : " ", type >= 0 ? type : 0, len);
    char line[3 * 32 + 16];
    for (int o = 0; o < len; o += 32) {
        int n = 0; n += sprintf(line + n, "+%02X ", o);
        for (int k = o; k < o + 32 && k < len; ++k) n += sprintf(line + n, "%02X%s", b[k], ((k + 1) % 4) ? "" : " ");
        windower::debug::log("RGPKT   %s", line);
    }
}

} // namespace aio
