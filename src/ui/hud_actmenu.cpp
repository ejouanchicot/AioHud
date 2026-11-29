// hud_actmenu.cpp -- the target ACTION menu (Enter on a target), drawn by AioHUD in place of the client's "playermo".
//
// A MIRROR, not a replacement : the client keeps its own menu (parked off-screen by native_ui, Game UI -> NU_ACT),
// its keyboard / gamepad input and every action it runs ; this only draws what that menu shows -- its rows (the
// command codes it built for this target), its cursor, which rows open a submenu -- where the client would have put
// it. Data : native_action_menu() (model/native_ui.h), read once a frame. Unknown codes are shown by number, never
// guessed (the code table is in native_ui.h).
//
// Look (2026-11-16, v3 after the user's "un block avec des capsules dedans, texte plus petit, la main d'AioHUD") :
// the menus' theme box (Game UI -> Menus : UiConfig::muBox, Same-as-Party by default) holding one thin glass capsule per row, each with its command's vector icon ; the
// picked row carries the PARTY's own gold glass selection (clipped to the capsule, with its moving sweep) gliding
// from row to row, and AioHUD's selection HAND bobs in the box's left gutter on the party's rhythm ; a submenu's row
// carries a small triangle. A submenu open on top dims the whole menu. Its SUBMENUS (Magic categories, Abilities) are
// drawn the same way beside the picked row (native_sub_menu) ; every open is smooth but near-instant (~70-80 ms).
#include "ui/hud.h"
#include "ui/hud_internal.h"
#include "ui/tune.h"          // dev : the name plates' look, tuned live
#include "ui/config_controls.h"   // gtr()
#include "ui/box_style.h"         // draw_themed_box : the block
#include "ui/party.h"             // party_cursor / party_selframe / party_cursor_bob : AioHUD's hand and gold glass
#include "model/ui_config.h"
#include "model/map_dat.h"     // menu_label : the menus' image labels
#include "model/native_ui.h"
#include "model/gamestate.h"   // GameState (me.mp)
#include "ui/buff_atlas.h"        // buff_atlas_tex / buff_cell_uv : the status-icon fallback
#include "model/buff_groups.h"     // buff_status_name_real : the buff icons' tip
#include "ui/tex_retry.h"         // ensure_raw_tex : the element strip / job emblems (bounded retry)
#include <ctime>                   // time : Treasure's time left (the pool's unix expiries)
#include "model/skillchain.h"     // sc_skill_lookup / sc_info : a weapon skill's property -> its element
#include "model/job_track_gen.h"  // job_track : which job a job ability belongs to
#include "model/paths.h"       // plugin_dir : Windower's own plugins\icons
#include "model/spells_gen.h"  // spell_info : the spell list's names and MP
#include "model/spell_cost.h"  // spell_cost_kind : Full Cure "All", Embrava "20%" 
#include "model/abilities_gen.h"        // abil_info : the ability list's job abilities
#include "model/itemnames_gen.h"        // item_display_name : the Items list
#include "model/mounts_gen.h"           // mount_name : the mount list
#include "model/zones.h"                // zone_name : the Profile's Home Point
#include "model/chat_log.h"             // chat_decode : the search comment lines (auto-translate)
#include "model/game_mem.h"             // PersonaMem : the stat panels' data
#include "model/party_state.h"          // party().encumbrance() : the Equipment grid's locked slots
#include "model/currencies_gen.h"       // CURRENCY1_EN / CURRENCY2_EN : the client's row order and labels
#include "model/weapon_skills_gen.h"    // ws_info : its weapon skills
#include "model/item_text.h"       // the NPC answers' item card : text + flags from the item's DAT record
#include "gfx/draw.h"
#include "gfx/font.h"
#include "gfx/texture.h"           // read_item_record_head / decode_gear_icon_from_rom : the item card
#include "gfx/d3d.h"               // dTexQuadState : its icon
#include "windower_debug.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <windows.h>

namespace aio {

// ---- THE UI AUDIT (dev, 2026-11-27 : "tu en as encore oublie -- ameliore tes outils") : every box this file draws is
// recorded with the source line that drew it ; //aio uiaudit lists the boxes of DIFFERENT drawers that overlap (a menu
// drawn twice, a panel over another) -- a menu walk calls it on every screen instead of a human eye on every capture
struct AuditBox { int line; float x, y, w, h, a; };
static int g_audCaller = 0;   // block_draw's CALLER (the macro after it) : the box is named by who asked for it
static AuditBox g_aud[128], g_audP[128]; static int g_audN = 0, g_audPN = 0;
static int g_audImg = 0, g_audImgP = 0;   // the client's letter IMAGES used this frame (another type than ours)
static void audit_box(int line, float x, float y, float w, float h, float a) {
    if (g_audCaller) { line = g_audCaller; g_audCaller = 0; }
    if (g_audN < 128 && w > 2.0f && h > 2.0f && a > 0.05f) { AuditBox& b = g_aud[g_audN++]; b.line = line; b.x = x; b.y = y; b.w = w; b.h = h; b.a = a; }
}
static void audit_frame_end() { memcpy(g_audP, g_aud, sizeof(g_aud)); g_audPN = g_audN; g_audN = 0; g_audImgP = g_audImg; g_audImg = 0; }
static inline void draw_themed_box_audited(int line, u32 dev, const WindowSkin* skin, float x, float y, float w, float h, const BoxStyle& bs, float base, float S) {
    audit_box(line, x, y, w, h, base);
    draw_themed_box(dev, skin, x, y, w, h, bs, base, S);
}
#define draw_themed_box(dev, skin, x, y, w, h, bs, base, S) draw_themed_box_audited(__LINE__, dev, skin, x, y, w, h, bs, base, S)

// the GAME's menus speak the GAME's language (the client : 1 English, 3 French), not the config's -- an English client
// with a French config showed its own menus in French (2026-11-27) -- unless Game UI > "Menu language" picks one.
// 0 English, 1 French ; the config's language only when the client's is unread.
static int menu_lang() {
    const int m = ui_config().muLang;
    if (m == 1) return 0; if (m == 2) return 1;
    const int cl = native_client_lang();
    return cl == 1 ? 0 : cl == 3 ? 1 : ui_config().lang;
}
static const char* gtr(const char* en, const char* fr) { return menu_lang() == 1 ? fr : en; }
// the client's own image labels speak the client's language : shown only when it is the menus' language
static bool client_labels_ok() { const int cl = native_client_lang(), ml = menu_lang(); return (cl == 1 && ml == 0) || (cl == 3 && ml == 1); }

unsigned job_role_color(int id);   // party_state.cpp : the role tint of a job (the JA emblems)
const char* job_abbr(int id);       // party_state_roster.cpp : job id -> "WAR".."RUN" (the search results)

namespace {

enum Icon { IC_NONE, IC_SWORD, IC_SHEATHE, IC_BUBBLE, IC_BOLT, IC_STAR, IC_BAG, IC_LENS, IC_RETICLE, IC_SWAP, IC_DUO };
struct Cmd { unsigned short code; const char* en; const char* fr; bool sub; Icon icon; };
// proven 2026-11-16 (captures + the user's screenshots of the three menus) ; `sub` = the client draws an arrow
const Cmd CMDS[] = {
    {  1, "Attack",        "Attaquer",              false, IC_SWORD   },
    {  3, "Disengage",     "D\xC3\xA9sengager",     true,  IC_SHEATHE },
    {  4, "Chat",          "Discuter",              true,  IC_BUBBLE  },   // the menu opened on NOTHING (a click in the void) : its Chat (2026-11-17, "#4")
    {  5, "Chat",          "Discuter",              true,  IC_BUBBLE  },
    {  7, "Abilities",     "Aptitudes",             false, IC_BOLT    },
    {  8, "Magic",         "Magie",                 true,  IC_STAR    },
    {  9, "Items",         "Objets",                false, IC_BAG     },
    { 10, "Check",         "Examiner",              false, IC_LENS    },
    { 11, "Check",         "Examiner",              false, IC_LENS    },
    { 12, "Treasure",      "Treasure",              false, IC_BAG     },   // the game's own word, in FR too (user, 2026-11-16)   // the treasure POOL : only while items are in it (2026-11-16)
    { 18, "Switch Target", "Changer de cible",      false, IC_RETICLE },
    { 19, "Trade",         "\xC3\x89""changer",     false, IC_SWAP    },
    { 25, "Trust",         "Alter Ego",             false, IC_DUO     },
    // the other fourteen, named 2026-11-24 from the client's OWN label sprites (code table FFXiMain RVA 0x370278 :
    // +0 sprite, +2 sheet 0 keytops3 / 1 windowps -- calibrated on Attack / Abilities / Trust / Trade) ; `sub` = the
    // sprite carries the arrow (Call for Help does, like Disengage). They used to show as "#13", "#16"... Mounted,
    // fellow and event menus are THIS menu with these codes (chocopc / fellow windows are never opened).
    {  2, "Call for Help", "Appel \xC3\xA0 l'aide",  true,  IC_BUBBLE  },
    {  6, "Talk",          "Parler",                false, IC_BUBBLE  },   // your adventuring fellow
    { 13, "Fish",          "P\xC3\xAA""cher",       false, IC_NONE    },
    { 14, "Dig",           "Creuser",               false, IC_LENS    },   // chocobo digging
    { 15, "Dismount",      "Descendre",             false, IC_NONE    },
    { 16, "Invite",        "Inviter",               false, IC_DUO     },
    { 17, "Disband",       "Cong\xC3\xA9""dier",    false, IC_DUO     },   // your fellow
    { 20, "Trade",         "\xC3\x89""changer",     false, IC_SWAP    },   // with your fellow
    { 21, "Attack",        "Attaquer",              false, IC_SWORD   },   // dismount and attack
    { 22, "Quarry",        "Fouiller",              false, IC_LENS    },   // event : search the ground for a Petra
    { 23, "Scout",         "Rep\xC3\xA9rer",        false, IC_LENS    },   // event : where is the nearest Rook
    { 24, "Sprint",        "Sprint",                false, IC_NONE    },   // event : a short speed-up
    { 26, "Release",       "Lib\xC3\xA9rer",        false, IC_DUO     },   // an alter ego
    { 27, "Request",       "Demander",              false, IC_DUO     },   // to join another's party
};
const Cmd* cmd_of(unsigned short code) {
    for (int i = 0; i < (int)(sizeof(CMDS) / sizeof(CMDS[0])); ++i) if (CMDS[i].code == code) return &CMDS[i];
    return 0;
}

inline u32 with_alpha(u32 c, float a) {
    if (a >= 1.0f) return c; if (a <= 0.0f) return c & 0x00FFFFFFu;
    return (c & 0x00FFFFFFu) | ((u32)((float)(c >> 24) * a + 0.5f) << 24);
}
inline u32 mix(u32 a, u32 b, float t) {   // every channel, alpha included
    if (t <= 0.0f) return a; if (t >= 1.0f) return b;
    u32 r = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        const int x = (a >> sh) & 255, y = (b >> sh) & 255;
        r |= (u32)(x + (int)((float)(y - x) * t + 0.5f)) << sh;
    }
    return r;
}
// an anti-aliased triangle (fill_poly_aa wants convex shapes : every icon below is built from convex pieces)
inline void tri(u32 dev, float x0, float y0, float x1, float y1, float x2, float y2, u32 c) {
    const float xy[6] = { x0, y0, x1, y1, x2, y2 }; fill_poly_aa(dev, xy, 3, c);
}
inline float ease_out(float t) { if (t <= 0.0f) return 0.0f; if (t >= 1.0f) return 1.0f; const float u = 1.0f - t; return 1.0f - u * u * u; }


// ---- the command icons : a few strokes in a z-sized square centred on (cx, cy) ----
void draw_icon(u32 dev, Icon ic, float cx, float cy, float z, float S, u32 c) {
    const float h = z * 0.5f, t = 1.5f * S;
    switch (ic) {
    case IC_SWORD:                                     // a blade on the diagonal, its guard and pommel
        seg_soft(dev, cx - h * 0.75f, cy + h * 0.75f, cx + h * 0.85f, cy - h * 0.85f, t, c);
        seg_soft(dev, cx - h * 0.70f, cy + h * 0.05f, cx - h * 0.05f, cy + h * 0.70f, t, c);
        disc(dev, cx - h * 0.85f, cy + h * 0.85f, 1.6f * S, c);
        break;
    case IC_SHEATHE:                                   // the blade going back into its scabbard
        seg_soft(dev, cx - h * 0.80f, cy + h * 0.80f, cx + h * 0.30f, cy - h * 0.30f, t, c);
        rrect_stroke(dev, cx - h * 0.05f, cy - h * 0.95f, h * 0.95f, h * 0.95f, h * 0.30f, c, 1.2f * S);
        break;
    case IC_BUBBLE: {                                  // a speech bubble and its tail
        const float bw = z * 0.92f, bh = z * 0.64f;
        rrect_stroke(dev, cx - bw * 0.5f, cy - h * 0.85f, bw, bh, bh * 0.42f, c, 1.3f * S);
        tri(dev, cx - h * 0.45f, cy - h * 0.85f + bh - 0.5f, cx - h * 0.05f, cy - h * 0.85f + bh - 0.5f, cx - h * 0.60f, cy + h * 0.80f, c);
        break; }
    case IC_BOLT:                                      // a lightning bolt : two triangles meeting in the middle
        tri(dev, cx + h * 0.30f, cy - h, cx - h * 0.60f, cy + h * 0.18f, cx + h * 0.18f, cy + h * 0.18f, c);
        tri(dev, cx - h * 0.18f, cy - h * 0.18f, cx + h * 0.60f, cy - h * 0.18f, cx - h * 0.30f, cy + h, c);
        break;
    case IC_STAR: {                                    // a four-point spark (two thin diamonds) and a small one
        const float o = h * 0.95f, i = h * 0.24f;
        const float v[8] = { cx, cy - o, cx + i, cy, cx, cy + o, cx - i, cy };
        const float w[8] = { cx - o, cy, cx, cy - i, cx + o, cy, cx, cy + i };
        fill_poly_aa(dev, v, 4, c); fill_poly_aa(dev, w, 4, c);
        disc(dev, cx + h * 0.80f, cy - h * 0.80f, 1.3f * S, c);
        break; }
    case IC_BAG:                                       // a pouch : body, neck tie, flap
        rrect(dev, cx - h * 0.78f, cy - h * 0.30f, h * 1.56f, h * 1.25f, h * 0.45f, c, c);
        rrect(dev, cx - h * 0.42f, cy - h * 0.82f, h * 0.84f, h * 0.42f, h * 0.18f, c, c);
        break;
    case IC_LENS:                                      // a magnifier
        rrect_stroke(dev, cx - h * 0.85f, cy - h * 0.85f, h * 1.25f, h * 1.25f, h * 0.625f, c, 1.4f * S);
        seg_soft(dev, cx + h * 0.30f, cy + h * 0.30f, cx + h * 0.90f, cy + h * 0.90f, 1.9f * S, c);
        break;
    case IC_RETICLE:                                   // a target reticle
        rrect_stroke(dev, cx - h * 0.62f, cy - h * 0.62f, h * 1.24f, h * 1.24f, h * 0.62f, c, 1.3f * S);
        seg_soft(dev, cx, cy - h, cx, cy - h * 0.40f, t, c); seg_soft(dev, cx, cy + h * 0.40f, cx, cy + h, t, c);
        seg_soft(dev, cx - h, cy, cx - h * 0.40f, cy, t, c); seg_soft(dev, cx + h * 0.40f, cy, cx + h, cy, t, c);
        disc(dev, cx, cy, 1.4f * S, c);
        break;
    case IC_SWAP:                                      // two arrows, opposite ways
        seg_soft(dev, cx - h * 0.85f, cy - h * 0.40f, cx + h * 0.55f, cy - h * 0.40f, t, c);
        tri(dev, cx + h * 0.95f, cy - h * 0.40f, cx + h * 0.40f, cy - h * 0.80f, cx + h * 0.40f, cy, c);
        seg_soft(dev, cx + h * 0.85f, cy + h * 0.45f, cx - h * 0.55f, cy + h * 0.45f, t, c);
        tri(dev, cx - h * 0.95f, cy + h * 0.45f, cx - h * 0.40f, cy + h * 0.05f, cx - h * 0.40f, cy + h * 0.85f, c);
        break;
    case IC_DUO:                                       // two companions
        disc(dev, cx - h * 0.38f, cy - h * 0.38f, h * 0.30f, c);
        rrect_topcaps(dev, cx - h * 0.92f, cy + h * 0.05f, h * 1.08f, h * 0.85f, h * 0.50f, c, c);
        disc(dev, cx + h * 0.45f, cy - h * 0.52f, h * 0.26f, with_alpha(c, 0.75f));
        rrect_topcaps(dev, cx + h * 0.02f, cy - h * 0.15f, h * 0.90f, h * 0.75f, h * 0.42f, with_alpha(c, 0.75f), with_alpha(c, 0.75f));
        break;
    default:
        disc(dev, cx, cy, h * 0.30f, c);
        break;
    }
}

u32 g_handTex = 0;   // the party's selection-hand texture, handed in by the HUD each frame (device-loss managed there)
float g_subXY[2] = { -1.0f, -1.0f };
float g_mbkAt[3] = { 0.0f, 0.0f, 0.0f };
float g_esAt[3] = { 0.0f, 0.0f, 0.0f };
float g_m0At[3] = { 0.0f, 0.0f, 0.0f };
float g_flmAt[3] = { 0.0f, 0.0f, 0.0f };   // the Friend List's menu (flistmai, generic) : left edge, its top, 1 = drawn
float g_mmAt[6] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };   // the main menu as drawn : x0, y0, x1, y1, the cursor row's top, 1 = drawn
float g_mlAt[3] = { 0.0f, 0.0f, 0.0f };    // the map's Markers list : left edge, the cursor row's top, 1 = drawn (a marker's menu, mapv2, hangs there)    // the map's menu (map0, the generic engine's) : left edge, its top, 1 = drawn (the Markers list hangs there)    // the equipment set list : left edge, the cursor row's top, 1 = drawn (mcresmn hangs there)
float g_medAt[2][3] = { { 0, 0, 0 }, { 0, 0, 0 } };   // the macro palette / the macro : right edge, top, 1 = drawn (their option menus hang there)   // the macro book list : its left edge, the cursor row's top, 1 = drawn this frame (mcrselop hangs there)     // where the main menu's submenu was last drawn (a player's options take its place)
const int HIT_N = 21;   // ... 20 the macro book list
float g_hit[HIT_N][4] = { { 0, 0, 0, 0 } };   // 13 the trade, 14 a confirm, 15 the buff bar, 16 a shop's Buy / Sell, 17 its list
struct CoinQ { float x, y, z, a; }; CoinQ g_coinQ[16]; int g_coinN = 0;   // a list's gil coins, drawn after its text pass  // the drawn blocks (menu, submenu ; NPC bubble, NPC answers ; the auto-translate picker ; the main menu, its categories, its list ; Unity Info) as screen FRACTIONS : their clicks never reach the game
// grow block i's (already set) hit rect down to `bottom` (screen px) -- a box drawn under it after the rect was set
// (a long description) ; never shrinks it
static void hit_extend(int i, float bottom, float screenH) {
    if (g_hit[i][2] <= 0.0f || screenH <= 0.0f) return;
    const float h = bottom / screenH - g_hit[i][1];
    if (h > g_hit[i][3]) g_hit[i][3] = h;
}

// ---- the action menu's submenus (native_sub_menu) : labels by ENTRY index (1-based), from their help texts ----
struct SubRow { const char* en; const char* fr; bool sub; Icon icon; };   // sub : none -- each row opens its LIST, no arrow in the client
const SubRow MAGSELEC[] = {
    { "White Magic", "Magie blanche",            false, IC_STAR },
    { "Black Magic", "Magie noire",              false, IC_STAR },
    { "Songs",       "Chants",                   false, IC_STAR },
    { "Ninjutsu",    "Ninjutsu",                 false, IC_STAR },
    { "Summoning",   "Invocation",               false, IC_STAR },
    { "Blue Magic",  "Magie bleue",              false, IC_STAR },
    { "Geomancy",    "G\xC3\xA9omancie",         false, IC_STAR },
};
const SubRow ABISELEC[] = {
    { "Job Abilities", "Aptitudes de job",       false, IC_BOLT    },
    { "Weapon Skills", "Weapon Skills",          false, IC_SWORD   },
    { "Ranged Attack", "Attaque \xC3\xA0 distance", false, IC_RETICLE },
    { "Pet Commands",  "Ordres au familier",     false, IC_DUO     },
    { "Mount",         "Monture",                false, IC_NONE    },
};
// Chat : no help texts in the client -- named from the user's reading of the client's own menu (2026-11-16)
const SubRow CHATCTRL[] = {
    { "Say",         "Dire",              false, IC_BUBBLE },
    { "Tell",        "Message priv\xC3\xA9", false, IC_BUBBLE },
    { "Party",       "Groupe",            false, IC_BUBBLE },
    { "Linkshell",   "Linkshell",         false, IC_BUBBLE },
    { "Linkshell 2", "Linkshell 2",       false, IC_BUBBLE },
    { "Unity",       "Unity",             false, IC_BUBBLE },
    { "Shout",       "Crier",             false, IC_BUBBLE },
};
// the main menu's Magic (mgcmenu) : the same seven categories in the same order, then Trust (its definition's help texts,
// docs/notes/native-menu-items-2026-11-15.txt ; its labels are images, no text -- "#1 #2" until 2026-11-18)
const SubRow MGC_TRUST = { "Trust", "Alter Ego", false, IC_DUO };
// the main menu's Status (statcom2) : 13 entries, labels are images -- named from their help texts (the definition,
// docs/notes/native-menu-items-2026-11-15.txt), by ENTRY index (the screen order is the client's, by y)
const SubRow STATCOM2[13] = {
    { "Profile",        "Profil",                         false, IC_DUO     },
    { "Job Levels",     "Niveaux de job",                 false, IC_STAR    },
    { "Combat Skills",  "Comp\xC3\xA9tences de combat", false, IC_SWORD   },
    { "Magic Skills",   "Comp\xC3\xA9tences de magie",  false, IC_STAR    },
    { "Crafts",         "Artisanat",                      false, IC_NONE    },
    { "Currencies",     "Monnaies",                       false, IC_BAG     },
    { "Merit Points",   "Points de m\xC3\xA9rite",      false, IC_STAR    },
    { "Job Points",     "Job Points",                     false, IC_STAR    },
    { "Play Time",      "Temps de jeu",                   false, IC_NONE    },
    { "Currencies 2",   "Monnaies 2",                     false, IC_BAG     },
    { "Unity",          "Unity",                          false, IC_DUO     },
    { "Master Levels",  "Master Levels",                  false, IC_STAR    },
    { "Alter Ego",      "Alter Ego",                      false, IC_DUO     },
};
// Status -> Unity (ut_menu) : 3 entries, labels are images -- the user's reading of them, 2026-11-18
const SubRow UT_MENU[3] = {
    { "Unity Info",     "Infos Unity",                    false, IC_DUO     },
    { "Ranking Info",   "Classement",                     false, IC_STAR    },
    { "Unity Lists",    "Listes Unity",                   false, IC_DUO     },
};
// a player's options from the search results (scoption) : 5 entries, labels are images -- named from their help texts
// (docs/notes/unity-lists-search-re-2026-11-18.md 3d)
const SubRow SCOPTION[5] = {
    { "Tell",                   "Tell",                           false, IC_BUBBLE  },
    { "PlayOnline Message",     "Message PlayOnline",             false, IC_BUBBLE  },
    { "Invite to Party",        "Inviter dans le groupe",         false, IC_DUO     },
    { "Express Desire to Join", "Demander \xC3\xA0 rejoindre",    false, IC_DUO     },
    { "Cancel Request",         "Annuler la demande",             false, IC_NONE    },
};
// Status -> Alter Ego (fe_main) : 7 entries, labels are images -- named from their help texts (status-panels-b C1)
const SubRow FE_MAIN[7] = {
    { "Alter Ego Points",  "Points Alter Ego",      false, IC_STAR    },
    { "Tank Celestite",    "C\xC3\xA9lestite tank",       false, IC_NONE    },
    { "Melee Celestite",   "C\xC3\xA9lestite m\xC3\xAAl\xC3\xA9""e",  false, IC_NONE    },
    { "Ranged Celestite",  "C\xC3\xA9lestite distance",   false, IC_NONE    },
    { "Magic Celestite",   "C\xC3\xA9lestite magie",      false, IC_NONE    },
    { "Healer Celestite",  "C\xC3\xA9lestite soin",       false, IC_NONE    },
    { "Support Celestite", "C\xC3\xA9lestite soutien",    false, IC_NONE    },
};
// Status -> Merit Points : merit1 (Categories / Mode Switch), merit2 (the mode : EXP / Limit Points -- the client greys
// the current one), merit3 (a merit : Raise / Lower). Labels are images -- the user's reading of them, 2026-11-18
const SubRow MERIT1[2] = { { "Categories", "Cat\xC3\xA9""gories", false, IC_STAR }, { "Mode Switch", "Changer de mode", false, IC_SWAP } };
const SubRow MERIT2[2] = { { "EXP", "EXP", false, IC_STAR }, { "Limit Points", "Limit Points", false, IC_STAR } };
const SubRow MERIT3[2] = { { "Raise", "Augmenter", false, IC_STAR }, { "Lower", "Diminuer", false, IC_STAR } };
// Equipment -> Storage Options (mnstorag) : the bag the list shows -- the user's reading, 2026-11-18
const SubRow MNSTORAG[9] = {
    { "Inventory", "Inventaire", false, IC_BAG }, { "Mog Wardrobe", "Mog Wardrobe", false, IC_BAG }, { "Mog Wardrobe 2", "Mog Wardrobe 2", false, IC_BAG },
    { "Mog Wardrobe 3", "Mog Wardrobe 3", false, IC_BAG }, { "Mog Wardrobe 4", "Mog Wardrobe 4", false, IC_BAG }, { "Mog Wardrobe 5", "Mog Wardrobe 5", false, IC_BAG },
    { "Mog Wardrobe 6", "Mog Wardrobe 6", false, IC_BAG }, { "Mog Wardrobe 7", "Mog Wardrobe 7", false, IC_BAG }, { "Mog Wardrobe 8", "Mog Wardrobe 8", false, IC_BAG },
};
// MacroPalette -> an equipment set -> a slot -> Storage Options (mcrmogc) : 16 bags by ENTRY = the bag id + 1 (entry 9 Mog
// Safe 2 is drawn third : the screen order is by y) ; labels are images -- read off the client's screen, 2026-11-25
const SubRow MCRMOGC[16] = {
    { "Inventory", "Inventaire", false, IC_BAG }, { "Mog Safe", "Mog Safe", false, IC_BAG }, { "Storage", "Storage", false, IC_BAG },
    { "Mog Locker", "Mog Locker", false, IC_BAG }, { "Mog Satchel", "Mog Satchel", false, IC_BAG }, { "Mog Sack", "Mog Sack", false, IC_BAG },
    { "Mog Case", "Mog Case", false, IC_BAG }, { "Mog Wardrobe", "Mog Wardrobe", false, IC_BAG }, { "Mog Safe 2", "Mog Safe 2", false, IC_BAG },
    { "Mog Wardrobe 2", "Mog Wardrobe 2", false, IC_BAG }, { "Mog Wardrobe 3", "Mog Wardrobe 3", false, IC_BAG }, { "Mog Wardrobe 4", "Mog Wardrobe 4", false, IC_BAG },
    { "Mog Wardrobe 5", "Mog Wardrobe 5", false, IC_BAG }, { "Mog Wardrobe 6", "Mog Wardrobe 6", false, IC_BAG }, { "Mog Wardrobe 7", "Mog Wardrobe 7", false, IC_BAG },
    { "Mog Wardrobe 8", "Mog Wardrobe 8", false, IC_BAG },
};
// Items -> a row (iuse) : labels are images -- named from their help texts (items-menu-re 3)
const SubRow IUSE[2] = { { "Use", "Utiliser", false, IC_NONE }, { "Dispose", "Jeter", false, IC_NONE } };
// Synthesis (cmbmenu) and History's favourite (cmbhwin) : labels are images -- named from their help texts (synthesis-re 6)
const SubRow CMBMENU[2] = { { "Crystal Synthesis", "Synth\xC3\xA8se", false, IC_NONE }, { "History", "Historique", false, IC_NONE } };
const SubRow CMBHWIN[2] = { { "Add to favorites", "Ajouter aux favoris", false, IC_NONE }, { "Remove from favorites", "Retirer des favoris", false, IC_NONE } };
// Abilities (abimenu) : by ENTRY (the screen order is by y : 1 2 3 4 6 5) -- abilities-re-2026-11-19.md s.1
const SubRow ABIMENU[6] = {
    { "Job Traits",    "Traits de job",            false, IC_NONE }, { "Job Abilities", "Aptitudes de job", false, IC_NONE },
    { "Weapon Skills", "Weapon Skills",            false, IC_NONE }, { "Ranged Attack", "Attaque \xC3\xA0 distance", false, IC_NONE },
    { "Pet Commands",  "Ordres au familier",       false, IC_NONE }, { "Mount",         "Monture",          false, IC_NONE },
};
// Party (party-re-2026-11-19.md) : labels are images -- the user's reading of them ; by ENTRY (the screen order is by y)
const SubRow PRTY1[7] = { { "Seek Party", "Chercher un groupe", false, IC_NONE }, { "Find Member", "Trouver un membre", false, IC_NONE },
    { "Autogroup", "Groupe auto", false, IC_NONE }, { "Languages", "Langues", false, IC_NONE }, { "Request", "Demandes", false, IC_NONE },
    { "View Request", "Voir les demandes", false, IC_NONE }, { "Alarm Type", "Alarme", false, IC_NONE } };
const SubRow PRTY2[7] = { { "Member List", "Liste des membres", false, IC_NONE }, { "Distribution", "Distribution", false, IC_NONE },
    { "Leave Party", "Quitter le groupe", false, IC_NONE }, { "Rearrange", "R\xC3\xA9organiser", false, IC_NONE }, { "Focus", "Cibler", false, IC_NONE },
    { "Request", "Demandes", false, IC_NONE }, { "View Request", "Voir les demandes", false, IC_NONE } };
const SubRow PRTY3[12] = { { "Find Member", "Trouver un membre", false, IC_NONE }, { "Member List", "Liste des membres", false, IC_NONE },
    { "Distribution", "Distribution", false, IC_NONE }, { "Change Leader", "Changer de leader", false, IC_NONE }, { "Remove Member", "Retirer un membre", false, IC_NONE },
    { "Disband", "Dissoudre", false, IC_NONE }, { "Alliance", "Alliance", false, IC_NONE }, { "Level Sync", "Level Sync", false, IC_NONE },
    { "Rearrange", "R\xC3\xA9organiser", false, IC_NONE }, { "Focus", "Cibler", false, IC_NONE }, { "Request", "Demandes", false, IC_NONE },
    { "View Request", "Voir les demandes", false, IC_NONE } };
const SubRow PRTY4[2] = { { "Form Alliance", "Former une alliance", false, IC_NONE }, { "Dissolve Alliance", "Dissoudre l'alliance", false, IC_NONE } };
const SubRow PRTY8[2] = { { "Lot (pool)", "Tirage au sort", false, IC_NONE }, { "Quartermaster", "Intendant", false, IC_NONE } };
const SubRow PRTY5[5] = { { "English", "Anglais", false, IC_NONE }, { "French", "Fran\xC3\xA7""ais", false, IC_NONE }, { "German", "Allemand", false, IC_NONE },
    { "Japanese", "Japonais", false, IC_NONE }, { "Other languages", "Autres langues", false, IC_NONE } };
// Region Info (region-info-re-2026-11-19.md s.1) : the labels are images ; each opens the map in its mode
const SubRow REGION[4] = { { "Conquest", "Conqu\xC3\xAAte", true, IC_NONE }, { "Besieged", "Besieged", true, IC_NONE },
    { "Campaign", "Campagne", true, IC_NONE }, { "Colonization", "Colonisation", true, IC_NONE } };
const SubRow ALARM[8] = { { "Off", "Aucune", false, IC_NONE }, { "Sound 1", "Son 1", false, IC_NONE }, { "Sound 2", "Son 2", false, IC_NONE },
    { "Sound 3", "Son 3", false, IC_NONE }, { "Sound 4", "Son 4", false, IC_NONE }, { "Sound 5", "Son 5", false, IC_NONE },
    { "Sound 6", "Son 6", false, IC_NONE }, { "Sound 7", "Son 7", false, IC_NONE } };
// Search (search-re-2026-11-19.md s.1b / 1d / 3 / 10) : labels are images -- named from their help texts ; by ENTRY
const SubRow SEARCHMA[17] = {
    { "Area", "Zone", false, IC_NONE }, { "Name", "Nom", false, IC_NONE }, { "Job", "Job", false, IC_NONE }, { "Allegiance", "Nation", false, IC_NONE },
    { "Race", "Race", false, IC_NONE }, { "Level", "Niveau", false, IC_NONE }, { "Mission Rank", "Rang de mission", false, IC_NONE },
    { "Friend List", "Amis", false, IC_NONE }, { "Linkshell", "Linkshell", false, IC_NONE }, { "Ballista", "Ballista", false, IC_NONE },
    { "Search by Comment", "Par commentaire", false, IC_NONE }, { "Edit Your Comment", "Mon commentaire", false, IC_NONE },
    { "Monstrosity", "Monstrosity", false, IC_NONE }, { "Unity", "Unity", false, IC_NONE }, { "Linkshell 2", "Linkshell 2", false, IC_NONE },
    { "Requests", "Demandes", false, IC_NONE }, { "Master Level", "Master Level", false, IC_NONE } };
const SubRow SCSIBORI[15] = {
    { "Area", "Zone", false, IC_NONE }, { "Name", "Nom", false, IC_NONE }, { "Job", "Job", false, IC_NONE }, { "Allegiance", "Nation", false, IC_NONE },
    { "Race", "Race", false, IC_NONE }, { "Level", "Niveau", false, IC_NONE }, { "Mission Rank", "Rang de mission", false, IC_NONE },
    { "Friend List", "Amis", false, IC_NONE }, { "Linkshell", "Linkshell", false, IC_NONE }, { "Ballista", "Ballista", false, IC_NONE },
    { "Comment", "Commentaire", false, IC_NONE }, { "Unity", "Unity", false, IC_NONE }, { "Linkshell 2", "Linkshell 2", false, IC_NONE },
    { "Requests", "Demandes", false, IC_NONE }, { "Master Level", "Master Level", false, IC_NONE } };
const SubRow SEARCHJO[22] = {
    { "Warrior", "Guerrier", false, IC_NONE }, { "Monk", "Moine", false, IC_NONE }, { "White Mage", "Mage blanc", false, IC_NONE },
    { "Black Mage", "Mage noir", false, IC_NONE }, { "Red Mage", "Mage rouge", false, IC_NONE }, { "Thief", "Voleur", false, IC_NONE },
    { "Paladin", "Paladin", false, IC_NONE }, { "Dark Knight", "Chevalier noir", false, IC_NONE }, { "Beastmaster", "Dresseur", false, IC_NONE },
    { "Bard", "Barde", false, IC_NONE }, { "Ranger", "Chasseur", false, IC_NONE }, { "Samurai", "Samoura\xC3\xAF", false, IC_NONE },
    { "Ninja", "Ninja", false, IC_NONE }, { "Dragoon", "Chevalier dragon", false, IC_NONE }, { "Summoner", "Invocateur", false, IC_NONE },
    { "Blue Mage", "Mage bleu", false, IC_NONE }, { "Corsair", "Corsaire", false, IC_NONE }, { "Puppetmaster", "Marionnettiste", false, IC_NONE },
    { "Dancer", "Danseur", false, IC_NONE }, { "Scholar", "\xC3\x89rudit", false, IC_NONE }, { "Geomancer", "G\xC3\xA9omancien", false, IC_NONE },
    { "Rune Fencer", "Escrimeur runique", false, IC_NONE } };
const SubRow SEARCHNA[3] = { { "San d'Oria", "San d'Oria", false, IC_NONE }, { "Bastok", "Bastok", false, IC_NONE }, { "Windurst", "Windurst", false, IC_NONE } };
const SubRow SEARCHRA[5] = { { "Hume", "Hume", false, IC_NONE }, { "Elvaan", "Elvaan", false, IC_NONE }, { "Tarutaru", "Tarutaru", false, IC_NONE },
    { "Mithra", "Mithra", false, IC_NONE }, { "Galka", "Galka", false, IC_NONE } };
const SubRow SEARCHLE[10] = { { "Rank 1", "Rang 1", false, IC_NONE }, { "Rank 2", "Rang 2", false, IC_NONE }, { "Rank 3", "Rang 3", false, IC_NONE },
    { "Rank 4", "Rang 4", false, IC_NONE }, { "Rank 5", "Rang 5", false, IC_NONE }, { "Rank 6", "Rang 6", false, IC_NONE }, { "Rank 7", "Rang 7", false, IC_NONE },
    { "Rank 8", "Rang 8", false, IC_NONE }, { "Rank 9", "Rang 9", false, IC_NONE }, { "Rank 10", "Rang 10", false, IC_NONE } };
const SubRow LINK2[4] = { { "Members", "Membres", false, IC_NONE }, { "Unequip", "Retirer", false, IC_NONE },
    { "Create Linkpearl", "Cr\xC3\xA9""er une linkpearl", false, IC_NONE }, { "Linkshell Message", "Message de la linkshell", false, IC_NONE } };
const SubRow LINK13[3] = { { "Equip as Linkshell 1", "\xC3\x89quiper en Linkshell 1", false, IC_NONE }, { "Dispose", "Jeter", false, IC_NONE },
    { "Equip as Linkshell 2", "\xC3\x89quiper en Linkshell 2", false, IC_NONE } };
const SubRow LINK1[2] = { { "Name the Linkshell", "Nommer la linkshell", false, IC_NONE }, { "Dispose", "Jeter", false, IC_NONE } };
const SubRow LINK7[3] = { { "Tell", "Tell", false, IC_NONE }, { "Promote to Pearlsack", "Promouvoir (Pearlsack)", false, IC_NONE }, { "Kick", "Exclure", false, IC_NONE } };
const SubRow LINK8[3] = { { "Tell", "Tell", false, IC_NONE }, { "Demote to Linkpearl", "R\xC3\xA9trograder (Linkpearl)", false, IC_NONE }, { "Kick", "Exclure", false, IC_NONE } };
const SubRow LINK9[2] = { { "Tell", "Tell", false, IC_NONE }, { "Kick", "Exclure", false, IC_NONE } };
const SubRow SCNAME[3] = { { "Name", "Nom", false, IC_NONE }, { "Search", "Rechercher", false, IC_NONE }, { "Cancel", "Annuler", false, IC_NONE } };
const SubRow SCCHAR[4] = { { "Minimum", "Minimum", false, IC_NONE }, { "Maximum", "Maximum", false, IC_NONE }, { "Search", "Rechercher", false, IC_NONE }, { "Cancel", "Annuler", false, IC_NONE } };
const SubRow COMGENRE[7] = { { "Leveling", "Monter de niveau", false, IC_NONE }, { "Battle Content", "Combats", false, IC_NONE },
    { "Missions & Quests", "Missions et qu\xC3\xAAtes", false, IC_NONE }, { "Items", "Objets", false, IC_NONE }, { "Linkshells", "Linkshells", false, IC_NONE },
    { "Friends", "Amis", false, IC_NONE }, { "Other", "Autre", false, IC_NONE } };
const SubRow SCCOMPAR[3] = { { "Seeking a Party", "Cherche un groupe", false, IC_NONE }, { "Seeking Members", "Cherche des membres", false, IC_NONE }, { "Other", "Autre", false, IC_NONE } };
const SubRow SCCOMITE[3] = { { "Selling", "Vente", false, IC_NONE }, { "Buying", "Achat", false, IC_NONE }, { "Crafting", "Artisanat", false, IC_NONE } };
const SubRow SCCOMLS[3] = { { "Want to Join", "Veut rejoindre", false, IC_NONE }, { "Recruiting", "Recrute", false, IC_NONE }, { "Other", "Autre", false, IC_NONE } };
const SubRow* sub_row(const char* menu, int entry) {
    if (!strcmp(menu, "searchma") && entry >= 1 && entry <= 17) return &SEARCHMA[entry - 1];
    if (!strcmp(menu, "scsibori") && entry >= 1 && entry <= 15) return &SCSIBORI[entry - 1];
    if (!strcmp(menu, "searchjo") && entry >= 1 && entry <= 22) return &SEARCHJO[entry - 1];
    if (!strcmp(menu, "searchna") && entry >= 1 && entry <= 3) return &SEARCHNA[entry - 1];
    if (!strcmp(menu, "searchra") && entry >= 1 && entry <= 5) return &SEARCHRA[entry - 1];
    if (!strcmp(menu, "searchle") && entry >= 1 && entry <= 10) return &SEARCHLE[entry - 1];
    if ((!strcmp(menu, "scchar") || !strcmp(menu, "scmlev")) && entry >= 1 && entry <= 4) return &SCCHAR[entry - 1];
    if (!strcmp(menu, "scname") && entry >= 1 && entry <= 3) return &SCNAME[entry - 1];
    if ((!strcmp(menu, "link2") || !strcmp(menu, "link3") || !strcmp(menu, "link4")) && entry >= 1 && entry <= 4) return &LINK2[entry - 1];
    if (!strcmp(menu, "link13") && entry >= 1 && entry <= 3) return &LINK13[entry - 1];
    if (!strcmp(menu, "link1") && entry >= 1 && entry <= 2) return &LINK1[entry - 1];
    if (!strcmp(menu, "link7") && entry >= 1 && entry <= 3) return &LINK7[entry - 1];
    if (!strcmp(menu, "link8") && entry >= 1 && entry <= 3) return &LINK8[entry - 1];
    if (!strcmp(menu, "link9") && entry >= 1 && entry <= 2) return &LINK9[entry - 1];
    if (!strcmp(menu, "link10") && entry == 1) return &LINK9[0];
    if (!strcmp(menu, "comgenre") && entry >= 1 && entry <= 7) return &COMGENRE[entry - 1];
    if (!strcmp(menu, "sccompar") && entry >= 1 && entry <= 3) return &SCCOMPAR[entry - 1];
    if (!strcmp(menu, "sccomite") && entry >= 1 && entry <= 3) return &SCCOMITE[entry - 1];
    if (!strcmp(menu, "sccomls") && entry >= 1 && entry <= 3) return &SCCOMLS[entry - 1];
    if (!strcmp(menu, "prty1") && entry >= 1 && entry <= 7) return &PRTY1[entry - 1];
    if (!strcmp(menu, "prty2") && entry >= 1 && entry <= 7) return &PRTY2[entry - 1];
    if ((!strcmp(menu, "prty3") || !strcmp(menu, "prty7")) && entry >= 1 && entry <= 12) return &PRTY3[entry - 1];
    if (!strcmp(menu, "prty4") && entry >= 1 && entry <= 2) return &PRTY4[entry - 1];
    if (!strcmp(menu, "prty8") && entry >= 1 && entry <= 2) return &PRTY8[entry - 1];
    if (!strcmp(menu, "prty5us") && entry >= 1 && entry <= 5) return &PRTY5[entry - 1];
    if (!strcmp(menu, "alarm") && entry >= 1 && entry <= 8) return &ALARM[entry - 1];
    if (!strcmp(menu, "region") && entry >= 1 && entry <= 4) return &REGION[entry - 1];
    if (!strcmp(menu, "abimenu") && entry >= 1 && entry <= 6) return &ABIMENU[entry - 1];
    if (!strcmp(menu, "cmbmenu") && entry >= 1 && entry <= 2) return &CMBMENU[entry - 1];
    if (!strcmp(menu, "cmbhwin") && entry >= 1 && entry <= 2) return &CMBHWIN[entry - 1];
    if (!strcmp(menu, "iuse") && entry >= 1 && entry <= 2) return &IUSE[entry - 1];
    if (!strcmp(menu, "mnstorag") && entry >= 1 && entry <= 9) return &MNSTORAG[entry - 1];
    if (!strcmp(menu, "mcrmogc") && entry >= 1 && entry <= 16) return &MCRMOGC[entry - 1];
    if (!strcmp(menu, "merit1") && entry >= 1 && entry <= 2) return &MERIT1[entry - 1];
    if (!strcmp(menu, "merit2") && entry >= 1 && entry <= 2) return &MERIT2[entry - 1];
    if (!strcmp(menu, "merit3") && entry >= 1 && entry <= 2) return &MERIT3[entry - 1];
    if (!strcmp(menu, "fe_main") && entry >= 1 && entry <= 7) return &FE_MAIN[entry - 1];
    if (!strcmp(menu, "scoption") && entry >= 1 && entry <= 5) return &SCOPTION[entry - 1];
    if (!strcmp(menu, "ut_menu") && entry >= 1 && entry <= 3) return &UT_MENU[entry - 1];
    if (!strcmp(menu, "mgcmenu") && entry >= 1 && entry <= 7) return &MAGSELEC[entry - 1];
    if (!strcmp(menu, "mgcmenu") && entry == 8) return &MGC_TRUST;
    if (!strcmp(menu, "statcom2") && entry >= 1 && entry <= 13) return &STATCOM2[entry - 1];
    if (!strcmp(menu, "chatctrl") && entry >= 1 && entry <= 7) return &CHATCTRL[entry - 1];
    if (!strcmp(menu, "magselec") && entry >= 1 && entry <= 7) return &MAGSELEC[entry - 1];
    if (!strcmp(menu, "abiselec") && entry >= 1 && entry <= 5) return &ABISELEC[entry - 1];
    return 0;
}
const SubRow* sub_row(const char* menu, int entry);
// Search : the value a criterion holds (Refine Search) / a level field (scchar, scmlev) ; false = nothing to show
bool search_value(const NativeEntryMenu& m, int e, char* out, int cap) {
    if (e < 1 || e >= 32) return false;
    const int v = m.entVal[e], v2 = m.entVal2[e];
    if (!strcmp(m.name, "scchar") || !strcmp(m.name, "scmlev")) { if ((e == 1 || e == 2) && v >= 0) { _snprintf(out, cap, "%d", v); out[cap - 1] = 0; return true; } return false; }
    if (!strcmp(m.name, "scname")) {                           // the name field : the text, a caret while typing
        if (e != 1) return false;
        const bool typing = m.entMarkKind == 3;
        _snprintf(out, cap, typing ? "%s_" : "%s", m.entName); out[cap - 1] = 0;
        if (!out[0]) lstrcpynA(out, gtr("(press Enter to type)", "(Entr\xC3\xA9""e pour taper)"), cap);
        return true;
    }
    if (strcmp(m.name, "scsibori") || v < 0) return false;
    switch (e) {
    case 1: { const char* z = zone_name(v); if (v2 > 1) _snprintf(out, cap, "%s +%d", z && z[0] ? z : "?", v2 - 1); else lstrcpynA(out, z && z[0] ? z : "?", cap); out[cap - 1] = 0; break; }
    case 2: lstrcpynA(out, m.entName, cap); break;
    case 3: { const char* j = job_abbr(v); lstrcpynA(out, j && j[0] ? j : "?", cap); break; }
    case 4: lstrcpynA(out, v == 0 ? "San d'Oria" : v == 1 ? "Bastok" : v == 2 ? "Windurst" : "?", cap); break;
    case 5: { static const char* const RC[5] = { "Hume", "Elvaan", "Tarutaru", "Mithra", "Galka" }; lstrcpynA(out, v < 5 ? RC[v] : "?", cap); break; }
    case 6: case 7: case 15: if (v2 >= 0 && v2 != v) _snprintf(out, cap, "%d-%d", v, v2); else _snprintf(out, cap, "%d", v); out[cap - 1] = 0; break;
    case 11: { const SubRow* g = sub_row("comgenre", v); lstrcpynA(out, g ? gtr(g->en, g->fr) : "?", cap); break; }
    default: lstrcpynA(out, gtr("on", "actif"), cap); break;
    }
    return true;
}

// ---- ONE block : the menus' theme box, thin capsules, the party's gold glass on the picked row, the hand ----
// `extra` : what the client shows on the right of a row (the Chat submenu : the Tell name, a shell's name, the Unity
// leader) ; `pearl` : 513 linkshell / 514 linkpearl / 515 pearlsack drawn before it, tinted `pearlArgb`
struct RowSpec { const char* label; Icon icon; bool sub; bool off; const char* extra = 0; int pearl = 0; u32 pearlArgb = 0;
                 bool cycle = false; bool center = false;
                 u32 tint = 0;
                 bool mark = false;   // the row HELD by a manual sort : a pulsing gold rim
                 u32 tex = 0; float tu0 = 0.0f, tu1 = 1.0f, tv0 = 0.0f, tv1 = 1.0f; u32 texTint = 0xFFFFFFFFu;
                 u32 ltex = 0; float lw = 0.0f, lh = 0.0f, lu1 = 1.0f, lv1 = 1.0f; };   // ltex : the LABEL as the client's own image (its letters, white) -- lw x lh texels
                 // tex + its UV : the row's picture (Windower's file, a status / element / job cell), tinted texTint   // tex : the row's own picture (a spell / ability icon from Windower's plugins\icons), drawn in place of `icon`   // tint : the label's own colour (the NPC answers : the client's green), 0 the menus' grey-white   // center : a lone message row (the empty list), centred in the block   // cycle : the extra can be changed with RIGHT (the Tell name ; left closes the submenu) -> name >
struct Block {
    float vis = 0.0f, curY = -1.0f; unsigned openMs = 0; int lastN = 0; bool wasOpen = false; float sel[32] = { 0 };
    float x = 0, y = 0, w = 0, h = 0;           // drawn rect this frame (w = 0 : not drawn)
    float rowY0 = 0, rowStep = 0, capX = 0, capW = 0, capH = 0;
    int hoverRow = 0;
    float wKeep = 0.0f; unsigned wKeepMs = 0;   // keep_width : the widest width since this block opened
    float inTop = 0.0f;                         // a band above the rows (the main menu's title and page), inside the box
};
Block g_main, g_subB, g_listB;

// a LIST row from its id : kind 0 a spell id, kind 1 the client's ability index (weapon skills 0..255, job abilities
// 512 + their id -- native_ui.h). `mp` gets the MP cost (0 none) ; `ws` says it is a weapon skill (needs 1000 TP).
const char* list_row_name(int kind, unsigned id, unsigned& mp, bool& ws) {
    mp = 0; ws = false;
    if (kind == 2) { const char* m = mount_name(id); return m ? m : "?"; }   // the mount list : the id itself
    if (kind == 3) { const char* m = item_display_name(id); return m ? m : "?"; }   // the items : its display name
    if (kind == 0) { const SpellRow* sp = spell_info(id); if (!sp) return "?"; mp = sp->mp; return sp->en; }
    if (id >= 0x600 && id < 0x700) { const char* t = native_ability_text(id, false); return t && t[0] ? t : "?"; }   // a JOB TRAIT (Abilities -> Job Traits)
    if (id < 512) { const WSRow* w = ws_info(id); ws = true; return w ? w->en : "?"; }
    if (id >= 512) { const AbilRow* a = abil_info(id - 512); if (!a) { const char* t = native_ability_text(id, false); return t && t[0] ? t : "?"; } mp = a->mp; return a->en; }
    return "?";
}
// ---- the spell / ability ICONS Windower ships for its Timers plugin : <windower>\plugins\icons\spells\NNNNN.png (by spell
// id) and ...\abilities\NNNNN.png (by RECAST id ; the shared recasts 0 (the 1-hours) and 254 have one per job :
// NNNNN.JJ.png). 2026-11-17 : "pour le menu action Windower avait mis ses propres icones". Read at run time from the
// user's install -- AioHUD does not ship them ; no file : the row keeps AioHUD's drawn icon. One texture per icon, a
// small cache (a list page shows ~12), a miss remembered so a missing file is looked up once.
struct IconSlot { unsigned key; u32 tex; unsigned used; bool miss; };
IconSlot g_icons[64]; int g_iconLoads = 0; unsigned g_iconFrame = 0;
bool icon_path(unsigned key, wchar_t* out, int cap) {
    const char* d = plugin_dir(); if (!d[0]) return false;                 // ...\plugins\AioHud
    char root[MAX_PATH]; lstrcpynA(root, d, sizeof(root));
    char* slash = strrchr(root, '\\'); if (!slash) return false; *slash = 0;   // ...\plugins
    char rel[96];
    const unsigned kind = key >> 24, id = (key >> 8) & 0xFFFFu, job = key & 0xFFu;
    if (kind == 1)      _snprintf(rel, sizeof(rel), "icons\\spells\\%05u.png", id);
    else if (job)       _snprintf(rel, sizeof(rel), "icons\\abilities\\%05u.%02u.png", id, job);
    else                _snprintf(rel, sizeof(rel), "icons\\abilities\\%05u.png", id);
    rel[sizeof(rel) - 1] = 0;
    char full[MAX_PATH]; _snprintf(full, sizeof(full), "%s\\%s", root, rel); full[sizeof(full) - 1] = 0;
    return MultiByteToWideChar(CP_ACP, 0, full, -1, out, cap) > 0;
}
bool icon_file(unsigned key, u32* px) {
    if ((key >> 24) == 3) return decode_gear_icon_from_rom((key >> 8) & 0xFFFFu, px);   // an ITEM : its own icon, the game's item DAT
    wchar_t path[MAX_PATH]; return icon_path(key, path, MAX_PATH) && load_png_argb(path, 32, 32, px);
}
bool spell_file(unsigned spellId, u32* px) { return icon_file((1u << 24) | ((spellId & 0xFFFFu) << 8), px); }
// a TRUST with no file of its own. Windower's Trust pictures follow the spell's res icon_id : 1000 + 9 * weapon + colour
// (weapons : shield, sword, bow, staff, club, harp, fist ; colours : red, blue, green, white, orange, purple, pink, cyan,
// grey -- read off the 105 files, 37 of 38 icon_ids consistent). 1) another Trust with the same icon_id has a file : that
// one. 2) else rebuild it : the same WEAPON in another colour, recoloured with the ramp of the wanted COLOUR read on
// another weapon (luminance -> colour, alpha kept). 2026-11-17 : Ygnas (1043), Monberaux (1039), AAHM / AAEV (1008).
bool trust_px(unsigned icon, u32* px) {
    if (icon < 1000 || icon > 1062) return false;
    for (int i = 0; i < SPELLS_N; ++i)
        if (SPELLS[i].trust && SPELLS[i].icon == icon && spell_file(SPELLS[i].id, px)) return true;
    const unsigned w = (icon - 1000) / 9, c = (icon - 1000) % 9;
    static u32 ref[32 * 32];
    bool haveT = false, haveR = false;
    for (int i = 0; i < SPELLS_N && !haveT; ++i) {             // the shape : this weapon, any other colour
        const unsigned ic = SPELLS[i].icon;
        if (SPELLS[i].trust && ic >= 1000 && ic <= 1062 && (ic - 1000) / 9 == w && ic != icon) haveT = spell_file(SPELLS[i].id, px);
    }
    for (int i = 0; i < SPELLS_N && !haveR; ++i) {             // the colour : this colour, any other weapon
        const unsigned ic = SPELLS[i].icon;
        if (SPELLS[i].trust && ic >= 1000 && ic <= 1062 && (ic - 1000) % 9 == c && (ic - 1000) / 9 != w) haveR = spell_file(SPELLS[i].id, ref);
    }
    if (!haveT || !haveR) return false;
    auto lum = [](u32 p) { return (int)((((p >> 16) & 255) * 77 + ((p >> 8) & 255) * 150 + (p & 255) * 29) >> 8); };
    // the colour's RAMP : the mean colour per luminance band, the gaps filled from the nearest band
    float sr[16] = { 0 }, sg[16] = { 0 }, sb[16] = { 0 }; int n[16] = { 0 }; int rlo = 255, rhi = 0, tlo = 255, thi = 0;
    for (int i = 0; i < 32 * 32; ++i) if ((ref[i] >> 24) > 128) { const int L = lum(ref[i]); if (L < rlo) rlo = L; if (L > rhi) rhi = L; }
    for (int i = 0; i < 32 * 32; ++i) if ((px[i] >> 24) > 128)  { const int L = lum(px[i]);  if (L < tlo) tlo = L; if (L > thi) thi = L; }
    if (rhi <= rlo || thi <= tlo) return false;
    for (int i = 0; i < 32 * 32; ++i) if ((ref[i] >> 24) > 128) {
        const int b = (lum(ref[i]) - rlo) * 15 / (rhi - rlo);
        sr[b] += (float)((ref[i] >> 16) & 255); sg[b] += (float)((ref[i] >> 8) & 255); sb[b] += (float)(ref[i] & 255); ++n[b];
    }
    u32 ramp[16]; int last = -1;
    for (int b = 0; b < 16; ++b) if (n[b]) { ramp[b] = 0xFF000000u | ((u32)(sr[b] / n[b]) << 16) | ((u32)(sg[b] / n[b]) << 8) | (u32)(sb[b] / n[b]); last = b; }
    if (last < 0) return false;
    for (int b = 0; b < 16; ++b) if (!n[b]) {                 // nearest filled band
        int best = -1; for (int d = 1; d < 16 && best < 0; ++d) { if (b - d >= 0 && n[b - d]) best = b - d; else if (b + d < 16 && n[b + d]) best = b + d; }
        ramp[b] = ramp[best];
    }
    for (int i = 0; i < 32 * 32; ++i) {
        const u32 a = px[i] >> 24; if (!a) continue;
        int b = (lum(px[i]) - tlo) * 15 / (thi - tlo); b = b < 0 ? 0 : (b > 15 ? 15 : b);
        px[i] = (a << 24) | (ramp[b] & 0x00FFFFFFu);
    }
    return true;
}
// the icon of a list row (kind 0 : spell id ; kind 1 : the client's ability index -- WS < 256, job abilities 512 + id),
// 0 when there is none (yet). At most 3 files read a frame : a page of new rows fills over a few frames.
u32 list_icon(const Frame& f, int kind, unsigned id) {
    unsigned key = 0;
    if (kind == 3) key = (3u << 24) | ((id & 0xFFFFu) << 8);
    else if (kind == 0) key = (1u << 24) | ((id & 0xFFFFu) << 8);
    else if (id >= 0x600) return 0;                                       // job traits : no icon of their own
    else if (id >= 512) {
        const AbilRow* a = abil_info(id - 512); if (!a) return 0;
        const unsigned r = a->recast_id;
        const unsigned job = (r == 0 || r == 254) && f.game ? (unsigned)f.game->me.mjob : 0u;
        if ((r == 0 || r == 254) && !job) return 0;
        key = (2u << 24) | ((r & 0xFFFFu) << 8) | (job & 0xFFu);
    } else return 0;                                                       // weapon skills : Windower has none
    if (g_iconFrame != (unsigned)(f.t * 1000.0f)) { g_iconFrame = (unsigned)(f.t * 1000.0f); g_iconLoads = 0; }
    const unsigned now = GetTickCount();
    int lru = 0;
    for (int i = 0; i < 64; ++i) {
        if (g_icons[i].key == key) { g_icons[i].used = now; return g_icons[i].tex; }
        if (g_icons[i].used < g_icons[lru].used) lru = i;
    }
    if (g_iconLoads >= 3 || !f.dev) return 0;
    ++g_iconLoads;
    static u32 px[32 * 32]; u32 tex = 0;
    bool got = icon_file(key, px);
    if (!got && kind == 0) { const SpellRow* sp = spell_info(id); got = sp && sp->trust && trust_px(sp->icon, px); }
    if (got) tex = make_texture_argb_mip(f.dev, 32, 32, px);
    IconSlot& sl = g_icons[lru];
    if (sl.tex) release_texture(sl.tex);
    sl.key = key; sl.tex = tex; sl.used = now; sl.miss = !tex;
    static int said = 0;
    if (said < 6) { ++said; windower::debug::log("ACTMENU icon %s %u%s -> %s", kind == 3 ? "item" : kind == 0 ? "spell" : "ability recast", (key >> 8) & 0xFFFFu, (key & 0xFF) ? " (per job)" : "", tex ? "loaded" : "none (drawn icon kept)"); }
    return tex;
}
// a row with no picture from Windower, in order : the status the action gives (the game's own icon, the buff atlas) ;
// a weapon skill : its damage element (elemental WS) or its weapon damage type (physical) ; a job
// ability : its JOB's emblem in the role colour (2026-11-17 : "il manque encore des icones pour les JA ... et les WS")
// ; a Trust : the party glyph.
u32 g_elemTex = 0, g_jobTex = 0, g_wpnTex = 0; TexRetry g_elemR, g_jobR, g_wpnR;
// the GIL coin : the player box's own icon (assets/icon_gil.raw, 64x64) -- the user 2026-11-20 : "tu as mis un cercle
// jaune, on a une icone piece de gils". Drawn centred on (cx, cy), z wide ; the old drawn coin while it is not loaded.
u32 g_gilTex = 0; TexRetry g_gilR;
char g_fpsFile[MAX_PATH] = { 0 };   // the FPS hand-over file (net_fps_flag, beside netbox_draw) : removed at unload
u32 g_netTex = 0; TexRetry g_netR;   // the connection box's icons (scripts/gen_net_icons.py) : mail, GM, bag, sword, spinner
void gil_coin(u32 dev, float cx, float cy, float z, float A) {
    const u32 t = ensure_raw_tex(dev, g_gilTex, g_gilR, plugin_path_r("assets\\icon_gil.raw"), 64, 64);
    if (t) {
        dTexQuadState(dev, t);
        tquad(dev, snap(cx - z * 0.5f), snap(cy - z * 0.5f), snap(z), snap(z), 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A));
        dSetTex(dev, 0, 0); cs(dev);
        return;
    }
    const float cr = z * 0.5f;
    disc(dev, cx, cy, cr, with_alpha(0xFFD9A93Au, A)); disc(dev, cx, cy, cr * 0.72f, with_alpha(0xFFF2CD5Cu, A));
}
void set_cell(RowSpec& r, u32 tex, int cell, int cols, int cellPx, int W, int H, float crop) {
    const float au = (float)cellPx / (float)W, av = (float)cellPx / (float)H, cu = au * crop, cv = av * crop;
    const float u = (float)(cell % cols) * au, v = (float)(cell / cols) * av;
    r.tex = tex; r.tu0 = u + cu; r.tu1 = u + au - cu; r.tv0 = v + cv; r.tv1 = v + av - cv;
}
bool status_cell(u32 dev, int st, RowSpec& r) {
    if (st <= 0 || st >= BUFF_COLS * BUFF_ATLAS_ROWS) return false;
    const u32 t = buff_atlas_tex(dev); if (!t) return false;
    set_cell(r, t, st, BUFF_COLS, BUFF_CELL, BUFF_ATLAS_W, BUFF_ATLAS_H, 0.0f); return true;
}
// which job a job ability is (the main job's list first, then the support's) ; 0 unknown
int abil_job(const Frame& f, const char* en) {
    if (!f.game || !en) return 0;
    // the CATEGORY rows (each opens a submenu, absent from the per-job tables) : named here
    static const struct { const char* en; int job; } CAT[] = { { "Waltzes", 19 }, { "Rune Enchantment", 22 }, { "Ward", 22 }, { "Effusion", 22 } };
    for (int i = 0; i < 4; ++i) if (!strcmp(CAT[i].en, en)) return CAT[i].job;
    const int jobs[2] = { f.game->me.mjob, f.game->me.sjob };
    for (int j = 0; j < 2; ++j) { int n = 0; const JobBuff* b = job_track((unsigned)jobs[j], n);
        for (int i = 0; i < n; ++i) if (b[i].name && !strcmp(b[i].name, en)) return jobs[j]; }
    return 0;
}
void list_fallback(const Frame& f, int kind, unsigned id, RowSpec& r) {
    const u32 dev = f.dev;
    if (kind == 0) {
        const SpellRow* sp = spell_info(id); if (!sp) return;
        if (!status_cell(dev, sp->status, r) && sp->trust) r.icon = IC_DUO;
        return;
    }
    if (id < 256) {
        // a weapon skill : an ELEMENTAL one (magical / hybrid -- BG Wiki, scripts/gen_ws.py) its damage element ; a
        // physical one its weapon's damage type (Slashing / Piercing / Blunt). NOT the skillchain property : Shining
        // Blade is Light damage with a Scission (earth) property (2026-11-17, "Shining Blade tu as mis earth")
        const WSRow* w = ws_info(id); if (!w) return;
        if (w->elem >= 0 && w->elem < 8) {
            static const int STRIP[8] = { 0, 4, 3, 1, 5, 2, 6, 7 };   // Fire Ice Wind Earth Thunder Water Light Dark -> element_icons.raw cells
            const u32 t = ensure_raw_tex(dev, g_elemTex, g_elemR, plugin_path_r("assets\\element_icons.raw"), 256, 32);
            if (t) set_cell(r, t, STRIP[w->elem], 8, 32, 256, 32, 0.0f);
            return;
        }
        int dt = -1;                                         // weapon_icons.raw : 0 Slashing 1 Piercing 2 Blunt
        switch (w->skill) {
            case 3: case 4: case 5: case 6: case 7: case 9: case 10: dt = 0; break;   // sword GS axe GA scythe katana GK
            case 2: case 8: case 25: case 26: dt = 1; break;                        // dagger polearm archery marksmanship
            case 1: case 11: case 12: dt = 2; break;                                // H2H club staff
            default: break;
        }
        if (dt < 0) return;
        const u32 t = ensure_raw_tex(dev, g_wpnTex, g_wpnR, plugin_path_r("assets\\weapon_icons.raw"), 96, 32);
        if (t) set_cell(r, t, dt, 3, 32, 96, 32, 0.0f);
        return;
    }
    if (id < 512) return;
    const AbilRow* a = abil_info(id - 512); if (!a) return;
    if (status_cell(dev, a->status, r)) return;
    const int job = abil_job(f, a->en); if (job < 1 || job > 22) return;
    const u32 t = ensure_raw_tex(dev, g_jobTex, g_jobR, plugin_path_r("assets\\job_icons.raw"), 512, 192);
    if (!t) return;
    set_cell(r, t, job - 1, 8, 64, 512, 192, 6.0f / 64.0f);   // the emblems' baked transparent margin, cropped (party.cpp)
    r.texTint = job_role_color(job) | 0xFF000000u;
}
// ---- the shell WORN, as the inventory shows it (2026-11-17 : "on a les icones dans mon inventaire") : the item's own
// icon from the game's item DAT (513 Linkshell, 514 Linkpearl, 515 Pearlsack -- General Items 118/106), recoloured
// in the shell's colour by luminance (the relief kept, the highlights toward white). A decode miss retries (bounded,
// spaced) ; until then the drawn pearl stays.
struct PearlTex { int item; u32 argb; u32 tex; unsigned char tries; unsigned nextMs; };
PearlTex g_pearl[4];
// ---- the menus' IMAGE labels : the client's sprite letters (model/map_dat : menu_label), one texture each, cached ----
struct LabelTex { unsigned char sheet = 0; unsigned short id = 0; u32 tex = 0; int w = 0, h = 0, pw = 0, ph = 0, ox = 0, oy = 0; unsigned char tries = 0; unsigned nextMs = 0; };
int g_lblSeen[512]; int g_lblSeenN = 0;   // every (sheet << 16 | id) drawn this session (dev audit)
LabelTex g_lbl[96]; unsigned g_lblClock = 0; int g_lblOx = 0, g_lblOy = 0;   // the last label's letters origin (a frame : where its texts sit)
// THE CLIENT'S LABEL IMAGES IN OUR TYPE (2026-11-27, the uniform pass) : every label image met in the menus, read once
// (//aio lbldump, transcribed) -- a word (x < 0 : the whole image), or a frame's captions at their place in its sprite
struct ImgText { unsigned char sheet; unsigned short id; short x, y, w, h; const char* en; const char* fr; };
static const ImgText IMG_TEXT[] = {
    { 1, 105, -1, -1, 0, 0, "ON", "OUI" },
    { 1, 106, -1, -1, 0, 0, "OFF", "NON" },
    { 1, 377, -1, -1, 0, 0, "Show", "Afficher" },
    { 1, 378, -1, -1, 0, 0, "Hide", "Masquer" },
    { 1, 379, -1, -1, 0, 0, "Log", "Journal" },
    { 1, 408, -1, -1, 0, 0, "Both", "Les deux" },
    { 1, 409, -1, -1, 0, 0, "Screen", "\xC3\x89""cran" },
    { 1, 432, -1, -1, 0, 0, "For Others", "Des autres" },
    { 1, 486, -1, -1, 0, 0, "Full", "Complet" },
    { 1, 487, -1, -1, 0, 0, "Compact", "Compact" },
    { 1, 500, -1, -1, 0, 0, "Movement", "D\xC3\xA9placement" },
    { 1, 501, -1, -1, 0, 0, "Commands", "Commandes" },
    { 1, 502, -1, -1, 0, 0, "Default", "D\xC3\xA9""faut" },
    { 1, 528, -1, -1, 0, 0, "High", "Haute" },
    { 1, 529, -1, -1, 0, 0, "Normal", "Normale" },
    { 1, 530, -1, -1, 0, 0, "Off", "Non" },
    { 1, 531, -1, -1, 0, 0, "Normal", "Normal" },
    { 1, 532, -1, -1, 0, 0, "Inverted", "Invers\xC3\xA9" },
    { 1, 533, -1, -1, 0, 0, "Chase Cam", "Cam\xC3\xA9ra suiveuse" },
    { 1, 534, -1, -1, 0, 0, "Type 1", "Type 1" },
    { 1, 535, -1, -1, 0, 0, "Type 2", "Type 2" },
    { 1, 630, -1, -1, 0, 0, "Full", "Complet" },
    { 1, 631, -1, -1, 0, 0, "Compact 1", "Compact 1" },
    { 1, 632, -1, -1, 0, 0, "Compact 2", "Compact 2" },
    { 1, 633, -1, -1, 0, 0, "Dynamic", "Dynamique" },
    { 1, 634, -1, -1, 0, 0, "Static", "Fixe" },
    { 1, 655, -1, -1, 0, 0, "Normal", "Normal" },
    { 1, 748, -1, -1, 0, 0, "Vertical", "Vertical" },
    { 1, 749, -1, -1, 0, 0, "Horizontal", "Horizontal" },
    { 1, 750, -1, -1, 0, 0, "OFF", "NON" },
    { 1, 760, -1, -1, 0, 0, "00:00", "00:00" },
    { 1, 761, -1, -1, 0, 0, "00:00:00", "00:00:00" },
    { 1, 794, -1, -1, 0, 0, "Off", "Non" },
    { 1, 795, -1, -1, 0, 0, "Full", "Complet" },
    { 1, 796, -1, -1, 0, 0, "Compact", "Compact" },
    { 1, 830, -1, -1, 0, 0, "On", "Oui" },
    { 1, 831, -1, -1, 0, 0, "Display Name Only", "Nom seulement" },
    { 2, 2, -1, -1, 0, 0, "Markers", "Marqueurs" },
    { 2, 3, -1, -1, 0, 0, "Wide Scan", "Wide Scan" },
    { 2, 82, -1, -1, 0, 0, "To List", "Vers la liste" },
    { 2, 83, -1, -1, 0, 0, "Messages", "Messages" },
    { 2, 85, -1, -1, 0, 0, "Online Stat.", "Statut en ligne" },
    { 2, 272, -1, -1, 0, 0, "Chat", "Chat" },
    { 2, 273, -1, -1, 0, 0, "For Self", "Les miens" },
    { 2, 277, -1, -1, 0, 0, "System", "Syst\xC3\xA8me" },
    { 2, 278, -1, -1, 0, 0, "Default", "D\xC3\xA9""faut" },
    { 2, 345, -1, -1, 0, 0, "10", "10" },
    { 2, 346, -1, -1, 0, 0, "20", "20" },
    { 2, 347, -1, -1, 0, 0, "30", "30" },
    { 2, 348, -1, -1, 0, 0, "40", "40" },
    { 2, 349, -1, -1, 0, 0, "50", "50" },
    { 2, 350, -1, -1, 0, 0, "60", "60" },
    { 2, 351, -1, -1, 0, 0, "OFF", "NON" },
    { 2, 494, -1, -1, 0, 0, "Change Map", "Changer de carte" },
    { 1, 380, 0, 0, 46, 11, "Global", "Global" },
    { 1, 380, 25, 27, 112, 13, "Language Filter", "Filtre de langue" },
    { 1, 380, 40, 43, 146, 13, "Chat Language Filter", "Filtre de langue du chat" },
    { 1, 380, 24, 91, 127, 11, "Auto-Disconnect", "D\xC3\xA9""connexion auto" },
    { 1, 380, 41, 107, 266, 11, "Idle time (min.) until auto-disconnect", "Inactivit\xC3\xA9 (min) avant d\xC3\xA9""connexion" },
    { 1, 464, 0, 0, 36, 11, "Misc.", "Divers" },
    { 1, 464, 26, 27, 112, 14, "Damage Display", "Affichage des d\xC3\xA9g\xC3\xA2ts" },
    { 1, 464, 42, 43, 198, 14, "On-screen damage display", "D\xC3\xA9g\xC3\xA2ts \xC3\xA0 l'\xC3\xA9""cran" },
    { 1, 464, 25, 75, 36, 11, "Misc.", "Divers" },
    { 1, 464, 41, 89, 160, 11, "Character Information", "Infos des personnages" },
    { 1, 464, 26, 123, 60, 11, "Shadows", "Ombres" },
    { 1, 464, 25, 156, 117, 11, "Weather Effects", "Effets m\xC3\xA9t\xC3\xA9o" },
    { 1, 464, 25, 187, 206, 14, "Character Models Displayed", "Personnages affich\xC3\xA9s" },
    { 1, 464, 47, 203, 22, 11, "Min", "Min" },
    { 1, 464, 285, 203, 26, 11, "Max", "Max" },
    { 1, 464, 26, 219, 66, 14, "Icon Type", "Type d'ic\xC3\xB4ne" },
    { 1, 464, 26, 251, 124, 14, "PC Armor Display", "Armures des joueurs" },
    { 1, 465, 0, 0, 101, 13, "Game Settings", "R\xC3\xA9glages du jeu" },
    { 1, 465, 24, 19, 262, 13, "Controls : Auto-target during battle", "Contr\xC3\xB4les : cible auto en combat" },
    { 1, 465, 25, 52, 44, 11, "Sound", "Son" },
    { 1, 465, 73, 60, 158, 11, "Sound Effects Volume", "Volume des effets" },
    { 1, 465, 46, 77, 22, 11, "Min", "Min" },
    { 1, 465, 284, 77, 26, 11, "Max", "Max" },
    { 1, 465, 72, 92, 96, 11, "Music Volume", "Volume de la musique" },
    { 1, 465, 46, 109, 22, 11, "Min", "Min" },
    { 1, 465, 284, 109, 26, 11, "Max", "Max" },
    { 1, 465, 24, 128, 128, 12, "Gamma Adjustment", "R\xC3\xA9glage gamma" },
    { 1, 465, 61, 145, 9, 11, "R", "R" },
    { 1, 465, 60, 162, 9, 11, "G", "V" },
    { 1, 465, 61, 181, 8, 11, "B", "B" },
    { 1, 465, 26, 204, 71, 14, "Inventory", "Inventaire" },
    { 1, 465, 73, 220, 30, 11, "Sort", "Tri" },
    { 1, 465, 72, 252, 34, 14, "Type", "Type" },
    { 1, 469, 0, 0, 48, 11, "Misc. 2", "Divers 2" },
    { 1, 469, 25, 27, 107, 13, "Clipping Plane", "Distance d'affichage" },
    { 1, 469, 47, 43, 22, 11, "Min", "Min" },
    { 1, 469, 285, 43, 26, 11, "Max", "Max" },
    { 1, 469, 27, 59, 126, 13, "Footstep Effects", "Effets de pas" },
    { 1, 469, 25, 91, 155, 11, "Animation Frame Rate", "Fluidit\xC3\xA9 des animations" },
    { 1, 469, 47, 107, 22, 11, "Min", "Min" },
    { 1, 469, 285, 107, 26, 11, "Max", "Max" },
    { 1, 469, 26, 135, 103, 14, "Keyboard Size", "Taille du clavier" },
    { 1, 469, 26, 171, 185, 13, "Background Aspect Ratio", "Format de l'arri\xC3\xA8re-plan" },
    { 1, 469, 47, 187, 22, 11, "Min", "Min" },
    { 1, 469, 285, 187, 26, 11, "Max", "Max" },
    { 1, 469, 26, 203, 113, 14, "Key Assignment", "Assignation des touches" },
    { 1, 469, 25, 235, 130, 12, "Macro Palette Size", "Taille de la palette de macros" },
    { 1, 469, 25, 267, 158, 11, "Macro Palette Position", "Position de la palette de macros" },
    { 1, 536, 0, 0, 103, 11, "Mouse/Camera", "Souris/Cam\xC3\xA9ra" },
    { 1, 536, 25, 29, 100, 11, "Mouse Control", "Contr\xC3\xB4le \xC3\xA0 la souris" },
    { 1, 536, 26, 61, 148, 13, "Screen Edge Panning", "D\xC3\xA9""filement aux bords" },
    { 1, 536, 25, 93, 86, 11, "Camera View", "Vue de la cam\xC3\xA9ra" },
    { 1, 536, 25, 125, 152, 11, "Third-Person Camera", "Cam\xC3\xA9ra 3e personne" },
    { 1, 536, 25, 142, 42, 11, "Y Axis", "Axe Y" },
    { 1, 536, 26, 162, 40, 11, "X Axis", "Axe X" },
    { 1, 536, 27, 185, 147, 11, "First-Person Camera", "Cam\xC3\xA9ra 1re personne" },
    { 1, 536, 25, 202, 42, 11, "Y Axis", "Axe Y" },
    { 1, 536, 26, 222, 40, 11, "X Axis", "Axe X" },
    { 1, 751, 0, 0, 47, 11, "Misc. 3", "Divers 3" },
    { 1, 751, 25, 26, 103, 13, "Weapon Effect", "Effet des armes" },
    { 1, 751, 26, 59, 74, 14, "Style Lock", "Style Lock" },
    { 1, 751, 25, 92, 91, 14, "Area Display", "Affichage de la zone" },
    { 1, 751, 25, 125, 134, 13, "Target Expressions", "Expressions de cible" },
    { 1, 751, 26, 157, 83, 11, "Status Icons", "Ic\xC3\xB4nes d'\xC3\xA9tat" },
    { 1, 751, 42, 172, 129, 14, "Party Icon Display", "Ic\xC3\xB4nes du groupe" },
    { 1, 751, 42, 204, 95, 14, "Timer Display", "Affichage des dur\xC3\xA9""es" },
    { 1, 751, 27, 238, 182, 11, "Furniture Camera Collision", "Collision cam\xC3\xA9ra / meubles" },
    { 1, 629, 0, 0, 184, 13, "Window Settings (Shared)", "R\xC3\xA9glages (commun)" },
    { 1, 629, 25, 28, 81, 13, "Log Window", "Fen\xC3\xAAtre du journal" },
    { 1, 629, 40, 42, 95, 11, "Multi-window", "Multi-fen\xC3\xAAtres" },
    { 1, 629, 40, 74, 74, 13, "Timestamp", "Horodatage" },
    { 1, 629, 25, 108, 89, 14, "Window Type", "Type de fen\xC3\xAAtre" },
    { 1, 629, 25, 140, 102, 11, "Window Effect", "Effet de fen\xC3\xAAtre" },
    { 1, 743, 0, 0, 193, 13, "Window Settings (Window 1)", "R\xC3\xA9glages (fen\xC3\xAAtre 1)" },
    { 1, 743, 25, 28, 81, 13, "Log Window", "Fen\xC3\xAAtre du journal" },
    { 1, 743, 41, 42, 172, 13, "Reactive window sizing", "Taille adaptative" },
    { 1, 743, 40, 74, 180, 14, "Maximum lines displayed", "Lignes affich\xC3\xA9""es max" },
    { 1, 743, 46, 92, 22, 11, "Min", "Min" },
    { 1, 743, 284, 92, 26, 11, "Max", "Max" },
    { 1, 743, 40, 106, 177, 14, "Minimum lines displayed", "Lignes affich\xC3\xA9""es min" },
    { 1, 743, 46, 124, 22, 11, "Min", "Min" },
    { 1, 743, 284, 124, 26, 11, "Max", "Max" },
    { 1, 743, 40, 140, 95, 11, "Window Width", "Largeur de la fen\xC3\xAAtre" },
    { 1, 743, 46, 156, 22, 11, "Min", "Min" },
    { 1, 743, 284, 156, 26, 11, "Max", "Max" },
    { 1, 743, 41, 172, 85, 11, "Resize Time", "Dur\xC3\xA9""e du redimensionnement" },
    { 1, 743, 46, 189, 22, 11, "Min", "Min" },
    { 1, 743, 284, 189, 26, 11, "Max", "Max" },
    { 1, 744, 0, 0, 193, 13, "Window Settings (Window 2)", "R\xC3\xA9glages (fen\xC3\xAAtre 2)" },
    { 1, 744, 25, 28, 81, 13, "Log Window", "Fen\xC3\xAAtre du journal" },
    { 1, 744, 41, 42, 172, 13, "Reactive window sizing", "Taille adaptative" },
    { 1, 744, 40, 74, 180, 14, "Maximum lines displayed", "Lignes affich\xC3\xA9""es max" },
    { 1, 744, 46, 92, 22, 11, "Min", "Min" },
    { 1, 744, 284, 92, 26, 11, "Max", "Max" },
    { 1, 744, 40, 106, 177, 14, "Minimum lines displayed", "Lignes affich\xC3\xA9""es min" },
    { 1, 744, 46, 124, 22, 11, "Min", "Min" },
    { 1, 744, 284, 124, 26, 11, "Max", "Max" },
    { 1, 744, 40, 140, 95, 11, "Window Width", "Largeur de la fen\xC3\xAAtre" },
    { 1, 744, 46, 156, 22, 11, "Min", "Min" },
    { 1, 744, 284, 156, 26, 11, "Max", "Max" },
    { 1, 744, 41, 172, 85, 11, "Resize Time", "Dur\xC3\xA9""e du redimensionnement" },
    { 1, 744, 46, 189, 22, 11, "Min", "Min" },
    { 1, 744, 284, 189, 26, 11, "Max", "Max" },
    { 1, 793, 0, 0, 48, 11, "Misc. 4", "Divers 4" },
    { 1, 793, 26, 25, 137, 14, "Software Keyboard", "Clavier logiciel" },
    { 1, 793, 25, 58, 74, 11, "Term Filter", "Filtre de termes" },
};
static const ImgText* img_word(int sheet, unsigned short id) {
    for (const ImgText& t : IMG_TEXT) if (t.sheet == sheet && t.id == id && t.x < 0) return &t;
    return nullptr;
}
static bool img_has_captions(int sheet, unsigned short id) {
    for (const ImgText& t : IMG_TEXT) if (t.sheet == sheet && t.id == id && t.x >= 0) return true;
    return false;
}
// fills r.ltex... from the entry's sprite (sheet 1 windowps, 2 keytops3 ; id + 1) ; false = keep the text label
bool label_img(u32 dev, int sheet, unsigned short sprPlus1, RowSpec& r) {
    if (!dev || !sheet || !sprPlus1) return false;
    const unsigned short id = (unsigned short)(sprPlus1 - 1);
    if (const ImgText* t = img_word(sheet, id)) { r.label = gtr(t->en, t->fr); r.ltex = 0; return false; }   // a word we know : OUR type
    int slot = -1; for (int i = 0; i < 96; ++i) if (g_lbl[i].sheet == sheet && g_lbl[i].id == id && (g_lbl[i].tex || g_lbl[i].tries)) { slot = i; break; }
    if (slot < 0) { for (int i = 0; i < 96 && slot < 0; ++i) if (!g_lbl[i].sheet) slot = i;
        if (slot < 0) { slot = (int)(g_lblClock++ % 96); if (g_lbl[slot].tex) release_texture(g_lbl[slot].tex); }
        g_lbl[slot] = LabelTex(); g_lbl[slot].sheet = (unsigned char)sheet; g_lbl[slot].id = id; }
    LabelTex& L = g_lbl[slot];
    if (!L.tex && L.tries < 4 && (!L.nextMs || (int)(GetTickCount() - L.nextMs) >= 0)) {
        ++L.tries; L.nextMs = GetTickCount() + 2000;
        const MenuLabel* M = menu_label(sheet == 1 ? "menu    windowps" : "menu    keytops3", id);
        if (M && M->w > 0 && M->h > 0 && M->w <= 512 && M->h <= 512) {
            int pw = 1, ph = 1; while (pw < M->w) pw <<= 1; while (ph < M->h) ph <<= 1;    // a power of two (old D3D8 parts)
            static u32 buf[512 * 512]; memset(buf, 0, sizeof(u32) * (size_t)pw * ph);
            for (int y = 0; y < M->h; ++y) memcpy(buf + (size_t)y * pw, M->px + (size_t)y * M->w, (size_t)M->w * 4);
            L.tex = make_texture_argb(dev, pw, ph, buf); L.w = M->w; L.h = M->h; L.pw = pw; L.ph = ph; L.ox = M->ox; L.oy = M->oy;
        }
    }
    if (!L.tex) return false;
    ++g_audImg;                                                       // the audit counts them
    {   // ... and remembers WHICH (dev : //aio lbldump writes them out, to be read and written in our type)
        bool known = false; for (int q = 0; q < g_lblSeenN; ++q) if (g_lblSeen[q] == (sheet << 16 | id)) known = true;
        if (!known && g_lblSeenN < 512) g_lblSeen[g_lblSeenN++] = sheet << 16 | id; }
    r.ltex = L.tex; r.lw = (float)L.w; r.lh = (float)L.h; r.lu1 = (float)L.w / (float)L.pw; r.lv1 = (float)L.h / (float)L.ph;
    g_lblOx = L.ox; g_lblOy = L.oy;
    return true;
}
// a menu row from an entry : its image label when the client has one (grey -> the grey look ; alt -> the toggle's other)
// THE MENUS WHOSE NAMES ARE IMAGES ONLY (a heavier bitmap type), written in OUR type -- one look with every other menu
// (2026-11-27). By window, the rows in the client's DISPLAY order, measured in game ; 0 : not one of them
static const char* known_label(const char* win, int row, int n) {
    struct K { const char* w; int n; const char* en[15]; const char* fr[15]; };
    static const K T[] = {
        { "configwi", 13, { "Gameplay", "Chat Filters", "Font Colors", "Windows", "Log", "Misc.", "Misc. 2", "Misc. 3", "Misc. 4", "Effects", "Mouse/Cam.", "Global", "Gamepad" },
                          { "Jeu", "Filtres du chat", "Couleurs du texte", "Fen\xC3\xAAtres", "Journal", "Divers", "Divers 2", "Divers 3", "Divers 4", "Effets", "Souris/Cam\xC3\xA9ra", "Global", "Manette" } },
        { "conf5m",   3, { "Shared", "Window 1", "Window 2" }, { "Commun", "Fen\xC3\xAAtre 1", "Fen\xC3\xAAtre 2" } },
        { "conf11m",  3, { "Window 1", "Window 2", "Default" }, { "Fen\xC3\xAAtre 1", "Fen\xC3\xAAtre 2", "Par d\xC3\xA9""faut" } },
        { "mcrmenu",  2, { "Edit Macro", "Edit Equip. Set" }, { "Modifier une macro", "Modifier un set" } },
        { "mogcont", 15, { "Mog Safe", "Mog Safe 2", "Storage", "Mog Locker", "Mog Satchel", "Mog Sack", "Mog Case", "Mog Wardrobe", "Mog Wardrobe 2", "Mog Wardrobe 3", "Mog Wardrobe 4", "Mog Wardrobe 5", "Mog Wardrobe 6", "Mog Wardrobe 7", "Mog Wardrobe 8" },
                          { "Coffre", "Coffre 2", "EntrepÃ´t", "Casier", "Sacoche", "Sac", "Valise", "Garde-robe", "Garde-robe 2", "Garde-robe 3", "Garde-robe 4", "Garde-robe 5", "Garde-robe 6", "Garde-robe 7", "Garde-robe 8" } },
        { "mcresmn",  8, { "Edit", "Change Name", "Copy", "Paste", "Delete", "Use Current", "Equip", "Style Lock" },
                          { "Modifier", "Renommer", "Copier", "Coller", "Supprimer", "Prendre l'actuel", "Ãquiper", "Style Lock" } },
        { "mcrselop", 5, { "Confirm", "Change Name", "Copy", "Paste", "Delete" }, { "Confirmer", "Renommer", "Copier", "Coller", "Supprimer" } },
    };
    for (const K& k : T) if (!strcmp(win, k.w)) return n == k.n && row >= 0 && row < k.n ? gtr(k.en[row], k.fr[row]) : 0;
    return 0;
}
void row_image(u32 dev, const NativeEntryMenu& m, int i, RowSpec& r, bool alt = false) {
    if (i < 0 || i >= 32 || !m.sheet[i]) return;
    if (const char* kn = known_label(m.name, i, m.n)) { r.label = kn; return; }   // a name in our type (the table above)
    if (!client_labels_ok()) return;   // the client's own label : in its language -- only when the menus speak it
    // (2026-11-27 : tried "our text first" -- Config's column then showed its HELP lines, the names are in the images only)
    const unsigned short id = alt && m.spr[i][1] ? m.spr[i][1] : m.spr[i][0];   // (grey : the normal look, dimmed by the row)
    label_img(dev, m.sheet[i], id, r);
}
u32 pearl_tex(u32 dev, int item, u32 argb) {
    if (!dev || item < 513 || item > 515) return 0;
    int slot = -1;
    for (int i = 0; i < 4; ++i) if (g_pearl[i].item == item && g_pearl[i].argb == argb) { slot = i; break; }
    if (slot < 0) {                                          // a new one : the first free slot, else the oldest replaced
        for (int i = 0; i < 4 && slot < 0; ++i) if (!g_pearl[i].item) slot = i;
        if (slot < 0) slot = 0;
        if (g_pearl[slot].tex) release_texture(g_pearl[slot].tex);
        g_pearl[slot] = PearlTex(); g_pearl[slot].item = item; g_pearl[slot].argb = argb;
    }
    PearlTex& P = g_pearl[slot];
    if (P.tex || P.tries >= 8 || (P.nextMs && (int)(GetTickCount() - P.nextMs) < 0)) return P.tex;
    static u32 px[32 * 32];
    if (decode_gear_icon_from_rom((unsigned)item, px)) {
        const float cr = (float)((argb >> 16) & 255), cg = (float)((argb >> 8) & 255), cb = (float)(argb & 255);
        for (int i = 0; i < 32 * 32; ++i) {
            const u32 q = px[i]; if (!(q >> 24)) continue;
            const float L = (float)(((q >> 16) & 255) * 77 + ((q >> 8) & 255) * 150 + (q & 255) * 29) / (256.0f * 255.0f);
            const float k = 0.20f + 1.05f * L, w = L > 0.78f ? (L - 0.78f) / 0.22f * 0.55f : 0.0f;   // shade, then a white sheen
            auto ch = [&](float c) { float v = c * k; v = v + (255.0f - v) * w; return (u32)(v > 255.0f ? 255.0f : v); };
            px[i] = (q & 0xFF000000u) | (ch(cr) << 16) | (ch(cg) << 8) | ch(cb);
        }
        P.tex = make_texture_argb_mip(dev, 32, 32, px);
    }
    if (!P.tex) { ++P.tries; P.nextMs = (GetTickCount() + 2000u) | 1u; if (P.tries == 8) windower::debug::log("ACTMENU pearl icon : item %d not decoded after 8 tries (the drawn pearl stays)", item); }
    return P.tex;
}
unsigned g_lastMs = 0;

struct Metrics { float S, tz, ow, capH, gap, icZ, pad, gutter, capPadL, icW, capPadR, triW, bi; bool icons; };   // bi : the frame theme's border a box reserves on each side (0 = normal frames)
Metrics metrics_at(float S);
// THE STANDARD PANEL TITLE (2026-11-27, the uniform pass) : the Equipment sheet's panel headings ("Hands", the name) --
// as written, light gold, the text size. (Small capitals in brass are the SECTION titles inside a panel, not these.)
static void panel_title(Font* fo, u32 dev, float x, float y, const char* t, float tz, float A, u32 sh, float ow) {
    fo->draw_lc(dev, x, y, t ? t : "", tz, with_alpha(0xFFE8D9B0u, A), sh, ow);
}
// the redrawn menus' HAND : gone (2026-11-27, the uniform pass -- "le curseur, c'est la ligne allumee") ; the calls stay as
// the record of where the client's own cursor sits
static inline void menu_hand(u32, u32, float, float, float, int) {}
// A number RIGHT-aligned at xR with TABULAR digits : each digit in a cell as wide as the widest one, centred in it.
// The fonts' digits are proportional ("1" narrow) : a right-aligned column of them started at ragged x (the user,
// 2026-11-29 : "STR 161 commence plus tard que le 1 de DEX 143"). Signs and other characters keep their own width.
void draw_num_r(u32 dev, Font* fo, float xR, float cy, const char* s, float z, u32 col, u32 sh, float ow) {
    float dw = 0.0f; char d[2] = { 0, 0 };
    for (char c = '0'; c <= '9'; ++c) { d[0] = c; const float w = fo->measure(d, z); if (w > dw) dw = w; }
    float tw = 0.0f; for (const char* p = s; *p; ++p) { d[0] = *p; tw += (*p >= '0' && *p <= '9') ? dw : fo->measure(d, z); }
    float x = xR - tw;
    for (const char* p = s; *p; ++p) {
        d[0] = *p; const float w = fo->measure(d, z);
        if (*p >= '0' && *p <= '9') { fo->draw_lc(dev, snap(x + (dw - w) * 0.5f), cy, d, z, col, sh, ow); x += dw; }
        else { fo->draw_lc(dev, snap(x), cy, d, z, col, sh, ow); x += w; }
    }
}
Metrics metrics(const Frame& f) {
    float sc = ui_config().muScale; if (!(sc >= 0.6f && sc <= 1.6f)) sc = 1.0f;   // Game UI -> Menus : their size
    // THE GAME'S UI SCALE (Windower's uiscale = screen px per client UI unit). The redrawn boxes sit at the client's
    // places, which spread with it ; the text did not, so at 1.0 the boxes crowded each other (a tester's 2560x1440 at
    // 1.0 vs the dev's 1.1). The text now scales with it too, relative to 1.1 -- the scale every menu was tuned at --
    // so the text keeps the same room at any uiscale. Unknown (title screen) : 1.1, the tuned look.
    float ui = UI_SCALE_REF; { int uw = 0, uh = 0; if (native_ui_size(uw, uh) && uh > 0) { const float g = f.screenH / (float)uh; if (g >= 0.5f && g <= 3.0f) ui = g; } }
    return metrics_at(f.screenH / 1000.0f * sc * (ui / UI_SCALE_REF));
}
Metrics metrics_at(float S_) {
    Metrics k; k.S = S_; const float S = k.S;
    // THE ONE STANDARD (2026-11-27, the uniform pass -- the Equipment sheet's) : the text, the row's height, rows packed
    // (no gap : a list, not a stack of pills), no hand gutter (the lit row IS the cursor)
    k.tz = 10.1f * S; k.ow = 0.9f * S; k.capH = snap(17.0f * S); k.gap = snap(1.0f * S); k.icZ = 9.0f * S;
    k.pad = snap(6.0f * S); k.gutter = snap(6.0f * S); k.icons = ui_config().muLabel == 1;
    k.capPadL = snap(9.0f * S); k.icW = k.icons ? snap(k.icZ + 7.0f * S) : 0.0f; k.capPadR = snap(6.0f * S); k.triW = snap(8.0f * S);
    k.bi = box_inset(ui_config().muBox);
    return k;
}
// the MAIN menu's chain : no icons (the client's has none -- the user, 2026-11-18) ; the spell lists keep theirs
Metrics no_icons(Metrics k) { k.icons = false; k.icW = 0.0f; return k; }
// ---- the menu boxes drawn THIS FRAME (a theme kit only) : the client's windows sit nearly flush, and a kit's thick frame
// grows every box by its border -- so neighbours overlapped. A box touching / overlapping / within a small gap of one
// already placed is GLUED to it : the two share ONE border (overlap = the border), its other edge snapped flush on the
// neighbour's when within 6 px ; a box only near a corner is pushed out. Then on screen, snapped, recorded. The JOIN mask
// (the sides glued, their ends aligned / protruding -- g_frameJoin's bits) is the one computed at the END of the previous
// frame for that site (`key`, the call site's __LINE__) : the neighbour drawn first is already drawn when this one moves.
// No frame (bi = 0) : the same placer, boxes glued edge to edge (a text-sized box must never cover its neighbour).
struct MenuRect { int key; float x, y, w, h, th; };   // th : the height it is ANIMATING to (the iron frame bakes that one)
struct MenuJoin { int key, mask; };
MenuRect g_mr[48]; int g_mrN = 0;
MenuJoin g_mj[48]; int g_mjN = 0;                       // last frame's join masks
// the procedural frame (theme_kit.cpp, kittest iron) bakes a whole GROUP : last frame's rects, and the slot plates / slots
// a box asked to be milled into the metal (relative to that box's drawn origin ; kind 1 plate, 0 slot)
struct MenuCut { int key, kind; float x, y, w, h, r; };
MenuRect g_mrP[48]; int g_mrPN = 0;
MenuCut g_mc[96], g_mcP[96]; int g_mcN = 0, g_mcPN = 0;
void menu_cut(int key, int kind, float x, float y, float w, float h, float r) {
    if (!theme_kit_bakes_slots()) return;                   // only the iron frame (dev kit) reads them
    if (g_mcN < 96) { MenuCut& c = g_mc[g_mcN++]; c.key = key; c.kind = kind; c.x = x; c.y = y; c.w = w; c.h = h; c.r = r; }
}
inline float ovl(float a0, float a1, float b0, float b1) { return (a1 < b1 ? a1 : b1) - (a0 > b0 ? a0 : b0); }   // > 0 : overlap length, < 0 : gap
void menu_frame_end() {
    audit_frame_end();                                  // once a frame (actmenu_hits_clear) : the joins of the rects placed, then a fresh list
    const float bi = box_inset(ui_config().muBox);
    g_mjN = 0;
    // the mask (gfx/window.h g_frameJoin) : bits 0-3 the glued sides (1 L 2 T 4 R 8 B) ; then PER SIDE s (0 L 1 T 2 R 3 B)
    // four bits at 4 + 4*s : its START end (top / left) aligned with a neighbour, its END end aligned, this box PROTRUDES
    // past every neighbour of that side at the start, at the end. Per side : two sides' neighbours must not mix
    for (int i = 0; i < g_mrN && bi > 0.0f; ++i) {
        const MenuRect& a = g_mr[i]; int m = 0;
        float lo[4] = { 1e9f, 1e9f, 1e9f, 1e9f }, hi[4] = { -1e9f, -1e9f, -1e9f, -1e9f }; bool alS[4] = {}, alE[4] = {};
        for (int j = 0; j < g_mrN; ++j) {
            if (j == i) continue;
            const MenuRect& b = g_mr[j];
            const float ox = ovl(a.x, a.x + a.w, b.x, b.x + b.w), oy = ovl(a.y, a.y + a.h, b.y, b.y + b.h);
            int sd = -1; float s0 = 0, s1 = 0, n0 = 0, n1 = 0;
            if (oy > bi + 1.0f && fabsf(ox - bi) < 1.0f) { sd = a.x < b.x ? 2 : 0; s0 = a.y; s1 = a.y + a.h; n0 = b.y; n1 = b.y + b.h; }        // side by side
            else if (ox > bi + 1.0f && fabsf(oy - bi) < 1.0f) { sd = a.y < b.y ? 3 : 1; s0 = a.x; s1 = a.x + a.w; n0 = b.x; n1 = b.x + b.w; }   // stacked
            if (sd < 0) continue;
            m |= 1 << sd;
            if (n0 < lo[sd]) lo[sd] = n0; if (n1 > hi[sd]) hi[sd] = n1;
            if (fabsf(s0 - n0) <= 2.0f) alS[sd] = true; if (fabsf(s1 - n1) <= 2.0f) alE[sd] = true;
        }
        for (int sd = 0; sd < 4; ++sd) if (m & (1 << sd)) {
            const float s0 = (sd & 1) ? a.x : a.y, s1 = (sd & 1) ? a.x + a.w : a.y + a.h;
            if (alS[sd]) m |= 1 << (4 + 4 * sd); if (alE[sd]) m |= 1 << (5 + 4 * sd);
            if (!alS[sd] && s0 < lo[sd] - 2.0f) m |= 1 << (6 + 4 * sd);
            if (!alE[sd] && s1 > hi[sd] + 2.0f) m |= 1 << (7 + 4 * sd);
        }
        g_mj[g_mjN].key = a.key; g_mj[g_mjN].mask = m; ++g_mjN;
    }
    {   // MENUJOIN log : the placed rects + their masks, once per change (a theme kit only) -- the merge's ground truth
        static unsigned lastSig = 0; unsigned sig = (unsigned)g_mrN * 2654435761u;
        for (int i = 0; i < g_mrN; ++i) sig = sig * 31u + (unsigned)g_mr[i].key * 7u + (unsigned)g_mr[i].x * 13u + (unsigned)g_mr[i].y * 17u + (unsigned)g_mr[i].w * 19u + (unsigned)g_mr[i].h * 23u + (unsigned)g_mj[i].mask;
        if (sig != lastSig && g_mrN > 0 && bi > 0.0f) { lastSig = sig;   // the joins only exist with a frame
            windower::debug::log("MENUJOIN %d box(es), border %d :", g_mrN, (int)bi);
            for (int i = 0; i < g_mrN; ++i) windower::debug::log("MENUJOIN   line %d : x %d y %d w %d h %d (right %d bottom %d) mask %X", g_mr[i].key, (int)g_mr[i].x, (int)g_mr[i].y, (int)g_mr[i].w, (int)g_mr[i].h, (int)(g_mr[i].x + g_mr[i].w), (int)(g_mr[i].y + g_mr[i].h), g_mj[i].mask);
        }
    }
    memcpy(g_mrP, g_mr, sizeof(MenuRect) * (size_t)g_mrN); g_mrPN = g_mrN;
    memcpy(g_mcP, g_mc, sizeof(MenuCut) * (size_t)g_mcN); g_mcPN = g_mcN;
    g_mrN = 0; g_mcN = 0;
}
// the mouse HOVERS a row only when it MOVED : a box that re-lays out (grows, glues elsewhere) under a still pointer must
// not drag the client's cursor back (2026-11-22 : Missions -- down from Current opened the timeline, the box moved, the
// Current card slid under the idle pointer and the hover sent the cursor back up : "bas ne descend pas"). One pair per site.
static bool mouse_moved(const MouseState* ms, float* last) {
    if (!ms) return false;
    const bool m = fabsf(ms->x - last[0]) > 0.5f || fabsf(ms->y - last[1]) > 0.5f; last[0] = ms->x; last[1] = ms->y; return m;
}
// growW (optional) : a box STACKED on a wider neighbour takes its width + left edge -> both vertical edges run straight
// through the join (the user : "les barres verticales mal alignees") ; its content must lay out from *growW afterwards
float topbar_height(const Metrics& k);   // below (the top bar)
// fixed : an ANCHOR (the Status column) -- it keeps the client's place and its neighbours move off it, never the
// reverse (2026-11-29, menuscale 1.2 : Profile, drawn first, took its place and Status was shoved under it)
int menu_place(const Frame& f, int key, float& x, float& y, float w, float h, float* growW = nullptr, float targetH = 0.0f, bool fixed = false) {
    // NEVER UNDER AioHUD's TOP BAR (2026-11-28 : "Status est trop haut, elle touche la barre d'infos") : the client's rects
    // sit under ITS bar, thinner than ours -- every redrawn menu starts below ours, a hair of gap
    if ((ui_config().nuHide & NU_HELP) && h > 0.0f) { const Metrics km = metrics(f); const float tb = snap(topbar_height(km) + 3.0f * km.S); if (y < tb) y = tb; }
    const float bi = box_inset(ui_config().muBox);
    // EVERY look, framed or not (a tester 2026-11-28, frameless menus at Windower UI scale 1.0 : Profile over Status,
    // Equipment over Status, Trust Ascension's list over its parent). The boxes are sized by their TEXT, not by the
    // client's rects, so a neighbour can be covered whatever the look : bi = 0 just glues them edge to edge.
    if (w <= 0.0f || h <= 0.0f) return 0;
    const float W = f.screenW, H = f.screenH, near_ = 2.0f * bi + 4.0f, al = 12.0f;   // al : side-by-side tops / bottoms snapped flush within this (6 left Profile 6-7 px under Status, 2026-11-29)
    auto fits = [&](float nx, float ny) { return nx >= 4.0f && nx + w <= W - 4.0f && ny >= 4.0f && ny + h <= H - 4.0f; };
    // the neighbours : this frame's placed so far, AND last frame's not placed yet -- a box drawn BEFORE an older
    // neighbour glues to it instead of shoving it (2026-11-20 : Profile, drawn before Status, pushed Status left)
    auto placedNow = [&](int k_) { for (int j = 0; j < g_mrN; ++j) if (g_mr[j].key == k_) return true; return false; };
    for (int pass = 0; pass < 4 && !fixed; ++pass) {
        bool moved = false;
        for (int i = 0; i < g_mrN + g_mrPN; ++i) {
            const MenuRect& r = i < g_mrN ? g_mr[i] : g_mrP[i - g_mrN];
            if (r.key == key || (i >= g_mrN && placedNow(r.key))) continue;
            const float ox = ovl(x, x + w, r.x, r.x + r.w), oy = ovl(y, y + h, r.y, r.y + r.h);
            const bool hz = oy > bi + 1.0f && ox > -near_, vt = ox > bi + 1.0f && oy > -near_;   // a side can be shared
            const bool gH = hz && fabsf(ox - bi) < 0.5f, gV = vt && fabsf(oy - bi) < 0.5f;     // already one border
            if (!gH && !gV) {
                if (!hz && !vt && (ox <= 0.0f || oy <= 0.0f)) continue;                        // apart, or only near a corner
                float best = 1e9f, dx = 0.0f, dy = 0.0f;
                auto cand = [&](float cx, float cy) { const float c = fabsf(cx) + fabsf(cy) + (fits(x + cx, y + cy) ? 0.0f : 1e6f); if (c < best) { best = c; dx = cx; dy = cy; } };
                if (hz) { cand(r.x + r.w - bi - x, 0.0f); cand(r.x - w + bi - x, 0.0f); }      // glue right / left of it
                if (vt) { cand(0.0f, r.y + r.h - bi - y); cand(0.0f, r.y - h + bi - y); }      // glue below / above it
                if (!hz && !vt) { cand(r.x + r.w - x, 0.0f); cand(r.x - w - x, 0.0f); cand(0.0f, r.y + r.h - y); cand(0.0f, r.y - h - y); }   // a corner : out
                x = snap(x + dx); y = snap(y + dy); moved = true;
                if (!hz && !vt) continue;
            }
            // glued : the other edges flush on the neighbour's when nearly so (more joins come out aligned)
            const bool side = fabsf(ovl(x, x + w, r.x, r.x + r.w) - bi) < 0.5f;
            if (side) { const float ty = fabsf(y - r.y) <= al ? r.y : fabsf(y + h - r.y - r.h) <= al ? r.y + r.h - h : y; if (ty != y) { y = ty; moved = true; } }
            else if (growW && r.w > w && r.w <= W - 8.0f) { if (x != r.x || w != r.w) { x = r.x; w = r.w; *growW = w; moved = true; } }   // stacked : the neighbour's width
            else      { const float tx = fabsf(x - r.x) <= al ? r.x : fabsf(x + w - r.x - r.w) <= al ? r.x + r.w - w : x; if (tx != x) { x = tx; moved = true; } }
        }
        if (!moved) break;
    }
    if (x + w > W - 4.0f) x = snap(W - 4.0f - w); if (x < 4.0f) x = 4.0f;
    if (y + h > H - 4.0f) y = snap(H - 4.0f - h); if (y < 4.0f) y = 4.0f;
    x = snap(x); y = snap(y);
    if (g_mrN < 48) { MenuRect& n = g_mr[g_mrN++]; n.key = key; n.x = x; n.y = y; n.w = w; n.h = h; n.th = targetH > 0.0f ? targetH : h; }
    for (int i = 0; i < g_mjN; ++i) if (g_mj[i].key == key) return g_mj[i].mask;
    return 0;
}
// the same for a box whose drawn (x, y) carries an opening slide : its rest place (ux, uy) is placed, (x, y) moved alike
int menu_place_at(const Frame& f, int key, float& x, float& y, float ux, float uy, float w, float h) {
    float px = ux, py = uy;
    const int m = menu_place(f, key, px, py, w, h);
    if (px != ux || py != uy) { x = snap(x + px - ux); y = snap(y + py - uy); }
    return m;
}
// the submenu arrow's column : only when a row has one (2026-11-16 : "trop large" -- Magic / Abilities / Chat have none)
float tri_col(const Metrics& k, const RowSpec* rows, int n) { for (int i = 0; i < n; ++i) if (rows[i].sub) return k.triW; return 0.0f; }
// the block's size for these rows
// an image label's drawn size : its letters at the text's height (the client's 9 x 11 glyphs, scaled)
float label_img_h(const Metrics& k) { return snap(k.tz * 0.82f); }
float label_img_w(const Metrics& k, const RowSpec& r) { return r.lh > 0.0f ? snap(r.lw * label_img_h(k) / r.lh) : 0.0f; }
void block_size(const Frame& f, const Metrics& k, const RowSpec* rows, int n, float& w, float& h) {
    float wLab = 0.0f, wEx = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float lw = rows[i].ltex ? label_img_w(k, rows[i]) : f.font->measure(rows[i].label, k.tz); if (lw > wLab) wLab = lw;
        float ew = rows[i].extra && rows[i].extra[0] ? f.font->measure(rows[i].extra, k.tz * 0.92f) : 0.0f;
        if (rows[i].pearl) ew += k.capH + 3.0f * k.S;   // its inventory icon, the capsule's height
        if (rows[i].cycle) ew += 9.0f * k.S;
        if (ew > wEx) wEx = ew;
    }
    const float capW = snap(k.capPadL + k.icW + wLab + (wEx > 0.0f ? wEx + 8.0f * k.S : 0.0f) + k.capPadR + tri_col(k, rows, n));
    w = snap(k.gutter + capW + k.pad) + 2.0f * k.bi; h = snap((float)n * k.capH + (float)(n - 1) * k.gap + 2.0f * k.pad) + 2.0f * k.bi;   // + the frame border
}
// open / close easing ; false when nothing is to be drawn
// FIXED widths (the user, 2026-11-19 : "on veut une taille fixe") : an item list is as wide as a long item name (99 % of
// the game's display names fit ; a longer one is cut with "...") ; the area list as wide as the game's longest zone name
const char* const ITEM_NAME_REF = "Bowl of soy sauce-based ramen";
const char* const ZONE_NAME_REF = "Silver Sea route to Al Zahbi";
// `s` cut to `maxW` with "..." (into buf) ; s itself when it fits
const char* fit_text(Font* fo, const char* s, float tz, float maxW, char* buf, int cap) {
    if (!s || fo->measure(s, tz) <= maxW) return s;
    int n = lstrlenA(s); if (n > cap - 4) n = cap - 4;
    for (; n > 0; --n) { memcpy(buf, s, (size_t)n); buf[n] = '.'; buf[n + 1] = '.'; buf[n + 2] = '.'; buf[n + 3] = 0; if (fo->measure(buf, tz) <= maxW) return buf; }
    return "...";
}
// a list's width NEVER shrinks while it stays open : scrolling shows other names, the box keeps its size (it only widens
// once, if a longer name than any seen comes into view). Reset each time the block opens.
float keep_width(Block& b, float w) {
    if (b.wKeepMs != b.openMs) { b.wKeepMs = b.openMs; b.wKeep = 0.0f; }
    if (w > b.wKeep) b.wKeep = w;
    return b.wKeep;
}
bool block_ease(Block& b, bool open, unsigned now, float dt) {
    const float kFast = 1.0f - expf(-dt * 45.0f);   // ~70 ms to settle : smooth, never in the way
    if (open && !b.wasOpen) { b.openMs = now; for (int i = 0; i < 32; ++i) b.sel[i] = 0.0f; b.curY = -1.0f; }
    b.wasOpen = open;
    b.vis += ((open ? 1.0f : 0.0f) - b.vis) * kFast;
    if (b.vis < 0.01f) { b.vis = 0.0f; b.curY = -1.0f; b.w = 0.0f; return false; }
    return true;
}
// draw at (bx, by) ; returns the row (1-based) under the mouse, 0 none
int block_draw(const Frame& f, const Metrics& k, Block& b, const RowSpec* rows, int n, int cursorRow, bool focused,
               float bx, float by, float bw, float bh, float A, float dt) {
    const float triU = tri_col(k, rows, n);   // the arrow column, when one row has an arrow
    const u32 dev = f.dev; const float S = k.S;
    const float kFast = 1.0f - expf(-dt * 30.0f), kSel = 1.0f - expf(-dt * 24.0f);   // the selection glides, quickly
    b.x = bx; b.y = by; b.w = bw; b.h = bh;              // the BOX rect (incl. the frame theme's border)
    draw_themed_box(dev, f.skin, bx, by, bw, bh, ui_config().muBox, A, S);   // Game UI -> Menus : one theme for all
    bx += k.bi; by += k.bi; bw -= 2.0f * k.bi; bh -= 2.0f * k.bi;   // from here : the CONTENT area, inside the border
    const float capW = bw - k.gutter - k.pad, cx0 = bx + k.gutter, step = k.capH + k.gap, r = k.capH * 0.5f;
    const float ry0 = by + b.inTop;                     // the rows' top (below the header band, when there is one)
    b.rowY0 = ry0 + k.pad; b.rowStep = step; b.capX = cx0; b.capW = capW; b.capH = k.capH;
    const bool hasCur = cursorRow >= 1 && cursorRow <= n;
    if (hasCur) {
        const float targetY = ry0 + k.pad + (float)(cursorRow - 1) * step;
        if (b.curY < 0.0f || b.lastN != n) b.curY = targetY;
        b.curY += (targetY - b.curY) * kFast;
        if (fabsf(targetY - b.curY) < 0.3f) b.curY = targetY;
    }
    b.lastN = n;
    for (int i = 0; i < n && i < 32; ++i) {
        const bool on = i + 1 == cursorRow;
        b.sel[i] += ((on ? 1.0f : 0.0f) - b.sel[i]) * kSel;
        if (fabsf((on ? 1.0f : 0.0f) - b.sel[i]) < 0.004f) b.sel[i] = on ? 1.0f : 0.0f;
        const float y = snap(ry0 + k.pad + (float)i * step);
        const float a = A * (rows[i].off ? 0.55f : 1.0f);
        if (rows[i].center) {   // a message row : its capsule spans the block evenly (no hand column -- nothing to pick)
            const float mx = bx + k.pad, mw = bw - 2.0f * k.pad;
            rrect(dev, mx, y, mw, k.capH, r, with_alpha(0x5A1C2638u, a), with_alpha(0x5A0A0F18u, a));
            rrect_topcaps(dev, mx + 1.0f, y + 1.0f, mw - 2.0f, snap(k.capH * 0.45f), r - 1.0f, with_alpha(0x14FFFFFFu, a), with_alpha(0x00FFFFFFu, a));
            rrect_stroke(dev, mx, y, mw, k.capH, r, with_alpha(0x38C8D6EAu, a), 1.0f);
            continue;
        }
        if ((i & 1) == 0) rrect(dev, cx0, y, capW, k.capH, 4.0f * S, with_alpha(0x14FFFFFFu, a), with_alpha(0x0CFFFFFFu, a));   // a faint stripe
        if (rows[i].mark) {                                    // held by a manual sort : a gold rim, breathing
            const float p = 0.55f + 0.45f * sinf(f.t * 6.0f);
            rrect(dev, cx0, y, capW, k.capH, r, with_alpha(0x30FFDA8Au, a * p), with_alpha(0x18FFDA8Au, a * p));
            rrect_stroke(dev, cx0, y, capW, k.capH, r, with_alpha(0xF0FFDA8Au, a * p), 1.5f * S);
        }
    }
    if (hasCur) {   // the selection glides between rows : the party glass + sweep, a gold rim ; dimmed when not driven
        const float y = snap(b.curY), la = focused ? 1.0f : 0.45f;
        rrect_clip_begin(dev, cx0, y, capW, k.capH, r);
        party_selframe(dev, cx0, y, capW, k.capH, f.t, A * la, 0);
        rrect_clip_end(dev);
        rrect_stroke(dev, cx0, y, capW, k.capH, r, with_alpha(0xC8FFDA8Au, A * la), 1.0f);
    }
    for (int i = 0; i < n && i < 32; ++i) {
        const float s = b.sel[i], a = A * (rows[i].off ? 0.55f : 1.0f);
        const float cy = snap(ry0 + k.pad + (float)i * step) + k.capH * 0.5f;
        if (k.icons && rows[i].tex) {                          // a picture : a touch larger than the drawn glyph, the capsule's height
            const float z = snap(k.capH - 3.0f * S), ix = snap(cx0 + k.capPadL + k.icZ * 0.5f - z * 0.5f), iy = snap(cy - z * 0.5f);
            const u32 tc = with_alpha(rows[i].texTint, a);
            dTexQuadState(dev, rows[i].tex);
            tquad(dev, ix, iy, z, z, rows[i].tu0, rows[i].tu1, rows[i].tv0, rows[i].tv1, tc, tc);
            dSetTex(dev, 0, 0); cs(dev);
        } else if (k.icons) draw_icon(dev, rows[i].icon, cx0 + k.capPadL + k.icZ * 0.5f, cy, k.icZ, S, with_alpha(mix(0xFF9FB0C6u, 0xFFFFF1CCu, s), a));
        const u32 ptex = rows[i].pearl ? pearl_tex(dev, rows[i].pearl, rows[i].pearlArgb) : 0;
        if (ptex) {                                            // the shell worn : its inventory icon, in its colour, before its name
            const float ew = rows[i].extra ? f.font->measure(rows[i].extra, k.tz * 0.92f) : 0.0f;
            const float z = snap(k.capH - 2.0f * S), ix = snap(cx0 + capW - k.capPadR - triU - ew - 5.0f * S - z), iy = snap(cy - z * 0.5f);
            dTexQuadState(dev, ptex);
            tquad(dev, ix, iy, z, z, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a));
            dSetTex(dev, 0, 0); cs(dev);
        } else if (rows[i].pearl) {                            // (the icon not read yet) the drawn pearl, in its colour
            const float ew = rows[i].extra ? f.font->measure(rows[i].extra, k.tz * 0.92f) : 0.0f;
            const float px = cx0 + capW - k.capPadR - triU - ew - 8.0f * S, pr = 4.2f * S;
            const u32 pc = with_alpha(rows[i].pearlArgb, a);
            if (rows[i].pearl == 515) rrect_stroke(dev, px - pr - 1.6f * S, cy - pr - 1.6f * S, 2.0f * pr + 3.2f * S, 2.0f * pr + 3.2f * S, pr + 1.6f * S, with_alpha(0xD0F2C66Bu, a), 1.2f * S);   // pearlsack : a gold ring
            if (rows[i].pearl == 513) disc_glow(dev, px, cy, pr, with_alpha(0x70F2C66Bu, a), 4.0f * S);                     // linkshell : a gold halo
            disc(dev, px, cy, pr, pc);
            disc(dev, px - pr * 0.35f, cy - pr * 0.35f, pr * 0.35f, with_alpha(0x90FFFFFFu, a));                            // the pearl's sheen
        }
        if (rows[i].cycle && rows[i].extra && rows[i].extra[0]) {   // < name > : left / right changes it
            const float ew = f.font->measure(rows[i].extra, k.tz * 0.92f), ch = 3.0f * S;
            const float R = cx0 + capW - k.capPadR - triU - 9.0f * S;          // where the name ends (text pass : same)
            const float rc = R + 4.5f * S;                                     // RIGHT only : right cycles, left closes the submenu
            (void)ew;
            const u32 cc = with_alpha(mix(0xB093A6BEu, 0xFFFFDA8Au, s), a);
            tri(dev, rc + ch * 0.7f, cy, rc - ch * 0.5f, cy - ch, rc - ch * 0.5f, cy + ch, cc);
        }
        if (rows[i].sub) {
            const float tx = cx0 + capW - k.capPadR * 0.5f - k.triW * 0.5f, th = 3.2f * S;
            tri(dev, tx + th * 0.8f, cy, tx - th * 0.6f, cy - th, tx - th * 0.6f, cy + th, with_alpha(mix(0xA0B9C8DCu, 0xFFFFF1CCu, s), a));
        }
    }
    // the IMAGE labels (the client's letters) : a shadow, then the letters in the text's colour
    for (int i = 0; i < n && i < 32; ++i) if (rows[i].ltex && !rows[i].center) {
        const float s = b.sel[i], a = A * (rows[i].off ? 0.5f : 1.0f), y = snap(ry0 + k.pad + (float)i * step);
        const float ih = label_img_h(k), iw = label_img_w(k, rows[i]), ix = snap(cx0 + k.capPadL + k.icW), iy = snap(y + (k.capH - ih) * 0.5f);
        const u32 lc = rows[i].tint ? mix(rows[i].tint, 0xFFE4FFD6u, s * 0.6f) : mix(0xFFC9D3E0u, 0xFFFFFFFFu, s);
        dTexQuadState(dev, rows[i].ltex);
        tquad(dev, ix + 1.0f * S, iy + 1.0f * S, iw, ih, 0.0f, rows[i].lu1, 0.0f, rows[i].lv1, with_alpha(0xC8000000u, a), with_alpha(0xC8000000u, a));
        tquad(dev, ix, iy, iw, ih, 0.0f, rows[i].lu1, 0.0f, rows[i].lv1, with_alpha(lc, a), with_alpha(lc, a));
        dSetTex(dev, 0, 0); cs(dev);
    }
    // the labels, in ONE textured pass (begin() binds the glyph state -- a shape drawn before leaves the stage on plain
    // colour, which draws every glyph as a solid quad : the white bands of 2026-11-16)
    Font* fo = f.font;
    fo->begin(dev);
    for (int i = 0; i < n && i < 32; ++i) {
        const float s = b.sel[i], a = A * (rows[i].off ? 0.5f : 1.0f);
        const float y = snap(ry0 + k.pad + (float)i * step);
        if (rows[i].center) {
            fo->draw_lc(dev, snap(bx + (bw - fo->measure(rows[i].label, k.tz)) * 0.5f), snap(y + k.capH * 0.5f), rows[i].label, k.tz,
                        with_alpha(0xFFC9D3E0u, a), with_alpha(0xC8000000u, a), k.ow);
            continue;
        }
        const u32 lc = rows[i].tint ? mix(rows[i].tint, 0xFFE4FFD6u, s * 0.6f) : mix(0xFFC9D3E0u, 0xFFFFFFFFu, s);
        if (!rows[i].ltex) fo->draw_lc(dev, snap(cx0 + k.capPadL + k.icW), snap(y + k.capH * 0.5f), rows[i].label, k.tz,
                                       with_alpha(lc, a), with_alpha(0xC8000000u, a), k.ow);
        if (rows[i].extra && rows[i].extra[0]) {
            const float ez = k.tz * 0.92f, ew = fo->measure(rows[i].extra, ez);
            fo->draw_lc(dev, snap(cx0 + capW - k.capPadR - triU - ew - (rows[i].cycle ? 9.0f * k.S : 0.0f)), snap(y + k.capH * 0.5f), rows[i].extra, ez,
                        with_alpha(mix(0xFF93A6BEu, 0xFFFFF1CCu, s), a), with_alpha(0xC8000000u, a), k.ow);
        }
    }
    // the row under the mouse (the menu being driven only)
    const MouseState* ms = f.mouse;
    if (!(ms && ms->focused && focused && ms->x >= cx0 && ms->x < cx0 + capW)) return 0;
    const float ry = ms->y - (ry0 + k.pad);
    if (ry < 0.0f) return 0;
    const int row = (int)(ry / step);
    return (row < n && ry - (float)row * step < k.capH) ? row + 1 : 0;
}
#define block_draw(...) (g_audCaller = __LINE__, block_draw(__VA_ARGS__))   // the UI audit names the caller

} // namespace

void actmenu_set_hand_tex(u32 tex) { g_handTex = tex; }
// the NPC answers block (g_hit[3]) : the wheel over it moves the client's cursor (npc_draw consumes it)
static volatile long g_npcWheel = 0;
bool npc_answers_hit(float fx, float fy) {
    const float* h = g_hit[3];
    return h[2] > 0.0f && fx >= h[0] && fx < h[0] + h[2] && fy >= h[1] && fy < h[1] + h[3];
}
void npc_wheel_add(int d) { InterlockedExchangeAdd(&g_npcWheel, d); }
void actmenu_hits_clear() { for (int i = 0; i < HIT_N; ++i) g_hit[i][2] = 0.0f; menu_frame_end(); }   // once a frame : the menu boxes' joins too
// the glued group of the box drawn at (x, y, w, h) (hud_internal.h) : its rest rect = last frame's rect of the same size
// nearest to it (a box drawn mid-slide sits a few px off its rest place) ; the group = the rects overlapping, transitively
bool menu_group_lookup(float x, float y, float w, float h, MenuGroup& g) {
    // the rects : THIS frame's placed so far (the box itself among them, at its exact rest place) + last frame's for the
    // others (not placed yet) -- a box that just appeared (the description back after an empty slot) is found at once
    MenuRect R[96]; int nR = 0;
    for (int i = 0; i < g_mrN; ++i) R[nR++] = g_mr[i];
    for (int i = 0; i < g_mrPN && nR < 96; ++i) { bool cur = false; for (int j = 0; j < g_mrN; ++j) if (g_mr[j].key == g_mrP[i].key) cur = true; if (!cur) R[nR++] = g_mrP[i]; }
    // the same size within 60 px (a slide) ; else the same PLACE within 12 px whatever the size (a box that just resized --
    // the description on every item : unmatched, it baked a plate of its own and blinked its plain frame, 2026-11-20)
    int me = -1; float best = 1e9f;
    for (int i = 0; i < nR; ++i) {
        const MenuRect& r = R[i];
        const float d = fabsf(r.x - x) + fabsf(r.y - y);
        const bool same = fabsf(r.w - w) <= 1.5f && fabsf(r.h - h) <= 1.5f;
        if (!(same ? d < 60.0f : d < 12.0f)) continue;
        const float score = d + (same ? 0.0f : 100.0f);
        if (score < best) { best = score; me = i; }
    }
    if (me < 0) return false;
    int id[96]; int n = 0; bool in[96] = {}; id[n++] = me; in[me] = true;
    for (int q = 0; q < n && n < 16; ++q) {
        const MenuRect& a = R[id[q]];
        for (int j = 0; j < nR && n < 16; ++j) {
            if (in[j]) continue;
            const MenuRect& b = R[j];
            if (ovl(a.x, a.x + a.w, b.x, b.x + b.w) > 0.5f && ovl(a.y, a.y + a.h, b.y, b.y + b.h) > 0.5f) { in[j] = true; id[n++] = j; }
        }
    }
    // ONE order for the whole group (top to bottom, left to right) : every member must describe it identically, or each
    // box keys its own copy of the same plate (seen 2026-11-20 : 5 keys, the cache thrashed, a 260 ms bake every frame)
    for (int a = 1; a < n; ++a) for (int b = a; b > 0; --b) {
        const MenuRect &p = R[id[b - 1]], &q = R[id[b]];
        if (q.y < p.y - 0.5f || (fabsf(q.y - p.y) <= 0.5f && q.x < p.x)) { const int t = id[b]; id[b] = id[b - 1]; id[b - 1] = t; } else break;
    }
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int q = 0; q < n; ++q) { const MenuRect& r = R[id[q]];
        if (r.x < x0) x0 = r.x; if (r.y < y0) y0 = r.y; if (r.x + r.w > x1) x1 = r.x + r.w; if (r.y + r.th > y1) y1 = r.y + r.th; }
    {   // MENUGROUP : what each box sees around it, once per change (the iron frame's grouping truth)
        static struct { int key; unsigned sig; } seen[24]; static int ns = 0;
        unsigned sig = (unsigned)n * 2654435761u; for (int q = 0; q < n; ++q) sig = sig * 31u + (unsigned)R[id[q]].key;
        int si = -1; for (int i = 0; i < ns; ++i) if (seen[i].key == R[me].key) si = i;
        if (si < 0 && ns < 24) { si = ns++; seen[si].key = R[me].key; seen[si].sig = 0; }
        if (si >= 0 && seen[si].sig != sig) {
            seen[si].sig = sig;
            windower::debug::log("MENUGROUP line %d (drawn %d,%d %dx%d) : %d box(es) of %d known (%d this frame)", R[me].key, (int)x, (int)y, (int)w, (int)h, n, nR, g_mrN);
            for (int i = 0; i < nR; ++i) windower::debug::log("MENUGROUP   %s line %d : %d,%d %dx%d%s", i < g_mrN ? "now " : "prev", R[i].key, (int)R[i].x, (int)R[i].y, (int)R[i].w, (int)R[i].h, in[i] ? "  <- in" : "");
        }
    }
    g.n = n; g.self = 0; g.np = 0; g.nc = 0;
    g.W = floorf(x1 - x0 + 0.5f); g.H = floorf(y1 - y0 + 0.5f); g.ox = floorf(x0 + 0.5f); g.oy = floorf(y0 + 0.5f);
    for (int q = 0; q < n; ++q) {
        const MenuRect& r = R[id[q]];
        if (id[q] == me) g.self = q;
        g.r[q][0] = floorf(r.x - x0 + 0.5f); g.r[q][1] = floorf(r.y - y0 + 0.5f); g.r[q][2] = floorf(r.w + 0.5f); g.r[q][3] = floorf(r.th + 0.5f);
        bool curCuts = false; for (int c = 0; c < g_mcN; ++c) if (g_mc[c].key == r.key) curCuts = true;   // this frame's, else last frame's
        const MenuCut* cl = curCuts ? g_mc : g_mcP; const int cn = curCuts ? g_mcN : g_mcPN;
        for (int c = 0; c < cn; ++c) {
            const MenuCut& k = cl[c];
            if (k.key != r.key) continue;
            if (k.kind && g.np < 8) g.po[g.np] = q; else if (!k.kind && g.nc < 64) g.co[g.nc] = q;
            float* d = k.kind ? (g.np < 8 ? g.p[g.np++] : nullptr) : (g.nc < 64 ? g.c[g.nc++] : nullptr);
            if (!d) continue;
            d[0] = floorf(g.r[q][0] + k.x + 0.5f); d[1] = floorf(g.r[q][1] + k.y + 0.5f); d[2] = floorf(k.w + 0.5f); d[3] = floorf(k.h + 0.5f); d[4] = k.r;
        }
    }
    return true;
}
// the auto-translate picker (g_hit[4]) : the wheel over it steps the client's selection (fep_draw consumes it)
static volatile long g_fepWheel = 0;
bool fep_hit(float fx, float fy) {
    const float* h = g_hit[4];
    return h[2] > 0.0f && fx >= h[0] && fx < h[0] + h[2] && fy >= h[1] && fy < h[1] + h[3];
}
void fep_wheel_add(int d) { InterlockedExchangeAdd(&g_fepWheel, d); }
bool actmenu_hit(float fx, float fy) {
    for (int i = 0; i < HIT_N; ++i) {
        const float* h = g_hit[i];
        if (h[2] > 0.0f && fx >= h[0] && fx < h[0] + h[2] && fy >= h[1] && fy < h[1] + h[3]) return true;
    }
    return false;
}

namespace {   // the item card (below, with the NPC windows) : the Items list draws it too
void card_load(u32 dev, unsigned id);
bool card_ready(unsigned id);
void card_use(int s);          // 0 the card, 1 the second one (the compare view)
extern float g_cardBottom;
void card_draw(const Frame& f, const Metrics& k, float bx, float bw, float top, float bottom, float tO, float A, bool above);
extern bool g_cardBare;        // the next card_draw : BARE -- no box, no icon (it is shown beside), the text straight in its host,
                               // NOT animated ; its page 2 from g_cardBareX (the host holds it with the card), never looked up
extern const ItemExtra* g_cardBareX;
float card_fit_w(const Frame& f, const Metrics& k, float lo, float hi);

// the Items lists' card : ABOVE AioHUD's chat (else below it), its left edge on the chat's, as wide as the chat (bounded).
// The user, 2026-11-19 : the list top left, the description above the chat -- from the action menu and from the main
// menu alike. false : no chat box shown (the caller places it).
bool card_on_chat(const Frame& f, const Metrics& k, unsigned iid, float tO, float A) {
    float ax, aw, top, bottom;
    if (!iid || !chat_anchor(ax, aw, top, bottom)) return false;
    card_use(0); card_load(f.dev, iid);
    if (!card_ready(iid)) return true;
    // AS WIDE AS ITS CONTENT (2026-11-27, "la fenetre description me semble vraiment grande") : its longest line, a prose
    // description wrapped at a reading width ; never wider than the chat it sits on
    const float S = k.S, lo = snap(240.0f * S), hi = snap(360.0f * S);
    const float cw = card_fit_w(f, k, lo, aw < hi ? (aw > lo ? aw : lo) : hi);
    float cx = snap(ax); if (cx + cw > f.screenW - 4.0f) cx = snap(f.screenW - 4.0f - cw); if (cx < 4.0f) cx = 4.0f;
    card_draw(f, k, cx, cw, snap(top - 4.0f * S), snap(bottom + 4.0f * S), tO, A, true);
    return true;
}
// ---- a LIST (native_list : spells, abilities, mounts, items), shared by the action menu and the main menu ----
// its rows and its size : a FIXED width (the widest row of the WHOLE list, cached per list -- scrolling never resizes it) ;
// EMPTY : the client opens it at its FULL size and writes "No spells available." in its first row
void list_build(const Frame& f, const Metrics& k, NativeList& L, RowSpec* lrows, char (*mps)[8], float& lw, float& lh) {
    const bool empty = L.n == 0;
    if (empty) L.rows = 1;
    const bool live = f.game && f.game->me.name[0];
    const int mpNow = live ? f.game->me.mp : -1, tpNow = live ? (int)f.game->me.tp : -1;
    for (int i = 0; i < L.rows && i < 32; ++i) {
        if (empty) {
            lrows[i].label = L.kind == 3 ? gtr("No items available.", "Aucun objet disponible.") : L.kind == 2 ? gtr("No mounts available.", "Aucune monture disponible.") : L.kind ? gtr("No abilities available.", "Aucune aptitude disponible.") : gtr("No spells available.", "Aucun sort disponible.");
            lrows[i].icon = IC_NONE; lrows[i].sub = false; lrows[i].off = false; lrows[i].center = true; break;
        }
        unsigned mp; bool ws;
        lrows[i].label = list_row_name(L.kind, L.id[i], mp, ws); lrows[i].icon = L.kind == 2 ? IC_NONE : L.kind ? (ws ? IC_SWORD : IC_BOLT) : IC_STAR; lrows[i].sub = false;
        lrows[i].tex = L.kind == 2 ? 0 : list_icon(f, L.kind, L.id[i]);
        if (L.kind == 3) { mp = 0; if (L.cnt[i]) { sprintf(mps[i], "%u", (unsigned)L.cnt[i]); lrows[i].extra = mps[i]; } lrows[i].icon = IC_BAG; }   // the count, right-aligned (not on the icon)
        if (!lrows[i].tex && L.kind < 2) list_fallback(f, L.kind, L.id[i], lrows[i]);   // spells / abilities only (a mount, an item : their own)
        // a mount : no picture exists per mount (Windower has none, the client's list none, res icon_id is 86 / 87
        // for all) -- the game's own "Mounted" status icon (252), the same on every row (user's choice 2026-11-17)
        if (L.kind == 2) status_cell(f.dev, 252, lrows[i]);
        // the spells whose cost is not a number (model/spell_cost.h) : ALL the MP left, or 20 % of the maximum
        const SpellCostKind ck = L.kind == 0 ? spell_cost_kind(L.id[i], mp) : SC_NUMBER;
        const bool allMp = ck == SC_ALL_MP, pctMp = ck == SC_PCT20;
        if (allMp) { lrows[i].extra = gtr("All", "Tout"); mp = 0; }
        else if (pctMp) { lrows[i].extra = "20%"; mp = 0; }
        if (mp) { sprintf(mps[i], "%u", mp); lrows[i].extra = mps[i]; }
        lrows[i].off = (mp && mpNow >= 0 && (int)mp > mpNow) || (ws && tpNow >= 0 && tpNow < 1000)   // not usable right now : dimmed
                    || (allMp && mpNow == 0) || (pctMp && live && f.game->me.mpp < 20);
        lrows[i].mark = L.kind < 2 && L.held >= 0 && L.top + i == L.held;                                              // manual sort : the held one
    }
    block_size(f, k, lrows, L.rows, lw, lh);
    if (empty) {                                        // the full list's height : as many rows as a page shows
        const int pg = L.vis > 0 ? L.vis : 12;
        lh = snap((float)pg * k.capH + (float)(pg - 1) * k.gap + 2.0f * k.pad) + 2.0f * k.bi;
    }
    static unsigned sig = 0; static float wAll = 0.0f; static float atS = 0.0f;
    unsigned h = (2166136261u ^ (unsigned)L.allN) * 16777619u ^ (unsigned)L.kind;
    for (int i = 0; i < L.allN; ++i) h = (h ^ L.all[i]) * 16777619u;
    if (h != sig || atS != k.S) {
        sig = h; atS = k.S; wAll = 0.0f;
        RowSpec one[1]; char mp1[8];
        for (int i = 0; i < L.allN; ++i) {
            unsigned mp; bool ws;
            one[0].label = list_row_name(L.kind, L.all[i], mp, ws); one[0].icon = IC_STAR; one[0].sub = false; one[0].off = false;
            if (mp) { sprintf(mp1, "%u", mp); one[0].extra = mp1; } else one[0].extra = 0;
            float w1, h1; block_size(f, k, one, 1, w1, h1); if (w1 > wAll) wAll = w1;
        }
    }
    if (wAll > lw) lw = wAll;
}
// draw it at (lx, ly) : the rows, where this page sits in the whole list (a thin rail), its click area (hit, while
// open) and, for the ITEMS, the card of the item under the cursor BESIDE it
void list_paint(const Frame& f, const Metrics& k, Block& B, const NativeList& L, const RowSpec* lrows, bool open,
                float lx, float ly, float lw, float lh, float LA, float tL, float dt, float* hit, int jm) {
    const float S = k.S;
    const bool empty = L.n == 0;
    const int cur = empty ? 0 : ((L.cursor >= L.top && L.cursor < L.top + L.rows) ? L.cursor - L.top + 1 : 0);
    if (LA <= 0.0f) return;
    g_frameJoin = jm;                                   // menu_place's join mask (a theme kit merges the shared sides)
    block_draw(f, k, B, lrows, L.rows, cur, L.focused, lx, ly, lw, lh, LA, dt);
    if (L.n > L.rows) {
        const float tx = lx + lw - k.bi - 3.0f * S, ty = ly + k.bi + k.pad, th = lh - 2.0f * k.bi - 2.0f * k.pad;   // inside the frame border
        const float th2 = th * (float)L.rows / (float)L.n, ty2 = ty + th * (float)L.top / (float)L.n;
        rrect(f.dev, tx - 1.0f * S, ty, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, LA), with_alpha(0x30FFFFFFu, LA));
        rrect(f.dev, tx - 1.0f * S, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, LA), with_alpha(0xC0FFDA8Au, LA));
    }
    if (open) { hit[0] = lx / f.screenW; hit[1] = ly / f.screenH; hit[2] = lw / f.screenW; hit[3] = lh / f.screenH; }
    const bool tradeQty = native_trade().open && native_trade().qtyUp && (ui_config().nuHide & NU_TRADE);   // the trade's quantity shows this card beside it
    if (L.kind == 3 && cur >= 1 && cur <= L.rows && !tradeQty && !card_on_chat(f, k, L.id[cur - 1], tL, LA)) {
        const unsigned iid = L.id[cur - 1];
        card_use(0); card_load(f.dev, iid);
        if (card_ready(iid)) {
            const float cw = snap(270.0f * S);
            float cx = snap(lx + lw + 3.0f * S);
            if (cx + cw > f.screenW - 4.0f) cx = snap(lx - 3.0f * S - cw);
            card_draw(f, k, cx, cw, ly, ly + lh, tL, LA, false);
        }
    }
}
}
void actmenu_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativeMenu& M = native_action_menu();
    const NativeEntryMenu& SM = native_sub_menu();
    g_hit[0][2] = g_hit[1][2] = 0.0f;                               // published again below, only while drawn and open
    if (!(C.nuHide & NU_ACT) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) {
        g_main.vis = g_subB.vis = 0.0f; g_main.wasOpen = g_subB.wasOpen = false; g_main.w = g_subB.w = 0.0f; return;
    }
    const unsigned now = GetTickCount();
    float dt = g_lastMs ? (float)(now - g_lastMs) / 1000.0f : 0.0f; g_lastMs = now;
    if (dt > 0.1f) dt = 0.1f;
    const Metrics k = metrics(f);
    const float S = k.S;

    // ======== the action menu ========
    static NativeMenu last;                       // the last menu seen : it fades out with its own rows
    if (M.open) last = M;
    // a spell / ability is being AIMED (the sub-target cursor is up) : the client hides its menus until you cast or back
    // out -- so do these (2026-11-16, "le menu depop quand la magie est en target ... puis repop")
    if (f.game && f.game->hasSubTarget) {
        block_ease(g_main, false, now, dt); block_ease(g_subB, false, now, dt); block_ease(g_listB, false, now, dt);
        g_main.hoverRow = g_subB.hoverRow = 0;
        return;
    }
    if (!block_ease(g_main, M.open, now, dt) || !last.n || last.uiW <= 0 || last.uiH <= 0) { g_subB.w = 0.0f; return; }
    const NativeMenu& m = last;
    RowSpec rows[16]; char nums[16][12];
    for (int i = 0; i < m.n && i < 16; ++i) {
        const Cmd* c = cmd_of(m.code[i]);
        if (c) { rows[i].label = gtr(c->en, c->fr); rows[i].icon = c->icon; rows[i].sub = c->sub; }
        else {
            sprintf(nums[i], "#%d", m.code[i]); rows[i].label = nums[i]; rows[i].icon = IC_NONE; rows[i].sub = false;
            static unsigned char said[64] = { 0 };   // an UNKNOWN code : logged once, with the whole menu, so it gets named
            if (m.code[i] < 64 && !said[m.code[i]]) {
                said[m.code[i]] = 1;
                char all[96]; int o = 0; for (int q = 0; q < m.n && o < 80; ++q) o += sprintf(all + o, "%s%d", q ? "," : "", m.code[q]);
                windower::debug::log("ACTMENU unknown command code %d (row %d ; the menu's codes : %s) -- shown as '#%d'", m.code[i], i + 1, all, m.code[i]);
            }
        }
        rows[i].off = false;
    }
    float bw, bh; block_size(f, k, rows, m.n, bw, bh);
    const float tOpen = ease_out(((float)(now - g_main.openMs) / 1000.0f) / 0.08f);
    // place : like the client, ABOVE THE CHAT -- the client opens it on top of its log (on the battle log when that one
    // sits above the talk log) ; AioHUD's chat boxes replace that log, so the menu sits on the HIGHER of the two that
    // are shown, flush with its left edge. No chat box shown : the client's own place (its bottom-left corner).
    // 2026-11-17 : the chat can be anywhere -- the anchor box (stacked : the higher, side by side : the left), above it
    // when the menu fits, else below it (place_on_chat, hud_chat.cpp)
    const float sx = f.screenW / (float)m.uiW, sy = f.screenH / (float)m.uiH;   // the client's UI units -> backbuffer px
    float bx = 0.0f, by = 0.0f;
    if (!place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, bx, by)) {
        bx = snap((float)m.rx0 * sx); by = snap((float)m.ry1 * sy - bh);
        if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
        if (by < 4.0f) by = 4.0f; if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh);
    }
    // recorded only while it is drawn : the spell list up (in its place) or Abilities (in its place) hide it
    const bool mHidden = (M.open && native_list().open) || (SM.open && !strcmp(SM.name, "abiselec"));
    const int jMain = mHidden ? 0 : menu_place(f, __LINE__, bx, by, bw, bh);
    // BELOW the chat (no room above it) : what opens from the menu grows DOWN, never over the chat
    bool below = false;
    { float ax_, aw_, top_, bot_; if (chat_anchor(ax_, aw_, top_, bot_)) below = by >= bot_; }
    by = snap(by + (1.0f - tOpen) * 4.0f * S);
    // ======== the SPELL list (native_list) : the client lays it over both menus -- same left, bottom anchored ========
    {
        const NativeList& NL = native_list();
        static NativeList lastL;
        if (NL.open) lastL = NL;
        if (block_ease(g_listB, NL.open && M.open, now, dt)) {
            RowSpec lrows[32]; char mps[32][8]; float lw, lh;
            list_build(f, k, lastL, lrows, mps, lw, lh);
            if (lw < bw) lw = bw;
            const float tL = ease_out(((float)(now - g_listB.openMs) / 1000.0f) / 0.07f);
            float lx = bx, ly = snap((below ? by : by + bh - lh) + (1.0f - tL) * 3.0f * S);
            if (lastL.kind == 3) { lx = snap(16.0f * sx); ly = snap(48.0f * sy + (1.0f - tL) * 3.0f * S); }   // Items : top left, as the client
            // ... a TRADE's picker : beside the trade's boxes, as the client (200,48) -- top left it lay BEHIND them (2026-11-20)
            extern float g_trBox[4];
            const bool besideTrade = lastL.kind == 3 && (ui_config().nuHide & NU_TRADE) && native_trade().open && g_trBox[2] > 0.0f;
            if (besideTrade) { lx = snap(g_trBox[0] + g_trBox[2] + 6.0f * S); ly = snap(g_trBox[1] + (1.0f - tL) * 3.0f * S); }
            if (ly + lh > f.screenH - 4.0f) ly = snap(f.screenH - 4.0f - lh); if (ly < 4.0f) ly = 4.0f;
            // IN PLACE of the menus (hidden while it is up) : placed while open only -- fading out it lies over them, as before
            int jL = 0;
            if (NL.open && M.open) {
                float ux = lx, uy = besideTrade ? snap(g_trBox[1]) : lastL.kind == 3 ? snap(48.0f * sy) : snap(below ? by : by + bh - lh);
                if (uy + lh > f.screenH - 4.0f) uy = snap(f.screenH - 4.0f - lh); if (uy < 4.0f) uy = 4.0f;
                jL = menu_place_at(f, __LINE__, lx, ly, ux, uy, lw, lh);
            }
            list_paint(f, k, g_listB, lastL, lrows, NL.open, lx, ly, lw, lh, g_listB.vis * tL, tL, dt, g_hit[0], jL);
            if (NL.open) return;                                // while it is up, the menus under it are not drawn
        }
    }

    // Abilities (abiselec) does not open BESIDE : the client puts it IN PLACE of this menu (same left, same bottom, its
    // own height) -- this menu gives way while it is up (a quick cross-fade) ; Magic's categories open beside.
    static NativeEntryMenu lastS;
    if (SM.open) lastS = SM;
    const bool replacing = lastS.n && !strcmp(lastS.name, "abiselec");
    // the client swaps them at ONCE (trace 2026-11-16 : abiselec readable the same frame playermo loses the focus) :
    // while Abilities is open this menu is not drawn at all -- no cross-fade (its top lingered ~1 s, "il reste un effet")
    const float give = (replacing && SM.open) ? 1.0f : 0.0f;
    const float A = g_main.vis * tOpen * (m.focused ? 1.0f : 0.62f) * (1.0f - give);   // a submenu on top : steps back
    if (A > 0.0f) g_frameJoin = jMain;
    const int row = A > 0.0f ? block_draw(f, k, g_main, rows, m.n, m.cursor, m.focused, bx, by, bw, bh, A, dt) : 0;
    if (M.open && give < 0.5f) {
        g_hit[0][0] = bx / f.screenW; g_hit[0][1] = by / f.screenH; g_hit[0][2] = bw / f.screenW; g_hit[0][3] = bh / f.screenH;
        // the MOUSE : hover moves the client's cursor, a click validates -- the client's own events (native_ui)
        if (row && row != g_main.hoverRow && row != M.cursor) native_action_hover(row);
        g_main.hoverRow = row;
        if (row && f.mouse && f.mouse->clicked) native_action_pick(row);
    } else g_main.hoverRow = 0;

    // ======== its submenu : Magic's categories beside it, Abilities in its place ========
    if (!block_ease(g_subB, SM.open && M.open, now, dt) || !lastS.n) return;
    RowSpec srows[32]; char snums[32][12]; int scur = 0;     // 32 = NativeEntryMenu's capacity : every row passed on is filled
    for (int i = 0; i < lastS.n && i < 32; ++i) {
        const SubRow* r = sub_row(lastS.name, lastS.entry[i]);
        if (r) { srows[i].label = gtr(r->en, r->fr); srows[i].icon = r->icon; srows[i].sub = r->sub; }
        else { sprintf(snums[i], "#%d", lastS.entry[i]); srows[i].label = snums[i]; srows[i].icon = IC_NONE; srows[i].sub = false; }
        srows[i].off = lastS.state[i] == 5;
        if (lastS.entry[i] == lastS.cursor) scur = i + 1;
    }
    // Chat : what the client shows on the right (native_chat_info) -- the Tell's name, each shell's pearl + name, Unity
    static NativeChatInfo lastC;
    if (native_chat_info().ok) lastC = native_chat_info();
    if (!strcmp(lastS.name, "chatctrl") && lastC.ok) {
        for (int i = 0; i < lastS.n && i < 32; ++i) {
            const int e = lastS.entry[i];
            if (e == 2) {                                         // Tell : the target's name (-1) or the history's
                if (lastC.tellSel == -1) srows[i].extra = (f.game && f.game->target.valid) ? f.game->target.name : 0;
                else if (lastC.tellSel != -3) srows[i].extra = lastC.tell;
                srows[i].cycle = true;                            // left / right picks another name : say so
            } else if (e == 4 || e == 5) {                        // Linkshell 1 / 2
                const int L = e - 4;
                if (lastC.lsItem[L]) { srows[i].extra = lastC.ls[L]; srows[i].pearl = lastC.lsItem[L]; srows[i].pearlArgb = lastC.lsArgb[L]; }
            } else if (e == 6 && lastC.unityId) srows[i].extra = lastC.unity;
        }
    }
    float sw, sh; block_size(f, k, srows, lastS.n, sw, sh);
    const float tS = ease_out(((float)(now - g_subB.openMs) / 1000.0f) / 0.07f);
    // beside the action menu, the SAME height (top and bottom level with it). More rows than the menu : it grows UP
    // (bottoms level, the default) or DOWN (tops level) -- Game UI -> Menus. Slides out from under it.
    float sbx, sby;
    if (replacing) {                                  // in place : same left, the BOTTOM anchored, its own height
        if (sw < bw) sw = bw;
        sbx = bx; sby = snap((below ? by : by + bh - sh) + (1.0f - tS) * 3.0f * S);
    } else {
        if (sh < bh) sh = bh;
        sbx = snap(bx + bw + 3.0f * S - (1.0f - tS) * 5.0f * S);
        sby = (C.muGrow == 1 || below) ? by : snap(by + bh - sh);
        if (sbx + sw > f.screenW - 4.0f) sbx = snap(bx - 3.0f * S - sw);        // no room on the right : on the left
    }
    if (sby + sh > f.screenH - 4.0f) sby = snap(f.screenH - 4.0f - sh); if (sby < 4.0f) sby = 4.0f;
    int jSub = 0;
    {   // its rest place (no slide) : glued beside the menu (theme kit) ; in its place for Abilities (the menu is hidden then)
        float ux = sbx, uy = sby;
        if (replacing) { uy = snap(below ? by : by + bh - sh); }
        else { ux = snap(bx + bw + 3.0f * S); if (ux + sw > f.screenW - 4.0f) ux = snap(bx - 3.0f * S - sw); }
        if (uy + sh > f.screenH - 4.0f) uy = snap(f.screenH - 4.0f - sh); if (uy < 4.0f) uy = 4.0f;
        jSub = menu_place_at(f, __LINE__, sbx, sby, ux, uy, sw, sh);
    }
    const float SA = g_subB.vis * tS * (lastS.focused ? 1.0f : 0.62f);          // its own list open on top : steps back
    if (SA <= 0.0f) return;
    g_frameJoin = jSub;
    const int srow = block_draw(f, k, g_subB, srows, lastS.n, scur, lastS.focused, sbx, sby, sw, sh, SA, dt);
    if (SM.open) {
        g_hit[1][0] = sbx / f.screenW; g_hit[1][1] = sby / f.screenH; g_hit[1][2] = sw / f.screenW; g_hit[1][3] = sh / f.screenH;
        const int ent = (srow >= 1 && srow <= lastS.n) ? lastS.entry[srow - 1] : 0;
        if (ent && srow != g_subB.hoverRow && ent != SM.cursor) native_sub_hover(ent);
        g_subB.hoverRow = srow;
        if (ent && f.mouse && f.mouse->clicked) native_sub_pick(ent);
    } else g_subB.hoverRow = 0;
}

// ======== the NPC windows (Game UI -> NU_NPC) : the dialogue and the answers, mirrored ========
// The client keeps rem4line / query (parked off-screen by native_ui) and their keys ; this draws what they show, on the
// chat (place_on_chat : above the anchor box when it fits, else below). Top to bottom : a BUBBLE (the dialogue lines,
// then the question), then the ANSWERS block (the action menu's capsules, gold selection and hand). A click on the
// bubble turns the page (the client's event 5) ; hover / click on an answer drives the client's own cursor.
namespace {
Block g_npcBubble, g_npcAns, g_npcCardB;
int   g_npcView = 0;                                   // the first answer shown (AioHUD shows up to 8 of them)

// ---- the ITEM CARD : the item a shop list's answer points at (the client's 'iteminfo', parked), drawn from its DAT
//      record (model/item_text.h) -- icon, name, Rare / Ex, level + jobs for equipment, the description ----
ItemText g_card; unsigned g_cardId = 0; bool g_cardOk = false;
u32 g_cardIcon = 0; unsigned g_cardIconId = 0;
float g_cardBottom = 0.0f;   // the last card drawn : its bottom edge (a second card stacks under it)
bool g_cardBare = false; const ItemExtra* g_cardBareX = nullptr;
// a SECOND card (the compare view : the item hovered over the one worn), swapped with the first by card_use
struct CardAlt { ItemText t; unsigned id = 0; bool ok = false; u32 icon = 0; unsigned iconId = 0; };
CardAlt g_cardAlt; int g_cardCur = 0;
void card_use(int s) {
    if (s == g_cardCur) return;
    static ItemText tmp; tmp = g_card; g_card = g_cardAlt.t; g_cardAlt.t = tmp;
    unsigned u = g_cardId; g_cardId = g_cardAlt.id; g_cardAlt.id = u;
    bool b = g_cardOk; g_cardOk = g_cardAlt.ok; g_cardAlt.ok = b;
    u32 x = g_cardIcon; g_cardIcon = g_cardAlt.icon; g_cardAlt.icon = x;
    u = g_cardIconId; g_cardIconId = g_cardAlt.iconId; g_cardAlt.iconId = u;
    g_cardCur = s;
}
const char* const JOBS3[23] = { "", "WAR", "MNK", "WHM", "BLM", "RDM", "THF", "PLD", "DRK", "BST", "BRD", "RNG", "SAM", "NIN", "DRG",
                                "SMN", "BLU", "COR", "PUP", "DNC", "SCH", "GEO", "RUN" };
void card_load(u32 dev, unsigned id) {
    static DWORD lastTry = 0;   // a failed read is retried every 2 s, never cached for good (rule 10)
    const DWORD nowT = GetTickCount();
    if (id == g_cardId && g_cardOk) {
        // the TEXT is read ; its ICON is retried on its own (a device not ready must not leave this item iconless --
        // review 2026-11-17)
        if (g_cardIcon || nowT - lastTry < 2000u) return;
        lastTry = nowT;
        static u32 px2[32 * 32];
        if (decode_gear_icon_from_rom(id, px2)) { g_cardIcon = make_texture_argb_mip(dev, 32, 32, px2); g_cardIconId = id; }
        return;
    }
    if (id == g_cardId && nowT - lastTry < 2000u) return;
    lastTry = nowT;
    g_cardId = id; g_cardOk = false;
    static unsigned char rec[0x2BD];
    if (id && read_item_record_head(id, rec, sizeof(rec)) && item_text_parse(rec, sizeof(rec), id, g_card)) g_cardOk = true;
    if (g_cardIcon) { release_texture(g_cardIcon); g_cardIcon = 0; }
    g_cardIconId = 0;
    if (g_cardOk) {
        static u32 px[32 * 32];
        if (decode_gear_icon_from_rom(id, px)) { g_cardIcon = make_texture_argb_mip(dev, 32, 32, px); g_cardIconId = id; }
    }
    if (id) windower::debug::log("NATIVEUI NPC item card : id %u -> %s%s", id, g_cardOk ? g_card.name : "NOT READ", g_cardOk && !g_cardIcon ? " (no icon)" : "");
}
// greedy word wrap of `s` ('\n' kept) into at most `maxL` lines of width `w`
int wrap_lines(Font* fo, const char* s, float tz, float w, char out[][160], int maxL);
// the card's width for its CONTENT : the widest of its lines as the client breaks them (title + its badges, the kind,
// each line of the description, the level line, the augments, the "<...>" lines), + the icon and the paddings ; a line
// longer than `hi` wraps there (prose). Same metrics as card_draw. Needs the card loaded (card_ready).
float card_fit_w(const Frame& f, const Metrics& k, float lo, float hi) {
    const float S = k.S; Font* fo = f.font; if (!fo) return hi;
    const float ctz = snap(k.tz * 1.0f), cpad = snap(7.0f * S) + k.bi, icon = snap(32.0f * S);
    const float chrome = 2.0f * cpad + icon + 6.0f * S, avail = hi - chrome - 2.0f * S;
    float w = 0.0f;
    auto para = [&](const char* t, float extra) {                   // each '\n'-separated line of t
        char ln[200]; int o = 0;
        for (const char* q = t; ; ++q) {
            if (*q == '\n' || !*q) {
                ln[o] = 0; float m = fo->measure(ln, ctz) + extra;
                // PROSE longer than the box : the width that splits it into EVEN lines (3 lines of a third, not 2 full + a
                // word) -- + a margin for the word breaks
                if (m > avail) { const int n = (int)(m / avail) + 1; m = m / (float)n * 1.10f + 12.0f * S; if (m > avail) m = avail; }
                if (m > w) w = m; o = 0; if (!*q) break; }
            else if (o < (int)sizeof(ln) - 1) ln[o++] = *q;
        }
    };
    char title[96]; item_title(g_card, title, sizeof(title));
    const float btz = snap(ctz * 0.85f);
    float badges = 0.0f;
    if (item_rare(g_card)) badges += fo->measure("Rare", btz) + 16.0f * S;
    if (item_ex(g_card))   badges += fo->measure("Ex", btz) + 16.0f * S;
    para(title, badges > 0.0f ? badges + 8.0f * S : 0.0f);
    char kind[96]; item_kind_line(g_card, kind, sizeof(kind)); if (kind[0]) para(kind, 0.0f);
    if (g_card.desc[0]) para(g_card.desc, 0.0f);
    char ench[64]; item_enchant_line(g_card, ench, sizeof(ench));
    const ItemExtra* X = native_item_extra(g_cardId);
    if (X && X->aug[0]) para(X->aug, 0.0f);
    if (X && X->line[0]) lstrcpynA(ench, X->line, sizeof(ench));
    if (ench[0]) para(ench, 0.0f);
    if (X && X->ilvl[0]) para(X->ilvl, 0.0f);
    if (g_card.level > 0) w = w > fo->measure("Lv.99 All Jobs", ctz) ? w : fo->measure("Lv.99 All Jobs", ctz);
    const float cw = snap(w + chrome + 2.0f * S);
    return cw < lo ? lo : cw > hi ? hi : cw;
}
int wrap_lines(Font* fo, const char* s, float tz, float w, char out[][160], int maxL) {
    int n = 0; char cur[160]; int cl = 0; cur[0] = 0;
    const char* p = s;
    while (*p && n < maxL) {
        if (*p == '\n') { cur[cl] = 0; lstrcpynA(out[n++], cur, 160); cl = 0; cur[0] = 0; ++p; continue; }
        // a word ends at a space, or just AFTER a '/' (the jobs line "RDM/PLD/DRK/..." breaks there, as the client's)
        const char* e = p; while (*e && *e != ' ' && *e != '\n') { if (*e == '/') { ++e; break; } ++e; }
        char word[160]; int wl = (int)(e - p); if (wl > 150) wl = 150; memcpy(word, p, (size_t)wl); word[wl] = 0;
        const bool glued = cl && cur[cl - 1] == '/';                    // after a '/' : no space between
        char trial[320]; _snprintf(trial, sizeof(trial), cl && !glued ? "%s %s" : "%s%s", cur, word); trial[sizeof(trial) - 1] = 0;
        if (cl && fo->measure(trial, tz) > w) { cur[cl] = 0; lstrcpynA(out[n++], cur, 160); lstrcpynA(cur, word, 160); cl = (int)strlen(cur); }
        else { lstrcpynA(cur, trial, 160); cl = (int)strlen(cur); }
        p = e; while (*p == ' ') ++p;
    }
    if (cl && n < maxL) lstrcpynA(out[n++], cur, 160);
    return n;
}
// THE ITEM CARD (g_card / g_cardIcon, card_load) : the NPC answers' (above their stack) and the Items list's (beside
// it). above : placed above `top` (else below `bottom`) ; else its top at `top`, kept on screen. bw : its width.
bool card_ready(unsigned id) { return id && id == g_cardId && g_cardOk; }
// the card's animated height (per card slot) and its last place : card_fold draws it folding away once it is gone
struct CardAnim { float h = 0.0f, h0 = 0.0f, t = -9.0f, gt = 0.0f, fold = 0.0f, x = 0.0f, y = 0.0f, w = 0.0f, A = 0.0f, S = 1.0f; bool above = false, ghost = false; };
CardAnim g_cardAnim[2];
enum { CARD_KEY = -1300 };                                    // its menu_place key (glued to the box it describes, theme kit)
// once a frame, AFTER the screen's card_draw calls : a card shown a moment ago and not this frame FOLDS -- its box,
// empty, shrinking into the edge it hangs from and fading -- instead of vanishing
void card_fold(const Frame& f) {
    CardAnim& an = g_cardAnim[0];
    if (an.t < -1.0f || an.t == f.t) { an.ghost = false; return; }      // never shown, or drawn this frame
    if (!an.ghost) { an.ghost = true; an.gt = an.t; an.h0 = an.h; }
    float dt = f.t - an.gt;
    if (dt < 0.0f || dt > 0.25f) { an.t = -9.0f; an.ghost = false; return; }   // the screen was away : no stale fold
    if (dt > 0.1f) dt = 0.1f;
    an.gt = f.t;
    const float bottom = an.y + an.h;
    an.h += (an.fold - an.h) * (1.0f - expf(-dt * 18.0f));
    const float a = an.A * (an.h0 - an.fold > 1.0f ? (an.h - an.fold) / (an.h0 - an.fold) : 0.0f);   // fading from its first frame
    if (an.h - an.fold < 1.0f || a <= 0.01f) { an.t = -9.0f; an.ghost = false; return; }
    const float h = snap(an.h);
    float x = an.x, y = an.above ? snap(bottom - h) : an.y;
    an.y = y;
    g_frameJoin = menu_place(f, CARD_KEY, x, y, an.w, h, nullptr, an.fold);   // folding : its final (fold) height
    draw_themed_box(f.dev, f.skin, x, y, an.w, h, ui_config().muBox, a, an.S);
}
// ---- THE EQUIPMENT SHEET'S DESCRIPTION (2026-11-27 : the client's text, wrapped as it came, read badly -- long ones,
// short ones, augments). SECTIONS : the name (+ Rare / Ex) ; the kind and item level on one quiet line ; the STATS as a
// two-column grid (name left, value right) ; the EFFECTS as bullets, whole sentences ; the AUGMENTS in green with their
// rank / path ; the level and jobs as a quiet footer. A description line is a STAT line when it is nothing but
// "<name><+|-|:><number>[%]" tokens ("DEF:200 HP+182", "Damage taken-20%", "\"Fast Cast\"+8%") ; anything else is an
// effect, and an effect line starting lower-case continues the one before (the client broke it to its width).
// ---- STAT FAMILIES (2026-11-27 : "STR..CHR together, then the accuracies, then the attacks... by group -- a mage or a DD
// looks for different ones") : one classifier for the description's names ("\"Magic Atk. Bonus\"") and the atelier's keys
// ("Magic Attack"). Families : 0 attributes, 1 physical, 2 magic, 3 defense, 4 other ; their order after the attributes by
// the main job's role. Inside a family, the stats a player looks for first.
enum { SG_ATTR, SG_PHYS, SG_MAGIC, SG_DEF, SG_OTHER, SG_PET, SG_N };   // SG_PET : what a "Pet:" / "Avatar:" ... line gives the pet
static void sg_norm(const char* in, char* out, int cap) {         // lower case, no quotes / dots
    int o = 0; for (const char* p = in; *p && o < cap - 1; ++p) { char c = *p; if (c == '"' || c == '.') continue; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); out[o++] = c; } out[o] = 0;
}
static int sg_find(const char* n, const char* const* keys, int nk) { for (int i = 0; i < nk; ++i) if (strstr(n, keys[i])) return i; return -1; }
static const char* const SG_MAG_K[] = { "magic accuracy", "magic acc", "magic atk", "magic attack", "magic damage", "magic burst", "fast cast", "cure", "conserve mp", "conserve",
    "spell", "healing", "enhancing", "enfeebling", "elemental", "dark magic", "divine", "summoning", "ninjutsu", "singing", "instrument", "blue magic", "geomancy", "handbell", "magic" };
static const char* const SG_PHY_K[] = { "accuracy", "attack", "haste", "double attack", "triple attack", "quadruple", "store tp", "critical", "crit", "weapon skill",
    "subtle", "tp bonus", "dmg", "delay", "skill", "counter", "kick", "zanshin", "snapshot", "rapid shot", "ranged" };
static const char* const SG_ATTR_K[] = { "str", "dex", "vit", "agi", "int", "mnd", "chr" };
// a stat's name normalised : lower case, no quotes / dots, the client's abbreviations spelled out (eva acc atk rng mag) --
// "Magic Acc." and "Magic Accuracy", "Rng. Acc." and "Ranged Accuracy" become one
static void sg_expand(const char* name, char* n, int cap) {
    char n0[48]; sg_norm(name, n0, sizeof(n0));
    static const char* const AB[][2] = { { "eva", "evasion" }, { "acc", "accuracy" }, { "atk", "attack" }, { "rng", "ranged" }, { "mag", "magic" } };
    int o = 0; const char* p = n0;
    while (*p && o < cap - 2) {
        const char* w = p; while (*p && *p != ' ' && *p != ':') ++p;
        const int wl = (int)(p - w); const char* rp = 0;
        for (const auto& ab : AB) if ((int)strlen(ab[0]) == wl && !strncmp(w, ab[0], (size_t)wl)) { rp = ab[1]; break; }
        if (rp) { for (const char* q = rp; *q && o < cap - 2; ++q) n[o++] = *q; } else { for (const char* q = w; q < p && o < cap - 2; ++q) n[o++] = *q; }
        while ((*p == ' ' || *p == ':') && o < cap - 2) n[o++] = *p++;
    }
    n[o] = 0;
}
static void stat_class(const char* name, int& grp, int& rank) {
    // the FAMILIES (2026-11-27, redone : "Enmity, MP ... are not defense") :
    //   base     : HP, MP, STR .. CHR                       (one compact line)
    //   defense  : what PROTECTS -- DEF, damage taken, evasion, magic evasion, MDB, enemy crits, block, resists
    //   physical : accuracy, attack, haste, multi-attacks, store TP, crits, WS, ranged, melee skills
    //   magic    : magic accuracy / attack / damage / burst, fast cast, cure, conserve MP, SIRD, magic skills
    //   utility  : enmity, refresh, regen, regain, movement speed, treasure hunter ... and the rest
    char n[64]; sg_expand(name, n, sizeof(n));
    if (!strcmp(n, "hp")) { grp = SG_ATTR; rank = 0; return; }
    if (!strcmp(n, "mp")) { grp = SG_ATTR; rank = 1; return; }
    for (int i = 0; i < 7; ++i) if (!strcmp(n, SG_ATTR_K[i])) { grp = SG_ATTR; rank = 2 + i; return; }
    // exact short keys first (as substrings "dt", "da" ... hit other words : "avatar", "data")
    static const char* const EXD[] = { "dt", "pdt", "mdt", "bdt", "pdt2", "mdt2", "def" };
    static const int EXDR[] = { 0, 1, 2, 3, 1, 2, 6 };                         // the damage-taken family first, then DEF
    for (int i = 0; i < 7; ++i) if (!strcmp(n, EXD[i])) { grp = SG_DEF; rank = EXDR[i]; return; }
    static const char* const EXP[] = { "da", "ta", "qa", "wsd", "pdl" };
    static const int EXR[] = { 3, 4, 5, 9, 9 };
    for (int i = 0; i < 5; ++i) if (!strcmp(n, EXP[i])) { grp = SG_PHYS; rank = EXR[i]; return; }
    // utility
    // Haste speeds the swings AND the recasts : not a melee stat only (the user, 2026-11-27) -- first of the utility
    static const char* const UTIL[] = { "haste", "enmity", "refresh", "regen", "regain", "movement", "treasure", "conserve tp", "dual wield" };
    for (int i = 0; i < 9; ++i) if (strstr(n, UTIL[i])) { grp = SG_OTHER; rank = i; return; }
    int r;
    // defense before magic : "magic evasion", "magic def. bonus", "magic damage taken" are defense
    static const char* const ELEM[] = { "fire", "ice", "wind", "earth", "lightning", "thunder", "water", "light", "dark" };   // "Earth+20" : a resistance
    for (const char* el : ELEM) if (!strcmp(n, el)) { grp = SG_DEF; rank = 30; return; }
    if (strstr(n, "damage taken") || strstr(n, "evasion") || strstr(n, "enemy") || strstr(n, "magic def") || strstr(n, "block") || strstr(n, "resist") || strstr(n, "shield def")) {
        grp = SG_DEF;   // the order a player reads them : damage taken, DEF (exact above), evasion, magic evasion, MDB
        rank = strstr(n, "physical damage taken") ? 1 : strstr(n, "magic damage taken") ? 2 : strstr(n, "breath") ? 3 : strstr(n, "damage taken") ? 0
             : strstr(n, "magic evasion") ? 10 : strstr(n, "evasion") ? 9 : strstr(n, "magic def") ? 11 : 20;
        return; }
    if (strstr(n, "spell interruption") || !strcmp(n, "sird")) { grp = SG_MAGIC; rank = 12; return; }
    if ((r = sg_find(n, SG_MAG_K, (int)(sizeof(SG_MAG_K) / sizeof(SG_MAG_K[0])))) >= 0) { grp = SG_MAGIC; rank = r; return; }
    if ((r = sg_find(n, SG_PHY_K, (int)(sizeof(SG_PHY_K) / sizeof(SG_PHY_K[0])))) >= 0) { grp = SG_PHYS; rank = r; return; }
    grp = SG_OTHER; rank = 50;
}
// the families' order for the main job : attributes first ; then a DD's physical, a mage's magic, a tank's defense
static void stat_group_order(int out[SG_N]) {
    const int mj = native_persona_data().ok ? native_persona_data().mjob : 0;
    const bool mage = mj == 3 || mj == 4 || mj == 5 || mj == 10 || mj == 15 || mj == 20 || mj == 21;
    const bool tank = mj == 7 || mj == 22;
    int o = 0; out[o++] = SG_ATTR;
    if (tank) { out[o++] = SG_DEF; out[o++] = SG_PHYS; out[o++] = SG_MAGIC; }
    else if (mage) { out[o++] = SG_MAGIC; out[o++] = SG_DEF; out[o++] = SG_PHYS; }
    else { out[o++] = SG_PHYS; out[o++] = SG_DEF; out[o++] = SG_MAGIC; }
    out[o++] = SG_OTHER; out[o++] = SG_PET;
}
static const char* stat_group_name(int g) {
    switch (g) { case SG_ATTR: return gtr("Attributes", "Attributs"); case SG_PHYS: return gtr("Physical", "Physique");
                 case SG_MAGIC: return gtr("Magic", "Magie"); case SG_DEF: return gtr("Defense", "D\xC3\xA9""fense"); case SG_PET: return gtr("Pet", "Familier"); default: return gtr("Utility", "Utilitaire"); }
}
struct CardStat { char name[40]; char val[16]; bool pet; };   // pet : a stat of the pet ("Pet: Accuracy+50 ...")
static bool card_stat_line(const char* ln, CardStat* out, int cap, int& n) {
    const int n0 = n; const char* p = ln;
    while (*p) {
        while (*p == ' ') ++p;
        if (!*p) break;
        const char* st = p; const char* sg = 0;
        for (const char* q = p; *q; ++q) {                             // the next sign followed by a digit (a space between allowed)
            if (*q == '+' || *q == '-' || *q == ':') { const char* d = q + 1; if (*d == ' ' && *q != ':') ++d; if (*d >= '0' && *d <= '9') { sg = q; break; } }
        }
        if (!sg || sg == st) { n = n0; return false; }
        const char* d = sg + 1; if (*d == ' ') ++d;
        const char* e = d; while ((*e >= '0' && *e <= '9') || *e == '.') ++e;
        if (*e == '%') ++e;
        if (*e && *e != ' ') { n = n0; return false; }                 // "+5~10", "+3x" : not a plain value
        char nm[40]; int o = 0;
        for (const char* q = st; q < sg && o < 39; ++q) if (*q != '"') nm[o++] = *q;
        while (o && nm[o - 1] == ' ') --o; nm[o] = 0;
        bool letter = false; for (int i = 0; i < o; ++i) if ((nm[i] >= 'A' && nm[i] <= 'Z') || (nm[i] >= 'a' && nm[i] <= 'z')) letter = true;
        if (!letter) { n = n0; return false; }
        if (n < cap) { CardStat& c = out[n++]; lstrcpynA(c.name, nm, sizeof(c.name)); c.pet = false;
            int v = 0; if (*sg != ':') c.val[v++] = *sg; for (const char* q = d; q < e && v < 15; ++q) c.val[v++] = *q; c.val[v] = 0; }
        p = e;
    }
    return n > n0;
}
// THE DESCRIPTION'S LINES, MENDED (2026-11-29) : the game's text carries hard breaks sized for ITS card, inside one stat --
// "Potency of "Cure" effect" / "received +10%" read as a stat named "received". A line that is not stats, followed by one
// opening on a lower-case letter, is the same sentence : joined. Returns the count ; out[i] NUL-terminated
static int desc_mended(const char* desc, char out[][200], int cap) {
    int n = 0;
    for (const char* q = desc; *q && n < cap; ) {
        const char* e = q; while (*e && *e != '\n') ++e;
        if (e > q) {
            char ln[200]; int L = (int)(e - q) < 199 ? (int)(e - q) : 199; memcpy(ln, q, L); ln[L] = 0;
            CardStat tmp[16]; int nt = 0;
            const bool cont = n > 0 && ln[0] >= 'a' && ln[0] <= 'z';
            bool prevStats = false;
            if (cont) { int np = 0; prevStats = card_stat_line(out[n - 1], tmp, 16, np); }
            if (cont && !prevStats) { const size_t l0 = strlen(out[n - 1]); _snprintf(out[n - 1] + l0, 200 - l0, " %s", ln); out[n - 1][199] = 0; }
            else { lstrcpynA(out[n], ln, 200); ++n; }
            (void)nt;
        }
        q = *e ? e + 1 : e;
    }
    return n;
}
// the loaded card's description (g_card) : its STAT lines -> st (the pet's named "Pet: ..."), the rest -> eff (whole sentences)
static void card_parse_desc(CardStat* st, int& ns, char eff[][200], int& ne) {
    ns = 0; ne = 0; bool petMode = false;
    {   static char md[40][200]; const int nm = desc_mended(g_card.desc, md, 40);
        for (int li = 0; li < nm; ++li) {
            char ln[200]; lstrcpynA(ln, md[li], sizeof(ln));
            if (!ln[0]) continue;
            // THE PET'S STATS (2026-11-27 : Nyame's "Pet: Accuracy+50 Ranged Acc.+50 ..." read as yours) : a line opening on
            // "Pet:" / "Avatar:" / "Wyvern:" / "Automaton:" / "Luopan:" gives the pet its stats -- and the stat lines that follow
            // it too, until a plain sentence
            static const char* const PETP[] = { "Pet:", "Avatar:", "Wyvern:", "Automaton:", "Luopan:" };
            const char* body = ln; bool petLine = false;
            for (const char* pp : PETP) { const size_t pl = strlen(pp); if (!_strnicmp(ln, pp, pl)) { body = ln + pl; while (*body == ' ') ++body; petLine = true; break; } }
            const int before = ns;
            if (card_stat_line(body, st, 48, ns)) {
                if (petLine) petMode = true;
                // the pet's stats sit in OUR families (Physical, Magic ...), named "Pet: ..." (the user, 2026-11-27)
                for (int q = before; q < ns; ++q) { st[q].pet = petMode;
                    if (petMode) { char t[40]; _snprintf(t, sizeof(t), "Pet: %s", st[q].name); t[sizeof(t) - 1] = 0; lstrcpynA(st[q].name, t, sizeof(st[q].name)); } }
                continue;
            }
            petMode = false;
            const bool cont = ne > 0 && ((ln[0] >= 'a' && ln[0] <= 'z') || ln[0] == '(');
            if (cont) { const size_t l0 = strlen(eff[ne - 1]); _snprintf(eff[ne - 1] + l0, sizeof(eff[0]) - l0, " %s", ln); eff[ne - 1][sizeof(eff[0]) - 1] = 0; }
            else if (ne < 12) lstrcpynA(eff[ne++], ln, sizeof(eff[0]));
        } }
}
// AioHUD's card in TWO PAGES at most (2026-11-29, the user : the game's three pages for a Nyame mail are too many turns, its
// one long card too massive) : page 1 the stats, page 2 the augments and the effects. The client's hidden card turns on
// numpad - / Y ; every turn of it turns ours one step ; a new item starts on page 1
static bool g_cardPaged = false; static int g_cardPage = 0;
static bool g_sheetIcon = false;
static float g_cardNatW = 0.0f;   // the width the last card's content needed (its natural width), set by card_draw_sheet
static float g_cardDecW = 0.0f;   // > 0 : the widest the card may be drawn -- two-column decisions use it (stable as it narrows)
// THE CARD, v2 (a TEST, 2026-11-29 -- TUNE card_v2 = 0 gives the card as it was) : the worn piece's stats, recorded when its
// card is laid out (role 1), so the candidate's (role 2) can show what it gains / loses beside each stat
struct CmpStat { char name[40]; float v; };
static CmpStat g_cmp[64]; static int g_cmpN = 0; static bool g_cmpOk = false; static int g_cmpRole = 0;
static float stat_num(const char* v) { while (*v && *v != '-' && *v != '+' && (*v < '0' || *v > '9')) ++v; return (float)atof(*v == '+' ? v + 1 : v); }
static bool stat_lower_better(const char* n) {   // these read better LOWER : a damage taken, a delay
    char l[48]; int i = 0; for (; n[i] && i < 47; ++i) l[i] = (char)((n[i] >= 'A' && n[i] <= 'Z') ? n[i] + 32 : n[i]); l[i] = 0;
    return strstr(l, "damage taken") || strstr(l, "delay") || strstr(l, "spell interruption");
}   // card_draw_sheet draws the item's icon itself (its callers without their own : the Equipment sheet)   // this card's paging, set by card_draw_sheet (AioHUD's layout)
static int card_page_follow(int slot, unsigned id, int clientPage, int total) {
    static unsigned lid[2] = { 0, 0 }; static int lcp[2] = { 0, 0 }, our[2] = { 0, 0 };
    slot &= 1;
    if (lid[slot] != id) { lid[slot] = id; lcp[slot] = clientPage; our[slot] = 0; }
    else if (clientPage != lcp[slot]) { lcp[slot] = clientPage; our[slot] = total > 1 ? (our[slot] + 1) % total : 0; }
    return total > 1 ? our[slot] % total : 0;
}
static float card_draw_sheet(const Frame& f, const Metrics& k, float bx, float bw, float top, const ItemExtra* X, float A) {
    const float S = k.S; const u32 dev = f.dev; Font* fo = f.font;
    // THE STATUS PANEL'S TYPE (2026-11-27 : "sinon ca fait tache") : the same size and colours as its rows -- names grey-blue, values light
    const float tz = k.tz, lh = snap(tz * 1.2f), sz = tz;
    const u32 cName = 0xFF93A6BEu;                                    // a stat's name : soft ; its value : bright
    const u32 sh = with_alpha(0xC8000000u, A), cTitle = 0xFFF4F6FAu, cLab = 0xFF93A6BEu, cVal = 0xFFE4EAF2u, cEff = 0xFFCFD8E4u, cAug = 0xFFA8E8B4u, cDim = 0xFF6E7C8Eu;
    float y = top;
    float nat = 0.0f; auto need = [&](float w) { if (w > nat) nat = w; };   // the content's natural width
    struct NatOut { float& n; ~NatOut() { g_cardNatW = n; } } natOut = { nat };
    const float decW = g_cardDecW > 0.0f ? g_cardDecW : bw;              // the two-column decisions' width
    char title[96]; item_title(g_card, title, sizeof(title));
    char kind[96]; item_kind_line(g_card, kind, sizeof(kind));
    char ench[64]; item_enchant_line(g_card, ench, sizeof(ench));
    if (X && X->line[0]) lstrcpynA(ench, X->line, sizeof(ench));
    const bool v2 = ui_config().cardHeader == 0;   // the balanced header (0) or the classic one (1)
    if (v2) {
        // THE HEADER, BALANCED (v2) : the icon in a framed well ; line 1 the NAME alone (never cut by the badges) ; line 2 the
        // kind cleaned ("Body . All Races"), and right the item level + Rare / Ex as small OUTLINED tags (filled pills
        // out-shouted the name)
        const bool ic = g_sheetIcon && ui_config().cardIcon && g_cardIcon;
        const float iz = snap(lh * 2.0f + 4.0f * S), gp = snap(7.0f * S);
        if (ic) {
            cs(dev);
            rrect(dev, bx, top, iz, iz, 4.0f * S, with_alpha(0xC0101826u, A), with_alpha(0xC0080C14u, A));
            rrect_stroke(dev, bx, top, iz, iz, 4.0f * S, with_alpha(0x60C8D6EAu, A), 1.0f);
            const float in = snap(2.0f * S);
            dTexQuadState(dev, g_cardIcon);
            tquad(dev, bx + in, top + in, iz - 2.0f * in, iz - 2.0f * in, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A));
            dSetTex(dev, 0, 0); cs(dev);
        }
        const float tx = ic ? snap(bx + iz + gp) : bx, tw = bx + bw - tx;
        const float y1 = ic ? snap(top + (iz - 2.0f * lh) * 0.5f) : top;
        fo->begin(dev);
        { char cut[96]; const float nz = snap(tz * 1.08f); need(tx - bx + fo->measure(title, nz)); fo->draw_lc(dev, tx, snap(y1 + lh * 0.5f), fit_text(fo, title, nz, tw, cut, sizeof(cut)), nz, with_alpha(cTitle, A), sh, k.ow); }
        // line 2 : the right cluster first (its width bounds the kind)
        const float ky = snap(y1 + lh * 1.5f), btz = snap(tz * 0.72f), bh2 = snap(btz * 1.45f);
        float right = snap(tx + tw);
        const char* BADGE[2] = { item_rare(g_card) ? "Rare" : 0, item_ex(g_card) ? "Ex" : 0 };
        const u32 BCOL[2] = { 0xFF7FA8F0u, 0xFF7CD08Cu };
        for (int b = 1; b >= 0; --b) if (BADGE[b]) {
            const float w2 = snap(fo->measure(BADGE[b], btz) + 8.0f * S), x2 = snap(right - w2);
            cs(dev); rrect_stroke(dev, x2, snap(ky - bh2 * 0.5f), w2, bh2, 3.0f * S, with_alpha(BCOL[b], A), 1.0f);
            fo->begin(dev); fo->draw_lc(dev, snap(x2 + 4.0f * S), ky, BADGE[b], btz, with_alpha(BCOL[b], A), sh, k.ow);
            right = snap(x2 - 4.0f * S);
        }
        {   const char* ilv = X && X->ilvl[0] ? X->ilvl : 0; char il[24] = "";
            if (ilv) { const char* q = ilv; while (*q && (*q < '0' || *q > '9')) ++q; int v = atoi(q); if (v > 0) sprintf(il, "iLv %d", v); }
            fo->begin(dev);
            if (il[0]) { right = snap(right - 2.0f * S - fo->measure(il, sz)); fo->draw_lc(dev, right, ky, il, sz, with_alpha(0xFFE8D9B0u, A), sh, k.ow); right = snap(right - 8.0f * S); }
        }
        if (kind[0]) {   // "[Body]All Races" -> "Body · All Races"
            char kc[96]; const char* q = kind;
            if (q[0] == '[') { const char* e = strchr(q, ']'); if (e) { int o = 0; for (const char* r = q + 1; r < e && o < 40; ++r) kc[o++] = *r;
                _snprintf(kc + o, sizeof(kc) - o, " \xC2\xB7 %s", e + 1); kc[sizeof(kc) - 1] = 0; q = kc; } }
            need((tx - bx) + fo->measure(q, sz) + 10.0f * S + (tx + tw - right));   // the kind + the right cluster
            char cut[96]; fo->draw_lc(dev, tx, ky, fit_text(fo, q, sz, right - tx, cut, sizeof(cut)), sz, with_alpha(cLab, A), sh, k.ow);
        }
        y = snap(top + (ic ? fmaxf(iz, 2.0f * lh) : 2.0f * lh) + 2.0f * S);
    } else {
    // THE ITEM'S ICON (2026-11-29, the user : the game's card has it, a card without reads as a technical sheet) : left of the
    // name and the kind, the two lines' height ; Game UI -> Item cards : icon. The content below keeps the full width
    const float hx0 = bx, hw0 = bw;                                     // the header's box ; restored after it
    if (g_sheetIcon && ui_config().cardIcon && g_cardIcon) {
        const float iz = snap(lh * 2.0f), gap = snap(6.0f * S);
        dTexQuadState(dev, g_cardIcon);
        tquad(dev, bx, top, iz, iz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A));
        dSetTex(dev, 0, 0); cs(dev);
        bx = snap(bx + iz + gap); bw = snap(bw - iz - gap);
    }
    // 1) the name, the badges right
    const char* BADGE[2] = { item_rare(g_card) ? "Rare" : 0, item_ex(g_card) ? "Ex" : 0 };
    const u32 BCOL[2] = { 0xFF2F5FB8u, 0xFF2E8A46u };
    const float btz = snap(tz * 0.8f), bh2 = snap(btz * 1.4f);
    float right = snap(bx + bw);
    float bxs[2] = { 0, 0 }, bws[2] = { 0, 0 };
    for (int b = 1; b >= 0; --b) if (BADGE[b]) { bws[b] = snap(fo->measure(BADGE[b], btz) + 10.0f * S); bxs[b] = snap(right - bws[b]); right = snap(bxs[b] - 3.0f * S); }
    const float ty = snap(y + lh * 0.5f);
    cs(dev);
    for (int b = 0; b < 2; ++b) if (BADGE[b]) {
        rrect(dev, bxs[b], snap(ty - bh2 * 0.5f), bws[b], bh2, bh2 * 0.5f, with_alpha(BCOL[b], A), with_alpha(mix(BCOL[b], 0xFF000000u, 0.35f), A));
        rrect_stroke(dev, bxs[b], snap(ty - bh2 * 0.5f), bws[b], bh2, bh2 * 0.5f, with_alpha(0xA0E8F0FFu, A), 1.0f);
    }
    fo->begin(dev);
    for (int b = 0; b < 2; ++b) if (BADGE[b]) fo->draw_lc(dev, snap(bxs[b] + (bws[b] - fo->measure(BADGE[b], btz)) * 0.5f), ty, BADGE[b], btz, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
    need((bx - hx0) + fo->measure(title, snap(tz * 1.04f)) + 6.0f * S + (bx + bw - right));
    { char cut[96]; fo->draw_lc(dev, bx, ty, fit_text(fo, title, snap(tz * 1.04f), right - bx - 6.0f * S, cut, sizeof(cut)), snap(tz * 1.04f), with_alpha(cTitle, A), sh, k.ow); }
    y = snap(y + lh);
    // 2) the kind ; the item level at the right
    {   const char* ilv = X && X->ilvl[0] ? X->ilvl : 0; char il[24] = "";
        if (ilv) { const char* q = ilv; while (*q && (*q < '0' || *q > '9')) ++q; int v = atoi(q); if (v > 0) sprintf(il, "iLv %d", v); }
        if (kind[0] || il[0]) {
            const float ky = snap(y + lh * 0.5f);
            if (il[0]) fo->draw_lc(dev, snap(bx + bw - fo->measure(il, sz)), ky, il, sz, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
            if (kind[0]) { char cut[96]; fo->draw_lc(dev, bx, ky, fit_text(fo, kind, sz, bw - (il[0] ? fo->measure(il, sz) + 10.0f * S : 0.0f), cut, sizeof(cut)), sz, with_alpha(cLab, A), sh, k.ow); }
            y = snap(y + lh);
        } }
    if (bx != hx0) { y = snap(fmaxf(y, top + lh * 2.0f)); bx = hx0; bw = hw0; }   // under the icon : the full width again
    }
    // 3') LIKE THE GAME (Game UI -> Item cards, 2026-11-29) : the game's description, its lines in its order, wrapped to the
    // column -- AioHUD's look (font, colours, box), the client's arrangement
    const bool gameLayout = ui_config().cardOrder == 1;
    if (gameLayout && ui_config().cardPages != 2) {
        // THE GAME'S TEXT, in ONE page or TWO (the stats, then the augments) -- not the game's own pages (a tester 2026-11-29 :
        // "comme le jeu, mais en une seule page"). Its lines in order ; in two columns only when every line fits half the card
        // a line : plain text, or STAT CHIPS (the game's "DEF:171 HP+138" read stat by stat, drawn "DEF 171   HP +138")
        struct GL { char s[160]; u32 c; bool right; int nc; CardStat cs[8]; float w; };
        static GL gl[64]; int ng = 0;
        const float chipGap = snap(sz * 1.1f), nvGap = snap(sz * 0.32f);
        auto chip_w = [&](const CardStat& c) { return fo->measure(c.name, sz) + nvGap + fo->measure(c.val, sz); };
        auto push = [&](const char* s, u32 c, bool right) { if (ng < 64) { GL& g = gl[ng++]; lstrcpynA(g.s, s, sizeof(g.s)); g.c = c; g.right = right; g.nc = 0; g.w = fo->measure(s, sz); } };
        // a description line : its stats as chips, wrapped at stat boundaries to the card's width ; a sentence stays text
        auto push_desc = [&](const char* ln) {
            CardStat cs[16]; int n = 0;
            if (!card_stat_line(ln, cs, 16, n) || n <= 0) { char wl[3][160]; const int nw = wrap_lines(fo, ln, sz, bw, wl, 3); for (int j = 0; j < nw; ++j) push(wl[j], cVal, false); return; }
            int i = 0;
            while (i < n && ng < 64) {
                GL& g = gl[ng++]; g.s[0] = 0; g.c = cVal; g.right = false; g.nc = 0; g.w = 0.0f;
                while (i < n && g.nc < 8) { const float cw = chip_w(cs[i]) + (g.nc ? chipGap : 0.0f);
                    if (g.nc && g.w + cw > bw) break; g.cs[g.nc++] = cs[i++]; g.w += cw; }
            }
        };
        const char* ilv = X && X->ilvl[0] ? X->ilvl : 0; (void)ilv;
        char augs[16][160]; int na = 0;
        if (X) { const char* q = X->aug; while (*q && na < 16) { int o = 0; while (*q && *q != '\n' && o < 159) augs[na][o++] = *q++; augs[na][o] = 0; if (*q == '\n') ++q; if (augs[na][0]) ++na; } }
        const bool two = ui_config().cardPages == 1 && na > 0;
        const int pg = two ? card_page_follow(g_cardCur, X ? X->id : 0, X ? X->page : 0, 2) : 0;
        if (pg == 0) {
            static char md[40][200]; const int nm = desc_mended(g_card.desc, md, 40);
            for (int li = 0; li < nm; ++li) {
                char* ln = md[li];
                // ""Cover": Physical damage converted to MP +41" : the ability's name a label line, its effect under it (the
                // user 2026-11-29 : break after the colon rather than wrap "to MP +41")
                const char* c = strstr(ln, "\": ");
                if (ln[0] == '"' && c && c - ln < 40) {
                    char lab[48]; const int L = (int)(c - ln - 1) < 47 ? (int)(c - ln - 1) : 47; memcpy(lab, ln + 1, L); lab[L] = 0;
                    push(lab, 0xFFD4B276u, false); push_desc(c + 3);
                } else push_desc(ln);
            }
            if (g_card.level > 0) {
                char lv[200]; int o = _snprintf(lv, sizeof(lv), "Lv.%d ", g_card.level); const unsigned all = 0x7FFFFEu;
                if ((g_card.jobs & all) == all) _snprintf(lv + o, sizeof(lv) - o, "All Jobs");
                else { const int o0 = o; for (int j = 1; j <= 22 && o < (int)sizeof(lv) - 6; ++j) if (g_card.jobs & (1u << j)) o += _snprintf(lv + o, sizeof(lv) - o, "%s%s", o > o0 ? "/" : "", JOBS3[j]); }
                lv[sizeof(lv) - 1] = 0; push(lv, cDim, false); }
        }
        if (pg == 1 || !two) { if (ench[0]) push(ench, 0xFF9CC8FFu, true); for (int i = 0; i < na; ++i) push(augs[i], cAug, false); }
        else if (ench[0]) push(ench, 0xFF9CC8FFu, true);
        // two columns : every left-aligned line fits half the card
        const float cg2 = snap(10.0f * S), halfD = snap((decW - cg2) * 0.5f);
        bool cols2 = ui_config().cardCols == 2 && ng >= 6;
        float mw = 0.0f; for (int i = 0; i < ng; ++i) { const float w = gl[i].w; if (w > mw) mw = w; if (!gl[i].right && w > halfD) cols2 = false; }
        need(cols2 ? 2.0f * mw + cg2 : mw);
        const float half = snap((bw - cg2) * 0.5f);
        y = snap(y + 3.0f * S); cs(dev); flat(dev, bx, y, bw, 1.0f, with_alpha(0x26C8D6EAu, A)); y = snap(y + 3.0f * S); fo->begin(dev);
        const int per = cols2 ? (ng + 1) / 2 : ng;
        const float lhG = snap(lh * 1.1f);                                // a little more leading : the lines breathe
        for (int i = 0; i < ng; ++i) {
            const int col = cols2 ? i / per : 0, row = cols2 ? i % per : i;
            const float cx = snap(bx + (float)col * (half + cg2)), cw = cols2 ? half : bw, ry = snap(y + (float)row * lhG + lhG * 0.5f);
            if (gl[i].nc) {                                               // the chips : name soft, value bright, a gap between stats
                float x = cx;
                for (int c = 0; c < gl[i].nc; ++c) {
                    const CardStat& s = gl[i].cs[c];
                    fo->draw_lc(dev, snap(x), ry, s.name, sz, with_alpha(cName, A), sh, k.ow); x += fo->measure(s.name, sz) + nvGap;
                    fo->draw_lc(dev, snap(x), ry, s.val, sz, with_alpha(cVal, A), sh, k.ow); x += fo->measure(s.val, sz) + chipGap;
                }
            } else fo->draw_lc(dev, gl[i].right ? snap(cx + cw - gl[i].w) : cx, ry, gl[i].s, sz, with_alpha(gl[i].c, A), sh, k.ow);
        }
        y = snap(y + (float)per * lhG);
        if (two) {
            const float ar = 3.5f * S, ax = snap(bx + bw - ar - 2.0f * S), ay = snap(y + lh * 0.5f);
            cs(dev); tri(dev, ax - ar, ay - ar * 0.7f, ax + ar, ay - ar * 0.7f, ax, ay + ar * 0.8f, with_alpha(0xFFE4EAF2u, A));
            char pn[40]; sprintf(pn, "%s  %d / 2", pg == 0 ? gtr("Augments", "Augments") : gtr("Stats", "Stats"), pg + 1); fo->begin(dev);
            fo->draw_lc(dev, snap(ax - ar - 6.0f * S - fo->measure(pn, sz * 0.85f)), ay, pn, sz * 0.85f, with_alpha(cDim, A), sh, k.ow);
            y = snap(y + lh);
        }
        if (const char* sig = native_item_signature(g_card.id)) {
            char sb[32]; _snprintf(sb, sizeof(sb), "[%s]", sig); sb[sizeof(sb) - 1] = 0; fo->begin(dev);
            fo->draw_lc(dev, snap(bx + bw - fo->measure(sb, sz)), snap(y + lh * 0.5f), sb, sz, with_alpha(0xFFC9D3E0u, A), sh, k.ow); y = snap(y + lh);
        }
        return y;
    }
    if (gameLayout) {
        // THE CLIENT'S PAGES (measured 2026-11-29 on its own card) : at most 12 lines -- the name and the kind, then page 1 = the
        // description's first lines + "Lv.. jobs" + the rank line + the item level ; the next pages = the rest of the description
        // (+ the item level) ; the last = the augments. numpad - / Y turn them (the client's card, hidden, turns : we follow
        // its page). The split is by the DESCRIPTION'S OWN LINES (the game's), as the game does
        const char* ilv = X && X->ilvl[0] ? X->ilvl : 0;
        const int foot1 = (g_card.level > 0 ? 1 : 0) + (ench[0] ? 1 : 0) + (ilv ? 1 : 0), footN = ilv ? 1 : 0;
        const int cap1 = 10 - foot1 > 1 ? 10 - foot1 : 1, capN = 10 - footN;
        const char* dl[40]; int dlen[40], nd = 0;                         // the description's lines (pointers into g_card.desc)
        for (const char* q = g_card.desc; *q && nd < 40; ) { const char* e = q; while (*e && *e != '\n') ++e; if (e > q) { dl[nd] = q; dlen[nd] = (int)(e - q); ++nd; } q = *e ? e + 1 : e; }
        const int nDesc = nd <= cap1 ? 1 : 1 + (nd - cap1 + capN - 1) / capN;
        const bool hasAug = X && X->aug[0];
        const int total = nDesc + (hasAug ? 1 : 0);
        const int pg = X && X->page < total ? X->page : 0;
        y = snap(y + 3.0f * S); cs(dev); flat(dev, bx, y, bw, 1.0f, with_alpha(0x26C8D6EAu, A)); y = snap(y + 3.0f * S); fo->begin(dev);
        if (pg < nDesc) {
            const int from = pg == 0 ? 0 : cap1 + (pg - 1) * capN, to = pg == 0 ? (nd < cap1 ? nd : cap1) : (from + capN < nd ? from + capN : nd);
            for (int i = from; i < to; ++i) {
                char ln[200]; const int L = dlen[i] < 199 ? dlen[i] : 199; memcpy(ln, dl[i], L); ln[L] = 0;
                char wl[3][160]; const int nw = wrap_lines(fo, ln, sz, bw, wl, 3);
                for (int j = 0; j < nw; ++j) { need(fo->measure(wl[j], sz)); fo->draw_lc(dev, bx, snap(y + lh * 0.5f), wl[j], sz, with_alpha(cVal, A), sh, k.ow); y = snap(y + lh); }
            }
            if (pg == 0 && g_card.level > 0) {                           // "Lv.99 All Jobs", as the game, under the first lines
                char lv[200]; int o = _snprintf(lv, sizeof(lv), "Lv.%d ", g_card.level);
                const unsigned all = 0x7FFFFEu;
                if ((g_card.jobs & all) == all) _snprintf(lv + o, sizeof(lv) - o, "All Jobs");
                else { const int o0 = o; for (int j = 1; j <= 22 && o < (int)sizeof(lv) - 6; ++j) if (g_card.jobs & (1u << j)) o += _snprintf(lv + o, sizeof(lv) - o, "%s%s", o > o0 ? "/" : "", JOBS3[j]); }
                lv[sizeof(lv) - 1] = 0;
                char wl[3][160]; const int nw = wrap_lines(fo, lv, sz, bw, wl, 3);
                for (int j = 0; j < nw; ++j) { fo->draw_lc(dev, bx, snap(y + lh * 0.5f), wl[j], sz, with_alpha(cVal, A), sh, k.ow); y = snap(y + lh); }
            }
            if (pg == 0 && ench[0]) { fo->draw_lc(dev, snap(bx + bw - fo->measure(ench, sz)), snap(y + lh * 0.5f), ench, sz, with_alpha(0xFF9CC8FFu, A), sh, k.ow); y = snap(y + lh); }
        } else {                                                          // the augments' page : "[1]Attack+30 ..." as it reads
            const char* q = X->aug;
            while (*q) {
                char ln[160]; int o = 0; while (*q && *q != '\n' && o < 159) ln[o++] = *q++; ln[o] = 0; if (*q == '\n') ++q;
                if (!ln[0]) continue;
                char wl[3][160]; const int nw = wrap_lines(fo, ln, sz, bw, wl, 3);
                for (int j = 0; j < nw; ++j) { fo->draw_lc(dev, bx, snap(y + lh * 0.5f), wl[j], sz, with_alpha(cAug, A), sh, k.ow); y = snap(y + lh); }
            }
        }
        if (total > 1) {                                                  // more pages : the game's little down arrow, bottom right
            const float ar = 3.5f * S, ax = snap(bx + bw - ar - 2.0f * S), ay = snap(y + lh * 0.5f);
            cs(dev); tri(dev, ax - ar, ay - ar * 0.7f, ax + ar, ay - ar * 0.7f, ax, ay + ar * 0.8f, with_alpha(0xFFE4EAF2u, A));
            char pn[16]; sprintf(pn, "%d / %d", pg + 1, total); fo->begin(dev);
            fo->draw_lc(dev, snap(ax - ar - 6.0f * S - fo->measure(pn, sz * 0.85f)), ay, pn, sz * 0.85f, with_alpha(cDim, A), sh, k.ow);
            y = snap(y + lh);
        }
        // the maker (a signed piece) : its own line, bottom right
        if (const char* sig = native_item_signature(g_card.id)) {
            char sb[32]; _snprintf(sb, sizeof(sb), "[%s]", sig); sb[sizeof(sb) - 1] = 0; fo->begin(dev);
            fo->draw_lc(dev, snap(bx + bw - fo->measure(sb, sz)), snap(y + lh * 0.5f), sb, sz, with_alpha(0xFFC9D3E0u, A), sh, k.ow); y = snap(y + lh);
        }
        return y;                                                         // the game's pages : sections 3 to 5 are not ours here
    }
    if (!gameLayout) {
    // 3) the description : stats and effects
    CardStat st[48]; int ns = 0;
    char eff[12][200]; int ne = 0;
    card_parse_desc(st, ns, eff, ne);
    {   int augN = 0; if (X) for (const char* q = X->aug; *q; ++q) if (*q == '\n' || !q[1]) ++augN;
        // two pages when the whole card would be long (a Nyame mail : ~30 stat lines + its augments) AND page 2 has something
        g_cardPaged = ui_config().cardPages != 0 && X && (ne > 0 || augN > 0);   // two pages (or the game's : by family, two)
        g_cardPage = g_cardPaged ? card_page_follow(g_cardCur, X->id, X->page, 2) : 0; }
    if (ns && !(g_cardPaged && g_cardPage == 1)) {
        y = snap(y + 3.0f * S); cs(dev); flat(dev, bx, y, bw, 1.0f, with_alpha(0x26C8D6EAu, A)); y = snap(y + 3.0f * S); fo->begin(dev);
        // by FAMILY, in the job's order ; inside one, the stats looked for first
        int ord[SG_N]; stat_group_order(ord);
        int gk[48], rk[48], idx[48];
        for (int i = 0; i < ns; ++i) { stat_class(st[i].name, gk[i], rk[i]); if (st[i].pet) rk[i] += 100; idx[i] = i;   // the pet's after ours, in the same family
            // the item's BASE (a weapon's DMG / Delay, armour's DEF) : first in the top grid, before HP / MP (a tester's card,
            // 2026-11-28 : "DEF 116 HP +22 MP +29" -- the DEF was lost inside Defense, far from them)
            if (!st[i].pet) { static const char* const BASE[3] = { "DMG", "Delay", "DEF" };
                for (int b = 0; b < 3; ++b) if (!_stricmp(st[i].name, BASE[b])) { gk[i] = SG_ATTR; rk[i] = -10 + b; } } }
        int pos[SG_N]; for (int g = 0; g < SG_N; ++g) pos[ord[g]] = g;
        for (int i = 1; i < ns; ++i) { const int v = idx[i]; int j = i - 1;   // stable insertion sort
            while (j >= 0 && (pos[gk[idx[j]]] > pos[gk[v]] || (pos[gk[idx[j]]] == pos[gk[v]] && rk[idx[j]] > rk[v]))) { idx[j + 1] = idx[j]; --j; }
            idx[j + 1] = v; }
        CardStat sorted[48]; for (int i = 0; i < ns; ++i) sorted[i] = st[idx[i]];
        int gs[48]; for (int i = 0; i < ns; ++i) gs[i] = gk[idx[i]];
        for (int i = 0; i < ns; ++i) st[i] = sorted[i];
        // v2 : the WORN piece records its stats ; the CANDIDATE shows, beside each, what it gains (green) / loses (red)
        char dlt[48][12]; int dsg[48]; for (int i = 0; i < ns; ++i) { dlt[i][0] = 0; dsg[i] = 0; }
        if (v2 && g_cmpRole == 1) { g_cmpN = 0; for (int i = 0; i < ns && g_cmpN < 64; ++i) { lstrcpynA(g_cmp[g_cmpN].name, st[i].name, 40); g_cmp[g_cmpN].v = stat_num(st[i].val); ++g_cmpN; } g_cmpOk = true; }
        if (v2 && g_cmpRole == 2 && g_cmpOk && ui_config().cardDelta) {
            for (int i = 0; i < ns; ++i) {
                float w = 0.0f; for (int c = 0; c < g_cmpN; ++c) if (!_stricmp(g_cmp[c].name, st[i].name)) { w = g_cmp[c].v; break; }
                const float d = stat_num(st[i].val) - w; if (fabsf(d) < 0.5f) continue;
                const bool pct = strchr(st[i].val, '%') != 0;
                _snprintf(dlt[i], sizeof(dlt[i]), "%+d%s", (int)(d >= 0.0f ? d + 0.5f : d - 0.5f), pct ? "%" : ""); dlt[i][sizeof(dlt[i]) - 1] = 0;
                dsg[i] = (d > 0.0f) != stat_lower_better(st[i].name) ? 1 : -1;
            }
        }
        const float dz = snap(sz * 0.8f);
        auto delta_w = [&](int i) { return dlt[i][0] ? fo->measure(dlt[i], dz) + 5.0f * S : 0.0f; };
        auto delta_draw = [&](int i, float x, float ry) { if (dlt[i][0]) fo->draw_lc(dev, snap(x + 4.0f * S), ry, dlt[i], dz, with_alpha(dsg[i] > 0 ? 0xFF7CE07Cu : 0xFFFF7A6Au, A), sh, k.ow); };
        // READ AT A GLANCE (2026-11-27 : "les infos au premier coup d'oeil, vite lire ce que fait une piece") :
        //  - the ATTRIBUTES on one compact line ("STR +34  DEX +28 ...") ;
        //  - every other FAMILY a small column, the VALUE first, right-aligned in its own lane, then the name : the eye runs
        //    down the numbers and reads the names beside them ; the families side by side in two columns, the role's first
        int a0 = 0; while (a0 < ns && gs[a0] == SG_ATTR) ++a0;
        if (a0) {   // the BASE (HP MP STR..CHR) : an aligned grid of 4 -- every value at the same place (a flowing line left
                    // uneven gaps : "beaucoup d'espace apres DEX")
            // as many columns as fit (4 on a wide card, 3 on a narrow one) : a name, its value, a gap
            float nw0 = fo->measure("MND", sz); for (int i = 0; i < a0; ++i) { const float w = fo->measure(st[i].name, sz); if (w > nw0) nw0 = w; }
            float dmax = 0.0f; for (int i = 0; i < a0; ++i) { const float w = delta_w(i); if (w > dmax) dmax = w; }
            const float nameW = snap(nw0 + 5.0f * S), need_ = nameW + fo->measure("+999", sz) + dmax + 14.0f * S;
            int nc4 = (int)(decW / need_); if (nc4 > 4) nc4 = 4; if (nc4 < 2) nc4 = 2;
            need((float)(a0 < nc4 ? a0 : nc4) * need_);
            const float cw4 = snap(bw / (float)nc4);
            for (int i = 0; i < a0; ++i) {
                const int r4 = i / nc4, c4 = i % nc4;
                const float cx = snap(bx + (float)c4 * cw4), ry = snap(y + (float)r4 * lh + lh * 0.5f);
                const bool base = v2 && (!_stricmp(st[i].name, "DEF") || !_stricmp(st[i].name, "DMG") || !_stricmp(st[i].name, "Delay"));   // the piece's own numbers : brighter
                fo->draw_lc(dev, cx, ry, st[i].name, sz, with_alpha(base ? 0xFFD4B276u : cName, A), sh, k.ow);
                fo->draw_lc(dev, snap(cx + nameW), ry, st[i].val, sz, with_alpha(base ? 0xFFF4E2B0u : cVal, A), sh, k.ow);
                delta_draw(i, snap(cx + nameW + fo->measure(st[i].val, sz)), ry);
            }
            y = snap(y + (float)((a0 + nc4 - 1) / nc4) * lh + 4.0f * S);
        }
        // the families after : blocks [title, rows], dealt to the shorter of two columns
        const float valLane = snap(fo->measure("+999%", sz) + 2.0f * S);
        // ONE LIST, full width (the user, 2026-11-27 : two columns cut the names -- "Pet: Ranged ..." -- "en liste c'est mieux")
        const float colW = bw;
        float yy0 = y;
        int b0 = a0;
        while (b0 < ns) {
            int b1 = b0; while (b1 < ns && gs[b1] == gs[b0]) ++b1;
            // a block's rows : a name too long for the column narrows to fit (fit_text)
            const float cx = bx;
            float yy = yy0;
            {   // the family's title : small capitals in brass, a hairline under it to the column's edge
                char up[32]; lstrcpynA(up, stat_group_name(gs[b0]), sizeof(up)); for (char* q = up; *q; ++q) if (*q >= 'a' && *q <= 'z') *q = (char)(*q - 32);
                const float hz = snap(sz * 0.78f), hy = snap(yy + lh * 0.45f);
                fo->draw_lc(dev, cx, hy, up, hz, with_alpha(0xFFD4B276u, A), sh, k.ow);
                const float tw2 = fo->measure(up, hz);
                cs(dev); flat(dev, snap(cx + tw2 + 6.0f * S), hy, snap(colW - tw2 - 6.0f * S), 1.0f, with_alpha(0x30D4B276u, A)); fo->begin(dev);
            }
            yy = snap(yy + lh * 0.9f);
            const float cg2 = snap(10.0f * S), half = snap((colW - cg2) * 0.5f), halfD = snap((decW - cg2) * 0.5f);
            bool two = ui_config().cardCols == 2 && b1 - b0 >= 3; float rw = 0.0f;
            for (int i = b0; i < b1; ++i) { const float w = valLane + 6.0f * S + fo->measure(st[i].name, sz) + delta_w(i); if (w > rw) rw = w; if (w > halfD) two = false; }
            need(two ? 2.0f * rw + cg2 : rw);
            const int perCol = two ? (b1 - b0 + 1) / 2 : b1 - b0;   // column-major : the left half first, then the right
            for (int i = b0; i < b1; ++i) {
                const int j = i - b0, col = j / perCol, row = j % perCol;
                const float ccx = snap(cx + (float)col * (half + cg2)), cwd = two ? half : colW;
                const float ry = snap(yy + (float)row * lh + lh * 0.5f), vw = fo->measure(st[i].val, sz);
                fo->draw_lc(dev, snap(ccx + valLane - vw), ry, st[i].val, sz, with_alpha(cVal, A), sh, k.ow);
                char cut[48]; const char* nm = fit_text(fo, st[i].name, sz, cwd - valLane - 6.0f * S - delta_w(i), cut, sizeof(cut));
                fo->draw_lc(dev, snap(ccx + valLane + 6.0f * S), ry, nm, sz, with_alpha(cName, A), sh, k.ow);
                delta_draw(i, snap(ccx + valLane + 6.0f * S + fo->measure(nm, sz)), ry);
            }
            yy = snap(yy + (float)perCol * lh);
            yy0 = snap(yy + 4.0f * S);
            b0 = b1;
        }
        y = yy0;
    }
    if (ne && !(g_cardPaged && g_cardPage == 0)) {
        y = snap(y + 4.0f * S);
        for (int i = 0; i < ne; ++i) {
            need(fminf(decW, fo->measure(eff[i], sz) + 12.0f * S));
            char wl[8][160]; const int nw = wrap_lines(fo, eff[i], sz, bw - 12.0f * S, wl, 8);
            for (int j = 0; j < nw; ++j) {
                const float ry = snap(y + lh * 0.5f);
                if (j == 0) { cs(dev); disc(dev, snap(bx + 3.0f * S), ry, 1.8f * S, with_alpha(0xFFE8D9B0u, A)); fo->begin(dev); }
                fo->draw_lc(dev, snap(bx + 10.0f * S), ry, wl[j], sz, with_alpha(cEff, A), sh, k.ow);
                y = snap(y + lh);
            }
        }
    }
    }
    // 4) the augments (their rank / path at the right of the label)
    if (((X && X->aug[0]) || ench[0]) && !(g_cardPaged && g_cardPage == 0)) {
        y = snap(y + 4.0f * S); cs(dev); flat(dev, bx, y, bw, 1.0f, with_alpha(0x26C8D6EAu, A)); y = snap(y + 4.0f * S); fo->begin(dev);
        const float ry = snap(y + lh * 0.5f);
        need(fo->measure(gtr("Augments", "Augments"), sz) + (ench[0] ? fo->measure(ench, sz) + 12.0f * S : 0.0f));
        fo->draw_lc(dev, bx, ry, gtr("Augments", "Augments"), sz, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
        if (ench[0]) { char cut[64]; const char* t = fit_text(fo, ench, sz, bw - fo->measure("Augments", sz) - 12.0f * S, cut, sizeof(cut)); fo->draw_lc(dev, snap(bx + bw - fo->measure(t, sz)), ry, t, sz, with_alpha(0xFF9CC8FFu, A), sh, k.ow); }
        y = snap(y + lh);
        if (X && X->aug[0]) {
            const char* p = X->aug;
            while (*p) {
                char ln[160]; int o = 0; while (*p && *p != '\n' && o < 159) ln[o++] = *p++; ln[o] = 0; if (*p == '\n') ++p;
                if (!ln[0]) continue;
                const char* t = ln; if (t[0] == '[' && t[1] && t[2] == ']') t += 3;   // "[1]HP+80" -> "HP+80" (the order is the line's)
                CardStat a2[8]; int na = 0;
                if (!gameLayout && card_stat_line(t, a2, 8, na)) {   // like the game : the augment's own line, as it reads
                    const float lane = snap(fo->measure("+999%", sz) + 2.0f * S);   // value first, as the families'
                    for (int i = 0; i < na; ++i) { const float ay = snap(y + lh * 0.5f);
                        fo->draw_lc(dev, snap(bx + lane - fo->measure(a2[i].val, sz)), ay, a2[i].val, sz, with_alpha(cAug, A), sh, k.ow);
                        need(lane + 6.0f * S + fo->measure(a2[i].name, sz));
                        fo->draw_lc(dev, snap(bx + lane + 6.0f * S), ay, a2[i].name, sz, with_alpha(cAug, A), sh, k.ow);
                        y = snap(y + lh); }
                } else {
                    char wl[4][160]; const int nw = wrap_lines(fo, t, sz, bw - 10.0f * S, wl, 4);
                    for (int j = 0; j < nw; ++j) { fo->draw_lc(dev, snap(bx + 10.0f * S), snap(y + lh * 0.5f), wl[j], sz, with_alpha(cAug, A), sh, k.ow); y = snap(y + lh); }
                }
            }
        }
    }
    // 5) the level and the jobs, quiet
    float lastLvW = -1.0f;                                              // its last line's width (the maker goes beside it)
    if (g_card.level > 0 && !(g_cardPaged && g_cardPage == 1)) {   // paged : with the stats (can I wear it)
        char lv[200]; int o = _snprintf(lv, sizeof(lv), "Lv.%d  ", g_card.level);
        const unsigned all = 0x7FFFFEu;
        if ((g_card.jobs & all) == all) _snprintf(lv + o, sizeof(lv) - o, "All Jobs");
        else { const int o0 = o; for (int j = 1; j <= 22 && o < (int)sizeof(lv) - 6; ++j) if (g_card.jobs & (1u << j)) o += _snprintf(lv + o, sizeof(lv) - o, "%s%s", o > o0 ? " " : "", JOBS3[j]); }
        lv[sizeof(lv) - 1] = 0;
        y = snap(y + 4.0f * S);
        char wl[3][160]; const int nw = wrap_lines(fo, lv, sz, bw, wl, 3);
        for (int j = 0; j < nw; ++j) { fo->draw_lc(dev, bx, snap(y + lh * 0.5f), wl[j], sz, with_alpha(cDim, A), sh, k.ow); y = snap(y + lh); }
        if (nw > 0) lastLvW = fo->measure(wl[nw - 1], sz);
        need(fminf(decW, fo->measure(lv, sz)));
    }
    // its MAKER (a crafted, signed piece) as the client writes it : "[Name]" at the bottom right -- on the level's last
    // line when there is room, else on its own line (2026-11-28 : under the name it "n'est pas beau")
    if (const char* sig = native_item_signature(g_card.id)) {
        char sb[32]; _snprintf(sb, sizeof(sb), "[%s]", sig); sb[sizeof(sb) - 1] = 0;
        const float sw = fo->measure(sb, sz);
        float ly = snap(y - lh * 0.5f);                                // the level's last line
        const bool own = lastLvW < 0.0f || lastLvW + sw + 16.0f * S > bw;
        if (own) { ly = snap(y + lh * 0.5f); y = snap(y + lh); }
        fo->draw_lc(dev, snap(bx + bw - sw), ly, sb, sz, with_alpha(0xFFC9D3E0u, A), sh, k.ow);
    }
    if (g_cardPaged) {                                                  // "1 / 2" and the game's down arrow : more on the other page
        // v2 : on the level's line when it has room (one line less) ; else its own
        const bool onLv = v2 && lastLvW >= 0.0f && !native_item_signature(g_card.id) && lastLvW + 160.0f * S < bw;
        if (onLv) y = snap(y - lh);
        const float ar = 3.5f * S, ax = snap(bx + bw - ar - 2.0f * S), ay = snap(y + lh * 0.5f);
        cs(dev); tri(dev, ax - ar, ay - ar * 0.7f, ax + ar, ay - ar * 0.7f, ax, ay + ar * 0.8f, with_alpha(0xFFE4EAF2u, A));
        char pn[24]; sprintf(pn, "%s  %d / 2", g_cardPage == 0 ? gtr("Augments, effects", "Augments, effets") : gtr("Stats", "Stats"), g_cardPage + 1); fo->begin(dev);
        fo->draw_lc(dev, snap(ax - ar - 6.0f * S - fo->measure(pn, sz * 0.85f)), ay, pn, sz * 0.85f, with_alpha(cDim, A), sh, k.ow);
        y = snap(y + lh);
    }
    return y;
}
static float card_draw_sheet_icon(const Frame& f, const Metrics& k, float bx, float bw, float top, const ItemExtra* X, float A) {
    g_sheetIcon = true; const float r = card_draw_sheet(f, k, bx, bw, top, X, A); g_sheetIcon = false; return r;
}
void card_draw(const Frame& f, const Metrics& k, float bx, float bw, float top, float bottom, float tO, float A, bool above) {
        const float S = k.S; const u32 dev = f.dev; Font* fo = f.font; const UiConfig& C = ui_config();
        // THE CLIENT'S LAYOUT (its own card, screenshot 2026-11-17) : the icon top-left ; ONE text column right of it,
        // white -- the title (the log name, "Ark tachi"), the kind ("(Great Katana)All Races"), the description, then
        // "Lv.1 All Jobs" ; the enchantment "<1/1 0:30/[1:00:00, 0:30]>" right-aligned in light blue ; round Rare / Ex
        // badges in the top-right corner. AioHUD's box and font.
        const bool bare = g_cardBare; g_cardBare = false;          // one call
        const ItemExtra* bareX = g_cardBareX; g_cardBareX = nullptr;
        if (bare) { g_cardBottom = card_draw_sheet_icon(f, k, bx, bw, top, bareX, A * (0.0f * tO + 1.0f)); return; }   // the Equipment sheet's sections
        const float ctz = snap(k.tz * 1.0f), clH = snap(ctz * 1.3f), cpad = bare ? 0.0f : snap(8.0f * S) + k.bi, icon = bare ? -6.0f * S : snap(32.0f * S);   // cpad : + the frame border (the width is the caller's : it lines up with its neighbours)
        float colX = snap(bx + cpad + icon + 6.0f * S); const float tw = bx + bw - cpad - colX;   // colX again once placed
        char title[96]; item_title(g_card, title, sizeof(title));
        char kind[96]; item_kind_line(g_card, kind, sizeof(kind));
        char ench[64]; item_enchant_line(g_card, ench, sizeof(ench));
        char lv[200] = "";
        if (g_card.level > 0) {
            int o = _snprintf(lv, sizeof(lv), "Lv.%d ", g_card.level);
            const unsigned all = 0x7FFFFEu;
            if ((g_card.jobs & all) == all) _snprintf(lv + o, sizeof(lv) - o, "All Jobs");
            else { const int o0 = o; for (int j = 1; j <= 22 && o < (int)sizeof(lv) - 6; ++j) if (g_card.jobs & (1u << j)) o += _snprintf(lv + o, sizeof(lv) - o, "%s%s", o > o0 ? "/" : "", JOBS3[j]); }
            lv[sizeof(lv) - 1] = 0;
        }
        // every line of the column, in order (the description wrapped to the column) ; then the client's page 2, when
        // its own card shows this item : the augments (their own colour), the "<...>" line, "<Item Level:n>"
        const ItemExtra* X = bare ? bareX : native_item_extra(g_cardId);
        char lines[30][160]; int nl = 0, augFrom = 99;
        nl += wrap_lines(fo, title, ctz, tw, lines + nl, 2);                    // what is longer than the box wraps, as the client
        if (kind[0]) nl += wrap_lines(fo, kind, ctz, tw, lines + nl, 2);
        if (g_card.desc[0]) nl += wrap_lines(fo, g_card.desc, ctz, tw, lines + nl, 14);
        if (lv[0] && nl < 28) nl += wrap_lines(fo, lv, ctz, tw, lines + nl, 2);
        if (X && X->aug[0] && nl < 24) { augFrom = nl; nl += wrap_lines(fo, X->aug, ctz, tw, lines + nl, 30 - nl > 6 ? 6 : 30 - nl); }
        if (X && X->line[0]) lstrcpynA(ench, X->line, sizeof(ench));             // the client's "<...>" (charges, or rank / path / RP)
        const char* ilv = X && X->ilvl[0] ? X->ilvl : 0;
        const float colH = (float)nl * clH, encH = (ench[0] ? clH : 0.0f) + (ilv ? clH : 0.0f);
        (void)colH; (void)encH; (void)augFrom;
        // THE EQUIPMENT SHEET'S SECTIONS in every card (2026-11-27, the uniform pass) : measured first (invisible), the box
        // as tall as them -- the icon kept at the top left
        const float sheetH = card_draw_sheet(f, k, colX, tw, 0.0f, X, 0.0f);
        const float chT = snap(cpad + (sheetH > icon ? sheetH : icon) + cpad);
        // THE HEIGHT, ANIMATED (the user 2026-11-20 : "rendre les transitions smooth") : it eases to the new item's height ;
        // shown again after a moment away, it UNFOLDS from a thin strip (or picks up its fold mid-way). The content waits
        // for the box : no text past its edge
        CardAnim& an = g_cardAnim[g_cardCur & 1];
        {   an.fold = snap(2.0f * k.bi + 6.0f * S);
            float dt = f.t - (an.ghost ? an.gt : an.t);
            if (an.t < -1.0f || dt < 0.0f || dt > 0.25f) { an.h = an.fold; dt = 0.0f; }
            if (dt > 0.1f) dt = 0.1f;
            an.h += (chT - an.h) * (1.0f - expf(-dt * 16.0f));
            if (bare) an.h = chT;                                     // bare : no height animation (its host swaps it whole)
            if (fabsf(chT - an.h) < 0.75f) an.h = chT;
            an.t = f.t; an.ghost = false; }
        const float ch = snap(an.h);
        // the content FADES IN as the box unfolds (from a third of its height), cut at the box's edge : it was held until the box
        // was all there, then popped (2026-11-25, "le texte pop un peu apres")
        const float prog = chT > an.fold + 1.0f ? (ch - an.fold) / (chT - an.fold) : 1.0f;
        const float pc = prog <= 0.3f ? 0.0f : prog >= 1.0f ? 1.0f : (prog - 0.3f) / 0.7f;
        float contentA = pc * pc * (3.0f - 2.0f * pc);
        {   // THE CLIENT'S PAGE 2 COMES A FEW FRAMES LATER (its own card refreshes after the cursor) : the augments / rank / item
            // level popped in under a card already shown (2026-11-27, "on dirait qu'il est en retard"). Its card on ANOTHER item
            // = it is about to refresh : the content waits for it, 0.4 s at most, then shows whole
            static unsigned seenId[2] = { 0, 0 }, seenMs[2] = { 0, 0 };
            const int sl = g_cardCur & 1; const unsigned nowMs = GetTickCount();
            if (seenId[sl] != g_cardId) { seenId[sl] = g_cardId; seenMs[sl] = nowMs; }
            const unsigned liveId = native_item_extra_live();
            if (!bare && !X && liveId && liveId != g_cardId && nowMs - seenMs[sl] < 400u) contentA = 0.0f;
            if (bare) contentA = 1.0f;                                // its host holds the previous one until this one is whole
        }
        const bool clipContent = ch < chT - 0.5f;
        float cy = above ? snap(top - snap(4.0f * S) - ch) : top;
        if (above && cy < 4.0f) cy = snap(bottom + snap(4.0f * S));
        if (!above && cy + ch > f.screenH - 4.0f) cy = snap(f.screenH - 4.0f - ch);
        // glued to the box it describes (theme kit) ; not the compare card : it hangs under the first, past its gold arrow
        const int jm = g_cardCur == 0 && !bare ? menu_place(f, CARD_KEY, bx, cy, bw, ch, nullptr, chT) : 0;   // chT : where it is going
        colX = snap(bx + cpad + icon + 6.0f * S);
        cy = snap(cy + (1.0f - tO) * 3.0f * S);
        g_cardBottom = cy + ch;
        g_frameJoin = jm;
        if (!bare) draw_themed_box(dev, f.skin, bx, cy, bw, ch, C.muBox, A, S);
        an.x = bx; an.y = cy; an.w = bw; an.A = A; an.S = S; an.above = above;
        A *= contentA;                                                    // the content : faded in with the unfolding
        if (A <= 0.0f) return;
        if (clipContent) clip_rect_begin(dev, bx, cy, bw, ch);            // ... and never past the box's edge
        struct ClipEnd { u32 d; bool on; ~ClipEnd() { if (on) clip_rect_end(d); } } clipEnd = { dev, clipContent };
        const float ix = snap(bx + cpad), iy = snap(cy + cpad);
        if (g_cardIcon && !bare) {
            dTexQuadState(dev, g_cardIcon);
            tquad(dev, ix, iy, icon, icon, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A));
            dSetTex(dev, 0, 0); cs(dev);                                  // back to the colour state : the badges' rrects follow
        }
        card_draw_sheet(f, k, colX, tw, snap(cy + cpad), X, A);
    }
}

void npc_card_forget()  {   // device lost : the handles are gone with it (the list icons' too -- they reload on demand)
    g_cardIcon = 0; g_cardIconId = 0; g_cardId = 0;
    g_cardAlt.icon = 0; g_cardAlt.iconId = 0; g_cardAlt.id = 0;      // the second card's handle is gone too
    for (int i = 0; i < 64; ++i) g_icons[i] = IconSlot();
    for (int i = 0; i < 4; ++i) g_pearl[i] = PearlTex();
    for (int i = 0; i < 96; ++i) g_lbl[i] = LabelTex();                 // the menus' image labels
    g_elemTex = g_jobTex = g_wpnTex = 0; g_elemR = TexRetry(); g_jobR = TexRetry(); g_wpnR = TexRetry();
    g_gilTex = 0; g_gilR = TexRetry();
    g_netTex = 0; g_netR = TexRetry();
}
void npc_card_dispose() {
    if (g_cardIcon) release_texture(g_cardIcon);
    if (g_cardAlt.icon) release_texture(g_cardAlt.icon);
    for (int i = 0; i < 64; ++i) if (g_icons[i].tex) release_texture(g_icons[i].tex);
    if (g_elemTex) release_texture(g_elemTex);
    if (g_jobTex) release_texture(g_jobTex);
    if (g_wpnTex) release_texture(g_wpnTex);
    if (g_gilTex) release_texture(g_gilTex);
    if (g_netTex) { release_texture(g_netTex); g_netTex = 0; g_netR = TexRetry(); }
    if (g_fpsFile[0]) remove(g_fpsFile);   // at unload : Windower's FPS counter comes back at once
    for (int i = 0; i < 4; ++i) if (g_pearl[i].tex) release_texture(g_pearl[i].tex);
    for (int i = 0; i < 96; ++i) if (g_lbl[i].tex) release_texture(g_lbl[i].tex);
    npc_card_forget();
}

void npc_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativeNpc& N = native_npc();
    g_hit[2][2] = g_hit[3][2] = 0.0f;
    if (!N.query) InterlockedExchange(&g_npcWheel, 0);    // a notch is for THESE answers, never kept for the next
    native_npc_box(0.0f, 0.0f, 0.0f, 0.0f);               // published again below while the answers are drawn
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) {
        g_npcBubble.vis = g_npcAns.vis = 0.0f; g_npcBubble.wasOpen = g_npcAns.wasOpen = false; return;
    }
    static unsigned lastMs = 0;
    const unsigned now = GetTickCount();
    float dt = lastMs ? (float)(now - lastMs) / 1000.0f : 0.0f; lastMs = now; if (dt > 0.1f) dt = 0.1f;
    const Metrics k = metrics(f); const float S = k.S; const u32 dev = f.dev; Font* fo = f.font;

    static NativeNpc last;                             // fades out with its own text
    if (N.talk || N.query) last = N;
    // the client's own windows are back (an unreadable one) : AioHUD draws nothing -- the text is never shown twice
    const bool bubbleOn = !N.fail && (N.talk || N.query), ansOn = !N.fail && N.query && N.n > 0;
    const bool bubbleVis = block_ease(g_npcBubble, bubbleOn, now, dt), ansVis = block_ease(g_npcAns, ansOn, now, dt);
    if (!bubbleVis && !ansVis) return;

    // ---- the bubble's lines : the dialogue (when shown), then the question ----
    const char* L[6]; bool lead[6], q[6]; int nL = 0;
    if (last.talk) for (int i = 0; i < last.nLines && nL < 5; ++i) { L[nL] = last.line[i]; lead[nL] = last.lead[i]; q[nL] = false; ++nL; }
    if (last.query && last.question[0] && nL < 6) { L[nL] = last.question; lead[nL] = false; q[nL] = true; ++nL; }
    const float tz = snap(k.tz * 1.08f), lineH = snap(tz * 1.45f), pad = snap(7.0f * S) + k.bi;   // the bubble's edge -> text (+ the frame border)
    float wText = 0.0f;
    for (int i = 0; i < nL; ++i) { const float w = fo->measure(L[i], tz); if (w > wText) wText = w; }
    // the answers : the CLIENT's page -- its 3 rows from its own top (2026-11-17 : "la liste contient moins d'items dans
    // le menu du jeu") ; the client scrolls it, the rail says where it sits
    const int vis = last.n < 3 ? last.n : 3;
    g_npcView = last.top;
    if (g_npcView > last.n - vis) g_npcView = last.n - vis; if (g_npcView < 0) g_npcView = 0;
    RowSpec rows[3]; static char marked[3][80];
    for (int i = 0; i < vis; ++i) {
        const unsigned short* c = last.ctl[g_npcView + i];
        rows[i].label = last.choice[g_npcView + i]; rows[i].icon = IC_NONE; rows[i].sub = false; rows[i].off = false;
        rows[i].tint = (c[0] == 0xFEFE || (c[1] == 0xFEFE && (c[0] == 0xB9 || c[0] == 0x9C))) ? 0xFF9CE27Au : 0xFFF4F6FAu;   // the client : an answer carrying FEFE (live 2026-11-17 : every ITEM of a shop list, FEFE FEFF) green ; "Back." / plain ones white
        // a reward list's mark (the client : "(star)" or "(_)" , taken or not -- 2026-11-21) : 0xB9 the star, 0x9C the dash
        // in the text, as the client writes it ("une vraie etoile") : U+2605 from the wide-glyph face
        if (c[0] == 0xB9 || c[0] == 0x9C) { _snprintf(marked[i], sizeof(marked[i]), "%s %s", c[0] == 0xB9 ? "(\xE2\x98\x85)" : "(\xE2\x80\x95)", last.choice[g_npcView + i]); marked[i][79] = 0; rows[i].label = marked[i]; }
    }
    float aw = 0.0f, ah = 0.0f;
    if (last.query && vis > 0) block_size(f, k, rows, vis, aw, ah);
    // one width for both : the widest of the text, the answers, and a floor ; the screen's 70 % at most
    float bw = snap(wText + 2.0f * pad + 14.0f * S); if (aw > bw) bw = aw;
    if (bw < snap(320.0f * S)) bw = snap(320.0f * S); if (bw > f.screenW * 0.7f) bw = snap(f.screenW * 0.7f);
    const float bh = nL ? snap((float)nL * lineH + 2.0f * pad) : 0.0f;
    const float gap = snap(3.0f * S), H = bh + (ah > 0.0f ? (bh > 0.0f ? gap : 0.0f) + ah : 0.0f);
    float bx = 0.0f, by = 0.0f;
    if (!place_on_chat(bw, H, snap(4.0f * S), f.screenW, f.screenH, bx, by)) { bx = snap(20.0f * S); by = snap(f.screenH * 0.72f - H); }
    // the stack's top box (the bubble, else the answers) placed first : the card glues above it, the answers under it
    const int jBub = menu_place(f, __LINE__, bx, by, bw, bh > 0.0f ? bh : ah);
    // ---- the item card : the item the answer under the cursor points at, ABOVE the stack (else below it) ----
    if (N.query) card_load(dev, N.itemId); else if (!last.query) g_cardId = 0;
    const bool cardOn = !N.fail && N.query && N.itemId && g_cardOk && g_cardId == N.itemId;
    if (block_ease(g_npcCardB, cardOn, now, dt) && g_cardOk) {
        const float tO = ease_out(((float)(now - g_npcCardB.openMs) / 1000.0f) / 0.08f);
        card_draw(f, k, bx, bw, by, by + H, tO, g_npcCardB.vis * tO, true);
    }
    // the client's windows that open WITH the answers (a shop list's item description) : parked while AioHUD draws the
    // card, else brought back above this box (native_ui)
    if (N.query && !N.fail) native_npc_box(bx / f.screenW, by / f.screenH, bw / f.screenW, H / f.screenH, cardOn);

    // ---- the bubble ----
    if (bubbleVis && bh > 0.0f) {
        const float tO = ease_out(((float)(now - g_npcBubble.openMs) / 1000.0f) / 0.08f), A = g_npcBubble.vis * tO;
        const float y0 = snap(by + (1.0f - tO) * 3.0f * S);
        g_frameJoin = jBub;
        draw_themed_box(dev, f.skin, bx, y0, bw, bh, C.muBox, A, S);
        const bool waits = last.talk && !last.query;   // a page the player turns : a small bobbing chevron, bottom right
        if (waits) {
            const float cx = bx + bw - pad - 4.0f * S, cy = y0 + bh - pad * 0.9f + sinf(f.t * 5.0f) * 1.5f * S, c = 3.5f * S;
            tri(dev, cx - c, cy - c * 0.6f, cx + c, cy - c * 0.6f, cx, cy + c * 0.7f, with_alpha(0xE0FFDA8Au, A));
        }
        fo->begin(dev);
        for (int i = 0; i < nL; ++i) {
            const float x = snap(bx + pad), yc = snap(y0 + pad + (float)i * lineH + lineH * 0.5f);
            const u32 sh = with_alpha(0xC8000000u, A);
            if (q[i]) { fo->draw_lc(dev, x, yc, L[i], tz, with_alpha(0xFFF4F6FAu, A), sh, k.ow); continue; }   // the question : white, as the client
            const char* colon = lead[i] ? strstr(L[i], " : ") : 0;
            if (colon && colon - L[i] < 40) {                 // "Name : text" -> the speaker in gold
                char nm[48]; const int n = (int)(colon - L[i]); memcpy(nm, L[i], (size_t)n); nm[n] = 0;
                fo->draw_lc(dev, x, yc, nm, tz, with_alpha(0xFFFFDA8Au, A), sh, k.ow);
                fo->draw_lc(dev, snap(x + fo->measure(nm, tz)), yc, colon, tz, with_alpha(0xFFE8EEF6u, A), sh, k.ow);
            } else fo->draw_lc(dev, x, yc, L[i], tz, with_alpha(0xFFE8EEF6u, A), sh, k.ow);
        }
        if (bubbleOn) {
            g_hit[2][0] = bx / f.screenW; g_hit[2][1] = y0 / f.screenH; g_hit[2][2] = bw / f.screenW; g_hit[2][3] = bh / f.screenH;
            const MouseState* ms = f.mouse;
            if (waits && ms && ms->focused && ms->clicked && ms->x >= bx && ms->x < bx + bw && ms->y >= y0 && ms->y < y0 + bh) native_npc_next();
        }
    }

    // ---- the answers ----
    if (ansVis && ah > 0.0f) {
        const float tO = ease_out(((float)(now - g_npcAns.openMs) / 1000.0f) / 0.08f), A = g_npcAns.vis * tO;
        float ax = bx, ay = by + (bh > 0.0f ? bh + gap : 0.0f);
        const int jAns = bh > 0.0f ? menu_place(f, __LINE__, ax, ay, bw, ah) : jBub;   // under the bubble (glued, theme kit) ; alone : placed above
        ay = snap(ay + (1.0f - tO) * 3.0f * S);
        const int cur = (last.sel >= g_npcView && last.sel < g_npcView + vis) ? last.sel - g_npcView + 1 : 0;
        g_frameJoin = jAns;
        const int row = block_draw(f, k, g_npcAns, rows, vis, cur, last.queryFocused, ax, ay, bw, ah, A, dt);
        if (last.n > vis) {                              // where this page sits in all the answers : a thin rail
            const float tx = ax + bw - k.bi - 3.0f * S, ty = ay + k.bi + k.pad, th = ah - 2.0f * k.bi - 2.0f * k.pad;   // inside the frame border
            const float th2 = th * (float)vis / (float)last.n, ty2 = ty + th * (float)g_npcView / (float)last.n;
            rrect(dev, tx - 1.0f * S, ty, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
            rrect(dev, tx - 1.0f * S, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, A), with_alpha(0xC0FFDA8Au, A));
        }
        if (ansOn) {                                     // the live answers only (not while they fade, not in the fallback)
            g_hit[3][0] = ax / f.screenW; g_hit[3][1] = ay / f.screenH; g_hit[3][2] = bw / f.screenW; g_hit[3][3] = ah / f.screenH;
            // the WHEEL over the answers : one choice per notch (up = the previous), the client scrolling its page
            const long wh = InterlockedExchange(&g_npcWheel, 0);
            if (wh && N.queryFocused) {
                int to = N.sel - (int)wh; if (to < 0) to = 0; if (to > N.n - 1) to = N.n - 1;
                if (to != N.sel) native_npc_hover(to);
            }
            const int idx = row ? g_npcView + row - 1 : -1;
            if (row && row != g_npcAns.hoverRow && idx != N.sel) native_npc_hover(idx);
            g_npcAns.hoverRow = row;
            if (idx >= 0 && f.mouse && f.mouse->clicked) native_npc_pick(idx);
        } else { g_npcAns.hoverRow = 0; InterlockedExchange(&g_npcWheel, 0); }   // no notch saved for the next question
    }
}

// ======== the auto-translate picker (Tab in the input line), mirrored on AioHUD's input field ========
// The client opens `fep` at its own input line's caret ; that line docked in AioHUD's chat box is parked, and the
// picker with it (2026-11-17 : "je n'ai pas de menu"). Its page (7 rows, the client's own paging), drawn ON the
// caret, above the field : everything white as the client, a category with an arrow (validating lists its phrases),
// the greyed part (a name's origin) on the right ; the counter "3/44" on top. Keys stay the
// client's (Tab / Shift+Tab / Enter / Escape) ; the mouse hovers / picks, the wheel steps.
Block g_fepB;
void fep_draw(const Frame& f) {
    const NativeFep& F = native_fep();
    g_hit[4][2] = 0.0f;
    static unsigned lastMs = 0;
    const unsigned now = GetTickCount();
    float dt = lastMs ? (float)(now - lastMs) / 1000.0f : 0.0f; lastMs = now; if (dt > 0.1f) dt = 0.1f;
    float ix = 0, iy = 0, iw = 0, ih = 0, cx = 0, wx = 0;
    const bool field = f.font && f.screenW > 0.0f && f.screenH > 0.0f && chat_input_rect(ix, iy, iw, ih, cx, wx);
    const bool on = field && F.open && !F.fail && F.rows > 0;
    static NativeFep last;
    if (on) { last = F; native_fep_drawn(); }
    else InterlockedExchange(&g_fepWheel, 0);
    // STILL while it is open (2026-11-17 : "il bouge en fonction de la longueur du choix") : the client writes the
    // selected phrase into the line, the caret runs with it -> the x of the caret AT OPENING, and a width that only grows
    // (a category validated closes and reopens it in a frame or two : the same opening, not a new one)
    static bool wasOn = false; static float anchorX = 0.0f, keepW = 0.0f; static unsigned onMs = 0;
    if (on && !wasOn && now - onMs > 300u) { anchorX = wx; keepW = 0.0f; }   // the caret before it opened
    if (on) onMs = now;
    wasOn = on;
    if (!block_ease(g_fepB, on, now, dt) || !field) return;
    const Metrics k = metrics(f); const float S = k.S; Font* fo = f.font; const u32 dev = f.dev;

    RowSpec rows[7]; const int n = last.rows;
    for (int i = 0; i < n; ++i) {
        rows[i].label = last.row[i]; rows[i].icon = IC_NONE; rows[i].off = false;
        rows[i].sub = last.cat[i];
        rows[i].tint = 0xFFF4F6FAu;                    // white, as the client (2026-11-17) ; a category's arrow tells it apart
        rows[i].extra = last.sub[i][0] ? last.sub[i] : 0;
    }
    float bw = 0.0f, bh = 0.0f; block_size(f, k, rows, n, bw, bh);
    char cnt[64];
    if (last.prefix[0]) _snprintf(cnt, sizeof(cnt), "%s  %d/%d", last.prefix, last.sel + 1, last.count);
    else _snprintf(cnt, sizeof(cnt), "%d/%d", last.sel + 1, last.count);
    cnt[sizeof(cnt) - 1] = 0;
    const float cz = snap(k.tz * 0.85f), lh = snap(cz * 1.5f);
    { const float need = snap(fo->measure(cnt, cz) + 2.0f * k.pad + 8.0f * S); if (bw < need) bw = need; }
    if (bw < snap(170.0f * S)) bw = snap(170.0f * S);
    if (bw < keepW) bw = keepW; else keepW = bw;
    // on the caret, its text column level with it ; inside the field, inside the screen
    float bx = snap(anchorX + 2.0f * S);                 // right after the caret (2026-11-17)
    if (bx + bw > ix + iw) bx = snap(ix + iw - bw); if (bx < ix) bx = snap(ix);
    if (bx + bw > f.screenW) bx = snap(f.screenW - bw); if (bx < 0.0f) bx = 0.0f;
    float by = snap(iy - snap(4.0f * S) - bh);
    if (by - lh < 0.0f) by = snap(iy + ih + snap(4.0f * S) + lh);    // no room above : below the field
    const float tO = ease_out(((float)(now - g_fepB.openMs) / 1000.0f) / 0.08f), A = g_fepB.vis * tO;
    by = snap(by + (1.0f - tO) * 3.0f * S);

    const int cur = last.sel - last.top + 1;
    const int row = block_draw(f, k, g_fepB, rows, n, cur, last.focused, bx, by, bw, bh, A, dt);
    if (last.count > 7) {                                // where this page sits in the whole list : a thin rail
        const float tx = bx + bw - k.bi - 3.0f * S, ty = by + k.bi + k.pad, th = bh - 2.0f * k.bi - 2.0f * k.pad;   // inside the frame border
        const float th2 = th * (float)n / (float)last.count, ty2 = ty + th * (float)last.top / (float)last.count;
        dColorQuadState(dev);
        rrect(dev, tx - 1.0f * S, ty, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
        rrect(dev, tx - 1.0f * S, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, A), with_alpha(0xC0FFDA8Au, A));
    }
    // the counter (and the filter typed before Tab), on the block's top-right, as the client's header
    fo->begin(dev);
    { const float w = fo->measure(cnt, cz);
      fo->draw_lc(dev, snap(bx + bw - k.bi - k.pad - w), snap(by - lh * 0.5f), cnt, cz, with_alpha(0xFFB8C4D4u, A), with_alpha(0xC8000000u, A), k.ow); }

    if (!on) { g_fepB.hoverRow = 0; return; }
    g_hit[4][0] = bx / f.screenW; g_hit[4][1] = (by - lh) / f.screenH; g_hit[4][2] = bw / f.screenW; g_hit[4][3] = (bh + lh) / f.screenH;
    const long wh = InterlockedExchange(&g_fepWheel, 0);       // a notch up = the previous row (Shift+Tab), down = the next (Tab)
    if (wh && F.focused) { const int st = wh > 0 ? -1 : 1; for (int g = 0, m = wh > 0 ? (int)wh : -(int)wh; g < m && g < 7; ++g) native_fep_step(st); }
    const int idx = row ? last.top + row - 1 : -1;
    if (row && row != g_fepB.hoverRow && idx != F.sel) native_fep_hover(idx);
    g_fepB.hoverRow = row;
    if (idx >= 0 && f.mouse && f.mouse->clicked) native_fep_pick(idx);
}

// ======== the Game UI SAMPLE (config preview + Help) : the redrawn action menu with Magic's submenu open, on fixed
// rows, through the SAME block_draw as in play -- size, frame / theme, icons, and how a taller submenu grows all show.
// Its own Blocks : the live menus' easing is never touched. s = the screen-height scale ; Game UI's Menu size on top.
// draw = false only measures (outW / outH in px).
void nui_sample(const Frame& f, float cx, float cy, float s, bool draw, float* outW, float* outH) {
    if (!f.font) { if (outW) *outW = 0.0f; if (outH) *outH = 0.0f; return; }
    float sc = ui_config().muScale; if (!(sc >= 0.6f && sc <= 1.6f)) sc = 1.0f;
    const Metrics k = metrics_at(s * sc); const float S = k.S;
    static const unsigned short CODES[6] = { 1, 8, 7, 9, 19, 10 };   // Attack / Magic / Abilities / Items / Trade / Check
    RowSpec rows[6];
    for (int i = 0; i < 6; ++i) { const Cmd* c = cmd_of(CODES[i]); rows[i].label = c ? gtr(c->en, c->fr) : "?"; rows[i].icon = c ? c->icon : IC_NONE; rows[i].sub = c && c->sub; rows[i].off = false; }
    // beside it : a spell LIST (White Magic), so the spell pictures show ; one row dimmed (not enough MP)
    static const unsigned SAMPLE_SPELLS[7] = { 1, 2, 3, 43, 48, 57, 108 };   // Cure / Cure II / Cure III / Protect / Shell / Haste / Regen
    RowSpec srows[7]; char mps[7][8];
    for (int i = 0; i < 7; ++i) {
        unsigned mp; bool ws; srows[i].label = list_row_name(0, SAMPLE_SPELLS[i], mp, ws); srows[i].icon = IC_STAR; srows[i].sub = false; srows[i].off = i == 2;
        if (mp) { sprintf(mps[i], "%u", mp); srows[i].extra = mps[i]; }
        if (draw) srows[i].tex = list_icon(f, 0, SAMPLE_SPELLS[i]);
    }
    float bw, bh, sw, sh; block_size(f, k, rows, 6, bw, bh); block_size(f, k, srows, 7, sw, sh);
    if (sh < bh) sh = bh;
    const float gap = snap(3.0f * S), W = bw + gap + sw, H = sh > bh ? sh : bh;
    if (outW) *outW = W;
    if (outH) *outH = H;
    if (!draw) return;
    static Block pvMain, pvSub; static unsigned last = 0;
    const unsigned now = GetTickCount(); float dt = last ? (float)(now - last) / 1000.0f : 0.0f; last = now; if (dt > 0.1f) dt = 0.1f;
    const float x0 = snap(cx - W * 0.5f), top = snap(cy - H * 0.5f);
    const bool down = ui_config().muGrow == 1;                  // the taller submenu : tops level (down) or bottoms level (up)
    const float my = down ? top : snap(top + H - bh), sy = down ? top : snap(top + H - sh);
    block_draw(f, k, pvMain, rows, 6, 2, false, x0, my, bw, bh, 0.62f, dt);       // Magic picked : the menu steps back
    block_draw(f, k, pvSub, srows, 7, 1, true, snap(x0 + bw + gap), sy, sw, sh, 1.0f, dt);
}
void nui_help_fit(const Frame& f, float availW, float maxScale, float& outScale, float& outH) {
    float w = 0.0f, h = 0.0f; nui_sample(f, 0.0f, 0.0f, 1.0f, false, &w, &h);
    float sc = w > 1.0f ? availW / w : maxScale; if (sc > maxScale) sc = maxScale; if (sc < 0.5f) sc = 0.5f;
    outScale = sc; outH = h * sc;
}
void nui_help_box(const Frame& f, float cx, float cy, float s) { nui_sample(f, cx, cy, s, true, 0, 0); }

// ======== Status's STAT PANELS (`persona`, `level` ; Game UI -> NU_MAIN), where the client puts its own ========
// What the client's two panels show (the user's screenshot 2026-11-18), from native_persona_data() (the 0x061 mirror)
// and the live vitals (f.game->me) : name ; Lv main job ; Lv support job ; iLv / Su ; HP MP TP ; the seven attributes
// with what the gear adds ; then Master Level, Exemplar Points and the next level, with its bar.
namespace {
Block g_persB, g_lvlB; unsigned g_persMs = 0;
const char* const JOB_FULL[23] = { "", "Warrior", "Monk", "White Mage", "Black Mage", "Red Mage", "Thief", "Paladin", "Dark Knight",
    "Beastmaster", "Bard", "Ranger", "Samurai", "Ninja", "Dragoon", "Summoner", "Blue Mage", "Corsair", "Puppetmaster", "Dancer",
    "Scholar", "Geomancer", "Rune Fencer" };
void thousands(unsigned v, char* out) {      // 1628503 -> "1,628,503"
    char t[16]; sprintf(t, "%u", v); const int n = (int)strlen(t); int o = 0;
    for (int i = 0; i < n; ++i) { out[o++] = t[i]; if ((n - 1 - i) % 3 == 0 && i != n - 1) out[o++] = ','; }
    out[o] = 0;
}
}
// the Status panel's rest rect, last frame it was drawn (GetTickCount) : the Equipment screen's Current Gil hangs under it,
// its edges on the panel's (2026-11-27, "Current Gil devrait etre parfaitement aligne sous Status")
static float g_persRx = 0.0f, g_persRy = 0.0f, g_persRw = 0.0f, g_persRh = 0.0f; static unsigned g_persAtMs = 0;
void persona_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativePanel& PP = native_persona(); const NativePanel& PL = native_level();
    const PersonaMem& D = native_persona_data();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_persB.vis = g_lvlB.vis = 0.0f; g_persB.wasOpen = g_lvlB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_persMs ? (float)(now - g_persMs) / 1000.0f : 0.0f; g_persMs = now; if (dt > 0.1f) dt = 0.1f;
    static PersonaMem lastD; static NativePanel lastP, lastL;
    // Currencies 1 / 2 open IN PLACE of the stat panels : the client hides them then (the user, 2026-11-18)
    const bool curOn = native_currencies().open || native_unity_info().open || native_search().open || native_job_points().open || native_faith().open || native_celestite().open || native_merit_cat().open;
    const bool sheetUp = C.eqStyle == 1 && native_equip().open && !native_equip().setMode;   // the Equipment SHEET draws the stats itself
    const bool onP = PP.open && D.ok && !curOn && !sheetUp, onL = PL.open && D.ok && !curOn && !native_levmerit().open;   // Merit Points' box takes its place
    if (D.ok) lastD = D;
    if (onP) lastP = PP;
    if (onL) lastL = PL;
    const bool drawP = block_ease(g_persB, onP, now, dt) && lastD.ok && lastP.uiW > 0;
    const bool drawL = block_ease(g_lvlB, onL, now, dt) && lastD.ok && lastL.uiW > 0;
    if (!drawP && !drawL) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(5.0f * S) + k.bi;   // the box edge -> text (+ the frame border)
    float tz = k.tz, lh = 0.0f;
    const u32 dev = f.dev; Font* fo = f.font;
    const bool live = f.game && f.game->me.name[0];
    auto place = [&](const NativePanel& P, float w, float h, float& x, float& y) {
        const float sx = f.screenW / (float)P.uiW, sy = f.screenH / (float)P.uiH;
        x = snap((float)P.rx0 * sx); y = snap((float)P.ry0 * sy);
        if (x + w > f.screenW - 4.0f) x = snap(f.screenW - 4.0f - w); if (x < 4.0f) x = 4.0f;
        if (y + h > f.screenH - 4.0f) y = snap(f.screenH - 4.0f - h); if (y < 4.0f) y = 4.0f;
    };
    const u32 cLab = 0xFF93A6BEu, cVal = 0xFFE4EAF2u, cGold = 0xFFE8D9B0u;
    static const char* ATTR[7] = { "STR", "DEX", "VIT", "AGI", "INT", "MND", "CHR" };
    float persBottom = 0.0f, persX = 0.0f, persW = 0.0f;
    static float s_mlW = 0.0f; static unsigned s_mlMs = 0;   // the Master Level box's own width, last frame : the stats take it when wider (one width, 2026-11-28)
    if (drawP) {
        const PersonaMem& d = lastD;
        char l1[40], l2[40], l3[32], hpS[24], mpS[24], tpS[12], av[7][8], ad[7][8];
        sprintf(l1, "Lv%d %s", d.mlvl, d.mjob >= 1 && d.mjob <= 22 ? JOB_FULL[d.mjob] : "?");
        if (d.sjob >= 1 && d.sjob <= 22 && d.slvl) sprintf(l2, "Lv%d %s", d.slvl, JOB_FULL[d.sjob]); else l2[0] = 0;
        { const int il = d.ilvlNow > 99 ? d.ilvlNow : d.ilvl;   // the current one, as the client's Status (the maximum before)
          if (il > 99) { if (d.su) sprintf(l3, "iLv %d / Su%d", il, d.su); else sprintf(l3, "iLv %d", il); } else l3[0] = 0; }
        const int hp = live ? f.game->me.hp : (int)d.maxHp, mp = live ? f.game->me.mp : (int)d.maxMp, tp = live ? f.game->me.tp : 0;
        sprintf(hpS, "%d / %u", hp, d.maxHp); sprintf(mpS, "%d / %u", mp, d.maxMp); sprintf(tpS, "%d", tp);
        for (int a = 0; a < 7; ++a) { sprintf(av[a], "%u", (unsigned)d.base[a]); if (d.added[a]) sprintf(ad[a], "%+d", (int)d.added[a]); else ad[a][0] = 0; }
        const char* nm = live ? f.game->me.name : "";
        // THE EQUIPMENT SHEET'S STATS (2026-11-27, the uniform pass) : the same header (the name, iLv / Su at the right ; the
        // main job in blue, the sub job), the same HP / MP / TP gauges, the same attribute rows -- its text size, its pitch ;
        // sized by the content, at the client's place
        (void)tpS; (void)hpS; (void)mpS;
        // THE CLIENT'S RECT, exactly (2026-11-27) : the panels it opens beside / under (Profile, Job / Master Levels, Skills,
        // Merit Points ...) sit at THEIR places, flush -- a bigger Status covered them, or showed the client's own window under
        // it. The content fitted into it : the text a touch smaller when it must (as the client's)
        const float sxP = f.screenW / (float)lastP.uiW, syP = f.screenH / (float)lastP.uiH;
        const float cW = snap((float)(lastP.rx1 - lastP.rx0) * sxP), cH = snap((float)(lastP.ry1 - lastP.ry0) * syP);
        // the menus' text size, never shrunk to the client's rect (it was, down to 70 % : "Status, texte trop petit" at a
        // tester's menuscale 1.2) : the box grows instead, and menu_place keeps the neighbours off it
        const float lzz = k.tz;
        const float jz = snap(lzz * 0.9f), gaugeBlk = snap(lzz * 1.25f + 5.0f * S + 5.0f * S), attrStep = snap(lzz * 1.12f), headL = snap(lzz * 1.15f / 0.85f);
        char mj[48] = "", sj[48] = "";
        _snprintf(mj, sizeof(mj), "%s %d", d.mjob >= 1 && d.mjob <= 22 ? JOB_FULL[d.mjob] : "?", d.mlvl); mj[sizeof(mj) - 1] = 0;
        if (d.sjob >= 1 && d.sjob <= 22 && d.slvl) { _snprintf(sj, sizeof(sj), "/  %s %d", JOB_FULL[d.sjob], d.slvl); sj[sizeof(sj) - 1] = 0; }
        // THE CLIENT'S WIDTH (its rect) : the panels it opens beside (Profile, Job / Master Levels, Skills ...) sit at THEIR
        // places, flush -- a wider Status covered them / showed the client's own under it (2026-11-27). Four header lines then :
        // the name, the main job, the sub job, iLv / Su
        float w = cW - 2.0f * pad + 2.0f * k.bi;                              // the content width inside the client's rect
        { const float wn = fo->measure(nm, snap(lzz * 1.12f)); if (wn > w) w = wn;
          const float w2 = fo->measure(mj, jz); if (w2 > w) w = w2; const float w3 = fo->measure(sj, jz); if (w3 > w) w = w3; }
        { const float lw = fo->measure("MP", lzz) + 10.0f * S, wh = lw + fo->measure(hpS, lzz), wmp = lw + fo->measure(mpS, lzz);   // the gauge lines, full size
          if (wh > w) w = wh; if (wmp > w) w = wmp; }
        float bw = snap(w + 2.0f * pad); const float bh = snap(fmaxf(cH + 2.0f * k.bi, pad + 4.0f * headL * 0.85f + 6.0f * S + 3.0f * gaugeBlk + 6.0f * S + 7.0f * attrStep + pad));
        if (s_mlMs && now - s_mlMs < 300u && s_mlW > bw) bw = s_mlW;           // the Master Level box under it is wider : the same width
        float bx, by; place(lastP, bw, bh, bx, by);
        const int jm = menu_place(f, __LINE__, bx, by, bw, bh, nullptr, 0.0f, true);   // Status : the anchor
        persBottom = by + bh; persX = bx; persW = bw;          // its REST place : the Master Level box hangs from it (it slides on its own)
        g_persRx = bx; g_persRy = by; g_persRw = bw; g_persRh = bh; g_persAtMs = now;
        const float tO = ease_out(((float)(now - g_persB.openMs) / 1000.0f) / 0.08f);
        by = snap(by + (1.0f - tO) * 4.0f * S);
        const float A = g_persB.vis * tO;
        if (A > 0.0f) {
            g_frameJoin = jm;
            draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
            const u32 sh = with_alpha(0xC8000000u, A);
            const float L = bx + pad, R = bx + bw - pad;
            float y = by + pad;
            fo->begin(dev);
            {   const float hl = snap(headL * 0.85f);
                fo->draw_lc(dev, L, snap(y + hl * 0.5f), nm, snap(lzz * 1.12f), with_alpha(0xFFF4F6FAu, A), sh, k.ow);
                fo->draw_lc(dev, L, snap(y + hl * 1.5f), mj, jz, with_alpha(0xFF4FA8F0u, A), sh, k.ow);
                if (sj[0]) fo->draw_lc(dev, L, snap(y + hl * 2.5f), sj + 3, jz, with_alpha(0xFFE4EAF2u, A), sh, k.ow);   // (no "/  ")
                if (l3[0]) fo->draw_lc(dev, L, snap(y + hl * 3.5f), l3, jz, with_alpha(0xFFE4EAF2u, A), sh, k.ow);
                y = snap(y + 4.0f * hl + 3.0f * S);
                rrect(dev, L, y, R - L, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
                y = snap(y + 3.0f * S); }
            auto gauge = [&](const char* lab, int cur, unsigned mx, u32 c0, u32 c1, u32 vc2) {
                const float ty = snap(y + lzz * 0.55f);
                // "cur / max" : the max in the GAUGE's colour, the same size (the user 2026-11-29 : a grey, smaller max read
                // as disabled -- it is the maximum, not a footnote) ; the current one the brighter ; only the "/" grey
                char a2[16], m2[16]; sprintf(a2, "%d", cur); sprintf(m2, "%u", mx);
                fo->begin(dev);
                fo->draw_lc(dev, L, ty, lab, lzz, with_alpha(cLab, A), sh, k.ow);
                const float wm = fo->measure(m2, lzz), ws = fo->measure(" / ", lzz);
                fo->draw_lc(dev, snap(R - wm), ty, m2, lzz, with_alpha(c0, A), sh, k.ow);
                fo->draw_lc(dev, snap(R - wm - ws), ty, " / ", lzz, with_alpha(0xFF56627Au, A), sh, k.ow);
                fo->draw_lc(dev, snap(R - wm - ws - fo->measure(a2, lzz)), ty, a2, lzz, with_alpha(vc2, A), sh, k.ow);
                const float gy = snap(y + lzz * 1.3f), gh = snap(5.0f * S), r = gh * 0.5f;
                const float fr = mx ? fminf(1.0f, fmaxf(0.0f, (float)cur / (float)mx)) : 0.0f;
                cs(dev);
                rrect(dev, L, gy, R - L, gh, r, with_alpha(0xC0080C12u, A), with_alpha(0xC0141A22u, A));
                if (fr > 0.0f) { const float fw = snap(fmaxf(gh, (R - L) * fr));
                    rrect(dev, L, gy, fw, gh, r, with_alpha(c0, A), with_alpha(c1, A));
                    rrect_topcaps(dev, L + 1.0f, gy + 0.5f, fw - 2.0f, snap(gh * 0.45f), r - 0.5f, with_alpha(0x50FFFFFFu, A), with_alpha(0x00FFFFFFu, A)); }
                rrect_stroke(dev, L, gy, R - L, gh, r, with_alpha(0x40000000u, A), 1.0f);
                y = snap(y + gaugeBlk);
            };
            gauge("HP", hp, d.maxHp, 0xFF6ED36Au, 0xFF3E9E44u, 0xFFC8F4B4u);
            gauge("MP", mp, d.maxMp, 0xFF6AA8F0u, 0xFF3A6CC0u, 0xFFB8D4FFu);
            gauge("TP", tp, 3000u, 0xFFF0C850u, 0xFFB8901Cu, 0xFFFFE8A0u);
            y = snap(y + 6.0f * S);
            cs(dev);
            for (int a = 0; a < 7; ++a) if ((a & 1) == 0)
                rrect(dev, snap(L - 4.0f * S), snap(y + (float)a * attrStep), snap(R - L + 8.0f * S), attrStep, 3.0f * S, with_alpha(0x10FFFFFFu, A), with_alpha(0x0AFFFFFFu, A));
            fo->begin(dev);
            const float baseR = snap(L + (R - L) * 0.62f);
            for (int a = 0; a < 7; ++a) {
                const float cy = snap(y + (float)a * attrStep + attrStep * 0.5f);
                fo->draw_lc(dev, snap(L + 2.0f * S), cy, ATTR[a], lzz, with_alpha(cLab, A), sh, k.ow);
                draw_num_r(dev, fo, baseR, cy, av[a], lzz, with_alpha(cVal, A), sh, k.ow);   // tabular : the column lines up
                if (ad[a][0]) draw_num_r(dev, fo, R, cy, ad[a], lzz, with_alpha(d.added[a] > 0 ? 0xFF7CE07Cu : 0xFFFF7A6Au, A), sh, k.ow);
            }
        }
    }
    if (drawL) {
        const PersonaMem& d = lastD;
        char ml[24], ep[24], nx[24]; sprintf(ml, "M.Level %d", d.ml); thousands(d.epCur, ep); thousands(d.epNext, nx);
        const char* lEp = gtr("Exemplar Points", "Exemplar Points");
        const char* lNx = gtr("Next M.Level", "Prochain M.Level");
        float w = fo->measure(ml, tz);
        const float ws[4] = { fo->measure(lEp, tz), fo->measure(ep, tz), fo->measure(lNx, tz), fo->measure(nx, tz) };
        for (int i = 0; i < 4; ++i) if (ws[i] > w) w = ws[i];
        const float sx = f.screenW / (float)lastL.uiW, sy = f.screenH / (float)lastL.uiH;
        float bw = snap((float)(lastL.rx1 - lastL.rx0) * sx), bh = snap((float)(lastL.ry1 - lastL.ry0) * sy);
        if (bh < 60.0f * S) bh = snap(60.0f * S);
        bw += 2.0f * k.bi; bh += 2.0f * k.bi;                                  // the client's rect + the frame border
        lh = (bh - 2.0f * pad - 7.0f * S) / 5.0f;
        // the text sets the rows (2026-11-28, the uniform pass) : it used to be capped to the client's rows instead
        { const float lhTxt = snap(tz * 1.5f); if (lhTxt > lh) { lh = lhTxt; bh = snap(5.0f * lh + 2.0f * pad + 7.0f * S); } }
        w = fo->measure(ml, tz); { const float w2[4] = { fo->measure(lEp, tz), fo->measure(ep, tz), fo->measure(lNx, tz), fo->measure(nx, tz) }; for (int i = 0; i < 4; ++i) if (w2[i] > w) w = w2[i]; }
        if (w + 2.0f * pad > bw) bw = snap(w + 2.0f * pad);
        s_mlW = bw; s_mlMs = now;                                             // its own width : the stats above take it when wider
        if (persW > bw) bw = persW;                                           // the stats' width : the two edges line up
        float bx, by; place(lastL, bw, bh, bx, by);
        // with the stats shown : RIGHT UNDER them, their left edge (2026-11-20 : the client's rect put it at the bottom of
        // the screen, on the chat, far from the stats it belongs to)
        if (persBottom > 0.0f) { bx = persX; by = snap(persBottom + 3.0f * S); if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); }
        const int jm = menu_place(f, __LINE__, bx, by, bw, bh, nullptr, 0.0f, true);   // under the stats : part of the anchor
        const float tO = ease_out(((float)(now - g_lvlB.openMs) / 1000.0f) / 0.08f);
        by = snap(by + (1.0f - tO) * 4.0f * S);
        const float A = g_lvlB.vis * tO;
        if (A > 0.0f) {
            g_frameJoin = jm;
            draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
            const float y = by + pad;
            const float barY = snap(y + 5.0f * lh + 2.0f * S), barW = bw - 2.0f * pad;
            const float fr = d.epNext ? (float)d.epCur / (float)d.epNext : 0.0f;
            rrect(dev, bx + pad, barY, barW, 4.0f * S, 2.0f * S, with_alpha(0x40FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
            if (fr > 0.0f) rrect(dev, bx + pad, barY, snap(barW * (fr > 1.0f ? 1.0f : fr)), 4.0f * S, 2.0f * S, with_alpha(0xE0FF8C8Cu, A), with_alpha(0xC0D86A6Au, A));
            const u32 sh = with_alpha(0xC8000000u, A);
            fo->begin(dev);
            const char* t[5] = { ml, lEp, ep, lNx, nx };
            const u32 c[5] = { cGold, cLab, cVal, cLab, cVal };
            for (int i = 0; i < 5; ++i) {
                const float cy = snap(y + (float)i * lh + lh * 0.5f);
                const bool num = i == 2 || i == 4;
                const float tx = num ? snap(bx + bw - pad - fo->measure(t[i], tz)) : snap(bx + pad);
                fo->draw_lc(dev, tx, cy, t[i], tz, with_alpha(c[i], A), sh, k.ow);
            }
        }
    }
}

// ======== Status -> JOB LEVELS / MASTER LEVELS (Game UI -> NU_MAIN), where the client puts its own ========
// The client's layout (Ghidra 2026-11-18, the draws FUN_05489500 / FUN_0548DB10) : jobs 1..22 in id order, TWO
// columns filled row by row (WAR | MNK, WHM | BLM ...), the name then its value right-aligned ; the MAIN job gold, the
// SUPPORT job steel blue, the rest grey ; no header, no paging. Job Levels lists the UNLOCKED jobs, Master Levels the
// MASTERED ones (being listed is the mark). At the client's size : 252 wide, ((n + 1) / 2) * 14 + 22 high.
namespace { Block g_jobB; unsigned g_jobMs = 0; }
void jobs_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativePanel& JW = native_joblevel(); const NativePanel& MW = native_masterle();
    const NativeJobs& J = native_jobs();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_jobB.vis = 0.0f; g_jobB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_jobMs ? (float)(now - g_jobMs) / 1000.0f : 0.0f; g_jobMs = now; if (dt > 0.1f) dt = 0.1f;
    static NativeJobs lastJ; static NativePanel lastW; static bool lastMaster = false;
    const bool on = J.ok && (JW.open || MW.open);
    if (on) { lastJ = J; lastMaster = !JW.open && MW.open; lastW = lastMaster ? MW : JW; }
    if (!block_ease(g_jobB, on, now, dt) || !lastJ.ok || lastW.uiW <= 0) return;
    // the jobs listed
    int ids[22]; int n = 0;
    for (int j = 1; j <= 22; ++j) {
        const bool listed = lastMaster ? ((lastJ.mastered >> j) & 1u) != 0 : (((lastJ.unlocked >> j) & 1u) != 0 || j == lastJ.mjob);
        if (listed) ids[n++] = j;
    }
    if (!n) return;
    const Metrics k = metrics(f);
    const float S = k.S;
    const float sx = f.screenW / (float)lastW.uiW, sy = f.screenH / (float)lastW.uiH;
    const int rowsN = (n + 1) / 2;
    // THE TEXT SETS THE SIZE (2026-11-28, the uniform pass) : drawn at k.tz, the panel grows to the longest job name +
    // its value, the rows to the text ; never smaller than the client's rect (it used to cap the text to its 14 px rows).
    const float tz = k.tz, ip = snap(10.0f * S);
    float nameW = 0.0f; for (int i = 0; i < n; ++i) { const float w = f.font->measure(JOB_FULL[ids[i]], tz); if (w > nameW) nameW = w; }   // f.font checked above
    const float colNeed = snap(2.0f * ip + nameW + 12.0f * S + f.font->measure("000", tz)), colCli = snap(252.0f * sx) * 0.5f;
    const float vpad = snap(6.0f * S) + k.bi;
    const float lhCli = ((float)rowsN * 14.0f + 22.0f) * sy / (float)rowsN, lhTxt = snap(tz * 1.5f);
    const float lh = lhTxt > lhCli ? lhTxt : lhCli;
    float bw = snap(2.0f * (colNeed > colCli ? colNeed : colCli)) + 2.0f * k.bi, bh = snap((float)rowsN * lh) + 2.0f * vpad;
    float bx = snap((float)lastW.rx0 * sx), by = snap((float)lastW.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float tO = ease_out(((float)(now - g_jobB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_jobB.vis * tO; if (A <= 0.0f) return;
    const u32 dev = f.dev; Font* fo = f.font;
    g_frameJoin = jm;
    // an OPAQUE base : the client's Master Levels leaves its text drawn here though its window is parked (2026-11-27)
    rrect(dev, bx + 1.0f, by + 1.0f, bw - 2.0f, bh - 2.0f, snap(6.0f * S), with_alpha(0xFF0E131Au, A), with_alpha(0xFF0A0E14u, A));
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    // the column split : a hairline between the two columns
    rrect(dev, snap(bx + bw * 0.5f), by + vpad, 1.0f, bh - 2.0f * vpad, 0.0f, with_alpha(0x24C8D6EAu, A), with_alpha(0x24C8D6EAu, A));
    const u32 sh = with_alpha(0xC8000000u, A);
    fo->begin(dev);
    const float colW = (bw - 2.0f * k.bi) * 0.5f;   // the two columns, inside the frame border
    for (int i = 0; i < n; ++i) {
        const int j = ids[i], col = i & 1, row = i >> 1;
        const float cx = bx + k.bi + (float)col * colW, cy = snap(by + vpad + (float)row * lh + lh * 0.5f);
        const u32 nc = j == lastJ.mjob ? 0xFFE8C860u : j == lastJ.sjob ? 0xFF86AEE6u : 0xFFC9D3E0u;
        char v[8]; sprintf(v, "%d", lastMaster ? (int)lastJ.ml[j] : (int)lastJ.lvl[j]);
        fo->draw_lc(dev, snap(cx + ip), cy, JOB_FULL[j], tz, with_alpha(nc, A), sh, k.ow);
        fo->draw_lc(dev, snap(cx + colW - ip - fo->measure(v, tz)), cy, v, tz, with_alpha(j == lastJ.mjob ? 0xFFFFF1CCu : 0xFFE4EAF2u, A), sh, k.ow);
    }
}

// ======== Status -> COMBAT / MAGIC SKILLS (Game UI -> NU_MAIN), where the client puts its own ========
// The client's layout (Ghidra 2026-11-18, the draws FUN_05489980 / FUN_05489B80) : the skills of the range in id order,
// every one whose value is not exactly 0x8000, TWO columns row by row, the name then the level right-aligned -- BLUE
// when capped (bit 15), white otherwise ; no header, no pages ; 252 wide, ((n + 1) / 2) * 14 + 22 high.
namespace {
Block g_sklB; unsigned g_sklMs = 0;
const char* const SKILL_EN[48] = { "", "Hand-to-Hand", "Dagger", "Sword", "Great Sword", "Axe", "Great Axe", "Scythe", "Polearm",
    "Katana", "Great Katana", "Club", "Staff", "", "", "", "", "", "", "", "", "", "Automaton Melee", "Automaton Archery",
    "Automaton Magic", "Archery", "Marksmanship", "Throwing", "Guard", "Evasion", "Shield", "Parrying", "Divine Magic",
    "Healing Magic", "Enhancing Magic", "Enfeebling Magic", "Elemental Magic", "Dark Magic", "Summoning Magic", "Ninjutsu",
    "Singing", "String", "Wind", "Blue Magic", "Geomancy", "Handbell", "", "" };
}
void skills_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativePanel& BW = native_btlskill(); const NativePanel& MW = native_mgcskill();
    const NativeSkills& K = native_skills();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_sklB.vis = 0.0f; g_sklB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_sklMs ? (float)(now - g_sklMs) / 1000.0f : 0.0f; g_sklMs = now; if (dt > 0.1f) dt = 0.1f;
    static NativeSkills lastK; static NativePanel lastW; static bool lastMagic = false;
    const bool on = K.ok && (BW.open || MW.open);
    if (on) { lastK = K; lastMagic = !BW.open && MW.open; lastW = lastMagic ? MW : BW; }
    if (!block_ease(g_sklB, on, now, dt) || !lastK.ok || lastW.uiW <= 0) return;
    int ids[32]; int n = 0;
    const int lo = lastMagic ? 32 : 1, hi = lastMagic ? 47 : 31;
    for (int id = lo; id <= hi && n < 32; ++id) if (lastK.v[id] != 0x8000 && SKILL_EN[id][0]) ids[n++] = id;
    if (!n) return;
    const Metrics k = metrics(f);
    const float S = k.S;
    const float sx = f.screenW / (float)lastW.uiW, sy = f.screenH / (float)lastW.uiH;
    const int rowsN = (n + 1) / 2;
    // THE TEXT SETS THE SIZE (2026-11-28, the uniform pass, the user : "String Instrument ... ecrits tout petits") : the
    // panel was the client's rect (252 x rows*14), and the text was CAPPED to those 14 px rows and long names SHRUNK to
    // fit a column -- the one Status screen still below the menus' text size. Now every name is drawn at k.tz and the
    // panel grows to hold the longest name + its value ; never smaller than the client's own rect.
    const float tz = k.tz, ip = snap(10.0f * S);
    float nameW = 0.0f; for (int i = 0; i < n; ++i) { const float w = f.font->measure(SKILL_EN[ids[i]], tz); if (w > nameW) nameW = w; }   // f.font checked above
    const float colNeed = snap(2.0f * ip + nameW + 12.0f * S + f.font->measure("000", tz));
    const float colCli = snap(252.0f * sx) * 0.5f;
    const float colW0 = colNeed > colCli ? colNeed : colCli;
    const float vpad = snap(6.0f * S) + k.bi;
    const float lhCli = ((float)rowsN * 14.0f + 22.0f) * sy / (float)rowsN, lhTxt = snap(tz * 1.5f);
    const float lh = lhTxt > lhCli ? lhTxt : lhCli;
    const float bw = snap(2.0f * colW0) + 2.0f * k.bi, bh = snap((float)rowsN * lh) + 2.0f * vpad;
    float bx = snap((float)lastW.rx0 * sx), by = snap((float)lastW.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float tO = ease_out(((float)(now - g_sklB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_sklB.vis * tO; if (A <= 0.0f) return;
    const u32 dev = f.dev; Font* fo = f.font;
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    rrect(dev, snap(bx + bw * 0.5f), by + vpad, 1.0f, bh - 2.0f * vpad, 0.0f, with_alpha(0x24C8D6EAu, A), with_alpha(0x24C8D6EAu, A));
    const u32 sh = with_alpha(0xC8000000u, A);
    fo->begin(dev);
    const float colW = (bw - 2.0f * k.bi) * 0.5f;   // the two columns, inside the frame border
    for (int i = 0; i < n; ++i) {
        const int id = ids[i], col = i & 1, row = i >> 1;
        const float cx = bx + k.bi + (float)col * colW, cy = snap(by + vpad + (float)row * lh + lh * 0.5f);
        const bool capped = (lastK.v[id] & 0x8000) != 0;
        char v[8]; sprintf(v, "%d", (int)(lastK.v[id] & 0x7FFF));
        fo->draw_lc(dev, snap(cx + ip), cy, SKILL_EN[id], tz, with_alpha(0xFFC9D3E0u, A), sh, k.ow);   // the column fits the longest name
        fo->draw_lc(dev, snap(cx + colW - ip - fo->measure(v, tz)), cy, v, tz, with_alpha(capped ? 0xFF6FB4FFu : 0xFFF2F5FAu, A), sh, k.ow);
    }
}

// ======== Status -> CRAFTS (`trdskill`) and Merit Points' panel (`levmerit`) ; Game UI -> NU_MAIN ========
// Crafts (Ghidra 2026-11-18, FUN_05489D70) : ONE column, ids 48..62 in order, every word but 0xFFFF : the craft's
// name, its RANK (blue when capped) and "(level)" right-aligned. Rank names : Windower res/synth_ranks.lua (0..10) ;
// above that the client's own pictures are unknown, so the number. Merit Points' panel (FUN_0548B390) : two lines,
// Limit Points "lp/10000" and merits "n/max P" (blue at the max), right-aligned.
namespace {
Block g_trdB, g_lmB; unsigned g_trdMs = 0;
const char* const CRAFT_EN[10] = { "Fishing", "Woodworking", "Smithing", "Goldsmithing", "Clothcraft", "Leathercraft",
    "Bonecraft", "Alchemy", "Cooking", "Synergy" };
const char* const RANK_EN[11] = { "Amateur", "Recruit", "Initiate", "Novice", "Apprentice", "Journeyman", "Craftsman",
    "Artisan", "Adept", "Veteran", "Expert" };
}
void crafts_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_trdB.vis = g_lmB.vis = 0.0f; g_trdB.wasOpen = g_lmB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_trdMs ? (float)(now - g_trdMs) / 1000.0f : 0.0f; g_trdMs = now; if (dt > 0.1f) dt = 0.1f;
    const Metrics k = metrics(f);
    const float S = k.S, vpad = snap(6.0f * S) + k.bi, ip = snap(10.0f * S) + k.bi;   // the box edge -> text (+ the frame border)
    const u32 dev = f.dev; Font* fo = f.font;
    // ---- Crafts ----
    {
        const NativePanel& W = native_trdskill(); const NativeSkills& K = native_skills();
        static NativeSkills lastK; static NativePanel lastW;
        const bool on = K.ok && W.open;
        if (on) { lastK = K; lastW = W; }
        if (block_ease(g_trdB, on, now, dt) && lastK.ok && lastW.uiW > 0) {
            int ids[16]; int n = 0;
            for (int id = 48; id <= 57; ++id) if (lastK.v[id] != 0xFFFF) ids[n++] = id;
            if (n) {
                const float sx = f.screenW / (float)lastW.uiW, sy = f.screenH / (float)lastW.uiH;
                // THE TEXT SETS THE SIZE (2026-11-28, the uniform pass) : k.tz, the rows and the three columns grow to it ;
                // never smaller than the client's rect (the text used to be capped to its 14 px rows)
                const float tz = k.tz;
                float wN = 0.0f, wR = 0.0f, wL = 0.0f;
                for (int i = 0; i < n; ++i) {
                    const unsigned v = lastK.v[ids[i]]; const int rank = (int)(v & 0x1F), lvl = (int)((v >> 5) & 0x3FF);
                    char rk[16], lv[16]; if (rank <= 10) sprintf(rk, "%s", RANK_EN[rank]); else sprintf(rk, "Rank %d", rank); sprintf(lv, "(%d)", lvl);
                    float w = fo->measure(CRAFT_EN[ids[i] - 48], tz); if (w > wN) wN = w;
                    w = fo->measure(rk, tz); if (w > wR) wR = w;
                    w = fo->measure(lv, tz); if (w > wL) wL = w;
                }
                const float gap = snap(14.0f * S);
                const float rkCol = ip + wN + gap;                                                 // where the rank column starts, from the box edge
                const float need = snap(rkCol + wR + gap + wL + ip), cli = snap(252.0f * sx) + 2.0f * k.bi;
                const float bw = need > cli ? need : cli;
                const float lhCli = ((float)n * 14.0f + 22.0f) * sy / (float)n, lhTxt = snap(tz * 1.5f);
                const float lh = lhTxt > lhCli ? lhTxt : lhCli;
                const float bh = snap((float)n * lh) + 2.0f * vpad;
                const float rkX = need > cli ? rkCol : (bw - 2.0f * k.bi) * 0.44f + k.bi;          // the client's 44 % split when it is wide enough
                float bx = snap((float)lastW.rx0 * sx), by = snap((float)lastW.ry0 * sy);
                if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
                if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
                const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
                const float tO = ease_out(((float)(now - g_trdB.openMs) / 1000.0f) / 0.08f);
                by = snap(by + (1.0f - tO) * 4.0f * S);
                const float A = g_trdB.vis * tO;
                if (A > 0.0f) {
                    g_frameJoin = jm;
                    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
                    const u32 sh = with_alpha(0xC8000000u, A);
                    fo->begin(dev);
                    for (int i = 0; i < n; ++i) {
                        const unsigned v = lastK.v[ids[i]];
                        const int rank = (int)(v & 0x1F), lvl = (int)((v >> 5) & 0x3FF); const bool capped = (v & 0x8000) != 0;
                        char rk[16], lv[16]; if (rank <= 10) sprintf(rk, "%s", RANK_EN[rank]); else sprintf(rk, "Rank %d", rank);
                        sprintf(lv, "(%d)", lvl);
                        const float cy = snap(by + vpad + (float)i * lh + lh * 0.5f);
                        fo->draw_lc(dev, snap(bx + ip), cy, CRAFT_EN[ids[i] - 48], tz, with_alpha(0xFFC9D3E0u, A), sh, k.ow);
                        fo->draw_lc(dev, snap(bx + rkX), cy, rk, tz, with_alpha(capped ? 0xFF6FB4FFu : 0xFFF2F5FAu, A), sh, k.ow);
                        fo->draw_lc(dev, snap(bx + bw - ip - fo->measure(lv, tz)), cy, lv, tz, with_alpha(0xFFF2F5FAu, A), sh, k.ow);
                    }
                }
            }
        }
    }
    // ---- Merit Points' panel ----
    {
        const NativePanel& W = native_levmerit(); const NativeMerits& M = native_merits();
        static NativeMerits lastM; static NativePanel lastW;
        const bool on = M.ok && W.open && !native_merit_cat().open;      // Categories has its own
        if (on) { lastM = M; lastW = W; }
        if (block_ease(g_lmB, on, now, dt) && lastM.ok && lastW.uiW > 0) {
            const float sx = f.screenW / (float)lastW.uiW, sy = f.screenH / (float)lastW.uiH;
            // THE TEXT SETS THE SIZE (2026-11-28, the uniform pass) : k.tz, four rows of it ; never smaller than the client's rect
            const float tz = k.tz;
            char a[24], b[24]; sprintf(a, "%d/10000", lastM.lp); sprintf(b, "%d/%d P", lastM.merits, lastM.maxMerits);
            const char* t[4] = { gtr("Limit Points", "Limit Points"), a, gtr("Merit Points", "Points de m\xC3\xA9rite"), b };
            float wMax = 0.0f; for (int i = 0; i < 4; ++i) { const float w = fo->measure(t[i], tz); if (w > wMax) wMax = w; }
            const float cliW = snap((float)(lastW.rx1 - lastW.rx0) * sx) + 2.0f * k.bi, cliH = snap((float)(lastW.ry1 - lastW.ry0) * sy) + 2.0f * k.bi;
            const float needW = snap(2.0f * ip + wMax), lhTxt = snap(tz * 1.5f), lhCli = (cliH - 2.0f * vpad) / 4.0f;
            const float lh = lhTxt > lhCli ? lhTxt : lhCli;
            const float bw = needW > cliW ? needW : cliW, bh = snap(4.0f * lh) + 2.0f * vpad;
            float bx = snap((float)lastW.rx0 * sx), by = snap((float)lastW.ry0 * sy);
            // where the M.Level box was : right under the stats (2026-11-27 : at the client's place it covered the stats' bottom)
            if (g_persRw > 0.0f && GetTickCount() - g_persAtMs < 250u) { bx = g_persRx; by = snap(g_persRy + g_persRh + 3.0f * S); }
            if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
            if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
            const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
            const float tO = ease_out(((float)(now - g_lmB.openMs) / 1000.0f) / 0.08f);
            by = snap(by + (1.0f - tO) * 4.0f * S);
            const float A = g_lmB.vis * tO;
            if (A > 0.0f) {
                g_frameJoin = jm;
                draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
                const u32 sh = with_alpha(0xC8000000u, A);
                const bool full = lastM.maxMerits > 0 && lastM.merits >= lastM.maxMerits;
                fo->begin(dev);
                for (int i = 0; i < 4; ++i) {
                    const float cy = snap(by + vpad + (float)i * lh + lh * 0.5f);
                    const bool num = (i & 1) != 0;
                    const u32 c = !num ? 0xFF93A6BEu : (i == 3 && full) ? 0xFF6FB4FFu : 0xFFF2F5FAu;
                    fo->draw_lc(dev, num ? snap(bx + bw - ip - fo->measure(t[i], tz)) : snap(bx + ip), cy, t[i], tz, with_alpha(c, A), sh, k.ow);
                }
            }
        }
    }
}

// ======== Status -> CURRENCIES 1 / 2 (`evitem` mode 1 / 2 ; Game UI -> NU_MAIN) ========
// The client's list (Ghidra 2026-11-18) : 8 rows, the currency's name then its value right-aligned, the cursor row
// picked, every row always present ; while the server's answer is awaited the client draws an empty frame -- here a
// "..." row. In the menus' list style (capsules, the gold glass, the hand, the position rail), at the client's place.
// Status -> Currencies 1 / 2 : 99 / 97 rows the client pages 8 at a time. AioHUD's box is a SEARCHABLE list (the user,
// 2026-11-18 : "il y en a beaucoup, une boite plus moderne") : typing while the list has the focus filters it (the
// typed text highlighted in each name), Backspace edits, Esc clears (a second Esc closes the window, the client's).
// The client keeps its window (parked) and its cursor : arrows / numpad / gamepad still drive it, and the box scrolls
// to that cursor whenever it is on a shown row. Every row's value is in memory (cur_read : rows + r * 8).
namespace {
Block g_curB; unsigned g_curMs = 0;
char g_curQ[32] = { 0 };                 // the search text (ASCII) ; written by the key thread, read by the draw
volatile long g_curQn = 0;
volatile long g_curKeysOn = 0;           // the draw says the list has the focus (the key thread's gate)
bool g_curAte[256] = { false };          // a key whose press was the search's : its release is too
bool ci_find(const char* hay, const char* q, int qn, int& at) {   // case-insensitive substring
    if (qn <= 0) { at = -1; return true; }
    for (int i = 0; hay[i]; ++i) {
        int j = 0;
        while (j < qn && hay[i + j] && tolower((unsigned char)hay[i + j]) == tolower((unsigned char)q[j])) ++j;
        if (j == qn) { at = i; return true; }
    }
    return false;
}
}
bool currencies_key(int dik, unsigned ch, bool pressed, bool mod) {
    if (!pressed) { if (dik >= 0 && dik < 256 && g_curAte[dik]) { g_curAte[dik] = false; return true; } return false; }
    if (!g_curKeysOn || mod) return false;
    // the numpad (the game's cursor keys, NumLock on or off) and the arrows stay the game's
    if ((dik >= 0x47 && dik <= 0x53) || dik == 0x37 || dik == 0xB5 || dik == 0x9C || dik == 0xC8 || dik == 0xD0 || dik == 0xCB || dik == 0xCD) return false;
    long n = g_curQn;
    bool mine = false;
    if (dik == 0x0E) { if (n > 0) { g_curQ[--n] = 0; mine = true; } }                       // Backspace
    else if (dik == 0x01) { if (n > 0) { n = 0; g_curQ[0] = 0; mine = true; } }              // Esc : clears first
    else if (ch && ch < 127 && (isalnum((int)ch) || ch == '\'' || ch == '-' || ch == '.' || ch == '(' || ch == ')' || (ch == ' ' && n > 0))) {
        if (n < (long)sizeof(g_curQ) - 1) { g_curQ[n++] = (char)ch; g_curQ[n] = 0; }
        mine = true;
    }
    if (!mine) return false;
    g_curQn = n;
    if (dik >= 0 && dik < 256) g_curAte[dik] = true;
    return true;
}
void currencies_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativeCurrencies& N = native_currencies();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_curB.vis = 0.0f; g_curB.wasOpen = false; g_curKeysOn = 0; return; }
    const unsigned now = GetTickCount();
    float dt = g_curMs ? (float)(now - g_curMs) / 1000.0f : 0.0f; g_curMs = now; if (dt > 0.1f) dt = 0.1f;
    static NativeCurrencies last;
    static int lastMode = 0;
    if (N.open) last = N;
    if (!N.open || N.mode != lastMode) { g_curQn = 0; g_curQ[0] = 0; }      // a new list starts unfiltered
    if (N.open) lastMode = N.mode;
    g_curKeysOn = N.open && N.focused && N.loaded ? 1 : 0;
    if (!block_ease(g_curB, N.open, now, dt) || last.uiW <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S;
    Font* fo = f.font; const u32 dev = f.dev;
    const char* const* T = last.mode == 1 ? CURRENCY1_EN : CURRENCY2_EN;
    const int TN = last.mode == 1 ? CURRENCY1_N : CURRENCY2_N;
    char q[32]; int qn = (int)g_curQn; if (qn < 0) qn = 0; if (qn > 31) qn = 31;
    memcpy(q, g_curQ, (size_t)qn); q[qn] = 0;
    // the shown rows : every row whose name holds the search
    int idx[99], at[99], m = 0;
    if (last.loaded) for (int r = 0; r < last.n && r < 99; ++r) { int p = -1; if (ci_find(r < TN ? T[r] : "?", q, qn, p)) { idx[m] = r; at[m] = p; ++m; } }
    // the size : the widest name of both lists + its value, so nothing resizes as it pages or filters
    const float tz = k.tz, vz = k.tz * 0.95f;
    static float wAll = 0.0f, atS = 0.0f;
    if (atS != S) { atS = S; wAll = 0.0f; for (int t = 0; t < 2; ++t) for (int i = 0; i < (t ? CURRENCY2_N : CURRENCY1_N); ++i) { const float w = fo->measure(t ? CURRENCY2_EN[i] : CURRENCY1_EN[i], tz); if (w > wAll) wAll = w; } }
    const int V = 12;                                                         // rows shown at once
    const float pad = snap(7.0f * S) + k.bi, rowH = snap(k.capH * 0.92f), headH = snap(18.0f * S), fieldH = snap(k.capH * 1.05f);   // pad : + the frame border
    const float bw = snap(pad + 6.0f * S + wAll + 18.0f * S + fo->measure("9,999,999", vz) + 10.0f * S + pad);
    const float listY = headH + 6.0f * S + fieldH + 6.0f * S;
    const float bh = snap(pad + listY + (float)V * rowH + pad);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float tO = ease_out(((float)(now - g_curB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_curB.vis * tO; if (A <= 0.0f) return;
    // the scroll : follows the client's cursor when it is on a shown row ; back to the top when the search changes
    static int scroll = 0, lastQn = -1; static char lastQ[32] = { 0 };
    if (qn != lastQn || strcmp(q, lastQ)) { scroll = 0; lastQn = qn; strcpy(lastQ, q); }
    int curPos = -1;
    for (int i = 0; i < m; ++i) if (idx[i] == last.cursor) { curPos = i; break; }
    if (curPos >= 0) { if (curPos < scroll) scroll = curPos; if (curPos >= scroll + V) scroll = curPos - V + 1; }
    if (scroll > m - V) scroll = m - V; if (scroll < 0) scroll = 0;
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, W = bw - 2.0f * pad;
    // the header : the list's name, how many rows the search keeps ; a hairline under it
    const float hy = snap(by + pad + headH * 0.5f);
    rrect(dev, L, snap(by + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    // the search field : a capsule, a magnifier, the text and its caret (or the hint)
    const float fy = snap(by + pad + headH + 6.0f * S), fr = fieldH * 0.5f, fcy = fy + fr;
    const bool typing = qn > 0;
    rrect(dev, L, fy, W, fieldH, fr, with_alpha(0x8A0A0F18u, A), with_alpha(0x8A141C2Au, A));
    rrect_stroke(dev, L, fy, W, fieldH, fr, with_alpha(typing ? 0xB0FFDA8Au : 0x40C8D6EAu, A), 1.0f);
    const float mgx = L + fr + 2.0f * S, mgr = 4.2f * S;
    const u32 mgc = with_alpha(typing ? 0xFFFFDA8Au : 0xFF93A6BEu, A);
    rrect_stroke(dev, mgx - mgr, fcy - mgr - 1.0f * S, 2.0f * mgr, 2.0f * mgr, mgr, mgc, 1.4f * S);
    seg_soft(dev, mgx + mgr * 0.7f, fcy + mgr * 0.7f - 1.0f * S, mgx + mgr * 1.6f, fcy + mgr * 1.6f - 1.0f * S, 2.2f * S, mgc);
    const float tx0 = snap(mgx + mgr + 8.0f * S);
    if (typing && last.focused && ((now / 530u) & 1u) == 0u) {               // the caret
        const float cxp = snap(tx0 + fo->measure(q, tz) + 1.0f * S);
        rrect(dev, cxp, snap(fcy - tz * 0.55f), snap(1.2f * S), snap(tz * 1.1f), 0.0f, with_alpha(0xFFFFDA8Au, A), with_alpha(0xFFFFDA8Au, A));
    }
    // the rows : zebra bands, the search's text lit in each name, the client's cursor in the party glass
    const float ly = snap(by + pad + listY);
    const int shown = m - scroll < V ? m - scroll : V;
    for (int i = 0; i < shown; ++i) {
        const float y = snap(ly + (float)i * rowH);
        if (((scroll + i) & 1) == 0) rrect(dev, L, y, W, rowH, 3.0f * S, with_alpha(0x18FFFFFFu, A), with_alpha(0x10FFFFFFu, A));
        if (typing && at[scroll + i] >= 0) {
            char pre[64]; const char* nm = idx[scroll + i] < TN ? T[idx[scroll + i]] : "?";
            int pn = at[scroll + i]; if (pn > 63) pn = 63; memcpy(pre, nm, (size_t)pn); pre[pn] = 0;
            char hit[32]; memcpy(hit, nm + at[scroll + i], (size_t)qn); hit[qn] = 0;
            const float hx = snap(L + 6.0f * S + fo->measure(pre, tz)), hw = snap(fo->measure(hit, tz));
            rrect(dev, hx - 1.0f * S, snap(y + 2.0f * S), hw + 2.0f * S, rowH - 4.0f * S, 2.5f * S, with_alpha(0x50FFDA8Au, A), with_alpha(0x38E8B860u, A));
        }
    }
    const int curRow = curPos >= scroll && curPos < scroll + V ? curPos - scroll : -1;
    if (curRow >= 0) {
        const float targetY = ly + (float)curRow * rowH;
        if (g_curB.curY < 0.0f) g_curB.curY = targetY;
        g_curB.curY += (targetY - g_curB.curY) * (1.0f - expf(-dt * 30.0f));
        if (fabsf(targetY - g_curB.curY) < 0.3f) g_curB.curY = targetY;
        const float y = snap(g_curB.curY), r = rowH * 0.5f;
        rrect_clip_begin(dev, L, y, W, rowH, r);
        party_selframe(dev, L, y, W, rowH, f.t, A, 0);
        rrect_clip_end(dev);
        rrect_stroke(dev, L, y, W, rowH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
    } else g_curB.curY = -1.0f;
    if (m > V) {                                                              // where the shown rows sit : a thin rail
        const float rx = bx + bw - k.bi - (pad - k.bi) * 0.5f - 1.0f * S, th = (float)V * rowH;   // in the right margin, inside the frame border
        const float th2 = th * (float)V / (float)m, ty2 = ly + th * (float)scroll / (float)m;
        rrect(dev, rx, ly, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
        rrect(dev, rx, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, A), with_alpha(0xC0FFDA8Au, A));
    }
    if (curRow >= 0 && last.focused) {                                        // AioHUD's hand, left of the box
        const float hand = snap(k.tz * 1.75f), cy = g_curB.curY + rowH * 0.5f;
        const float hx = bx - hand * 0.35f + party_cursor_bob(f.t, hand);
        if (g_handTex) menu_hand(dev, g_handTex, hx, cy, hand, 0);
    }
    // the text, in one pass
    const u32 sh = with_alpha(0xC8000000u, A);
    fo->begin(dev);
    panel_title(fo, dev, L, hy, last.mode == 1 ? "Currencies" : "Currencies 2", tz, A, sh, k.ow);
    {
        char cnt[32];
        if (!last.loaded) strcpy(cnt, "...");
        else if (typing) sprintf(cnt, "%d / %d", m, last.n); else sprintf(cnt, "%d", last.n);
        fo->draw_lc(dev, snap(L + W - fo->measure(cnt, tz * 0.85f)), hy, cnt, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
    }
    if (typing) fo->draw_lc(dev, tx0, snap(fcy), q, tz, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
    else fo->draw_lc(dev, tx0, snap(fcy), gtr("Type to search...", "Tapez pour chercher..."), tz, with_alpha(0x9093A6BEu, A), sh, k.ow);
    if (!last.loaded) fo->draw_lc(dev, snap(L + (W - fo->measure("...", tz)) * 0.5f), snap(ly + rowH * 0.5f), "...", tz, with_alpha(0xFFC9D3E0u, A), sh, k.ow);
    else if (m == 0) { const char* no = gtr("No match", "Aucun r\xC3\xA9sultat"); fo->draw_lc(dev, snap(L + (W - fo->measure(no, tz)) * 0.5f), snap(ly + rowH * 0.5f), no, tz, with_alpha(0xFF93A6BEu, A), sh, k.ow); }
    for (int i = 0; i < shown; ++i) {
        const int r = idx[scroll + i];
        const float cy = snap(ly + (float)i * rowH + rowH * 0.5f);
        const bool on = i == curRow;
        const int v = last.all[r] < 0 ? 0 : last.all[r];
        char val[16]; thousands((unsigned)v, val);
        fo->draw_lc(dev, snap(L + 6.0f * S), cy, r < TN ? T[r] : "?", tz, with_alpha(on ? 0xFFFFFFFFu : 0xFFC9D3E0u, A), sh, k.ow);
        const u32 vc = v == 0 ? 0xFF6E7C8Eu : (on ? 0xFFFFF1CCu : 0xFFE8D9B0u);
        fo->draw_lc(dev, snap(L + W - 8.0f * S - fo->measure(val, vz)), cy, val, vz, with_alpha(vc, A), sh, k.ow);
    }
}

// Status -> Unity -> Unity Info (quest00 mode 1) : the client's five lines, then its chat setting's two rows (Active /
// Inactive -- the client's entries 1 / 2, driven through it : hover, click, keys). In place of the stat panels, as the
// client puts it. Data : native_unity_info (docs/notes/unity-info-re-2026-11-18.md).
namespace {
Block g_uiB; unsigned g_uiMs = 0;
// the leaders' names : d_msg cat 0xC #402 + id (ROM/165/77.DAT)
const char* const LEADER[12] = { "None", "Pieuje", "Ayame", "Invincible Shield", "Apururu", "Maat", "Aldo",
                                 "Jakoh Wahcondalo", "Naja Salaheem", "Flaviria", "Yoran-Oran", "Sylvie" };
}
void unityinfo_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativeUnityInfo& U = native_unity_info();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_uiB.vis = 0.0f; g_uiB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_uiMs ? (float)(now - g_uiMs) / 1000.0f : 0.0f; g_uiMs = now; if (dt > 0.1f) dt = 0.1f;
    static NativeUnityInfo last;
    const bool on = U.open && !native_unity_rank().open;                 // Ranking Results covers Ranking Info
    if (on) last = U;
    if (!block_ease(g_uiB, on, now, dt) || last.uiW <= 0 || last.rows.n != 2) return;
    const bool info = last.mode == 1;                                    // 2 : Ranking Info, its title and two rows only
    const Metrics k = no_icons(metrics(f));   // the main menu's chain : no icons
    const float S = k.S;
    Font* fo = f.font; const u32 dev = f.dev;
    const char* lab[5] = { gtr("Current Unity:", "Unity actuelle :"), gtr("Ranking Results:", "Classement :"),
                           gtr("Partial Ranking Results:", "Classement partiel :"), gtr("Personal Evaluation:", "\xC3\x89valuation personnelle :"),
                           gtr("Partial Personal Evaluation:", "\xC3\x89valuation personnelle partielle :") };
    const char* title = info ? gtr("Unity Information", "Informations Unity") : gtr("Ranking Information", "Classements");
    const char* chatL = gtr("Unity chat settings:", "Chat Unity :");
    char rk[2][8], pt[4][16];
    for (int i = 0; i < 2; ++i) { if (last.rank[i]) { sprintf(rk[i], "%d", last.rank[i]); sprintf(pt[i], "%dpt", last.pts[i]); } else { strcpy(rk[i], "--"); pt[i][0] = 0; } }
    sprintf(pt[2], "%dpt", last.personal); sprintf(pt[3], "%dpt", last.partial);
    const char* name = LEADER[last.unity >= 0 && last.unity <= 11 ? last.unity : 0];
    // the chat rows : the client's entries, the setting chosen marked
    RowSpec rows[2] = {}; int cur = 0;
    for (int i = 0; i < 2; ++i) {
        const int e = last.rows.entry[i];
        // the client's mark goes in the icon's slot (Menus -> icons on) ; without icons, a few spaces make its room
        rows[i].label = !info ? (e == 1 ? gtr("Ranking Results", "Classement") : gtr("Partial Ranking Results", "Classement partiel"))
                      : k.icons ? (e == 1 ? gtr("Active", "Actif") : gtr("Inactive", "Inactif"))
                                : (e == 1 ? gtr("     Active", "     Actif") : gtr("     Inactive", "     Inactif")); rows[i].icon = IC_NONE; rows[i].sub = false; rows[i].off = false;
        if (e == last.rows.cursor) cur = i + 1;
    }
    // the size : the labels' column, the values ; the rows' own width ; never under the client's
    const float tz = k.tz, lh = snap(k.capH * 0.92f), pad = k.pad;
    float labW = 0.0f; for (int i = 0; i < 5; ++i) { const float w = fo->measure(lab[i], tz); if (w > labW) labW = w; }
    float valW = fo->measure(name, tz); { const float w = fo->measure("99", tz) + 16.0f * S + fo->measure("999999pt", tz); if (w > valW) valW = w; }
    float bw = (info ? snap(k.gutter + labW + 14.0f * S + valW + k.capPadR + pad) : snap(k.gutter + fo->measure(title, tz) + k.capPadR + pad)) + 2.0f * k.bi;   // + the frame border
    { float rw, rh; block_size(f, k, rows, 2, rw, rh); if (rw > bw) bw = rw; }
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    { const float nW = snap((float)(last.rx1 - last.rx0) * sx * 0.85f) + 2.0f * k.bi; if (nW > bw) bw = nW; }
    const float inTop = info ? snap(pad + lh + 4.0f * S + 5.0f * lh + 4.0f * S + lh)   // title, 5 lines, "Unity chat settings:"
                             : snap(pad + lh + 4.0f * S);                            // title
    const float bh = snap(inTop + 2.0f * k.capH + k.gap + 2.0f * k.pad) + 2.0f * k.bi;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float tO = ease_out(((float)(now - g_uiB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_uiB.vis * tO; if (A <= 0.0f) return;
    g_uiB.inTop = inTop;
    g_frameJoin = jm;
    const int row = block_draw(f, k, g_uiB, rows, 2, cur, last.focused, bx, by, bw, bh, A, dt);
    if (U.open) {                                         // the mouse : hover moves the client's cursor, a click validates
        g_hit[9][0] = bx / f.screenW; g_hit[9][1] = by / f.screenH; g_hit[9][2] = bw / f.screenW; g_hit[9][3] = bh / f.screenH;
        const int ent = (row >= 1 && row <= 2) ? last.rows.entry[row - 1] : 0;
        if (ent && row != g_uiB.hoverRow && ent != U.rows.cursor) native_unity_info_hover(ent);
        g_uiB.hoverRow = row;
        if (ent && f.mouse && f.mouse->clicked) native_unity_info_pick(ent);
    } else g_uiB.hoverRow = 0;
    // the client's mark, left of each label : the setting chosen gets its yellow bubble with a fluo-green "!", the other
    // a small grey bullet (the user's reading of the client's sprites, 2026-11-18)
    for (int i = 0; i < 2 && info; ++i) {
        const bool chosen = (last.rows.entry[i] == 1) == (last.chat == 1);
        const float cy = snap(g_uiB.rowY0 + (float)i * g_uiB.rowStep + k.capH * 0.5f);
        const float cx = k.icons ? snap(g_uiB.capX + k.capPadL + k.icZ * 0.5f)                // over the slot's default bullet
                                 : snap(g_uiB.capX + k.capPadL + fo->measure("     ", tz) * 0.45f);
        if (chosen) {
            const float r = snap(k.capH * 0.34f);
            tri(dev, cx - r * 0.55f, cy + r * 0.55f, cx - r * 0.05f, cy + r * 0.85f, cx - r * 1.05f, cy + r * 1.15f, with_alpha(0xFFE8C238u, A));   // the tail
            disc(dev, cx, cy, r, with_alpha(0xFFF2D24Au, A));
            disc(dev, cx - r * 0.3f, cy - r * 0.35f, r * 0.35f, with_alpha(0x70FFFFFFu, A));                                                       // its sheen
            const u32 g = with_alpha(0xFF6CFF3Au, A);
            rrect(dev, snap(cx - 0.9f * S), snap(cy - r * 0.62f), snap(1.8f * S), snap(r * 0.78f), 0.9f * S, g, g);                                // "!"
            disc(dev, cx, cy + r * 0.45f, 1.1f * S, g);
        } else {                                                     // a metal-grey ball : a dark rim, the body, a sheen
            const float r = snap(k.capH * 0.2f);
            disc(dev, cx, cy, r + 0.8f * S, with_alpha(0xFF4A525Cu, A));
            disc(dev, cx, cy, r, with_alpha(0xFFA8B2BEu, A));
            disc(dev, cx - r * 0.3f, cy - r * 0.32f, r * 0.42f, with_alpha(0xC0F4F8FCu, A));
        }
    }
    // the info band : the title and its hairline, the five lines (or the client's wait), the chat setting's caption
    const float L = snap(bx + k.bi + k.gutter), Rr = snap(bx + bw - k.bi - k.capPadR - pad), X = snap(L + labW + 14.0f * S);   // inside the frame border
    const float ty = snap(by + k.bi + pad + lh * 0.5f);
    rrect(dev, L, snap(by + k.bi + pad + lh + 1.0f * S), Rr - L, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    const u32 sh = with_alpha(0xC8000000u, A), cl = with_alpha(0xFF93A6BEu, A), cv = with_alpha(0xFFE4EAF2u, A), cg = with_alpha(0xFFE8D9B0u, A);
    fo->begin(dev);
    fo->draw_lc(dev, L, ty, title, tz * 0.95f, cg, sh, k.ow);
    const float y0 = by + k.bi + pad + lh + 4.0f * S;
    auto rowC = [&](int i) { return snap(y0 + (float)i * lh + lh * 0.5f); };
    if (!info) {}
    else if (last.loading) {
        fo->draw_lc(dev, L, rowC(1), gtr("Preparing data.", "Pr\xC3\xA9paration des donn\xC3\xA9""es."), tz, cv, sh, k.ow);
        fo->draw_lc(dev, L, rowC(2), gtr("Please wait a moment.", "Un instant, s'il vous pla\xC3\xAEt."), tz, cl, sh, k.ow);
    } else {
        for (int i = 0; i < 5; ++i) fo->draw_lc(dev, L, rowC(i), lab[i], tz, cl, sh, k.ow);
        fo->draw_lc(dev, X, rowC(0), name, tz, cg, sh, k.ow);
        for (int i = 0; i < 2; ++i) {
            fo->draw_lc(dev, X, rowC(1 + i), rk[i], tz, with_alpha(last.rank[i] == 1 ? 0xFFFFDA8Au : 0xFFE4EAF2u, A), sh, k.ow);
            if (pt[i][0]) fo->draw_lc(dev, snap(Rr - fo->measure(pt[i], tz)), rowC(1 + i), pt[i], tz, cv, sh, k.ow);
        }
        for (int i = 2; i < 4; ++i) fo->draw_lc(dev, snap(Rr - fo->measure(pt[i], tz)), rowC(1 + i), pt[i], tz, cv, sh, k.ow);
    }
    if (info) fo->draw_lc(dev, L, snap(y0 + 5.0f * lh + 4.0f * S + lh * 0.5f), chatL, tz, cl, sh, k.ow);
}

// Ranking Info -> Ranking Results / Partial Ranking Results (quest01) : the 11 Unities, rank / leader / points, the
// player's own in gold, the client's cursor in the party glass. Where the client puts its list.
namespace { Block g_urB; unsigned g_urMs = 0; }
void unityrank_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativeUnityRank& K = native_unity_rank();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_urB.vis = 0.0f; g_urB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_urMs ? (float)(now - g_urMs) / 1000.0f : 0.0f; g_urMs = now; if (dt > 0.1f) dt = 0.1f;
    static NativeUnityRank last;
    if (K.open) last = K;
    if (!block_ease(g_urB, K.open, now, dt) || last.uiW <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi;   // the box edge -> content (+ the frame border)
    Font* fo = f.font; const u32 dev = f.dev;
    const int mine = native_unity_info().unity;
    const char* title = last.list ? gtr("Partial Ranking Results", "Classement partiel") : gtr("Ranking Results", "Classement");
    const float tz = k.tz, rowH = snap(k.capH * 0.92f), headH = snap(18.0f * S);
    float nameW = 0.0f; for (int i = 1; i <= 11; ++i) { const float w = fo->measure(LEADER[i], tz); if (w > nameW) nameW = w; }
    const float rankW = fo->measure("10", tz), ptW = fo->measure("999999pt", tz);
    float bw = snap(pad + 8.0f * S + rankW + 16.0f * S + nameW + 24.0f * S + ptW + 8.0f * S + pad);
    const int V = 11;
    const float listY = headH + 6.0f * S;
    const float bh = snap(pad + listY + (float)V * rowH + pad);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    { const float nW = snap((float)(last.rx1 - last.rx0) * sx * 0.85f) + 2.0f * k.bi; if (nW > bw) bw = nW; }
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float tO = ease_out(((float)(now - g_urB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_urB.vis * tO; if (A <= 0.0f) return;
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, W = bw - 2.0f * pad, ly = snap(by + pad + listY);
    const float hy = snap(by + pad + headH * 0.5f);
    rrect(dev, L, snap(by + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    const int n = last.loading ? 0 : last.n;
    for (int i = 0; i < n; ++i) {
        const float y = snap(ly + (float)i * rowH);
        if ((i & 1) == 0) rrect(dev, L, y, W, rowH, 3.0f * S, with_alpha(0x18FFFFFFu, A), with_alpha(0x10FFFFFFu, A));
        if (last.id[i] == mine) rrect_stroke(dev, L, y, W, rowH, rowH * 0.5f, with_alpha(0x60FFDA8Au, A), 1.0f);
    }
    const int cr = last.cursor >= 0 && last.cursor < n ? last.cursor : -1;
    if (cr >= 0) {
        const float targetY = ly + (float)cr * rowH;
        if (g_urB.curY < 0.0f) g_urB.curY = targetY;
        g_urB.curY += (targetY - g_urB.curY) * (1.0f - expf(-dt * 30.0f));
        if (fabsf(targetY - g_urB.curY) < 0.3f) g_urB.curY = targetY;
        const float y = snap(g_urB.curY), r = rowH * 0.5f;
        rrect_clip_begin(dev, L, y, W, rowH, r);
        party_selframe(dev, L, y, W, rowH, f.t, A, 0);
        rrect_clip_end(dev);
        rrect_stroke(dev, L, y, W, rowH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
        if (last.focused) {
            const float hand = snap(k.tz * 1.75f), cy = g_urB.curY + rowH * 0.5f;
            const float hx = bx - hand * 0.35f + party_cursor_bob(f.t, hand);
            if (g_handTex) menu_hand(dev, g_handTex, hx, cy, hand, 0);
        }
    } else g_urB.curY = -1.0f;
    const u32 sh = with_alpha(0xC8000000u, A);
    fo->begin(dev);
    panel_title(fo, dev, L, hy, title, tz, A, sh, k.ow);
    if (last.loading) {
        const char* w = gtr("Preparing data.", "Pr\xC3\xA9paration des donn\xC3\xA9""es.");
        fo->draw_lc(dev, snap(L + (W - fo->measure(w, tz)) * 0.5f), snap(ly + rowH * 0.5f), w, tz, with_alpha(0xFFC9D3E0u, A), sh, k.ow);
    }
    const float rx = snap(L + 8.0f * S + rankW), nx = snap(rx + 16.0f * S);
    for (int i = 0; i < n; ++i) {
        const float cy = snap(ly + (float)i * rowH + rowH * 0.5f);
        const bool me = last.id[i] == mine, on = i == cr;
        char rk[8], pt[16]; sprintf(rk, "%d", last.rank[i]); sprintf(pt, "%dpt", last.score[i]);
        const u32 c = me ? 0xFFFFDA8Au : (on ? 0xFFFFFFFFu : 0xFFC9D3E0u);
        fo->draw_lc(dev, snap(rx - fo->measure(rk, tz)), cy, rk, tz, with_alpha(last.rank[i] <= 3 ? 0xFFE8D9B0u : 0xFF93A6BEu, A), sh, k.ow);
        fo->draw_lc(dev, nx, cy, LEADER[last.id[i] >= 1 && last.id[i] <= 11 ? last.id[i] : 0], tz, with_alpha(c, A), sh, k.ow);
        fo->draw_lc(dev, snap(L + W - 8.0f * S - fo->measure(pt, tz)), cy, pt, tz, with_alpha(me ? 0xFFFFF1CCu : 0xFFE4EAF2u, A), sh, k.ow);
    }
}

// Status -> Unity -> Unity Lists : the Unity to list (arealist mode 4 -- all 12 rows at once, the client pages 5),
// the people found (scresult -- the client's page and cursor), a player's options (scoption, in the submenu's place).
namespace { Block g_alB, g_srB, g_soB; unsigned g_alMs = 0, g_srMs = 0, g_soMs = 0; }
void unitylists_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) {
        g_alB.vis = g_srB.vis = g_soB.vis = 0.0f; g_alB.wasOpen = g_srB.wasOpen = g_soB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    const Metrics k = no_icons(metrics(f));   // the main menu's chain : no icons
    const float S = k.S;
    Font* fo = f.font; const u32 dev = f.dev;
    const int own = native_unity_info().unity ? native_unity_info().unity : native_unity().unity;
    // ---- the Unity to list ----
    {
        float dt = g_alMs ? (float)(now - g_alMs) / 1000.0f : 0.0f; g_alMs = now; if (dt > 0.1f) dt = 0.1f;
        const NativeAreaList& A0 = native_arealist();
        static NativeAreaList last;
        if (A0.open) last = A0;
        if (last.mode != 4) {
            // Search -> Area / Monipulators : Current Area, Current Region, All Areas, then the regions (a region opens its
            // zones). The client shows 5 rows ; AioHUD shows 12 from the client's top (its scroll follows the hand).
            if (block_ease(g_alB, A0.open, now, dt) && last.uiW > 0 && last.arRows > 0) {
                RowSpec rows[12] = {}; char lab[12][48], cnt[12][8]; const int n = last.arRows;
                const unsigned myZone = f.game ? f.game->zone : 0;
                for (int r = 0; r < n; ++r) {
                    const int v = last.arVal[r]; const char* t = 0;
                    if (last.arTop + r == 0 && v > 0) { const char* z = zone_name(v); lstrcpynA(lab[r], z && z[0] ? z : "?", sizeof(lab[r])); t = lab[r]; rows[r].extra = gtr("current", "actuelle"); rows[r].tint = 0xFFFFDA8Au; }
                    else if (v == -1) t = gtr("Current Region", "R\xC3\xA9gion actuelle");
                    else if (v == 0) t = gtr("All Areas", "Toutes les zones");
                    else if (v > 0) { const char* z = zone_name(v); lstrcpynA(lab[r], z && z[0] ? z : "?", sizeof(lab[r])); t = lab[r]; rows[r].icon = IC_NONE; }
                    else if (last.arLabel[r][0]) { lstrcpynA(lab[r], last.arLabel[r], sizeof(lab[r])); t = lab[r]; }
                    else { _snprintf(lab[r], sizeof(lab[r]), "%s %d", gtr("Region", "R\xC3\xA9gion"), -v - 1); t = lab[r]; }
                    rows[r].label = t; rows[r].sub = v <= -2; rows[r].off = false;
                    if (v <= -2 && last.arCount[r] > 0) { _snprintf(cnt[r], sizeof(cnt[r]), "%d", last.arCount[r]); rows[r].extra = cnt[r]; }
                    if (v > 0 && (unsigned)v == myZone) rows[r].tint = 0xFFFFDA8Au;
                }
                float bw, bh; block_size(f, k, rows, n, bw, bh);
                {   // FIXED : as tall as 12 rows whatever the page holds, as wide as the widest page seen since it opened
                    RowSpec one[12] = {}; for (int r = 0; r < 12; ++r) { one[r].label = ZONE_NAME_REF; one[r].extra = gtr("current", "actuelle"); one[r].sub = true; }
                    float w12, h12; block_size(f, k, one, 12, w12, h12); bw = w12; bh = h12;   // never from the page
                }
                const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
                float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
                { float cx, cy; if (place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, cx, cy)) { bx = cx; by = cy; } }   // above the chat, as the client
                if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
                if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
                const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
                const float tO = ease_out(((float)(now - g_alB.openMs) / 1000.0f) / 0.08f);
                by = snap(by + (1.0f - tO) * 4.0f * S);
                const float A = g_alB.vis * tO;
                if (A > 0.0f) {
                    const int cr = last.cursor >= last.arTop && last.cursor < last.arTop + n ? last.cursor - last.arTop + 1 : 0;
                    g_frameJoin = jm;
                    const int row = block_draw(f, k, g_alB, rows, n, cr, last.focused, bx, by, bw, bh, A, dt);
                    if (last.n > n || last.arTop > 0) {                // where this page sits : a thin rail
                        const float rx = bx + bw - k.bi - 4.0f * S, ty = by + k.bi + k.pad, th = bh - 2.0f * k.bi - 2.0f * k.pad;   // inside the frame border
                        const float th2 = th * (float)n / (float)last.n, ty2 = ty + th * (float)last.arTop / (float)last.n;
                        rrect(f.dev, rx, ty, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
                        rrect(f.dev, rx, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, A), with_alpha(0xC0FFDA8Au, A));
                    }
                    if (A0.open) {
                        g_hit[9][0] = bx / f.screenW; g_hit[9][1] = by / f.screenH; g_hit[9][2] = bw / f.screenW; g_hit[9][3] = bh / f.screenH;
                        const int abs = row ? last.arTop + row - 1 : -1;
                        if (row && row != g_alB.hoverRow && abs != A0.cursor) native_textlist_hover("arealist", abs);
                        g_alB.hoverRow = row;
                        if (row && f.mouse && f.mouse->clicked) native_textlist_pick("arealist", abs);
                    } else g_alB.hoverRow = 0;
                }
            }
        } else
        if (block_ease(g_alB, A0.open, now, dt) && last.uiW > 0 && last.n == 12) {
            RowSpec rows[12] = {}; char ownB[40];
            for (int r = 0; r < 12; ++r) {
                rows[r].icon = r ? IC_DUO : IC_STAR; rows[r].sub = false; rows[r].off = false;
                rows[r].label = r ? LEADER[r] : gtr("Your Unity", "Ton Unity");
                if (r == own && r) rows[r].tint = 0xFFFFDA8Au;
            }
            if (own >= 1 && own <= 11) { sprintf(ownB, "%s", LEADER[own]); rows[0].extra = ownB; }
            float bw, bh; block_size(f, k, rows, 12, bw, bh);
            const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
            float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
            { float cx, cy; if (place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, cx, cy)) { bx = cx; by = cy; } }   // above the chat, as the client
            if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
            if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
            const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
            const float tO = ease_out(((float)(now - g_alB.openMs) / 1000.0f) / 0.08f);
            by = snap(by + (1.0f - tO) * 4.0f * S);
            const float A = g_alB.vis * tO;
            if (A > 0.0f) {
                g_frameJoin = jm;
                const int row = block_draw(f, k, g_alB, rows, 12, last.cursor >= 0 ? last.cursor + 1 : 0, last.focused, bx, by, bw, bh, A, dt);
                if (A0.open) {
                    g_hit[9][0] = bx / f.screenW; g_hit[9][1] = by / f.screenH; g_hit[9][2] = bw / f.screenW; g_hit[9][3] = bh / f.screenH;
                    if (row && row != g_alB.hoverRow && row - 1 != A0.cursor) native_textlist_hover("arealist", row - 1);
                    g_alB.hoverRow = row;
                    if (row && f.mouse && f.mouse->clicked) native_textlist_pick("arealist", row - 1);
                } else g_alB.hoverRow = 0;
            }
        }
    }
    // ---- the people found ----
    {
        float dt = g_srMs ? (float)(now - g_srMs) / 1000.0f : 0.0f; g_srMs = now; if (dt > 0.1f) dt = 0.1f;
        const NativeSearch& S0 = native_search();
        static NativeSearch last;
        if (S0.open) last = S0;
        if (block_ease(g_srB, S0.open, now, dt) && last.uiW > 0) {
            const float pad = snap(7.0f * S) + k.bi, tz = k.tz, rowH = snap(k.capH * 0.92f), headH = snap(18.0f * S);   // pad : + the frame border
            const int V = last.vis;
            const float jobW = fo->measure("MNK99/WAR49", tz * 0.92f), nameW = fo->measure("Wwwwwwwwwwwwwww", tz) * 0.8f;
            // a linkshell's member list, as the client's : the member's LS item (shell / sack / pearl) as an icon, job / sub, race, name, zone
            const bool lsList = last.ctx == 4;
            const float lsIz = snap(rowH - 4.0f * S), raceW = fo->measure("Hum", tz * 0.92f);
            const float rankW = lsList ? lsIz + 6.0f * S + raceW + 10.0f * S : 0.0f;
            float bw = snap(pad + 6.0f * S + jobW + 14.0f * S + nameW + 14.0f * S + rankW + fo->measure("Southern San d'Oria [S]", tz * 0.92f) + 6.0f * S + pad);
            const float listY = headH + 6.0f * S;
            const float bh = snap(pad + listY + (float)V * rowH + pad);
            const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
            float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
            if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
            if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
            const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
            const float tO = ease_out(((float)(now - g_srB.openMs) / 1000.0f) / 0.08f);
            by = snap(by + (1.0f - tO) * 4.0f * S);
            const float A = g_srB.vis * tO * (last.focused || !native_scoption().open ? 1.0f : 0.62f);
            if (A > 0.0f) {
                g_frameJoin = jm;
                draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
                const float L = bx + pad, W = bw - 2.0f * pad, ly = snap(by + pad + listY), hy = snap(by + pad + headH * 0.5f);
                rrect(dev, L, snap(by + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
                const int shown = last.n - last.top < V ? last.n - last.top : V;
                for (int i = 0; i < shown; ++i) {
                    const float y = snap(ly + (float)i * rowH);
                    if (((last.top + i) & 1) == 0) rrect(dev, L, y, W, rowH, 3.0f * S, with_alpha(0x18FFFFFFu, A), with_alpha(0x10FFFFFFu, A));
                    if (last.row[i].type == 2) rrect(dev, L + 6.0f * S, snap(y + rowH * 0.5f), W - 12.0f * S, 1.0f, 0.0f, with_alpha(0x40C8D6EAu, A), with_alpha(0x40C8D6EAu, A));
                }
                const int cr = last.cursor >= last.top && last.cursor < last.top + shown ? last.cursor - last.top : -1;
                if (cr >= 0) {
                    const float targetY = ly + (float)cr * rowH;
                    if (g_srB.curY < 0.0f) g_srB.curY = targetY;
                    g_srB.curY += (targetY - g_srB.curY) * (1.0f - expf(-dt * 30.0f));
                    if (fabsf(targetY - g_srB.curY) < 0.3f) g_srB.curY = targetY;
                    const float y = snap(g_srB.curY), r = rowH * 0.5f;
                    rrect_clip_begin(dev, L, y, W, rowH, r);
                    party_selframe(dev, L, y, W, rowH, f.t, A, 0);
                    rrect_clip_end(dev);
                    rrect_stroke(dev, L, y, W, rowH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
                    if (last.focused) {
                        const float hand = snap(k.tz * 1.75f), cy = g_srB.curY + rowH * 0.5f;
                        const float hx = bx - hand * 0.35f + party_cursor_bob(f.t, hand);
                        if (g_handTex) menu_hand(dev, g_handTex, hx, cy, hand, 0);
                    }
                } else g_srB.curY = -1.0f;
                if (last.n > V) {                                  // where this page sits : a thin rail
                    const float rx = bx + bw - k.bi - (pad - k.bi) * 0.5f - 1.0f * S, th = (float)V * rowH;   // in the right margin, inside the frame border
                    const float th2 = th * (float)V / (float)last.n, ty2 = ly + th * (float)last.top / (float)last.n;
                    rrect(dev, rx, ly, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
                    rrect(dev, rx, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, A), with_alpha(0xC0FFDA8Au, A));
                }
                // the mouse : the hand follows, a click validates (a player : his options ; the header : refine)
                const MouseState* ms = f.mouse;
                int mrow = -1;
                if (S0.open && last.focused && ms && ms->focused && ms->x >= L && ms->x < L + W && ms->y >= ly && ms->y < ly + (float)shown * rowH)
                    mrow = last.top + (int)((ms->y - ly) / rowH);
                if (S0.open) {
                    g_hit[9][0] = bx / f.screenW; g_hit[9][1] = by / f.screenH; g_hit[9][2] = bw / f.screenW; g_hit[9][3] = bh / f.screenH;
                    const char* sw = S0.ctx == 2 ? "levelsyn" : S0.ctx == 4 ? "link12" : "scresult";
                    if (mrow >= 0 && mrow + 1 != g_srB.hoverRow && mrow != S0.cursor) native_textlist_hover(sw, mrow);
                    g_srB.hoverRow = mrow + 1;
                    if (mrow >= 0 && ms->clicked) native_textlist_pick(sw, mrow);
                }
                const u32 sh = with_alpha(0xC8000000u, A);
                fo->begin(dev);
                if (last.ctx == 4) fo->draw_lc(dev, L, hy, last.lsName[0] ? last.lsName : "Linkshell", tz * 0.95f, with_alpha(last.lsRgb ? (last.lsRgb | 0xFF000000u) : 0xFFE8D9B0u, A), sh, k.ow);
                else panel_title(fo, dev, L, hy, last.ctx == 3 ? gtr("Search", "Recherche") : last.ctx == 2 ? "Level Sync" : last.ctx == 1 ? gtr("Party", "Groupe") : gtr("Unity Lists", "Listes Unity"), tz, A, sh, k.ow);
                if (last.ctx != 2) {
                    char cnt[48];
                    if (last.counted) sprintf(cnt, gtr("%d found", "%d trouv\xC3\xA9(s)"), last.total); else strcpy(cnt, gtr("Searching...", "Recherche..."));
                    fo->draw_lc(dev, snap(L + W - fo->measure(cnt, tz * 0.85f)), hy, cnt, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
                }
                if (last.n == 0 && last.empty[0]) fo->draw_lc(dev, snap(L + (W - fo->measure(last.empty, tz)) * 0.5f), snap(ly + rowH * 0.5f), last.empty, tz, with_alpha(0xFFC9D3E0u, A), sh, k.ow);
                const unsigned myZone = f.game ? f.game->zone : 0;
                const float ix = snap(L + 6.0f * S), jx = lsList ? snap(ix + lsIz + 6.0f * S) : ix;
                const float rcx = snap(jx + jobW + 8.0f * S), nx = lsList ? snap(rcx + raceW + 10.0f * S) : snap(jx + jobW + 14.0f * S);
                static const char* const RACE3[9] = { 0, "Hum", "Hum", "Elv", "Elv", "Tar", "Tar", "Mit", "Gal" };
                for (int i = 0; i < shown; ++i) {
                    const NativeSearchRow& r = last.row[i];
                    const float cy = snap(ly + (float)i * rowH + rowH * 0.5f);
                    const bool on = i == cr;
                    if (r.type == 1) {
                        const char* t = gtr("Refine search", "Affiner la recherche");
                        fo->draw_lc(dev, jx, cy, t, tz * 0.92f, with_alpha(on ? 0xFFFFF1CCu : 0xFF93A6BEu, A), sh, k.ow);
                        continue;
                    }
                    if (r.type != 0) continue;
                    char job[24];
                    if (r.hasJob) {
                        if (r.sjob) sprintf(job, "%s%d/%s%d", job_abbr(r.mjob), r.mlvl, job_abbr(r.sjob), r.slvl);
                        else sprintf(job, "%s%d", job_abbr(r.mjob), r.mlvl);
                    } else strcpy(job, "Anon");
                    fo->draw_lc(dev, jx, cy, job, tz * 0.92f, with_alpha(r.hasJob ? 0xFFC9D3E0u : 0xFF7E8A98u, A), sh, k.ow);
                    // Level Sync : the client greys a member under level 10 or anonymous (it cannot be the target)
                    const bool lsOff = last.ctx == 2 && (r.mlvl < 10 || !r.hasJob);
                    const u32 nc = lsOff ? 0xFF6E7C8Eu : (r.flags & 8) ? 0xFFFFD27Au : (r.flags & 0x2000) ? 0xFF8FD0FFu : (on ? 0xFFFFFFFFu : 0xFFE4EAF2u);
                    fo->draw_lc(dev, nx, cy, r.name, tz, with_alpha(nc, A), sh, k.ow);
                    if (lsList) {   // the member's LS item : 1 the shell (513), 2 a sack (514), 3 a pearl (515) ; then the race
                        const unsigned itemId = r.lsRank == 1 ? 513u : r.lsRank == 2 ? 514u : r.lsRank == 3 ? 515u : 0u;
                        const u32 tex = itemId ? list_icon(f, 3, itemId) : 0;
                        if (tex) { dTexQuadState(dev, tex); tquad(dev, ix, snap(cy - lsIz * 0.5f), lsIz, lsIz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A)); dSetTex(dev, 0, 0); cs(dev); fo->begin(dev); }
                        const char* rc = r.race <= 8 ? RACE3[r.race] : 0;
                        if (rc && r.hasJob) fo->draw_lc(dev, rcx, cy, rc, tz * 0.92f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
                    }
                    if (r.zone && r.zone != myZone) {
                        const char* z = zone_name(r.zone);
                        if (z && z[0]) fo->draw_lc(dev, snap(L + W - 8.0f * S - fo->measure(z, tz * 0.92f)), cy, z, tz * 0.92f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
                    }
                }
            }
        }
    }
    // ---- a player's options : in the submenu's place (the client's 384,48), our menu style ----
    {
        float dt = g_soMs ? (float)(now - g_soMs) / 1000.0f : 0.0f; g_soMs = now; if (dt > 0.1f) dt = 0.1f;
        const NativeEntryMenu& O = native_scoption();
        static NativeEntryMenu last;
        if (O.open) last = O;
        if (block_ease(g_soB, O.open, now, dt) && last.n > 0 && last.uiW > 0) {
            RowSpec rows[32] = {}; char nums[32][8]; int cur = 0;   // 32 = NativeEntryMenu's capacity
            for (int i = 0; i < last.n && i < 32; ++i) {
                const SubRow* r = sub_row("scoption", last.entry[i]);
                if (r) { rows[i].label = gtr(r->en, r->fr); rows[i].icon = r->icon; } else { sprintf(nums[i], "#%d", last.entry[i]); rows[i].label = nums[i]; rows[i].icon = IC_NONE; }
                rows[i].sub = false; rows[i].off = last.state[i] == 5;
                if (last.entry[i] == last.cursor) cur = i + 1;
            }
            float bw, bh; block_size(f, k, rows, last.n, bw, bh);
            const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
            float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
            if (g_subXY[0] >= 0.0f) { bx = g_subXY[0]; by = g_subXY[1]; }   // where Unity's menu was (it steps aside meanwhile)
            if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
            if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
            const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
            const float tO = ease_out(((float)(now - g_soB.openMs) / 1000.0f) / 0.07f);
            by = snap(by + (1.0f - tO) * 3.0f * S);
            const float A = g_soB.vis * tO;
            if (A > 0.0f) {
                g_frameJoin = jm;
                const int row = block_draw(f, k, g_soB, rows, last.n, cur, last.focused, bx, by, bw, bh, A, dt);
                if (O.open) {
                    g_hit[6][0] = bx / f.screenW; g_hit[6][1] = by / f.screenH; g_hit[6][2] = bw / f.screenW; g_hit[6][3] = bh / f.screenH;   // the submenu's slot : it is hidden meanwhile
                    const int ent = (row >= 1 && row <= last.n) ? last.entry[row - 1] : 0;
                    if (ent && row != g_soB.hoverRow && ent != O.cursor) native_scoption_hover(ent);
                    g_soB.hoverRow = row;
                    if (ent && f.mouse && f.mouse->clicked) native_scoption_pick(ent);
                } else g_soB.hoverRow = 0;
            }
        }
    }
}

// Status -> Job Points, laid out as the client : on top the job list (merit2ca -- all its rows at once, a job under 99
// greyed, each row's Job Points on its right) or, a job validated, its page (jbpcat : categories / gifts, the two tabs
// behind two arrows) ; under it, the job's CP / JP (levmeri2) on the left and the description (bluehelp) on the right.
// The names and descriptions are the client's own, from its d_msg files (native_jp_text).
namespace {
Block g_jpB, g_j2B, g_j3B; unsigned g_jpMs = 0;
// the client's text made drawable : 81 9A (a star) -> '*', any other byte past ASCII dropped ; 0x0A kept
void jp_clean(const char* src, char* out, int cap) {
    int o = 0;
    for (int i = 0; src && src[i] && o < cap - 1; ++i) {
        const unsigned char c = (unsigned char)src[i];
        if (c == 0x81 && (unsigned char)src[i + 1] == 0x9A) { out[o++] = '*'; ++i; }
        else if (c == 0x0A || (c >= 0x20 && c < 0x7F)) out[o++] = (char)c;
    }
    out[o] = 0;
}
// greedy word wrap to `w` : up to `maxL` lines into lines[][96] ; returns the count
int jp_wrap(Font* fo, const char* text, float tz, float w, char (*lines)[96], int maxL) {
    int nl = 0; char cur[96] = ""; int cl = 0;
    const char* p = text;
    while (*p && nl < maxL) {
        if (*p == 0x0A) { memcpy(lines[nl++], cur, (size_t)cl + 1); cl = 0; cur[0] = 0; ++p; continue; }
        while (*p == ' ') ++p;
        const char* q = p; while (*q && *q != ' ' && *q != 0x0A) ++q;
        char word[96]; int wl = (int)(q - p); if (wl > 90) wl = 90; memcpy(word, p, (size_t)wl); word[wl] = 0;
        char trial[96]; _snprintf(trial, sizeof(trial), cl ? "%s %s" : "%s%s", cur, word); trial[95] = 0;
        if (cl && fo->measure(trial, tz) > w) { memcpy(lines[nl++], cur, (size_t)cl + 1); if (nl >= maxL) break; strcpy(cur, word); cl = wl; }
        else { strcpy(cur, trial); cl = (int)strlen(cur); }
        p = q;
    }
    if (cl && nl < maxL) memcpy(lines[nl++], cur, (size_t)cl + 1);
    return nl;
}
}
void jobpoints_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_jpB.vis = g_j2B.vis = g_j3B.vis = 0.0f; g_jpB.wasOpen = g_j2B.wasOpen = g_j3B.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_jpMs ? (float)(now - g_jpMs) / 1000.0f : 0.0f; g_jpMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeJobPoints& P0 = native_job_points(); const NativeJpCat& K0 = native_jp_cat();
    static NativeJobPoints last; static NativeJpCat lastK;
    const bool on = P0.open && P0.ok;
    if (on) last = P0;
    const bool cat = on && K0.open;                                        // a job's page over the list (jbpcat open : merit2ca +0x54 stays 0, measured)
    if (cat) lastK = K0;
    if (!block_ease(g_jpB, on, now, dt) || last.uiW <= 0 || last.n <= 0) { g_j2B.vis = g_j3B.vis = 0.0f; return; }
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, rowH = snap(k.capH * 0.92f), headH = snap(18.0f * S), gap = snap(6.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_jpB.openMs) / 1000.0f) / 0.08f);
    const float A = g_jpB.vis * tO; if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    const int job = cat ? lastK.job : (last.cursor >= 0 && last.cursor < last.n ? last.job[last.cursor] : (last.chosen ? last.chosen : 0));
    // ---- the size : the list as wide as the widest of the job names / the page's rows ----
    const int nRows = cat ? (lastK.n - lastK.top < lastK.vis ? lastK.n - lastK.top : lastK.vis) : last.n;
    const int V = cat ? lastK.vis : last.n;
    float wName = 0.0f;
    if (cat) for (int i = 0; i < nRows; ++i) {
        const NativeJpRow& r = lastK.row[i];
        char t[96]; jp_clean(lastK.tab ? native_jp_text(2, r.gift, false, lastK.job) : native_jp_text(1, r.id, false), t, sizeof(t));
        const float w = fo->measure(t[0] ? t : "?", tz); if (w > wName) wName = w;
    }
    else for (int i = 0; i < last.n; ++i) { const int j = last.job[i]; const float w = fo->measure(j >= 1 && j <= 22 ? JOB_FULL[j] : "?", tz); if (w > wName) wName = w; }
    const float wRight = cat ? (lastK.tab ? fo->measure("2100", tz) : fo->measure("20/20", tz) + 18.0f * S + fo->measure("NEXT 999 P", tz)) : fo->measure("500 JP", tz);
    float bw = snap(pad + 8.0f * S + wName + 28.0f * S + wRight + 8.0f * S + pad);
    if (bw < 360.0f * S) bw = snap(360.0f * S);
    bw = keep_width(g_jpB, bw);
    const float listY = headH + 6.0f * S;
    const float bh = snap(pad + listY + (float)V * rowH + pad);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    // the two boxes under it
    const char* lab[3] = { gtr("Capacity Points", "Capacity Points"), gtr("Job Points", "Job Points"), gtr("Spent", "D\xC3\xA9pens\xC3\xA9s") };
    char v[3][24] = { "", "", "" };
    if (job >= 1 && job <= 23) { sprintf(v[0], "%d/30000", last.capPts[job]); sprintf(v[1], "%d/500 P", last.jobPts[job]); sprintf(v[2], "%d", last.jpSpent[job]); }
    // a FIXED width (the longest values it can show) : it no longer changes from one job to the next (the user, 2026-11-18)
    float lw = 0.0f; for (int i = 0; i < 3; ++i) { const float a1 = fo->measure(lab[i], tz); if (a1 > lw) lw = a1; }
    { const float t1 = fo->measure("Dark Knight", tz * 0.95f); if (t1 > lw) lw = t1; }
    const float vw = fo->measure("29999/30000", tz) > fo->measure("500/500 P", tz) ? fo->measure("29999/30000", tz) : fo->measure("500/500 P", tz);
    const float jw = snap(pad + lw + 16.0f * S + vw + pad), jh = snap(pad + headH + 6.0f * S + 3.0f * rowH + pad);
    // the description beside it : wide enough for the client's texts on about two lines
    { const float need = jw + gap + snap(560.0f * S); if (bw < need) bw = snap(need); }
    // the description : what the hand is on
    char dTitle[96] = "", dBody[400] = "";
    {
        const char* t = 0; const char* d = 0;
        if (cat) {
            const int cr = lastK.cursor - lastK.top;
            if (cr >= 0 && cr < nRows) {
                const NativeJpRow& r = lastK.row[cr];
                if (lastK.tab) { t = native_jp_text(2, r.gift, false, lastK.job); d = native_jp_text(2, r.gift, true, lastK.job); }
                else { t = native_jp_text(1, r.id, false); d = native_jp_text(1, r.id, true); }
            }
        } else if (job >= 1 && job <= 22) { t = native_jp_text(0, job, false); d = native_jp_text(0, job, true); if (!t) t = JOB_FULL[job]; }
        jp_clean(t, dTitle, sizeof(dTitle)); jp_clean(d, dBody, sizeof(dBody));
    }
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    const float totalH = bh + gap + jh;
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + totalH > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - totalH); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float by0 = by;                                    // its rest place : the boxes under it are placed from it
    by = snap(by + (1.0f - tO) * 4.0f * S);
    // ======== the list / the page ========
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, W = bw - 2.0f * pad, ly = snap(by + pad + listY), hy = snap(by + pad + headH * 0.5f);
    rrect(dev, L, snap(by + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    for (int i = 0; i < nRows; ++i) if (((i + (cat ? lastK.top : 0)) & 1) == 0) rrect(dev, L, snap(ly + (float)i * rowH), W, rowH, 3.0f * S, with_alpha(0x18FFFFFFu, A), with_alpha(0x10FFFFFFu, A));
    const int curAll = cat ? lastK.cursor : last.cursor, top = cat ? lastK.top : 0;
    const int cr = curAll >= top && curAll < top + nRows ? curAll - top : -1;
    const bool foc = cat ? lastK.focused : last.focused;
    if (cr >= 0) {
        const float targetY = ly + (float)cr * rowH;
        if (g_jpB.curY < 0.0f) g_jpB.curY = targetY;
        g_jpB.curY += (targetY - g_jpB.curY) * (1.0f - expf(-dt * 30.0f));
        if (fabsf(targetY - g_jpB.curY) < 0.3f) g_jpB.curY = targetY;
        const float y = snap(g_jpB.curY), r = rowH * 0.5f;
        rrect_clip_begin(dev, L, y, W, rowH, r);
        party_selframe(dev, L, y, W, rowH, f.t, A, 0);
        rrect_clip_end(dev);
        rrect_stroke(dev, L, y, W, rowH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
        if (foc) {
            const float hand = snap(k.tz * 1.75f), cy = g_jpB.curY + rowH * 0.5f;
            const float hx = bx - hand * 0.35f + party_cursor_bob(f.t, hand);
            if (g_handTex) menu_hand(dev, g_handTex, hx, cy, hand, 0);
        }
    } else g_jpB.curY = -1.0f;
    if (cat && lastK.n > lastK.vis) {                       // where this page sits : a thin rail
        const float rx = bx + bw - k.bi - (pad - k.bi) * 0.5f - 1.0f * S, th = (float)V * rowH;
        const float th2 = th * (float)lastK.vis / (float)lastK.n, ty2 = ly + th * (float)lastK.top / (float)lastK.n;
        rrect(dev, rx, ly, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
        rrect(dev, rx, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, A), with_alpha(0xC0FFDA8Au, A));
    }
    // the page's two arrows (the client's left / right : its other tab), clickable
    const char* title = cat ? (lastK.tab ? gtr("Gifts", "Cadeaux") : gtr("Job Points", "Job Points")) : gtr("Job Points", "Job Points");
    const float ar = 3.6f * S, tW = fo->measure(title, tz * 0.95f);
    const float a1x = L + ar, a2x = L + ar * 2.0f + 8.0f * S + tW + 8.0f * S + ar;
    const float tx = cat ? snap(L + ar * 2.0f + 8.0f * S) : L;
    const MouseState* ms = f.mouse;
    if (cat) {
        auto over = [&](float cx) { return ms && ms->focused && fabsf(ms->x - cx) < 9.0f * S && fabsf(ms->y - hy) < 9.0f * S; };
        const bool o1 = over(a1x), o2 = over(a2x);
        tri(dev, a1x - ar, hy, a1x + ar * 0.7f, hy - ar, a1x + ar * 0.7f, hy + ar, with_alpha(o1 ? 0xFFFFF1CCu : 0xFFD8A060u, A));
        tri(dev, a2x + ar, hy, a2x - ar * 0.7f, hy - ar, a2x - ar * 0.7f, hy + ar, with_alpha(o2 ? 0xFFFFF1CCu : 0xFFD8A060u, A));
        if (K0.open && ms && ms->clicked && (o1 || o2)) native_jp_cat_tab(o1 ? -1 : 1);
    }
    // the mouse on the rows : the client's hand follows, a click validates
    {
        int mrow = -1;
        const bool live = cat ? K0.open : P0.open;
        if (live && foc && ms && ms->focused && ms->x >= L && ms->x < L + W && ms->y >= ly && ms->y < ly + (float)nRows * rowH)
            mrow = top + (int)((ms->y - ly) / rowH);
        if (live) {
            g_hit[9][0] = bx / f.screenW; g_hit[9][1] = by / f.screenH; g_hit[9][2] = bw / f.screenW; g_hit[9][3] = (bh + gap + jh) / f.screenH;
            const char* wn = cat ? "jbpcat" : "merit2ca";
            if (mrow >= 0 && mrow + 1 != g_jpB.hoverRow && mrow != curAll) native_textlist_hover(wn, mrow);
            g_jpB.hoverRow = mrow + 1;
            if (mrow >= 0 && ms->clicked) native_textlist_pick(wn, mrow);
        }
    }
    fo->begin(dev);
    panel_title(fo, dev, tx, hy, title, tz, A, sh, k.ow);
    if (cat && job >= 1 && job <= 23) {                       // the header's right : the spent total (gifts) / JP to spend
        char hr[40];
        if (lastK.tab) sprintf(hr, gtr("Combo Total: %d", "Total : %d"), last.jpSpent[job]); else sprintf(hr, "%d JP", last.jobPts[job]);
        fo->draw_lc(dev, snap(L + W - fo->measure(hr, tz * 0.9f)), hy, hr, tz * 0.9f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
    }
    const u32 GREY = 0x80404040u, BLUE = 0x802060A0u;
    for (int i = 0; i < nRows; ++i) {
        const float cy = snap(ly + (float)i * rowH + rowH * 0.5f);
        const bool me = i == cr;
        if (!cat) {
            const int j = last.job[i]; const bool can = j >= 1 && j <= 23 && last.lvl[j] >= 99;
            fo->draw_lc(dev, snap(L + 8.0f * S), cy, j >= 1 && j <= 22 ? JOB_FULL[j] : "?", tz, with_alpha(!can ? 0xFF6E7C8Eu : me ? 0xFFFFFFFFu : 0xFFC9D3E0u, A), sh, k.ow);
            if (can) { char t[16]; sprintf(t, "%d JP", last.jobPts[j]); fo->draw_lc(dev, snap(L + W - 8.0f * S - fo->measure(t, tz)), cy, t, tz, with_alpha(last.jobPts[j] >= 500 ? 0xFF6FB4FFu : 0xFFE8D9B0u, A), sh, k.ow); }
            continue;
        }
        const NativeJpRow& r = lastK.row[i];
        char nm[96]; jp_clean(lastK.tab ? native_jp_text(2, r.gift, false, lastK.job) : native_jp_text(1, r.id, false), nm, sizeof(nm));
        if (!nm[0]) strcpy(nm, "...");
        if (lastK.tab) {                                       // a gift : greyed until the spent total reaches it
            const bool grey = r.colThr == GREY || r.colName == GREY;
            fo->draw_lc(dev, snap(L + 8.0f * S), cy, nm, tz, with_alpha(grey ? 0xFF6E7C8Eu : me ? 0xFFFFFFFFu : 0xFFC9D3E0u, A), sh, k.ow);
            char t[16]; sprintf(t, "%d", r.thr);
            fo->draw_lc(dev, snap(L + W - 8.0f * S - fo->measure(t, tz)), cy, t, tz, with_alpha(grey ? 0xFF6E7C8Eu : 0xFFE8D9B0u, A), sh, k.ow);
        } else {                                               // a category : level / max (blue maxed), the next cost
            const bool grey = r.colLvl == GREY, maxed = r.colLvl == BLUE;
            fo->draw_lc(dev, snap(L + 8.0f * S), cy, nm, tz, with_alpha(grey ? 0xFF6E7C8Eu : me ? 0xFFFFFFFFu : 0xFFC9D3E0u, A), sh, k.ow);
            char lv[16]; sprintf(lv, "%d/%d", r.lvl, r.max);
            const float costW = fo->measure("NEXT 999 P", tz);
            fo->draw_lc(dev, snap(L + W - 8.0f * S - costW - 18.0f * S - fo->measure(lv, tz)), cy, lv, tz, with_alpha(maxed ? 0xFF6FB4FFu : grey ? 0xFF6E7C8Eu : 0xFFF2F5FAu, A), sh, k.ow);
            if (r.cost >= 0 && !maxed) {
                char c[24]; sprintf(c, "NEXT %d P", r.cost);
                fo->draw_lc(dev, snap(L + W - 8.0f * S - fo->measure(c, tz)), cy, c, tz, with_alpha(r.colCost == GREY || grey ? 0xFF6E7C8Eu : 0xFFE8D9B0u, A), sh, k.ow);
            }
        }
    }
    // ======== under it : the CP / JP box (left), the description (right) ========
    const float y2 = snap(by + bh + gap), sl = by - by0;     // sl : the opening slide, shared by the boxes under it
    if (job >= 1 && job <= 23) {
        float jx = bx, jy = y2;
        g_frameJoin = menu_place_at(f, __LINE__, jx, jy, bx, y2 - sl, jw, jh);   // glued under the list (theme kit)
        draw_themed_box(dev, f.skin, jx, jy, jw, jh, C.muBox, A, S);
        const float Lb = jx + pad, Rb = jx + jw - pad, hyb = snap(jy + pad + headH * 0.5f), lyb = jy + pad + headH + 6.0f * S;
        rrect(dev, Lb, snap(jy + pad + headH), Rb - Lb, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
        fo->begin(dev);
        panel_title(fo, dev, Lb, hyb, job <= 22 ? JOB_FULL[job] : "?", tz, A, sh, k.ow);
        for (int i = 0; i < 3; ++i) {
            const float cy = snap(lyb + (float)i * rowH + rowH * 0.5f);
            const bool full = (i == 0 && last.capPts[job] >= 30000) || (i == 1 && last.jobPts[job] >= 500);
            fo->draw_lc(dev, Lb, cy, lab[i], tz, with_alpha(0xFF93A6BEu, A), sh, k.ow);
            fo->draw_lc(dev, snap(Rb - fo->measure(v[i], tz)), cy, v[i], tz, with_alpha(full ? 0xFF6FB4FFu : 0xFFF2F5FAu, A), sh, k.ow);
        }
    }
    if (dTitle[0] || dBody[0]) {
        float dx = snap(bx + jw + gap); const float dw = snap(bw - jw - gap);
        if (dw > 120.0f * S) {
            char lines[6][96]; const int nl = jp_wrap(fo, dBody, tz * 0.95f, dw - 2.0f * pad - 10.0f * S, lines, 6);
            const float dh = jh > snap(pad + headH + 6.0f * S + (float)nl * rowH + pad) ? jh : snap(pad + headH + 6.0f * S + (float)nl * rowH + pad);
            float dy = y2; g_frameJoin = menu_place_at(f, __LINE__, dx, dy, dx, y2 - sl, dw, dh);   // glued beside / under (theme kit)
            draw_themed_box(dev, f.skin, dx, dy, dw, dh, C.muBox, A, S);
            hit_extend(9, dy + dh, f.screenH);               // a long description grows past jh : its clicks stay ours
            const float Ld = dx + pad, hyd = snap(dy + pad + headH * 0.5f), lyd = dy + pad + headH + 6.0f * S;
            rrect(dev, Ld, snap(dy + pad + headH), dw - 2.0f * pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
            fo->begin(dev);
            fo->draw_lc(dev, Ld, hyd, dTitle, tz * 0.95f, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
            for (int i = 0; i < nl; ++i) fo->draw_lc(dev, snap(Ld + 10.0f * S), snap(lyd + (float)i * rowH + rowH * 0.5f), lines[i], tz * 0.95f, with_alpha(0xFFC9D3E0u, A), sh, k.ow);
        }
    }
}

// Status -> Alter Ego -> its points : the categories (fp_cat) then a category's abilities (fp_cat2), laid out as Job
// Points -- the list on top ; under it the points (fp_info, "n/1000") on the left and the description on the right.
// Names / descriptions : the client's faith d_msg (native_faith_text) ; numbers and colours : its own cells.
namespace { Block g_aeB; unsigned g_aeMs = 0; }
void alterego_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_aeB.vis = 0.0f; g_aeB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_aeMs ? (float)(now - g_aeMs) / 1000.0f : 0.0f; g_aeMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeFaith& F0 = native_faith();
    static NativeFaith last;
    if (F0.open) last = F0;
    if (!block_ease(g_aeB, F0.open, now, dt) || last.uiW <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, rowH = snap(k.capH * 0.92f), headH = snap(18.0f * S), gap = snap(6.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_aeB.openMs) / 1000.0f) / 0.08f);
    const float A = g_aeB.vis * tO; if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A), GREY = 0x80404040u, BLUE = 0x802060A0u;
    const bool abil = last.level == 1;
    const int nRows = last.n - last.top < last.vis ? last.n - last.top : last.vis;
    const int V = abil ? last.vis : (nRows > 0 ? nRows : 1);
    char names[16][96];
    float wName = 0.0f;
    for (int i = 0; i < nRows; ++i) { jp_clean(native_faith_text(last.row[i].id, false), names[i], sizeof(names[i])); if (!names[i][0]) strcpy(names[i], "..."); const float w = fo->measure(names[i], tz); if (w > wName) wName = w; }
    const float wRight = abil ? fo->measure("60/60", tz) + 18.0f * S + fo->measure("NEXT 99 P", tz) : 0.0f;
    float bw = snap(pad + 8.0f * S + wName + 28.0f * S + wRight + 8.0f * S + pad);
    if (bw < 360.0f * S) bw = snap(360.0f * S);
    bw = keep_width(g_aeB, bw);
    const float listY = headH + 6.0f * S, bh = snap(pad + listY + (float)V * rowH + pad);
    // the points box and the description under it
    const char* pl = gtr("Alter Ego Points", "Points Alter Ego");
    char pv[24] = "--"; if (last.pointsOk) sprintf(pv, "%d/1000", last.points);
    const float jw = snap(pad + fo->measure(pl, tz) + 16.0f * S + pad), jh = snap(pad + headH + 6.0f * S + rowH + pad);
    { const float need = jw + gap + snap(560.0f * S); if (bw < need) bw = snap(need); }   // the description : about two lines
    char dTitle[96] = "", dBody[400] = "";
    const int cr = last.cursor >= last.top && last.cursor < last.top + nRows ? last.cursor - last.top : -1;
    if (cr >= 0) { strcpy(dTitle, names[cr]); jp_clean(native_faith_text(last.row[cr].id, true), dBody, sizeof(dBody)); }
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    const float totalH = bh + gap + jh;
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + totalH > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - totalH); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float by0 = by;                                    // its rest place : the boxes under it are placed from it
    by = snap(by + (1.0f - tO) * 4.0f * S);
    // ======== the list ========
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, W = bw - 2.0f * pad, ly = snap(by + pad + listY), hy = snap(by + pad + headH * 0.5f);
    rrect(dev, L, snap(by + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    for (int i = 0; i < nRows; ++i) if (((i + last.top) & 1) == 0) rrect(dev, L, snap(ly + (float)i * rowH), W, rowH, 3.0f * S, with_alpha(0x18FFFFFFu, A), with_alpha(0x10FFFFFFu, A));
    if (cr >= 0) {
        const float targetY = ly + (float)cr * rowH;
        if (g_aeB.curY < 0.0f) g_aeB.curY = targetY;
        g_aeB.curY += (targetY - g_aeB.curY) * (1.0f - expf(-dt * 30.0f));
        if (fabsf(targetY - g_aeB.curY) < 0.3f) g_aeB.curY = targetY;
        const float y = snap(g_aeB.curY), r = rowH * 0.5f;
        rrect_clip_begin(dev, L, y, W, rowH, r);
        party_selframe(dev, L, y, W, rowH, f.t, A, 0);
        rrect_clip_end(dev);
        rrect_stroke(dev, L, y, W, rowH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
        if (last.focused) {
            const float hand = snap(k.tz * 1.75f), cy = g_aeB.curY + rowH * 0.5f;
            const float hx = bx - hand * 0.35f + party_cursor_bob(f.t, hand);
            if (g_handTex) menu_hand(dev, g_handTex, hx, cy, hand, 0);
        }
    } else g_aeB.curY = -1.0f;
    if (last.n > last.vis) {
        const float rx = bx + bw - k.bi - (pad - k.bi) * 0.5f - 1.0f * S, th = (float)V * rowH;
        const float th2 = th * (float)last.vis / (float)last.n, ty2 = ly + th * (float)last.top / (float)last.n;
        rrect(dev, rx, ly, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
        rrect(dev, rx, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, A), with_alpha(0xC0FFDA8Au, A));
    }
    {   // the mouse : the client's hand follows, a click validates (a category opens its abilities ; an ability : its yes / no)
        const MouseState* ms = f.mouse;
        int mrow = -1;
        if (F0.open && last.focused && ms && ms->focused && ms->x >= L && ms->x < L + W && ms->y >= ly && ms->y < ly + (float)nRows * rowH)
            mrow = last.top + (int)((ms->y - ly) / rowH);
        if (F0.open) {
            g_hit[9][0] = bx / f.screenW; g_hit[9][1] = by / f.screenH; g_hit[9][2] = bw / f.screenW; g_hit[9][3] = totalH / f.screenH;
            const char* wn = abil ? "fp_cat2" : "fp_cat";
            if (mrow >= 0 && mrow + 1 != g_aeB.hoverRow && mrow != F0.cursor) native_textlist_hover(wn, mrow);
            g_aeB.hoverRow = mrow + 1;
            if (mrow >= 0 && ms->clicked) native_textlist_pick(wn, mrow);
        }
    }
    fo->begin(dev);
    panel_title(fo, dev, L, hy, gtr("Alter Ego Points", "Points Alter Ego"), tz, A, sh, k.ow);
    if (last.pointsOk) { char hr[24]; sprintf(hr, "%d P", last.points); fo->draw_lc(dev, snap(L + W - fo->measure(hr, tz * 0.9f)), hy, hr, tz * 0.9f, with_alpha(0xFF93A6BEu, A), sh, k.ow); }
    for (int i = 0; i < nRows; ++i) {
        const NativeJpRow& r = last.row[i];
        const float cy = snap(ly + (float)i * rowH + rowH * 0.5f);
        const bool me = i == cr, grey = abil && r.colLvl == GREY, maxed = abil && r.colLvl == BLUE;
        fo->draw_lc(dev, snap(L + 8.0f * S), cy, names[i], tz, with_alpha(grey ? 0xFF6E7C8Eu : me ? 0xFFFFFFFFu : 0xFFC9D3E0u, A), sh, k.ow);
        if (!abil) continue;
        char lv[16]; sprintf(lv, "%d/%d", r.lvl, r.max);
        const float costW = fo->measure("NEXT 99 P", tz);
        fo->draw_lc(dev, snap(L + W - 8.0f * S - costW - 18.0f * S - fo->measure(lv, tz)), cy, lv, tz, with_alpha(maxed ? 0xFF6FB4FFu : grey ? 0xFF6E7C8Eu : 0xFFF2F5FAu, A), sh, k.ow);
        if (r.cost >= 0 && !maxed) {
            char c[24]; sprintf(c, "NEXT %d P", r.cost);
            fo->draw_lc(dev, snap(L + W - 8.0f * S - fo->measure(c, tz)), cy, c, tz, with_alpha(r.colCost == GREY || grey ? 0xFF6E7C8Eu : 0xFFE8D9B0u, A), sh, k.ow);
        }
    }
    // ======== under it : the points (left), the description (right) ========
    const float y2 = snap(by + bh + gap), sl = by - by0;     // sl : the opening slide, shared by the boxes under it
    float jx = bx, jy = y2;
    g_frameJoin = menu_place_at(f, __LINE__, jx, jy, bx, y2 - sl, jw, jh);   // glued under the list (theme kit)
    draw_themed_box(dev, f.skin, jx, jy, jw, jh, C.muBox, A, S);
    {
        const float Lb = jx + pad, Rb = jx + jw - pad, hyb = snap(jy + pad + headH * 0.5f), cy = snap(jy + pad + headH + 6.0f * S + rowH * 0.5f);
        rrect(dev, Lb, snap(jy + pad + headH), Rb - Lb, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
        fo->begin(dev);
        panel_title(fo, dev, Lb, hyb, pl, tz, A, sh, k.ow);
        fo->draw_lc(dev, snap(Rb - fo->measure(pv, tz)), cy, pv, tz, with_alpha(last.points > 999 ? 0xFF6FB4FFu : 0xFFF2F5FAu, A), sh, k.ow);
    }
    if (dTitle[0]) {
        float dx = snap(bx + jw + gap); const float dw = snap(bw - jw - gap);
        if (dw > 120.0f * S) {
            char lines[6][96]; const int nl = jp_wrap(fo, dBody, tz * 0.95f, dw - 2.0f * pad - 10.0f * S, lines, 6);
            const float need = snap(pad + headH + 6.0f * S + (float)nl * rowH + pad), dh = jh > need ? jh : need;
            float dy = y2; g_frameJoin = menu_place_at(f, __LINE__, dx, dy, dx, y2 - sl, dw, dh);   // glued beside / under (theme kit)
            draw_themed_box(dev, f.skin, dx, dy, dw, dh, C.muBox, A, S);
            hit_extend(9, dy + dh, f.screenH);               // a long description grows past jh : its clicks stay ours
            const float Ld = dx + pad, hyd = snap(dy + pad + headH * 0.5f), lyd = dy + pad + headH + 6.0f * S;
            rrect(dev, Ld, snap(dy + pad + headH), dw - 2.0f * pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
            fo->begin(dev);
            fo->draw_lc(dev, Ld, hyd, dTitle, tz * 0.95f, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
            for (int i = 0; i < nl; ++i) fo->draw_lc(dev, snap(Ld + 10.0f * S), snap(lyd + (float)i * rowH + rowH * 0.5f), lines[i], tz * 0.95f, with_alpha(0xFFC9D3E0u, A), sh, k.ow);
        }
    }
}

// Alter Ego -> Change Celestite : one box, the type's slots on the left (fe_equip : a Lv badge, the Celestite set) and the
// Celestite owned on the right (fe_inven : icon, name in the client's colour), the description under it. Both lists stay
// the client's (their cursor, their picks, the 0x0C5 it sends) ; a click on the other list hands it the focus first.
namespace {
Block g_celB; unsigned g_celMs = 0;
struct CelText { bool ok; int tries; DWORD next; char name[64]; char desc[400]; };
CelText g_celT[64];
const CelText* cel_text(int n) {                    // item 0x72F0 + n, read once from the item DAT (retried every 2 s, 5 times)
    if (n < 1 || n > 63) return 0;
    CelText& t = g_celT[n];
    if (t.ok) return &t;
    const DWORD now = GetTickCount();
    if (t.tries >= 5 || (t.tries && (int)(now - t.next) < 0)) return 0;
    ++t.tries; t.next = now + 2000;
    static unsigned char rec[0x2BD]; ItemText it;
    if (read_item_record_head(0x72F0u + (unsigned)n, rec, sizeof(rec)) && item_text_parse(rec, sizeof(rec), 0x72F0u + (unsigned)n, it)) {
        snprintf(t.name, sizeof(t.name), "%s", it.name); jp_clean(it.desc, t.desc, sizeof(t.desc)); t.ok = true; return &t;
    }
    if (t.tries == 5) windower::debug::log("NATIVEUI celestite %d : item %u not read (5 tries)", n, 0x72F0u + (unsigned)n);
    return 0;
}
u32 cel_rgb(unsigned c) {                           // the client's row colour, in ours
    if (c == 0x80804020u) return 0xFFFFB45Au;       // the Celestite picked : orange
    if (c == 0x80509050u) return 0xFF7CE07Cu;       // set in this type : green
    if (c == 0x80404040u) return 0xFF6E7C8Eu;       // not changeable here : grey
    return 0xFFE4EAF2u;
}
}
void celestite_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_celB.vis = 0.0f; g_celB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_celMs ? (float)(now - g_celMs) / 1000.0f : 0.0f; g_celMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeCelestite& K0 = native_celestite();
    static NativeCelestite last;
    if (K0.open) last = K0;
    if (!block_ease(g_celB, K0.open, now, dt) || last.equip.uiW <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, rowH = snap(k.capH * 0.98f), headH = snap(18.0f * S), gap = snap(6.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_celB.openMs) / 1000.0f) / 0.08f);
    const float A = g_celB.vis * tO; if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    static const char* TYPE_EN[6] = { "Tank", "Melee Fighter", "Ranged Fighter", "Offensive Caster", "Healer", "Support" };
    static const char* TYPE_FR[6] = { "Tank", "Combattant au corps \xC3\xA0 corps", "Combattant \xC3\xA0 distance", "Lanceur offensif", "Soigneur", "Soutien" };
    const int nE = last.equip.n - last.equip.top < last.equip.vis ? last.equip.n - last.equip.top : last.equip.vis;
    const int nI = last.inven.n - last.inven.top < last.inven.vis ? last.inven.n - last.inven.top : last.inven.vis;
    float wName = fo->measure("Celestite (M. Def.)", tz);
    for (int i = 0; i < nI; ++i) { const CelText* t = cel_text(last.inven.cel[i]); if (t) { const float w = fo->measure(t->name, tz); if (w > wName) wName = w; } }
    const float badgeW = snap(fo->measure("Lv3", tz * 0.8f) + 10.0f * S), iconZ = snap(rowH - 4.0f * S);
    const float colW = snap(10.0f * S + (badgeW > iconZ ? badgeW : iconZ) + 8.0f * S + wName + 10.0f * S);
    const float bw = keep_width(g_celB, snap(pad + colW + gap + colW + pad));
    const int V = nE > nI ? nE : nI; const int Vr = V < 6 ? 6 : V;
    const float listY = headH + 6.0f * S;
    const float bh = snap(pad + listY + (float)Vr * rowH + pad);
    // the description : what the focused list's hand is on
    int selN = 0;
    if (last.inven.focused) { const int r = last.inven.cursor - last.inven.top; if (r >= 0 && r < nI) selN = last.inven.cel[r]; }
    else { const int r = last.equip.cursor - last.equip.top; if (r >= 0 && r < nE) selN = last.equip.cel[r]; }
    const CelText* sel = cel_text(selN);
    char lines[6][96]; int nl = 0;
    if (sel) nl = jp_wrap(fo, sel->desc, tz * 0.95f, bw - 2.0f * pad - 10.0f * S, lines, 6);
    const float dh = snap(pad + headH + 6.0f * S + (float)(nl > 2 ? nl : 2) * rowH + pad);
    const float sx = f.screenW / (float)last.equip.uiW, sy = f.screenH / (float)last.equip.uiH;
    float bx = snap((float)last.equip.rx0 * sx), by = snap((float)last.equip.ry0 * sy);
    const float totalH = bh + gap + dh;
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + totalH > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - totalH); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float by0 = by;                                    // its rest place : the description is placed from it
    by = snap(by + (1.0f - tO) * 4.0f * S);
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L1 = bx + pad, L2 = bx + pad + colW + gap, ly = snap(by + pad + listY), hy = snap(by + pad + headH * 0.5f);
    rrect(dev, L1, snap(by + pad + headH), bw - 2.0f * pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    rrect(dev, snap(L2 - gap * 0.5f), ly, 1.0f, (float)Vr * rowH, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    for (int i = 0; i < Vr; ++i) if ((i & 1) == 0) {
        rrect(dev, L1, snap(ly + (float)i * rowH), colW, rowH, 3.0f * S, with_alpha(0x14FFFFFFu, A), with_alpha(0x0CFFFFFFu, A));
        rrect(dev, L2, snap(ly + (float)i * rowH), colW, rowH, 3.0f * S, with_alpha(0x14FFFFFFu, A), with_alpha(0x0CFFFFFFu, A));
    }
    // the picks : the slot picked (a gold rim), the Celestite picked (orange, from its colour)
    if (last.picked >= last.equip.top && last.picked < last.equip.top + nE)
        rrect_stroke(dev, L1, snap(ly + (float)(last.picked - last.equip.top) * rowH), colW, rowH, rowH * 0.5f, with_alpha(0xD0FFDA8Au, A), 1.5f * S);
    if (last.pickedRow >= last.inven.top && last.pickedRow < last.inven.top + nI)
        rrect_stroke(dev, L2, snap(ly + (float)(last.pickedRow - last.inven.top) * rowH), colW, rowH, rowH * 0.5f, with_alpha(0xD0FFB45Au, A), 1.5f * S);
    // the focused list's cursor : the party glass and the hand
    const bool invF = last.inven.focused;
    const NativeCelList& FL = invF ? last.inven : last.equip;
    const int fN = invF ? nI : nE, cr = FL.cursor - FL.top;
    const float cX = invF ? L2 : L1;
    if (cr >= 0 && cr < fN) {
        const float targetY = ly + (float)cr * rowH;
        static float lastX = -1.0f;
        if (g_celB.curY < 0.0f || lastX != cX) g_celB.curY = targetY;
        lastX = cX;
        g_celB.curY += (targetY - g_celB.curY) * (1.0f - expf(-dt * 30.0f));
        if (fabsf(targetY - g_celB.curY) < 0.3f) g_celB.curY = targetY;
        const float y = snap(g_celB.curY), r = rowH * 0.5f;
        rrect_clip_begin(dev, cX, y, colW, rowH, r);
        party_selframe(dev, cX, y, colW, rowH, f.t, A, 0);
        rrect_clip_end(dev);
        rrect_stroke(dev, cX, y, colW, rowH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
        const float hand = snap(k.tz * 1.75f), cy = g_celB.curY + rowH * 0.5f;
        const float hx = cX - hand * 0.35f + party_cursor_bob(f.t, hand);
        if (g_handTex) menu_hand(dev, g_handTex, hx, cy, hand, 0);
    } else g_celB.curY = -1.0f;
    // the Lv badges (gold Lv3, silver Lv2, bronze Lv1) and the icons
    for (int i = 0; i < nE; ++i) {
        const int lv = last.equip.badge[i]; if (lv < 1 || lv > 3) continue;
        static const u32 BC[4] = { 0, 0xFFB07848u, 0xFFB8C2CEu, 0xFFE8C46Au };
        const float y = snap(ly + (float)i * rowH + 3.0f * S);
        rrect(dev, snap(L1 + 8.0f * S), y, badgeW, rowH - 6.0f * S, 3.0f * S, with_alpha(BC[lv], A * 0.95f), with_alpha(mix(BC[lv], 0xFF000000u, 0.35f), A * 0.95f));
    }
    for (int i = 0; i < nI; ++i) {
        const u32 tex = list_icon(f, 3, 0x72F0u + (unsigned)last.inven.cel[i]);
        const float ix = snap(L2 + 8.0f * S), iy = snap(ly + (float)i * rowH + 2.0f * S);
        const float a = A * (last.inven.col[i] == 0x80404040u ? 0.5f : 1.0f);
        if (tex) { dTexQuadState(dev, tex); tquad(dev, ix, iy, iconZ, iconZ, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a)); dSetTex(dev, 0, 0); cs(dev); }
        else disc(dev, ix + iconZ * 0.5f, iy + iconZ * 0.5f, iconZ * 0.3f, with_alpha(0xFF9FB0C6u, a));
    }
    // the mouse : a row of the focused list moves its hand ; a click picks (the other list is handed the focus first)
    {
        const MouseState* ms = f.mouse;
        if (K0.open) {
            g_hit[9][0] = bx / f.screenW; g_hit[9][1] = by / f.screenH; g_hit[9][2] = bw / f.screenW; g_hit[9][3] = totalH / f.screenH;
            int list = -1, row = -1;
            if (ms && ms->focused && ms->y >= ly) {
                const int r = (int)((ms->y - ly) / rowH);
                if (ms->x >= L1 && ms->x < L1 + colW && r < nE) { list = 0; row = last.equip.top + r; }
                if (ms->x >= L2 && ms->x < L2 + colW && r < nI) { list = 1; row = last.inven.top + r; }
            }
            const int key = list < 0 ? 0 : (list * 100 + row + 1);
            if (list >= 0 && key != g_celB.hoverRow && (list == 1) == invF && row != FL.cursor) native_celestite_hover(list, row);
            g_celB.hoverRow = key;
            if (list >= 0 && ms->clicked) native_celestite_pick(list, row);
        }
    }
    fo->begin(dev);
    panel_title(fo, dev, L1, hy, last.type >= 0 && last.type < 6 ? gtr(TYPE_EN[last.type], TYPE_FR[last.type]) : "?", tz, A, sh, k.ow);
    if (!last.mayChange) { const char* m = gtr("Mog House only", "Mog House uniquement"); fo->draw_lc(dev, snap(bx + bw - pad - fo->measure(m, tz * 0.85f)), hy, m, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow); }
    for (int i = 0; i < nE; ++i) {
        const float cy = snap(ly + (float)i * rowH + rowH * 0.5f);
        const int lv = last.equip.badge[i];
        if (lv >= 1 && lv <= 3) { char b[8]; sprintf(b, "Lv%d", lv); fo->draw_lc(dev, snap(L1 + 8.0f * S + (badgeW - fo->measure(b, tz * 0.8f)) * 0.5f), cy, b, tz * 0.8f, with_alpha(0xFF1A1E26u, A), with_alpha(0x60FFFFFFu, A), 0.0f); }
        const CelText* t = cel_text(last.equip.cel[i]);
        const float nx = snap(L1 + 8.0f * S + badgeW + 8.0f * S);
        if (last.equip.cel[i]) fo->draw_lc(dev, nx, cy, t ? t->name : "...", tz, with_alpha(!invF && i == cr ? 0xFFFFFFFFu : 0xFFE4EAF2u, A), sh, k.ow);
        else fo->draw_lc(dev, nx, cy, "-", tz, with_alpha(0xFF6E7C8Eu, A), sh, k.ow);
    }
    for (int i = 0; i < nI; ++i) {
        const float cy = snap(ly + (float)i * rowH + rowH * 0.5f);
        const CelText* t = cel_text(last.inven.cel[i]);
        fo->draw_lc(dev, snap(L2 + 8.0f * S + iconZ + 8.0f * S), cy, t ? t->name : "...", tz, with_alpha(cel_rgb(last.inven.col[i]), A), sh, k.ow);
    }
    // ======== the description ========
    float dx = bx, dy = snap(by + bh + gap);
    g_frameJoin = menu_place_at(f, __LINE__, dx, dy, bx, dy - (by - by0), bw, dh);   // glued under the slots (theme kit)
    draw_themed_box(dev, f.skin, dx, dy, bw, dh, C.muBox, A, S);
    if (sel) {
        const float Ld = dx + pad, hyd = snap(dy + pad + headH * 0.5f), lyd = dy + pad + headH + 6.0f * S;
        rrect(dev, Ld, snap(dy + pad + headH), bw - 2.0f * pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
        fo->begin(dev);
        fo->draw_lc(dev, Ld, hyd, sel->name, tz * 0.95f, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
        for (int i = 0; i < nl; ++i) fo->draw_lc(dev, snap(Ld + 10.0f * S), snap(lyd + (float)i * rowH + rowH * 0.5f), lines[i], tz * 0.95f, with_alpha(0xFFC9D3E0u, A), sh, k.ow);
    }
}

// Status -> Merit Points -> Categories (meritcat), laid out as Job Points : on top the categories, or a category's merits
// (job categories in two groups, each under its header) ; under it, the merit points and the category's Combo Total/Max
// (meritinf) on the left, the description on the right. Names / descriptions : the client's d_msg (native_merit_text).
namespace { Block g_mcB; unsigned g_mcMs = 0; }
void meritcat_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_mcB.vis = 0.0f; g_mcB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_mcMs ? (float)(now - g_mcMs) / 1000.0f : 0.0f; g_mcMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeMeritCat& K0 = native_merit_cat();
    static NativeMeritCat last;
    if (K0.open) last = K0;
    if (!block_ease(g_mcB, K0.open, now, dt) || last.uiW <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, rowH = snap(k.capH * 0.92f), headH = snap(18.0f * S), gap = snap(6.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_mcB.openMs) / 1000.0f) / 0.08f);
    const float A = g_mcB.vis * tO; if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A), GREY = 0x80404040u, BLUE = 0x802060A0u;
    const bool merits = last.cat != 0;
    const int nRows = last.n - last.top < last.vis ? last.n - last.top : last.vis, V = last.vis;
    // the rows' texts
    char names[16][96]; int grp[16];
    { int g = last.top > 0 ? 1 : 0; for (int i = 0; i < nRows; ++i) { if (last.row[i].header) ++g; grp[i] = g; } }
    float wName = 0.0f;
    for (int i = 0; i < nRows; ++i) {
        const NativeMeritRow& r = last.row[i];
        if (r.header) sprintf(names[i], gtr("Group %d", "Groupe %d"), grp[i]);
        else { jp_clean(native_merit_text(r.id, false), names[i], sizeof(names[i])); if (!names[i][0]) strcpy(names[i], "..."); }
        const float w = fo->measure(names[i], tz); if (w > wName) wName = w;
    }
    const float wRight = merits ? fo->measure("15", tz) + 18.0f * S + fo->measure("NEXT 99 P", tz) : fo->measure("G1 10/10   G2 10/10", tz * 0.9f);
    float bw = snap(pad + 8.0f * S + wName + 28.0f * S + wRight + 8.0f * S + pad);
    bw = keep_width(g_mcB, bw);
    // a category's state : spent / cap of a group (cat, or cat + 26 its group 2) ; full = capped
    auto grpTxt = [&](int c, char* out) -> int { const int sp = c >= 0 && c < 96 ? last.spentAll[c] : 0, cp = c >= 0 && c < 96 ? last.capAll[c] : -1;
        if (cp <= 0) { out[0] = 0; return 0; } sprintf(out, "%d/%d", sp, cp); return sp >= cp ? 2 : sp > 0 ? 1 : 0; };
    const char* l1 = gtr("Merit Points", "Merit Points"); const char* l2 = gtr("Combo Total/Max", "Total / max");
    const float jw = snap(pad + (fo->measure(l2, tz) > fo->measure(l1, tz) ? fo->measure(l2, tz) : fo->measure(l1, tz)) + 16.0f * S + fo->measure("10/10 152/152", tz) + pad);
    const float jh = snap(pad + headH + 6.0f * S + 2.0f * rowH + pad);
    { const float need = jw + gap + snap(560.0f * S); if (bw < need) bw = snap(need); }
    const float listY = headH + 6.0f * S, bh = snap(pad + listY + (float)V * rowH + pad);
    // the description : what the hand is on
    char dTitle[96] = "", dBody[400] = "";
    const int cr = last.cursor >= last.top && last.cursor < last.top + nRows ? last.cursor - last.top : -1;
    if (cr >= 0 && !last.row[cr].header) { strcpy(dTitle, names[cr]); jp_clean(native_merit_text(last.row[cr].id, true), dBody, sizeof(dBody)); }
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    const float totalH = bh + gap + jh;
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + totalH > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - totalH); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float by0 = by;                                    // its rest place : the boxes under it are placed from it
    by = snap(by + (1.0f - tO) * 4.0f * S);
    // ======== the list ========
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, W = bw - 2.0f * pad, ly = snap(by + pad + listY), hy = snap(by + pad + headH * 0.5f);
    rrect(dev, L, snap(by + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    for (int i = 0; i < nRows; ++i) {
        const float y = snap(ly + (float)i * rowH);
        if (last.row[i].header) {                              // the group's gauge : gold filling, blue once capped
            const int c = grp[i] == 2 ? last.cat + 26 : last.cat;
            const int sp = c < 96 ? last.spentAll[c] : 0, cp = last.row[i].cap > 0 ? last.row[i].cap : (c < 96 ? last.capAll[c] : 0);
            const float gx = snap(L + 4.0f * S + fo->measure(names[i], tz * 0.9f) + 14.0f * S), gw = snap(L + W - 8.0f * S - fo->measure("10/10  MAX", tz * 0.9f) - 12.0f * S - gx);
            const float gy = snap(y + rowH * 0.5f - 2.0f * S);
            rrect(dev, L, snap(y + rowH - 2.0f * S), W, 1.0f, 0.0f, with_alpha(0x40FFDA8Au, A), with_alpha(0x40FFDA8Au, A));
            if (gw > 20.0f * S && cp > 0) {
                const float fr = sp >= cp ? 1.0f : (float)sp / (float)cp;
                rrect(dev, gx, gy, gw, 4.0f * S, 2.0f * S, with_alpha(0x40FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
                if (fr > 0.0f) rrect(dev, gx, gy, snap(gw * fr), 4.0f * S, 2.0f * S, with_alpha(sp >= cp ? 0xF06FB4FFu : 0xE0FFDA8Au, A), with_alpha(sp >= cp ? 0xD04A90E0u : 0xC0E8B860u, A));
            }
        }
        else if (((i + last.top) & 1) == 0) rrect(dev, L, y, W, rowH, 3.0f * S, with_alpha(0x18FFFFFFu, A), with_alpha(0x10FFFFFFu, A));
    }
    if (cr >= 0) {
        const float targetY = ly + (float)cr * rowH;
        if (g_mcB.curY < 0.0f) g_mcB.curY = targetY;
        g_mcB.curY += (targetY - g_mcB.curY) * (1.0f - expf(-dt * 30.0f));
        if (fabsf(targetY - g_mcB.curY) < 0.3f) g_mcB.curY = targetY;
        const float y = snap(g_mcB.curY), r = rowH * 0.5f;
        rrect_clip_begin(dev, L, y, W, rowH, r);
        party_selframe(dev, L, y, W, rowH, f.t, A, 0);
        rrect_clip_end(dev);
        rrect_stroke(dev, L, y, W, rowH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
        if (last.focused) {
            const float hand = snap(k.tz * 1.75f), cy = g_mcB.curY + rowH * 0.5f;
            const float hx = bx - hand * 0.35f + party_cursor_bob(f.t, hand);
            if (g_handTex) menu_hand(dev, g_handTex, hx, cy, hand, 0);
        }
    } else g_mcB.curY = -1.0f;
    if (last.n > last.vis) {
        const float rx = bx + bw - k.bi - (pad - k.bi) * 0.5f - 1.0f * S, th = (float)V * rowH;
        const float th2 = th * (float)last.vis / (float)last.n, ty2 = ly + th * (float)last.top / (float)last.n;
        rrect(dev, rx, ly, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
        rrect(dev, rx, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, A), with_alpha(0xC0FFDA8Au, A));
    }
    {   // the mouse : the client's hand follows (its page scrolled first), a click validates
        const MouseState* ms = f.mouse;
        int mrow = -1;
        if (K0.open && last.focused && ms && ms->focused && ms->x >= L && ms->x < L + W && ms->y >= ly && ms->y < ly + (float)nRows * rowH)
            mrow = last.top + (int)((ms->y - ly) / rowH);
        if (K0.open) {
            g_hit[9][0] = bx / f.screenW; g_hit[9][1] = by / f.screenH; g_hit[9][2] = bw / f.screenW; g_hit[9][3] = totalH / f.screenH;
            if (mrow >= 0 && mrow + 1 != g_mcB.hoverRow && mrow != K0.cursor) native_textlist_hover("meritcat", mrow);
            g_mcB.hoverRow = mrow + 1;
            if (mrow >= 0 && ms->clicked) native_textlist_pick("meritcat", mrow);
        }
    }
    fo->begin(dev);
    {
        char title[96]; if (merits) { jp_clean(native_merit_text(last.cat, false), title, sizeof(title)); if (!title[0]) strcpy(title, "..."); } else strcpy(title, gtr("Categories", "Cat\xC3\xA9gories"));
        panel_title(fo, dev, L, hy, title, tz, A, sh, k.ow);
    }
    for (int i = 0; i < nRows; ++i) {
        const NativeMeritRow& r = last.row[i];
        const float cy = snap(ly + (float)i * rowH + rowH * 0.5f);
        const bool me = i == cr;
        if (r.header) {
            fo->draw_lc(dev, snap(L + 4.0f * S), cy, names[i], tz * 0.9f, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
            const int c = grp[i] == 2 ? last.cat + 26 : last.cat;
            const int sp = c < 96 ? last.spentAll[c] : 0, cp = r.cap > 0 ? r.cap : (c < 96 ? last.capAll[c] : 0);
            if (cp > 0) {
                char t[24]; const bool full = sp >= cp;
                sprintf(t, full ? "%d/%d  MAX" : "%d/%d", sp, cp);
                fo->draw_lc(dev, snap(L + W - 8.0f * S - fo->measure(t, tz * 0.9f)), cy, t, tz * 0.9f, with_alpha(full ? 0xFF6FB4FFu : 0xFFF2F5FAu, A), sh, k.ow);
            }
            continue;
        }
        const bool grey = merits && r.colName == GREY, maxed = merits && r.colLvl == BLUE;
        fo->draw_lc(dev, snap(L + 8.0f * S), cy, names[i], tz, with_alpha(grey ? 0xFF6E7C8Eu : me ? 0xFFFFFFFFu : 0xFFC9D3E0u, A), sh, k.ow);
        if (!merits) {                                         // the category's state : spent / cap (a job : its two groups)
            static const u32 SC[3] = { 0xFF93A6BEu, 0xFFE8D9B0u, 0xFF6FB4FFu };   // none spent, some, capped
            const float z = tz * 0.9f; float x = L + W - 8.0f * S;
            char a1[16], a2[16]; const int s1 = grpTxt(r.id, a1);
            if (r.id >= 6 && r.id <= 28 && r.id != 26) {
                const int s2 = grpTxt(r.id + 26, a2);
                if (a2[0]) { x -= fo->measure(a2, z); fo->draw_lc(dev, snap(x), cy, a2, z, with_alpha(SC[s2], A), sh, k.ow); x -= fo->measure("G2 ", z); fo->draw_lc(dev, snap(x), cy, "G2", z, with_alpha(0xFF6E7C8Eu, A), sh, k.ow); x -= 12.0f * S; }
                if (a1[0]) { x -= fo->measure(a1, z); fo->draw_lc(dev, snap(x), cy, a1, z, with_alpha(SC[s1], A), sh, k.ow); x -= fo->measure("G1 ", z); fo->draw_lc(dev, snap(x), cy, "G1", z, with_alpha(0xFF6E7C8Eu, A), sh, k.ow); }
            } else if (a1[0]) { x -= fo->measure(a1, z); fo->draw_lc(dev, snap(x), cy, a1, z, with_alpha(SC[s1], A), sh, k.ow); }
            continue;
        }
        char lv[8]; sprintf(lv, "%d", r.lvl);
        const float costW = fo->measure("NEXT 99 P", tz);
        fo->draw_lc(dev, snap(L + W - 8.0f * S - costW - 18.0f * S - fo->measure(lv, tz)), cy, lv, tz, with_alpha(maxed ? 0xFF6FB4FFu : grey ? 0xFF6E7C8Eu : 0xFFF2F5FAu, A), sh, k.ow);
        if (r.cost >= 0 && !maxed) {
            char c[24]; sprintf(c, "NEXT %d P", r.cost);
            fo->draw_lc(dev, snap(L + W - 8.0f * S - fo->measure(c, tz)), cy, c, tz, with_alpha(r.colCost == GREY || grey ? 0xFF6E7C8Eu : 0xFFE8D9B0u, A), sh, k.ow);
        }
    }
    // ======== under it : the merit points and the Combo Total/Max (left), the description (right) ========
    const float y2 = snap(by + bh + gap), sl = by - by0;     // sl : the opening slide, shared by the boxes under it
    float jx = bx, jy = y2;
    g_frameJoin = menu_place_at(f, __LINE__, jx, jy, bx, y2 - sl, jw, jh);   // glued under the list (theme kit)
    draw_themed_box(dev, f.skin, jx, jy, jw, jh, C.muBox, A, S);
    {
        const float Lb = jx + pad, Rb = jx + jw - pad, lyb = jy + pad;
        char v1[24] = "- P", v2[40] = "";
        if (last.meritsLeft >= 0) sprintf(v1, "%d P", last.meritsLeft);
        char a2[16] = "", b2[16] = "";
        if (last.spent >= 0 && last.cap > 0) sprintf(a2, "%d/%d", last.spent, last.cap);
        if (last.spent2 >= 0 && last.cap2 > 0) sprintf(b2, "%d/%d", last.spent2, last.cap2);
        if (b2[0]) sprintf(v2, "%s  %s", b2, a2); else strcpy(v2, a2);
        const float c1 = snap(lyb + rowH * 0.5f), c2 = snap(lyb + headH + 6.0f * S + rowH * 0.5f), c3 = snap(lyb + headH + 6.0f * S + rowH * 1.5f);
        rrect(dev, Lb, snap(lyb + headH), Rb - Lb, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
        fo->begin(dev);
        panel_title(fo, dev, Lb, c1, l1, tz, A, sh, k.ow);
        fo->draw_lc(dev, snap(Rb - fo->measure(v1, tz)), c1, v1, tz, with_alpha(0xFFF2F5FAu, A), sh, k.ow);
        fo->draw_lc(dev, Lb, c2, l2, tz, with_alpha(0xFF93A6BEu, A), sh, k.ow);
        const bool full = last.cap > 0 && last.spent >= last.cap;
        if (v2[0]) fo->draw_lc(dev, snap(Rb - fo->measure(v2, tz)), c3, v2, tz, with_alpha(full ? 0xFF6FB4FFu : 0xFFF2F5FAu, A), sh, k.ow);
    }
    if (dTitle[0]) {
        float dx = snap(bx + jw + gap); const float dw = snap(bw - jw - gap);
        char lines[6][96]; const int nl = jp_wrap(fo, dBody, tz * 0.95f, dw - 2.0f * pad - 10.0f * S, lines, 6);
        const float need = snap(pad + headH + 6.0f * S + (float)nl * rowH + pad), dh = jh > need ? jh : need;
        float dy = y2; g_frameJoin = menu_place_at(f, __LINE__, dx, dy, dx, y2 - sl, dw, dh);   // glued beside / under (theme kit)
        draw_themed_box(dev, f.skin, dx, dy, dw, dh, C.muBox, A, S);
        hit_extend(9, dy + dh, f.screenH);                   // a long description grows past jh : its clicks stay ours
        const float Ld = dx + pad, hyd = snap(dy + pad + headH * 0.5f), lyd = dy + pad + headH + 6.0f * S;
        rrect(dev, Ld, snap(dy + pad + headH), dw - 2.0f * pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
        fo->begin(dev);
        fo->draw_lc(dev, Ld, hyd, dTitle, tz * 0.95f, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
        for (int i = 0; i < nl; ++i) fo->draw_lc(dev, snap(Ld + 10.0f * S), snap(lyd + (float)i * rowH + rowH * 0.5f), lines[i], tz * 0.95f, with_alpha(0xFFC9D3E0u, A), sh, k.ow);
    }
}

// The main menu's Equipment : the 4 x 4 grid (the client's order : Main Sub Range Ammo / Head Neck L.Ear R.Ear / Body
// Hands L.Ring R.Ring / Back Waist Legs Feet), Attack / Defense and the 8 resists under it ; the slot's item list beside
// it (the client's colours) ; the item card of what the hand is on. The client does the equipping (0x050).
namespace { Block g_eqB, g_elB; unsigned g_eqMs = 0; bool g_eqPreview = false; }
bool equip_preview_toggle() { g_eqPreview = !g_eqPreview; return g_eqPreview; }
// a bag's name, short enough for a list row's right edge : the inventory and the wardrobes (where gear lives) ; the others
// for completeness
static const char* bag_short_name(int bag) {
    switch (bag) {
        case 0:  return gtr("Inventory", "Inventaire");
        case 8:  return gtr("Wardrobe", "Garde-robe");
        case 10: return gtr("Wardrobe 2", "Garde-robe 2"); case 11: return gtr("Wardrobe 3", "Garde-robe 3");
        case 12: return gtr("Wardrobe 4", "Garde-robe 4"); case 13: return gtr("Wardrobe 5", "Garde-robe 5");
        case 14: return gtr("Wardrobe 6", "Garde-robe 6"); case 15: return gtr("Wardrobe 7", "Garde-robe 7");
        case 16: return gtr("Wardrobe 8", "Garde-robe 8");
        case 1: return gtr("Mog Safe", "Coffre"); case 2: return gtr("Storage", "Entrep\xC3\xB4t"); case 4: return gtr("Locker", "Casier");
        case 5: return gtr("Satchel", "Sacoche"); case 6: return gtr("Sack", "Sac"); case 7: return gtr("Case", "Valise"); case 9: return gtr("Mog Safe 2", "Coffre 2");
        default: return 0;
    }
}
// the worn piece's page 2 (augments, rank), cached per slot while its cell is on the grid : the worn card of the comparison
static ItemExtra g_eqsWornX[16]; static unsigned g_eqsWornXid[16];
// the client fills its card's page 2 ONE FRAME AFTER the card (measured 2026-11-27 : empty, then the augments / item level) :
// an empty page never replaces a filled one of the same piece -- an Enter right on arrival kept the empty one
static void eqs_worn_cache(int slot, unsigned id) {
    const ItemExtra* wx = native_item_extra(id);
    if (!wx || slot < 0 || slot > 15) return;
    const bool filled = wx->aug[0] || wx->line[0] || wx->ilvl[0];
    const bool had = g_eqsWornXid[slot] == id && (g_eqsWornX[slot].aug[0] || g_eqsWornX[slot].line[0] || g_eqsWornX[slot].ilvl[0]);
    if (filled || !had) { g_eqsWornX[slot] = *wx; g_eqsWornXid[slot] = id; }
}

// ======== THE EQUIPMENT SHEET (Game UI -> Equipment screen : Sheet, the default ; 2026-11-27) ========
// ONE COMPACT panel for what the screen is opened for : your stats, your gil, changing a piece (the user 2026-11-27 : a body
// silhouette was "too much", the window huge). The header : who you are and your gil. Left : the stats. Centre : the
// client's 4 x 4 grid (its arrows / pad as they are), Attack / Defense / the resists under it. Right, ONE column : on the
// grid the piece worn ; in a slot its candidates -- and under the panel the DUEL : the piece worn beside the candidate.
// The keys, the pad and the validation stay the client's (it equips : AioHUD sends nothing). Sets keep the Classic layout.
static Block g_eqsB, g_eqsLB; static unsigned g_eqsMs = 0;
static float g_eqsCardNeed = 0.0f, g_eqsH = 0.0f, g_eqsRightBot = 0.0f;   // + the right inset's bottom (the comparison goes under it)   // the worn card's bottom (from the panel's top) last frame ; the panel's eased height
static bool equip_sheet_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativeEquip& E0 = native_equip();
    static NativeEquip last;
    if (E0.open) last = E0;
    if (last.setMode) return false;                                       // a set's grid : the Classic view
    const unsigned now = GetTickCount();
    float dt = g_eqsMs ? (float)(now - g_eqsMs) / 1000.0f : 0.0f; g_eqsMs = now; if (dt > 0.1f) dt = 0.1f;
    if (!block_ease(g_eqsB, E0.open, now, dt) || last.uiW <= 0) return true;
    const PersonaMem& D0 = native_persona_data(); static PersonaMem D; if (D0.ok) D = D0;
    Metrics k = metrics(f);   // the sheet's text a size down (2026-11-27 : "trop gros, police, padding") -- cards included
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, gap = snap(7.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_eqsB.openMs) / 1000.0f) / 0.08f);
    const float A = g_eqsB.vis * tO; if (A <= 0.0f) return true;
    const u32 sh = with_alpha(0xC8000000u, A);
    const u32 cLab = 0xFF93A6BEu, cVal = 0xFFE4EAF2u, cGold = 0xFFE8D9B0u, cDim = 0xFF56627Au, cUp = 0xFF7CE07Cu, cDown = 0xFFFF7A6Au;
    static const int SLOT_AT[16] = { 0, 1, 2, 3, 4, 9, 11, 12, 5, 6, 13, 14, 15, 10, 7, 8 };
    static const int ENTRY_OF[16] = { 1, 5, 9, 13, 2, 3, 7, 12, 16, 6, 8, 10, 14, 11, 15, 4 };
    static const char* SLOT_EN[16] = { "Main", "Sub", "Range", "Ammo", "Head", "Body", "Hands", "Legs", "Feet", "Neck", "Waist", "L.Ear", "R.Ear", "L.Ring", "R.Ring", "Back" };
    static const char* SLOT_FR[16] = { "Main", "Bouclier", "Distance", "Munition", "T\xC3\xAAte", "Corps", "Mains", "Jambes", "Pieds", "Cou", "Taille", "Oreille G", "Oreille D", "Anneau G", "Anneau D", "Dos" };
    // ---- the geometry ----
    const float headH = snap(tz * 2.7f);   // two lines : the name + the item level ; the jobs in full
    const float cell = snap(30.0f * S), cg = snap(2.0f * S);
    // YOUR GIL under the stats (2026-11-27 : "il reste la place sous CHR, elargis status s'il le faut") -- the column as wide
    // as the purse needs
    unsigned gil = 0;
    if (last.gilOk) gil = last.gil;                                     // the poller's (rule 6 : no memory read here)
    char gilS[32]; thousands(gil, gilS); strcat(gilS, " G");
    const float coinZ = snap(k.capH * 1.0f), gilW = snap(coinZ + 5.0f * S + fo->measure(gilS, tz));
    const float colS = snap(fmaxf(92.0f * S, gilW)), colB = snap(4.0f * cell + 3.0f * cg), colLmax = snap(310.0f * S);
    // THE RIGHT PANEL AS WIDE AS ITS CONTENT (the user 2026-11-29 : one column of stats in a panel built for two "desequilibre
    // toute la page") : the list's longest name and the card's natural width, measured LAST frame ; never past the old width
    static float s_eqsNeedL = 0.0f, s_eqsNeedC = 0.0f;
    const float colL = snap(fminf(colLmax, fmaxf(200.0f * S, fmaxf(s_eqsNeedL, s_eqsNeedC))));
    float needL = 0.0f, needC = 0.0f;
    // the heights from the CONTENT (2026-11-27 : the stats were spaced to fill a fixed height -- "tres aere")
    const float step0 = snap(tz * 1.4f);
    const float gaugeBlk = snap(tz * 1.3f + 5.0f * S + 8.0f * S), attrStep = snap(tz * 1.2f);
    const float gilBlk = snap(8.0f * S + tz * 1.4f);                  // a hairline, then the purse
    const float statsH = 3.0f * gaugeBlk + 8.0f * S + 7.0f * attrStep + gilBlk;
    const float gridSide = colB + 10.0f * S + step0 + 2.0f * snap(tz * 1.45f);
    const float bodyH = snap(fmaxf(statsH, gridSide));
    // the insets (ip round each column) : the SAME margin between two insets as between the frame and an inset (2026-11-27)
    const float ip = snap(5.0f * S), colGap = snap(2.0f * ip + (pad - ip));
    // TWO PANELS (2026-11-27, "fini le cadre principal apres equip view, la description collee a equip view") :
    //  - the MAIN frame : the header, the stats and the grid, each in its own inset ;
    //  - the DESCRIPTION panel (or the candidates), glued to the main frame's right edge, as tall as the main frame at least,
    //    taller when its content asks (measured last frame : the card swaps whole)
    const float Wm = snap(pad + colS + colGap + colB + pad), Wd = snap(pad + colL + pad);
    const float W = snap(Wm + Wd);                                       // the two together (the mouse, the comparison under)
    float Hw = snap(pad + headH + gap + bodyH + pad);
    if (g_eqsH <= 0.0f || g_eqsB.vis < 0.05f) g_eqsH = Hw;
    g_eqsH = Hw;
    const float H = snap(g_eqsH);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap(16.0f * sx), by = snap((float)last.ry0 * sy);
    if (bx + W > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - W); if (bx < 4.0f) bx = 4.0f;
    if (by + H > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - H); if (by < 4.0f) by = 4.0f;
    by = snap(by + (1.0f - tO) * 4.0f * S);
    // the description panel's height : its content's bottom last frame
    const float dxp = snap(bx + Wm - k.bi);                              // glued : the two borders on one line
    const float yR = snap(by + pad);                                     // its content starts at its own top
    float rightBot = snap(by + H - pad);
    if (g_eqsCardNeed > 0.0f && by + g_eqsCardNeed > rightBot) rightBot = snap(by + g_eqsCardNeed);
    if (last.lopen && (last.lfocused || last.compare) && last.lvis > 0) {
        const float lb = snap(yR + snap(tz * 1.3f) + (float)last.lvis * snap(tz * 1.75f) + 4.0f * S);
        if (lb > rightBot) rightBot = lb;
    }
    const float Hd = snap(rightBot + pad - by);
    g_frameJoin = 0;
    draw_themed_box(dev, f.skin, dxp, by, snap(Wd + k.bi), Hd, C.muBox, A, S);
    g_frameJoin = 0;
    draw_themed_box(dev, f.skin, bx, by, Wm, H, C.muBox, A, S);
    const float L = bx + pad, R = bx + Wm - pad, top = by + pad;
    const float yBody = snap(top + headH + gap);
    const float xS = L, xB = snap(L + colS + colGap), xL = snap(dxp + k.bi + pad);
    auto hair = [&](float x, float y, float w) { rrect(dev, x, snap(y), w, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A)); };
    hair(L, top + headH, R - L);
    {   // the main frame's two insets : a sunk pane each
        const float ir = snap(6.0f * S);
        cs(dev);
        auto inset = [&](float x, float y, float w, float h) {
            rrect(dev, x, y, w, h, ir, with_alpha(0x58080C12u, A), with_alpha(0x58101620u, A));
            rrect_stroke(dev, x, y, w, h, ir, with_alpha(0x34C8D6EAu, A), 1.0f);
            rrect_topcaps(dev, x + 1.0f, y + 1.0f, w - 2.0f, snap(6.0f * S), ir - 1.0f, with_alpha(0x30000000u, A), with_alpha(0x00000000u, A));
        };
        inset(snap(xS - ip), snap(yBody - ip), snap(colS + 2.0f * ip), snap(bodyH + 2.0f * ip));
        inset(snap(xB - ip), snap(yBody - ip), snap(colB + 2.0f * ip), snap(bodyH + 2.0f * ip));
    }
    g_eqsRightBot = by + Hd;
    // ---- the cells (the body), the cursor ----
    int curCell = -1;
    for (int c = 0; c < 16; ++c) if (ENTRY_OF[SLOT_AT[c]] == last.cursor) curCell = c;
    auto cellX = [&](int i) { return snap(xB + (float)i * (cell + cg)); };
    auto cellY = [&](int b) { return snap(yBody + (float)b * (cell + cg)); };
    const MouseState* ms = f.mouse; int mcell = -1;
    const unsigned encMask = party().encumbrance();
    for (int c = 0; c < 16; ++c) {
        const float cx = cellX(c % 4), cy = cellY(c / 4);
        rrect(dev, cx, cy, cell, cell, 6.0f * S, with_alpha(0x80101826u, A), with_alpha(0x80080C14u, A));
        rrect_stroke(dev, cx, cy, cell, cell, 6.0f * S, with_alpha(last.id[SLOT_AT[c]] ? 0x40C8D6EAu : 0x22C8D6EAu, A), 1.0f);
        if (c == curCell) {
            rrect_clip_begin(dev, cx, cy, cell, cell, 6.0f * S);
            party_selframe(dev, cx, cy, cell, cell, f.t, A, 0);
            rrect_clip_end(dev);
            rrect_stroke(dev, cx, cy, cell, cell, 6.0f * S, with_alpha(0xD8FFDA8Au, A), 1.5f * S);
        }
        const unsigned id = last.id[SLOT_AT[c]];
        if (id) {
            const u32 tex = list_icon(f, 3, id);
            const float z = snap(cell - 4.0f * S);
            if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(cx + 2.0f * S), snap(cy + 2.0f * S), z, z, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A)); dSetTex(dev, 0, 0); cs(dev); }
        }
        if ((encMask >> SLOT_AT[c]) & 1u) {
            const float m = snap(7.0f * S), th = snap(2.5f * S); const u32 red = with_alpha(0xD2FF3838u, A);
            seg_soft(dev, cx + m, cy + m, cx + cell - m, cy + cell - m, th, red);
            seg_soft(dev, cx + cell - m, cy + m, cx + m, cy + cell - m, th, red);
        }
        if (ms && ms->focused && ms->x >= cx && ms->x < cx + cell && ms->y >= cy && ms->y < cy + cell) mcell = c;
    }
    // NO HAND here (2026-11-27) : the lit cell / the lit row IS the cursor -- a hand beside it pointed at the wrong cell
    // ---- the candidates (the client's list of the slot under the cursor) ----
    const int nRows = last.lvis > 0 ? (last.ln - last.ltop < last.lvis ? last.ln - last.ltop : last.lvis) : 0;
    const float rowH = snap(tz * 1.75f), lTop = snap(yR + snap(tz * 1.3f)), iz = snap(rowH - 6.0f * S);
    const int cr = last.lopen && last.lcursor >= last.ltop && last.lcursor < last.ltop + nRows ? last.lcursor - last.ltop : -1;
    const bool listHand = last.lfocused || last.compare;
    // the client's list is RIGHT only once the slot is entered : on the grid it still holds another slot's pieces, or every
    // piece at once after a return (measured 2026-11-27 : Back's row showed earrings, then weapons). Shown then only.
    const bool showList = last.lopen && listHand;
    if (showList) {
        for (int i = 0; i < nRows; ++i) if (!last.lrow[i].header && ((i + last.ltop) & 1) == 0)
            rrect(dev, xL, snap(lTop + (float)i * rowH), colL, rowH, 4.0f * S, with_alpha(0x14FFFFFFu, A), with_alpha(0x0CFFFFFFu, A));
        if (cr >= 0) {
            const float targetY = lTop + (float)cr * rowH;
            if (g_eqsLB.curY < 0.0f) g_eqsLB.curY = targetY;
            g_eqsLB.curY += (targetY - g_eqsLB.curY) * (1.0f - expf(-dt * 30.0f));
            if (fabsf(targetY - g_eqsLB.curY) < 0.3f) g_eqsLB.curY = targetY;
            const float y = snap(g_eqsLB.curY), r = rowH * 0.5f, la = listHand ? 1.0f : 0.45f;   // the client's cursor : dim until the list has the hand
            rrect_clip_begin(dev, xL, y, colL, rowH, r);
            party_selframe(dev, xL, y, colL, rowH, f.t, A * la, 0);
            rrect_clip_end(dev);
            rrect_stroke(dev, xL, y, colL, rowH, r, with_alpha(0xC8FFDA8Au, A * la), 1.0f);
        } else g_eqsLB.curY = -1.0f;
        if (last.ln > last.lvis && last.lvis > 0) {
            const float rx = snap(xL + colL + 3.0f * S), th = (float)last.lvis * rowH;
            const float th2 = th * (float)last.lvis / (float)last.ln, ty2 = lTop + th * (float)last.ltop / (float)last.ln;
            rrect(dev, rx, lTop, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
            rrect(dev, rx, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, A), with_alpha(0xC0FFDA8Au, A));
        }
        for (int i = 0; i < nRows; ++i) if (!last.lrow[i].header && last.lrow[i].id) {
            const u32 tex = list_icon(f, 3, last.lrow[i].id);
            const float a = A * (last.lrow[i].col == 0x80404040u ? 0.5f : 1.0f);
            if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(xL + 6.0f * S), snap(lTop + (float)i * rowH + 3.0f * S), iz, iz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a)); dSetTex(dev, 0, 0); cs(dev); }
        }
    }
    // ---- the mouse : the client's own controls (its cursor follows ; a click validates, as its keys) ----
    if (E0.open) {
        g_hit[9][0] = bx / f.screenW; g_hit[9][1] = by / f.screenH; g_hit[9][2] = W / f.screenW; g_hit[9][3] = H / f.screenH;
        g_hit[8][2] = 0.0f;
        const int ent = mcell >= 0 ? ENTRY_OF[SLOT_AT[mcell]] : 0;
        if (ent && ent != g_eqsB.hoverRow && ent != E0.cursor && E0.focused) native_equip_hover(ent);
        g_eqsB.hoverRow = ent;
        if (ent && ms->clicked) native_equip_pick(ent);
        int mrow = -1;
        if (E0.lopen && E0.lfocused && ms && ms->focused && ms->x >= xL && ms->x < xL + colL && ms->y >= lTop && ms->y < lTop + (float)nRows * rowH)
            mrow = last.ltop + (int)((ms->y - lTop) / rowH);
        if (mrow >= 0 && mrow + 1 != g_eqsLB.hoverRow && mrow != E0.lcursor) native_textlist_hover("inventor", mrow);
        g_eqsLB.hoverRow = mrow + 1;
        if (mrow >= 0 && ms->clicked) native_textlist_pick("inventor", mrow);
    }
    // ---- the text ----
    fo->begin(dev);
    {   // the header : who you are (name, jobs, item level) ; your gil, right
        const bool live = f.game && f.game->me.name[0];
        const float hy = snap(top + headH * 0.3f), hy2 = snap(top + headH * 0.74f);
        const char* nm = live ? f.game->me.name : "";
        fo->draw_lc(dev, L, hy, nm, snap(tz * 1.12f), with_alpha(0xFFF4F6FAu, A), sh, k.ow);
        // the jobs IN FULL, the CURRENT item level and Su (as the client's Status, 2026-11-27)
        char jl[96] = "", il[32] = "";
        if (D.ok) {
            _snprintf(jl, sizeof(jl), "%s %d", D.mjob >= 1 && D.mjob <= 22 ? JOB_FULL[D.mjob] : "?", D.mlvl); jl[sizeof(jl) - 1] = 0;
            const int iv = D.ilvlNow > 99 ? D.ilvlNow : D.ilvl;
            if (iv > 99) { if (D.su) sprintf(il, "iLv %d / Su %d", iv, D.su); else sprintf(il, "iLv %d", iv); }
        }
        const float jz = snap(tz * 0.9f);
        if (il[0]) fo->draw_lc(dev, snap(R - fo->measure(il, jz)), hy, il, jz, with_alpha(0xFFE4EAF2u, A), sh, k.ow);
        // the MAIN job in the client's blue, the sub job plain (its own Status, 2026-11-27)
        fo->draw_lc(dev, L, hy2, jl, jz, with_alpha(0xFF4FA8F0u, A), sh, k.ow);
        if (D.ok && D.sjob >= 1 && D.sjob <= 22 && D.slvl) {
            char sj[48]; _snprintf(sj, sizeof(sj), "/  %s %d", JOB_FULL[D.sjob], D.slvl); sj[sizeof(sj) - 1] = 0;
            const float sx2 = snap(L + fo->measure(jl, jz) + 6.0f * S);
            char cut[64]; fo->draw_lc(dev, sx2, hy2, fit_text(fo, sj, jz, R - sx2, cut, sizeof(cut)), jz, with_alpha(0xFFE4EAF2u, A), sh, k.ow);
        }
    }
    {   // THE STATS (2026-11-27, redone : "pas tres quali, tres aere, les barres vertes") -- HP and MP as the party's gauges ;
        // the attributes as a tight table (name, base, the gear's bonus in green), alternate rows ; no decorative bars
        const float lz = tz;
        const bool live = f.game && f.game->me.name[0];
        char a[24], b[24];
        float y = yBody;
        if (D.ok) {
            auto gauge = [&](const char* lab, int cur, unsigned mx, u32 c0, u32 c1, u32 vc) {
                const float ty = snap(y + tz * 0.55f);
                fo->begin(dev);
                fo->draw_lc(dev, xS, ty, lab, lz, with_alpha(cLab, A), sh, k.ow);
                sprintf(a, "%d", cur); sprintf(b, "%u", mx);   // the max in the gauge's colour, the same size (as Status)
                const float wm = fo->measure(b, lz), ws = fo->measure(" / ", lz);
                fo->draw_lc(dev, snap(xS + colS - wm), ty, b, lz, with_alpha(c0, A), sh, k.ow);
                fo->draw_lc(dev, snap(xS + colS - wm - ws), ty, " / ", lz, with_alpha(cDim, A), sh, k.ow);
                fo->draw_lc(dev, snap(xS + colS - wm - ws - fo->measure(a, lz)), ty, a, lz, with_alpha(vc, A), sh, k.ow);
                const float gy = snap(y + tz * 1.3f), gh = snap(5.0f * S), r = gh * 0.5f;
                const float fr = mx ? fminf(1.0f, fmaxf(0.0f, (float)cur / (float)mx)) : 0.0f;
                cs(dev);
                rrect(dev, xS, gy, colS, gh, r, with_alpha(0xC0080C12u, A), with_alpha(0xC0141A22u, A));   // the track, sunk
                if (fr > 0.0f) {
                    const float fw = snap(fmaxf(gh, colS * fr));
                    rrect(dev, xS, gy, fw, gh, r, with_alpha(c0, A), with_alpha(c1, A));
                    rrect_topcaps(dev, xS + 1.0f, gy + 0.5f, fw - 2.0f, snap(gh * 0.45f), r - 0.5f, with_alpha(0x50FFFFFFu, A), with_alpha(0x00FFFFFFu, A));   // its sheen
                }
                rrect_stroke(dev, xS, gy, colS, gh, r, with_alpha(0x40000000u, A), 1.0f);
                y = snap(y + gaugeBlk);
            };
            gauge("HP", live ? f.game->me.hp : (int)D.maxHp, D.maxHp, 0xFF6ED36Au, 0xFF3E9E44u, 0xFFC8F4B4u);
            gauge("MP", live ? f.game->me.mp : (int)D.maxMp, D.maxMp, 0xFF6AA8F0u, 0xFF3A6CC0u, 0xFFB8D4FFu);
            gauge("TP", live ? f.game->me.tp : 0, 3000u, 0xFFF0C850u, 0xFFB8901Cu, 0xFFFFE8A0u);
            y = snap(y + 8.0f * S);
            static const char* ATTR[7] = { "STR", "DEX", "VIT", "AGI", "INT", "MND", "CHR" };
            cs(dev);
            for (int i = 0; i < 7; ++i) if ((i & 1) == 0)
                rrect(dev, snap(xS - 4.0f * S), snap(y + (float)i * attrStep), snap(colS + 8.0f * S), attrStep, 3.0f * S, with_alpha(0x10FFFFFFu, A), with_alpha(0x0AFFFFFFu, A));
            fo->begin(dev);
            // name, base, its gear bonus at the column's edge -- the comparison's deltas live in its table (STR..CHR included)
            const float baseR = snap(xS + colS * 0.62f), addR = snap(xS + colS);
            for (int i = 0; i < 7; ++i) {
                const float ry = snap(y + (float)i * attrStep + attrStep * 0.5f);
                fo->draw_lc(dev, snap(xS + 2.0f * S), ry, ATTR[i], lz, with_alpha(cLab, A), sh, k.ow);
                sprintf(a, "%u", (unsigned)D.base[i]);
                fo->draw_lc(dev, snap(baseR - fo->measure(a, lz)), ry, a, lz, with_alpha(cVal, A), sh, k.ow);
                if (D.added[i]) { sprintf(b, "%+d", (int)D.added[i]); fo->draw_lc(dev, snap(addR - fo->measure(b, lz)), ry, b, lz, with_alpha(D.added[i] > 0 ? cUp : cDown, A), sh, k.ow); }
            }
            // the purse, under CHR : a hairline, the coin, the amount right-aligned
            const float gy0 = snap(y + 7.0f * attrStep + 4.0f * S);
            cs(dev); flat(dev, xS, gy0, colS, 1.0f, with_alpha(0x30C8D6EAu, A));
            const float gcy = snap(gy0 + 4.0f * S + tz * 0.7f), gw = fo->measure(gilS, lz);
            gil_coin(dev, snap(xS + colS - gw - 5.0f * S - coinZ * 0.5f), gcy, coinZ, A);
            fo->begin(dev);
            fo->draw_lc(dev, snap(xS + colS - gw), gcy, gilS, lz, with_alpha(0xFFF4F6FAu, A), sh, k.ow);
        }
        if (last.statsOk) {   // under the grid : Attack, Defense ; the resists as compact chips (dim at 0)
            const float gx0 = xB, gw = colB;
            float yy = snap(yBody + colB + 10.0f * S + step0 * 0.5f);
            fo->begin(dev);
            sprintf(a, "%d", last.atk); sprintf(b, "%d", last.def);
            // ATK / DEF : the stats column's own short labels (the grid is narrow : "Defense" ran into its value)
            fo->draw_lc(dev, gx0, yy, "ATK", lz, with_alpha(cLab, A), sh, k.ow);
            fo->draw_lc(dev, snap(gx0 + gw * 0.5f - 8.0f * S - fo->measure(a, lz)), yy, a, lz, with_alpha(cVal, A), sh, k.ow);
            fo->draw_lc(dev, snap(gx0 + gw * 0.5f + 8.0f * S), yy, "DEF", lz, with_alpha(cLab, A), sh, k.ow);
            fo->draw_lc(dev, snap(gx0 + gw - fo->measure(b, lz)), yy, b, lz, with_alpha(cVal, A), sh, k.ow);
            static const u32 ELC[8] = { 0xFFE85A4Au, 0xFF7FD4F0u, 0xFF6CD48Au, 0xFFC8A060u, 0xFFB07CE8u, 0xFF5A8CE8u, 0xFFF0F0E0u, 0xFF8A6AA8u };
            const float rs = snap(tz * 1.45f), cw4 = snap((gw - 3.0f * 4.0f * S) / 4.0f), chH = snap(rs - 5.0f * S);
            const float y0r = snap(yy + step0 * 0.5f + 4.0f * S);
            for (int i = 0; i < 8; ++i) {
                const float cx = snap(gx0 + (float)(i % 4) * (cw4 + 4.0f * S)), cy = snap(y0r + (float)(i / 4) * rs);
                const float ca = last.res[i] ? 1.0f : 0.75f;            // the value dims a little at 0 ; the orb keeps its colour
                cs(dev);
                const float ox = snap(cx + chH * 0.5f + 1.0f * S), oy = snap(cy + chH * 0.5f), orr = 4.4f * S;
                disc(dev, ox, oy, orr, with_alpha(mix(ELC[i], 0xFF000000u, 0.35f), A));              // the orb : its colour, a dark rim
                disc(dev, ox, oy - 0.6f * S, orr - 1.2f * S, with_alpha(ELC[i], A));
                disc(dev, ox - 1.2f * S, oy - 1.6f * S, 1.3f * S, with_alpha(0xB0FFFFFFu, A));       // its glint
                fo->begin(dev);
                sprintf(a, "%d", (int)last.res[i]);
                fo->draw_lc(dev, snap(cx + cw4 - 7.0f * S - fo->measure(a, snap(lz * 0.88f))), snap(cy + chH * 0.5f), a, snap(lz * 0.88f), with_alpha(cVal, A * ca), sh, k.ow);
            }
        }
    }
    {   // the body : each slot's name under it when empty ; the wardrobe number on a worn piece
        for (int c = 0; c < 16; ++c) {
            const float cx = cellX(c % 4), cy = cellY(c / 4);
            const int sl = SLOT_AT[c];
            if (!last.id[sl]) { const char* sn = gtr(SLOT_EN[sl], SLOT_FR[sl]); const float z = snap(tz * 0.72f); fo->draw_lc(dev, snap(cx + (cell - fo->measure(sn, z)) * 0.5f), snap(cy + cell * 0.5f), sn, z, with_alpha(cDim, A), sh, k.ow); }
            else if (last.ward[sl]) { char w[4]; sprintf(w, "%d", last.ward[sl]); const float z = snap(tz * 0.72f); fo->draw_lc(dev, snap(cx + cell - 4.0f * S - fo->measure(w, z)), snap(cy + 8.0f * S), w, z, with_alpha(0xFFFFE6A8u, A), sh, k.ow); }
        }
        if (curCell >= 0) {   // the slot under the cursor : its name over the candidates
            const int sl = SLOT_AT[curCell];
            fo->draw_lc(dev, xL, snap(yR + tz * 0.6f), gtr(SLOT_EN[sl], SLOT_FR[sl]), tz, with_alpha(cGold, A), sh, k.ow);
        }
    }
    if (showList) {   // the candidates' names
        // the BAG shown : the client lists ONE bag at a time ("Storage Options" picks it) -- its name on that row ; a row's own
        // tag only when the page mixes bags
        int oneBag = -2;
        for (int i = 0; i < nRows; ++i) { const NativeEqRow& r = last.lrow[i]; if (r.header || !r.id) continue; if (oneBag == -2) oneBag = r.bag; else if (oneBag != r.bag) oneBag = -3; }
        const bool mixed = oneBag == -3;
        for (int i = 0; i < nRows; ++i) {
            const NativeEqRow& r = last.lrow[i];
            const float cy = snap(lTop + (float)i * rowH + rowH * 0.5f);
            if (r.header) {
                const char* t = gtr("Storage Options", "Options de stockage");
                fo->draw_lc(dev, snap(xL + 6.0f * S), cy, t, snap(tz * 0.9f), with_alpha(cLab, A), sh, k.ow);
                const char* bn = oneBag >= 0 ? bag_short_name(oneBag) : 0;   // the bag listed, brass, at the row's right with its arrow
                needL = fmaxf(needL, 6.0f * S + fo->measure(t, snap(tz * 0.9f)) + (bn ? 16.0f * S + fo->measure(bn, tz) + 14.0f * S : 8.0f * S));
                if (bn) {
                    const float ar = 3.2f * S, ax = snap(xL + colL - 8.0f * S);
                    fo->draw_lc(dev, snap(ax - ar * 2.0f - 6.0f * S - fo->measure(bn, tz)), cy, bn, tz, with_alpha(0xFFFFDA8Au, A), sh, k.ow);
                    cs(dev); tri(dev, ax, cy, ax - ar * 1.6f, cy - ar, ax - ar * 1.6f, cy + ar, with_alpha(0xFFFFDA8Au, A)); fo->begin(dev);
                }
                continue;
            }
            const char* nm = r.id ? item_display_name(r.id) : (r.text[0] ? r.text : 0);
            const u32 c = r.col == 0x80509050u ? cUp : r.col == 0x80404040u ? 0xFF6E7C8Eu : r.col == 0x80804020u ? 0xFFFFB45Au : (i == cr ? 0xFFFFFFFFu : cVal);
            // WHERE IT IS (2026-11-27) : the bag, right-aligned, small -- "Inventory", "Wardrobe 2" ...
            const char* bn = mixed && r.bag >= 0 ? bag_short_name(r.bag) : 0;
            const float bz = snap(tz * 0.78f), bw0 = bn ? fo->measure(bn, bz) + 8.0f * S : 0.0f;
            if (bn) fo->draw_lc(dev, snap(xL + colL - 6.0f * S - fo->measure(bn, bz)), cy, bn, bz, with_alpha(r.bag == 0 ? 0xFFB4BECCu : 0xFFE8C88Au, A), sh, k.ow);
            needL = fmaxf(needL, iz + 22.0f * S + bw0 + fo->measure(nm ? nm : "?", tz));
            char cut[64]; fo->draw_lc(dev, snap(xL + 6.0f * S + iz + 8.0f * S), cy, fit_text(fo, nm ? nm : "?", tz, colL - iz - 22.0f * S - bw0, cut, sizeof(cut)), tz, with_alpha(c, A), sh, k.ow);
        }
        if (!nRows) fo->draw_lc(dev, snap(xL + 6.0f * S), snap(lTop + rowH * 0.5f), gtr("Nothing else to wear here.", "Rien d'autre \xC3\xA0 porter ici."), tz, with_alpha(cDim, A), sh, k.ow);
    }
    // ---- the cards. On the grid : the piece worn, in the right column. In a slot : under the panel, the DUEL -- worn | candidate
    {
        const unsigned cellId = curCell >= 0 ? last.id[SLOT_AT[curCell]] : 0;
        const unsigned rowId = showList && cr >= 0 && !last.lrow[cr].header ? last.lrow[cr].id : 0;
        if (!showList) {
            g_eqsCardNeed = 0.0f;
            if (curCell >= 0 && cellId) eqs_worn_cache(SLOT_AT[curCell], cellId);
            // the card SHOWN is held until the new piece is whole -- its page 2 (augments, rank) read by the client's own card,
            // 0.4 s at most -- then swapped at once : no blank, no late lines (2026-11-27, moving from cell to cell)
            static unsigned shownId = 0, pendMs = 0; static ItemExtra shownX; static bool shownHasX = false;
            if (cellId != shownId) {
                if (!pendMs) pendMs = now;
                const ItemExtra* nx = native_item_extra(cellId);
                if (!cellId || nx || now - pendMs > 400u || !shownId) { shownId = cellId; shownHasX = nx != nullptr; if (nx) shownX = *nx; pendMs = 0; }
            } else { pendMs = 0; if (const ItemExtra* nx = native_item_extra(cellId)) { shownX = *nx; shownHasX = true; } }
            const unsigned showId = shownId;
            if (showId) { card_use(1); card_load(dev, showId); if (card_ready(showId)) { g_cardBare = true; g_cardBareX = shownHasX ? &shownX : nullptr; g_cardDecW = colLmax; card_draw(f, k, xL, colL, lTop, lTop, tO, A, false); g_cardDecW = 0.0f; needC = fmaxf(needC, g_cardNatW); g_eqsCardNeed = g_cardBottom - by + 4.0f * S; } card_use(0); }
            else { fo->begin(dev); fo->draw_lc(dev, xL, snap(lTop + rowH * 1.5f), gtr("Nothing worn.", "Rien de port\xC3\xA9."), tz, with_alpha(cDim, A), sh, k.ow); }
        } else {
            g_eqsCardNeed = 0.0f;
            // THE TWO PIECES SIDE BY SIDE under stats + grid (the user, 2026-11-27) : the worn one's card, a gold chevron, the
            // candidate's card -- each the description's sections, its augments included ; the two as tall as the taller
            if (rowId && rowId == cellId && curCell >= 0) eqs_worn_cache(SLOT_AT[curCell], cellId);   // the worn row : its page 2
            if (rowId) {
                const int sl = curCell >= 0 ? SLOT_AT[curCell] : -1;
                const ItemExtra* wX = sl >= 0 && cellId && g_eqsWornXid[sl] == cellId ? &g_eqsWornX[sl] : nullptr;
                const ItemExtra* cX = native_item_extra(rowId);
                // each under its SISTER above (2026-11-27) : the worn card under stats + grid, its width ; the candidate's under
                // the description / list panel, its width ; glued, the chevron on the seam (it may overlap the borders)
                const float cp = snap(8.0f * S) + k.bi;
                const float y0 = snap(fmaxf(by + H, g_eqsRightBot) - k.bi);
                const float xw = bx, wW = Wm, xc = dxp, wC = snap(Wd + k.bi);
                float hW = 0.0f, hC = 0.0f;
                g_cmpOk = false;
                if (cellId) { card_use(1); card_load(dev, cellId); g_cmpRole = 1; if (card_ready(cellId)) hW = card_draw_sheet_icon(f, k, xw + cp, wW - 2.0f * cp, y0 + cp, wX, 0.0f) - (y0 + cp); }
                g_cmpRole = 2; g_cardDecW = colLmax + 2.0f * pad + k.bi - 2.0f * cp; card_use(0); card_load(dev, rowId); if (card_ready(rowId)) { hC = card_draw_sheet_icon(f, k, xc + cp, wC - 2.0f * cp, y0 + cp, cX, 0.0f) - (y0 + cp); needC = fmaxf(needC, g_cardNatW + 2.0f * cp - k.bi - 2.0f * pad); } g_cardDecW = 0.0f;
                g_cmpRole = 0;
                const float hh = snap(fmaxf(fmaxf(hW, hC), tz * 2.0f) + 2.0f * cp);
                g_frameJoin = 0; draw_themed_box(dev, f.skin, xw, y0, wW, hh, C.muBox, A, S);
                g_frameJoin = 0; draw_themed_box(dev, f.skin, xc, y0, wC, hh, C.muBox, A, S);
                {   const float ax = snap(xc + k.bi * 0.5f), ay = snap(y0 + hh * 0.5f), ar = 6.0f * S;   // the chevron, on the seam
                    cs(dev); tri(dev, ax + ar, ay, ax - ar * 0.7f, ay - ar * 1.2f, ax - ar * 0.7f, ay + ar * 1.2f, with_alpha(0xFFFFD23Cu, A)); }
                g_cmpOk = false;
                if (cellId) { card_use(1); card_load(dev, cellId); g_cmpRole = 1; if (card_ready(cellId)) card_draw_sheet_icon(f, k, xw + cp, wW - 2.0f * cp, y0 + cp, wX, A); }
                else { fo->begin(dev); fo->draw_lc(dev, xw + cp, snap(y0 + cp + tz), gtr("Nothing worn.", "Rien de port\xC3\xA9."), tz, with_alpha(cDim, A), sh, k.ow); }
                g_cmpRole = 2; g_cardDecW = colLmax + 2.0f * pad + k.bi - 2.0f * cp; card_use(0); card_load(dev, rowId); if (card_ready(rowId)) card_draw_sheet_icon(f, k, xc + cp, wC - 2.0f * cp, y0 + cp, cX, A); g_cardDecW = 0.0f;
                g_cmpRole = 0;
            }
        }
    }
    s_eqsNeedL = needL; s_eqsNeedC = needC;   // next frame's right panel width
    return true;
}

void equipment_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (C.eqStyle == 1 && (C.nuHide & NU_MAIN) && f.font && f.screenH > 0.0f && f.screenW > 0.0f && equip_sheet_draw(f)) { g_eqB.vis = g_elB.vis = 0.0f; g_eqB.wasOpen = g_elB.wasOpen = false; return; }
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_eqB.vis = g_elB.vis = 0.0f; g_eqB.wasOpen = g_elB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_eqMs ? (float)(now - g_eqMs) / 1000.0f : 0.0f; g_eqMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeEquip& E0 = native_equip();
    static NativeEquip last;
    if (E0.open) last = E0;
    if (!block_ease(g_eqB, E0.open, now, dt) || last.uiW <= 0) { g_elB.vis = 0.0f; return; }
    unsigned encMask = party().encumbrance();
    static NativeEquip shown;                                            // //aio eqpreview : every state, on the real items (copied only then)
    if (g_eqPreview) {
        shown = last;
        encMask = 0;
        for (int s = 0; s < 16; ++s) {
            shown.ward[s] = (unsigned char)(s % 9);                     // 0 the inventory (no badge), 1..8 the wardrobes
            if (s % 4 == 3) encMask |= 1u << s;                          // every 4th slot locked (Encumbrance)
        }
        shown.id[15] = 0;                                                // Back : an empty slot
        static const unsigned COLS[4] = { 0x80509050u, 0x80404040u, 0x80804020u, 0x80808080u };   // worn, refused, held, normal
        for (int i = 0; i < 16; ++i) shown.lrow[i].col = COLS[i % 4];
    }
    const NativeEquip& lastS = g_eqPreview ? shown : last;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, headH = snap(18.0f * S), gap = snap(6.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_eqB.openMs) / 1000.0f) / 0.08f);
    const float A = g_eqB.vis * tO; if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    // the client's grid, row-major on screen ; its entries are column-major
    static const int SLOT_AT[16] = { 0, 1, 2, 3, 4, 9, 11, 12, 5, 6, 13, 14, 15, 10, 7, 8 };
    static const int ENTRY_OF[16] = { 1, 5, 9, 13, 2, 3, 7, 12, 16, 6, 8, 10, 14, 11, 15, 4 };   // by packet slot
    static const char* SLOT_EN[16] = { "Main", "Sub", "Range", "Ammo", "Head", "Body", "Hands", "Legs", "Feet", "Neck", "Waist", "L.Ear", "R.Ear", "L.Ring", "R.Ring", "Back" };
    const float cell = snap(30.0f * S), cg = snap(2.0f * S);   // the standard cell (the sheet's)
    const float gridW = 4.0f * cell + 3.0f * cg;
    const float statH = snap(k.capH * 0.9f);
    const float bw = snap(pad + gridW + pad), bh = snap(pad + headH + 6.0f * S + gridW + (last.setMode ? 0.0f : 8.0f * S + 3.0f * statH) + pad);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int eqKey = __LINE__, jm = menu_place(f, eqKey, bx, by, bw, bh);
    const float by0 = by;                                    // its rest place : the list beside it is placed from it
    by = snap(by + (1.0f - tO) * 4.0f * S);
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, hy = snap(by + pad + headH * 0.5f), gy = snap(by + pad + headH + 6.0f * S);
    rrect(dev, L, snap(by + pad + headH), gridW, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    // the procedural frame (kittest iron) : the user 2026-11-20 -- "la plaque de metal toujours pleine, et tu creuses ce
    // qu'on a besoin" (an island plate read as a frame inside the frame ; wells in the glass were not it either)
    // the WHOLE box is the plate (a solid one : welded to its border) ; milled out of it : the 16 slots, and the stats block
    // as one glass pane from just above them to the border (left, right, bottom : no thin metal strip along the border)
    menu_cut(eqKey, 1, 0.0f, 0.0f, bw, bh, 0.0f);
    for (int c = 0; c < 16; ++c) menu_cut(eqKey, 0, snap(L + (float)(c % 4) * (cell + cg)) - bx, snap(gy + (float)(c / 4) * (cell + cg)) - by, cell, cell, 5.0f * S);
    if (!last.setMode) menu_cut(eqKey, 0, k.bi, snap(gy + gridW + 4.0f * S) - by, bw - 2.0f * k.bi, bh - k.bi - (snap(gy + gridW + 4.0f * S) - by), 6.0f * S);
    int curCell = -1;
    for (int c = 0; c < 16; ++c) if (ENTRY_OF[SLOT_AT[c]] == last.cursor) curCell = c;
    // WHO HAS THE HAND : the list (the client's inventor, or the item compare it opened) or the grid. Only that side is
    // lit gold ; the grid's entered slot keeps a faint stroke as context while the list has it.
    const bool listHandC = last.lfocused || last.compare;
    // the cells : a dark well, the item's icon (or the slot's name), the hand's cell in the party glass
    const MouseState* ms = f.mouse; int mcell = -1;
    for (int c = 0; c < 16; ++c) {
        const float cx = snap(L + (float)(c % 4) * (cell + cg)), cy = snap(gy + (float)(c / 4) * (cell + cg));
        if (!theme_kit_bakes_slots()) {                          // the iron frame bakes them as wells : not twice
            rrect(dev, cx, cy, cell, cell, 5.0f * S, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
            rrect_stroke(dev, cx, cy, cell, cell, 5.0f * S, with_alpha(0x30C8D6EAu, A), 1.0f);
        }
        if (c == curCell && !listHandC) {
            rrect_clip_begin(dev, cx, cy, cell, cell, 5.0f * S);
            party_selframe(dev, cx, cy, cell, cell, f.t, A, 0);
            rrect_clip_end(dev);
            rrect_stroke(dev, cx, cy, cell, cell, 5.0f * S, with_alpha(0xD8FFDA8Au, A), 1.5f * S);
        } else if (c == curCell) rrect_stroke(dev, cx, cy, cell, cell, 5.0f * S, with_alpha(0x70FFDA8Au, A), 1.0f);
        const unsigned id = lastS.id[SLOT_AT[c]];
        if (id) {
            const u32 tex = list_icon(f, 3, id);
            const float z = snap(cell - 4.0f * S);
            if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(cx + 2.0f * S), snap(cy + 2.0f * S), z, z, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A)); dSetTex(dev, 0, 0); cs(dev); }
        }
        if (id && lastS.ward[SLOT_AT[c]]) {                     // the wardrobe it comes from : a small plate, top right
            const float bz = snap(cell * 0.34f);
            rrect(dev, snap(cx + cell - bz - 2.0f * S), snap(cy + 2.0f * S), bz, bz, 3.0f * S, with_alpha(0xE0303848u, A), with_alpha(0xE0181E28u, A));
            rrect_stroke(dev, snap(cx + cell - bz - 2.0f * S), snap(cy + 2.0f * S), bz, bz, 3.0f * S, with_alpha(0x80FFDA8Au, A), 1.0f);
        }
        // ENCUMBRANCE : a slot locked by it (0x01B flags, bit = packet slot) gets the Equip Viewer's red cross
        if ((encMask >> SLOT_AT[c]) & 1u) {
            const float m = snap(6.0f * S), th = snap(2.5f * S); const u32 red = with_alpha(0xD2FF3838u, A);
            seg_soft(dev, cx + m, cy + m, cx + cell - m, cy + cell - m, th, red);
            seg_soft(dev, cx + cell - m, cy + m, cx + m, cy + cell - m, th, red);
        }
        if (ms && ms->focused && ms->x >= cx && ms->x < cx + cell && ms->y >= cy && ms->y < cy + cell) mcell = c;
    }
    if (curCell >= 0 && last.focused) {
        const float cx = snap(L + (float)(curCell % 4) * (cell + cg)), cy = snap(gy + (float)(curCell / 4) * (cell + cg));
        const float hand = snap(k.tz * 1.75f);
        const float hx = cx - hand * 0.35f + party_cursor_bob(f.t, hand);
        if (g_handTex) menu_hand(dev, g_handTex, hx, cy + cell * 0.5f, hand, 0);
    }
    if (E0.open) {
        g_hit[9][0] = bx / f.screenW; g_hit[9][1] = by / f.screenH; g_hit[9][2] = bw / f.screenW; g_hit[9][3] = bh / f.screenH;
        const int ent = mcell >= 0 ? ENTRY_OF[SLOT_AT[mcell]] : 0;
        if (ent && ent != g_eqB.hoverRow && ent != E0.cursor && E0.focused) native_equip_hover(ent);
        g_eqB.hoverRow = ent;
        if (ent && ms->clicked) native_equip_pick(ent);
    }
    // the stats : Attack, Defense ; the 8 resists, a dot of their element's colour
    static const u32 ELC[8] = { 0xFFE85A4Au, 0xFF7FD4F0u, 0xFF6CD48Au, 0xFFC8A060u, 0xFFB07CE8u, 0xFF5A8CE8u, 0xFFF0F0E0u, 0xFF8A6AA8u };   // fire ice wind earth lightning water light dark
    const float sy0 = gy + gridW + 8.0f * S;
    const float colW = gridW / 4.0f;
    for (int i = 0; i < 8 && !last.setMode; ++i) {
        const float dx = snap(L + (float)(i / 2) * colW + 5.0f * S), dyc = snap(sy0 + statH * (1.5f + (float)(i % 2)));   // column-major, as the client
        disc(dev, dx, dyc, 3.2f * S, with_alpha(ELC[i], A));
    }
    fo->begin(dev);
    panel_title(fo, dev, L, hy, last.setMode ? (last.setName[0] ? last.setName : gtr("Equipment Set", "Set")) : gtr("Equipment", "\xC3\x89quipement"), tz, A, sh, k.ow);
    if (curCell >= 0) { const char* sn = SLOT_EN[SLOT_AT[curCell]]; fo->draw_lc(dev, snap(L + gridW - fo->measure(sn, tz * 0.85f)), hy, sn, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow); }
    for (int c = 0; c < 16; ++c) if (lastS.id[SLOT_AT[c]] && lastS.ward[SLOT_AT[c]]) {
        const float cx = snap(L + (float)(c % 4) * (cell + cg)), cy = snap(gy + (float)(c / 4) * (cell + cg));
        const float bz = snap(cell * 0.34f); char w[4]; sprintf(w, "%d", lastS.ward[SLOT_AT[c]]);
        fo->draw_lc(dev, snap(cx + cell - bz - 2.0f * S + (bz - fo->measure(w, tz * 0.75f)) * 0.5f), snap(cy + 2.0f * S + bz * 0.5f), w, tz * 0.75f, with_alpha(0xFFFFE6A8u, A), sh, k.ow);
    }
    for (int c = 0; c < 16; ++c) if (!lastS.id[SLOT_AT[c]]) {
        const float cx = snap(L + (float)(c % 4) * (cell + cg)), cy = snap(gy + (float)(c / 4) * (cell + cg));
        const char* sn = SLOT_EN[SLOT_AT[c]]; const float z = tz * 0.72f;
        const bool kp = last.setMode && last.keep[SLOT_AT[c]];                // the set keeps what is worn there
        fo->draw_lc(dev, snap(cx + (cell - fo->measure(sn, z)) * 0.5f), snap(cy + cell * (kp ? 0.36f : 0.5f)), sn, z, with_alpha(0xFF56627Au, A), sh, k.ow);
        if (kp) { const char* kt = gtr("Keep", "Garder"); fo->draw_lc(dev, snap(cx + (cell - fo->measure(kt, z)) * 0.5f), snap(cy + cell * 0.68f), kt, z, with_alpha(0xFFFFDA8Au, A), sh, k.ow); }
    }
    if (last.statsOk && !last.setMode) {
        char a[24], d[24]; sprintf(a, "%d", last.atk); sprintf(d, "%d", last.def);
        const float r0 = snap(sy0 + statH * 0.5f);
        fo->draw_lc(dev, L, r0, gtr("Attack", "Attaque"), tz * 0.9f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
        fo->draw_lc(dev, snap(L + colW * 2.0f - 10.0f * S - fo->measure(a, tz * 0.9f)), r0, a, tz * 0.9f, with_alpha(0xFFF2F5FAu, A), sh, k.ow);
        fo->draw_lc(dev, snap(L + colW * 2.0f + 4.0f * S), r0, gtr("Defense", "D\xC3\xA9""fense"), tz * 0.9f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
        fo->draw_lc(dev, snap(L + gridW - fo->measure(d, tz * 0.9f)), r0, d, tz * 0.9f, with_alpha(0xFFF2F5FAu, A), sh, k.ow);
        for (int i = 0; i < 8; ++i) {
            char v[12]; sprintf(v, "%d", (int)last.res[i]);
            const float dx = snap(L + (float)(i / 2) * colW + 12.0f * S), dyc = snap(sy0 + statH * (1.5f + (float)(i % 2)));
            fo->draw_lc(dev, dx, dyc, v, tz * 0.9f, with_alpha(0xFFE4EAF2u, A), sh, k.ow);
        }
    }
    // ======== Current Gil (the client's `money` box), where it puts it ========
    if (last.money.open && last.gilOk && last.money.uiW > 0) {
        const float msx = f.screenW / (float)last.money.uiW, msy = f.screenH / (float)last.money.uiH;
        char g[32]; thousands(last.gil, g); strcat(g, " G");
        const char* gl = gtr("Current Gil", "Gils");
        float gw = snap((float)(last.money.rx1 - last.money.rx0) * msx) + 2.0f * k.bi;   // the client's width + the frame border
        { const float need = snap(2.0f * pad + fo->measure(gl, tz) + 24.0f * S); if (gw < need) gw = need; const float n2 = snap(2.0f * pad + fo->measure(g, tz)); if (gw < n2) gw = n2; }
        const float gh = snap(pad + headH + 6.0f * S + k.capH + pad);
        float gx = snap((float)last.money.rx0 * msx), gyy = snap((float)last.money.ry0 * msy);
        // NEVER OVER THE GRID beside it (2026-11-27 : a 9-digit purse widened it over the Equipment box) : bounded by the
        // grid's left edge ; the figure shrinks to fit instead
        if (gx < bx && gx + gw > bx - 4.0f * S) { const float cap = snap(bx - 4.0f * S - gx); if (cap > 0.0f) gw = cap; }
        // the Status panel drawn beside (this frame or the last) : UNDER it, its two edges on the panel's, the same gap as
        // the client's two boxes
        const bool underPers = g_persRw > 0.0f && now - g_persAtMs < 250u && g_persRx < bx;
        if (gx + gw > f.screenW - 4.0f) gx = snap(f.screenW - 4.0f - gw); if (gx < 4.0f) gx = 4.0f;
        if (gyy + gh > f.screenH - 4.0f) gyy = snap(f.screenH - 4.0f - gh); if (gyy < 4.0f) gyy = 4.0f;
        g_frameJoin = menu_place(f, __LINE__, gx, gyy, gw, gh, &gw);   // glued to its neighbour (theme kit) : one panel ; stacked -> its width
        if (underPers) { gx = g_persRx; gw = g_persRw; gyy = snap(g_persRy + g_persRh + 3.0f * S); }   // after the placer : it moved it
        draw_themed_box(dev, f.skin, gx, gyy, gw, gh, C.muBox, A, S);
        const float Lg = gx + pad, Rg = gx + gw - pad, hyg = snap(gyy + pad + headH * 0.5f), vy = snap(gyy + pad + headH + 6.0f * S + k.capH * 0.5f);
        rrect(dev, Lg, snap(gyy + pad + headH), Rg - Lg, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
        const float coinZ = snap(k.capH * 1.1f);
        gil_coin(dev, snap(Rg - coinZ * 0.5f), hyg, coinZ, A);   // the gil icon
        fo->begin(dev);
        { float lz = tz * 0.95f; const float room = Rg - Lg - coinZ - 6.0f * S, lw0 = fo->measure(gl, lz);   // the label never under the coin
          if (lw0 > room && lw0 > 0.0f && room > 0.0f) lz = snap(lz * room / lw0);
          fo->draw_lc(dev, Lg, hyg, gl, lz, with_alpha(0xFFE8D9B0u, A), sh, k.ow); }
        { float gz = tz; const float gwT = fo->measure(g, gz); if (gwT > Rg - Lg && gwT > 0.0f) gz = snap(tz * (Rg - Lg) / gwT);   // the figure fits its box
          fo->draw_lc(dev, snap(Rg - fo->measure(g, gz)), vy, g, gz, with_alpha(0xFFF2F5FAu, A), sh, k.ow); }
    }
    // ======== the slot's item list (inventor), beside the grid ========
    float dt2 = dt;
    const bool lon = E0.open && E0.lopen;
    if (block_ease(g_elB, lon, now, dt2) && last.lvis > 0) {
        // AS TALL AS THE GRID'S BOX (the user, 2026-11-18) : the client's page of rows spread over that height
        const float rowH = snap((bh - 2.0f * pad) / (float)last.lvis), iz = snap(rowH - 4.0f * S);
        const float wName = fo->measure(ITEM_NAME_REF, tz);
        const int nRows = last.ln - last.ltop < last.lvis ? last.ln - last.ltop : last.lvis;
        const float lw = keep_width(g_elB, snap(pad + 8.0f * S + iz + 8.0f * S + wName + 16.0f * S + fo->measure("99", tz) + 8.0f * S + pad));
        const float lh = bh;
        float lx = snap(bx + bw + gap), ly = by;
        if (lx + lw > f.screenW - 4.0f) lx = snap(bx - gap - lw);
        const int jl = menu_place_at(f, __LINE__, lx, ly, lx, by0, lw, lh);   // glued beside the grid (theme kit)
        const float LA = g_elB.vis * tO;
        if (LA > 0.0f) {
            g_frameJoin = jl;
            draw_themed_box(dev, f.skin, lx, ly, lw, lh, C.muBox, LA, S);
            const float Lx = lx + pad, Wx = lw - 2.0f * pad, ry = snap(ly + pad);
            for (int i = 0; i < nRows; ++i) {
                const float y = snap(ry + (float)i * rowH);
                if (lastS.lrow[i].header) rrect(dev, Lx, snap(y + rowH - 2.0f * S), Wx, 1.0f, 0.0f, with_alpha(0x40FFDA8Au, LA), with_alpha(0x40FFDA8Au, LA));
                else if (((i + last.ltop) & 1) == 0) rrect(dev, Lx, y, Wx, rowH, 3.0f * S, with_alpha(0x18FFFFFFu, LA), with_alpha(0x10FFFFFFu, LA));
            }
            const int cr = listHandC && last.lcursor >= last.ltop && last.lcursor < last.ltop + nRows ? last.lcursor - last.ltop : -1;   // only while the list has the hand
            if (cr >= 0) {
                const float targetY = ry + (float)cr * rowH;
                if (g_elB.curY < 0.0f) g_elB.curY = targetY;
                g_elB.curY += (targetY - g_elB.curY) * (1.0f - expf(-dt * 30.0f));
                if (fabsf(targetY - g_elB.curY) < 0.3f) g_elB.curY = targetY;
                const float y = snap(g_elB.curY), r = rowH * 0.5f;
                rrect_clip_begin(dev, Lx, y, Wx, rowH, r);
                party_selframe(dev, Lx, y, Wx, rowH, f.t, LA, 0);
                rrect_clip_end(dev);
                rrect_stroke(dev, Lx, y, Wx, rowH, r, with_alpha(0xC8FFDA8Au, LA), 1.0f);
                if (last.lfocused) {
                    const float hand = snap(k.tz * 1.75f), cy = g_elB.curY + rowH * 0.5f;
                    const float hx = lx - hand * 0.35f + party_cursor_bob(f.t, hand);
                    if (g_handTex) menu_hand(dev, g_handTex, hx, cy, hand, 0);
                }
            } else g_elB.curY = -1.0f;
            if (last.ln > last.lvis) {
                const float rx = lx + lw - k.bi - (pad - k.bi) * 0.5f - 1.0f * S, th = (float)last.lvis * rowH;
                const float th2 = th * (float)last.lvis / (float)last.ln, ty2 = ry + th * (float)last.ltop / (float)last.ln;
                rrect(dev, rx, ry, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, LA), with_alpha(0x30FFFFFFu, LA));
                rrect(dev, rx, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, LA), with_alpha(0xC0FFDA8Au, LA));
            }
            for (int i = 0; i < nRows; ++i) if (!lastS.lrow[i].header && lastS.lrow[i].id) {
                const u32 tex = list_icon(f, 3, lastS.lrow[i].id);
                const float a = LA * (lastS.lrow[i].col == 0x80404040u ? 0.5f : 1.0f);
                if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(Lx + 8.0f * S), snap(ry + (float)i * rowH + 2.0f * S), iz, iz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a)); dSetTex(dev, 0, 0); cs(dev); }
            }
            {   // the mouse : the client's hand follows, a click validates (equips, or takes off the one worn)
                int mrow = -1;
                if (E0.lopen && E0.lfocused && ms && ms->focused && ms->x >= Lx && ms->x < Lx + Wx && ms->y >= ry && ms->y < ry + (float)nRows * rowH)
                    mrow = last.ltop + (int)((ms->y - ry) / rowH);
                if (E0.lopen) {
                    g_hit[8][0] = lx / f.screenW; g_hit[8][1] = ly / f.screenH; g_hit[8][2] = lw / f.screenW; g_hit[8][3] = lh / f.screenH;
                    if (mrow >= 0 && mrow + 1 != g_elB.hoverRow && mrow != E0.lcursor) native_textlist_hover("inventor", mrow);
                    g_elB.hoverRow = mrow + 1;
                    if (mrow >= 0 && ms->clicked) native_textlist_pick("inventor", mrow);
                }
            }
            fo->begin(dev);
            for (int i = 0; i < nRows; ++i) {
                const NativeEqRow& r = lastS.lrow[i];
                const float cy = snap(ry + (float)i * rowH + rowH * 0.5f);
                if (r.header) {                                        // the client's "Storage Options" : it opens the bag chooser
                    const char* t = gtr("Storage Options", "Options de stockage");
                    fo->draw_lc(dev, snap(Lx + 4.0f * S), cy, t, tz * 0.9f, with_alpha(0xFFE8D9B0u, LA), sh, k.ow);
                    const float ax = snap(Lx + 4.0f * S + fo->measure(t, tz * 0.9f) + 8.0f * S), ar = 3.2f * S;
                    tri(dev, ax + ar, cy, ax - ar * 0.6f, cy - ar, ax - ar * 0.6f, cy + ar, with_alpha(0xFFE8D9B0u, LA));
                    fo->begin(dev);
                    continue;
                }
                const char* nm = r.id ? item_display_name(r.id) : (r.text[0] ? r.text : 0);
                const u32 c = r.col == 0x80509050u ? 0xFF7CE07Cu : r.col == 0x80404040u ? 0xFF6E7C8Eu : r.col == 0x80804020u ? 0xFFFFB45Au : (i == cr ? 0xFFFFFFFFu : 0xFFE4EAF2u);
                { char cut[64]; fo->draw_lc(dev, snap(Lx + 8.0f * S + iz + 8.0f * S), cy, fit_text(fo, nm ? nm : "?", tz, wName, cut, sizeof(cut)), tz, with_alpha(c, LA), sh, k.ow); }
                if (r.count > 1) { char n[8]; sprintf(n, "%d", r.count); fo->draw_lc(dev, snap(Lx + Wx - 8.0f * S - fo->measure(n, tz)), cy, n, tz, with_alpha(0xFF93A6BEu, LA), sh, k.ow); }
            }
            // the item card : what has the hand -- the list's row, else the grid's cell (the list is up all along)
            // the compare card (itemxinf) TAKES the focus when it opens (log 2026-11-18) : the list keeps the hand then
            const bool listHand = last.lfocused || last.compare;
            const unsigned rowId = listHand && cr >= 0 && !lastS.lrow[cr].header ? lastS.lrow[cr].id : 0;
            const unsigned cellId = curCell >= 0 ? lastS.id[SLOT_AT[curCell]] : 0;
            const unsigned iid = listHand ? rowId : cellId;
            if (iid) {
                // UNDER the grid and the list, as the client (the user, 2026-11-18) : from the grid's left to the list's right
                const float cx = bx, cw = snap((lx > bx ? lx + lw : bx + bw) - bx);
                const float ctop = snap((by + bh > ly + lh ? by + bh : ly + lh) + gap);
                card_use(0); card_load(dev, iid);
                if (card_ready(iid)) {
                    card_draw(f, k, cx, cw, ctop, ctop, tO, LA, false);
                    // the compare view (LB / Ctrl) : the item worn in that slot, under it, a gold arrow between
                    if (last.compare && listHand && cellId && cellId != iid) {
                        const float ay = snap(g_cardBottom + 7.0f * S), ar = 5.0f * S, acx = snap(cx + cw * 0.5f);
                        tri(dev, acx - ar * 1.6f, ay - ar * 0.5f, acx + ar * 1.6f, ay - ar * 0.5f, acx, ay + ar * 0.7f, with_alpha(0xFFFFD23Cu, LA));
                        card_use(1); card_load(dev, cellId);
                        if (card_ready(cellId)) card_draw(f, k, cx, cw, snap(ay + ar + 4.0f * S), snap(ay + ar + 4.0f * S), tO, LA, false);
                        card_use(0);
                    }
                }
            }
        }
    } else {
        g_elB.hoverRow = 0;
        // no list : the card of the grid's cell under the hand
        if (curCell >= 0 && lastS.id[SLOT_AT[curCell]]) {
            const unsigned iid = lastS.id[SLOT_AT[curCell]];
            card_load(dev, iid);
            if (card_ready(iid)) {
                const float cw = bw > snap(300.0f * S) ? bw : snap(300.0f * S), cx = bx;   // under the grid, as the client
                card_draw(f, k, cx, cw, snap(by + bh + gap), snap(by + bh + gap), tO, A, false);
            }
        }
    }
}

// The main menu's ITEMS : the inventory list where the client opens it (top left), in its colours (the client's verdict :
// blue enchanted and ready, green worn, gold usable, grey refused, orange held in Manual Sort ; the Temporary Items first,
// a hairline under them), "used / size" in its header ; the item card under it. The sort options (itmsort2), Use / Dispose
// (iuse) and the Yes / No (sortyn) are the main menu's blocks (mainmenu_draw). The client does the rest (0x037 / 0x028 /
// 0x03A / 0x029).
namespace { Block g_itB, g_binB, g_qtyB; unsigned g_itMs = 0; }
u32 item_row_rgb(unsigned col, bool cur) {
    switch (col) {
    case 0x80407090u: return 0xFF86B8FFu;     // enchanted, worn and ready
    case 0x80509050u: return 0xFF7CE07Cu;     // worn (or the linkshell worn)
    case 0x80909040u: return 0xFFF0D878u;     // usable
    case 0x80404040u: return 0xFF6E7C8Eu;     // refused (bazaar, the whole list while the player cannot)
    case 0x80804020u: return 0xFFFFB45Au;     // held (Manual Sort)
    case 0x80806040u: return 0xFFE6C89Au;     // a temporary item
    default:          return cur ? 0xFFFFFFFFu : 0xFFE4EAF2u;
    }
}
// one Items list box : rows (the client's cells), its title and counter, the cursor, the mouse (hover / click through
// the client's text list `win`), a hit rect. Returns the cursor row's item (0 none).
struct ItemsBox { const NativeItemRow* row; int n, top, vis, cursor, tempRows; bool focused, live; const char* title; const char* counter; bool full;
                  bool prices;            // a shop's price column (the rows' hasPrice ; price -2 : none on that row)
                  const int* tax;         // a bazaar's tax per row (-1 none), drawn in gold before the price
                  const char* noItem;    // the label of a row with no item (a guild's "Select from your inventory.")
                  bool shortNames = false; };   // the game's SHORT item names (the auction house's list : the log names repeat for variants)
// a price, grouped by thousands ("12,345")
void price_text(char* out, int v) {
    char t[16]; sprintf(t, "%d", v < 0 ? 0 : v);
    const int n = (int)strlen(t); int o = 0;
    for (int i = 0; i < n; ++i) { out[o++] = t[i]; if ((n - 1 - i) % 3 == 0 && i < n - 1) out[o++] = ','; }
    out[o] = 0;
}
float items_box_width(const Frame& f, const Metrics& k, const ItemsBox& L) {   // one width whatever the rows : the widest name's
    Font* fo = f.font; const float S = k.S, tz = k.tz, pad = snap(7.0f * S) + k.bi, iz = snap(snap(k.tz * 1.75f) - 4.0f * S);
    const float wName = fo->measure(ITEM_NAME_REF, tz);
    float wRight = L.prices ? fo->measure("99,999,999", tz) + snap(k.capH) + 4.0f * S : fo->measure("999", tz);
    if (L.prices) for (int i = 0; i < L.vis && L.top + i < L.n; ++i) {   // a count beside the price, a tax before it
        if (L.row[i].itemCount > 1) { wRight += fo->measure("x999", tz * 0.85f) + 10.0f * S; break; } }
    if (L.prices && L.tax) for (int i = 0; i < L.vis && L.top + i < L.n; ++i) if (L.tax[i] >= 0) { wRight += fo->measure("+99,999", tz * 0.85f) + 6.0f * S; break; }
    return snap(pad + 8.0f * S + iz + 8.0f * S + wName + 16.0f * S + wRight + 8.0f * S + pad);
}
unsigned items_box_draw(const Frame& f, const Metrics& k, Block& B, const ItemsBox& L, const char* win, float lx, float ly, float lw, float lh, float A, float dt, float* hit) {
    const UiConfig& C = ui_config(); Font* fo = f.font; const u32 dev = f.dev;
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, headH = snap(18.0f * S);
    const u32 sh = with_alpha(0xC8000000u, A);
    const int nRows = L.n - L.top < L.vis ? L.n - L.top : L.vis;
    const float rowH = snap(k.tz * 1.75f), iz = snap(rowH - 6.0f * S);   // the Equipment list's pitch and icon
    draw_themed_box(dev, f.skin, lx, ly, lw, lh, C.muBox, A, S);
    const float Lx = lx + pad, Wx = lw - 2.0f * pad, hy = snap(ly + pad + headH * 0.5f), ry = snap(ly + pad + headH + 6.0f * S);
    rrect(dev, Lx, snap(ly + pad + headH), Wx, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    for (int i = 0; i < nRows; ++i) {
        const float y = snap(ry + (float)i * rowH);
        if (((i + L.top) & 1) == 0) rrect(dev, Lx, y, Wx, rowH, 3.0f * S, with_alpha(0x14FFFFFFu, A), with_alpha(0x0CFFFFFFu, A));
        // the Temporary Items end here : a gold hairline
        if (L.row[i].tempRow && L.top + i == L.tempRows - 1) rrect(dev, Lx, snap(y + rowH - 1.0f), Wx, 1.0f, 0.0f, with_alpha(0x60FFDA8Au, A), with_alpha(0x60FFDA8Au, A));
    }
    const int cr = L.cursor >= L.top && L.cursor < L.top + nRows ? L.cursor - L.top : -1;
    if (cr >= 0 && L.focused) {                                   // the cursor : only on the list that has the hand
        const float targetY = ry + (float)cr * rowH;
        if (B.curY < 0.0f) B.curY = targetY;
        B.curY += (targetY - B.curY) * (1.0f - expf(-dt * 30.0f));
        if (fabsf(targetY - B.curY) < 0.3f) B.curY = targetY;
        const float y = snap(B.curY), r = rowH * 0.5f;
        rrect_clip_begin(dev, Lx, y, Wx, rowH, r);
        party_selframe(dev, Lx, y, Wx, rowH, f.t, A, 0);
        rrect_clip_end(dev);
        rrect_stroke(dev, Lx, y, Wx, rowH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
    } else B.curY = -1.0f;
    for (int i = 0; i < nRows; ++i) if (L.row[i].itemCol == 0x80804020u) {   // held (Manual Sort, a bin retrieve) : a gold rim breathing
        const float p = 0.55f + 0.45f * sinf(f.t * 6.0f), y = snap(ry + (float)i * rowH);
        rrect_stroke(dev, Lx, y, Wx, rowH, rowH * 0.5f, with_alpha(0xFFFFB45Au, A * p), 1.5f * S);
    }
    if (L.n > L.vis) {
        const float sxr = lx + lw - k.bi - (pad - k.bi) * 0.5f - 1.0f * S, th = (float)L.vis * rowH;
        const float th2 = th * (float)L.vis / (float)L.n, ty2 = ry + th * (float)L.top / (float)L.n;
        rrect(dev, sxr, ry, 2.0f * S, th, 1.0f * S, with_alpha(0x30FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
        rrect(dev, sxr, snap(ty2), 2.0f * S, snap(th2 < 6.0f * S ? 6.0f * S : th2), 1.0f * S, with_alpha(0xC0FFDA8Au, A), with_alpha(0xC0FFDA8Au, A));
    }
    for (int i = 0; i < nRows; ++i) if (L.row[i].itemId) {
        const u32 tex = list_icon(f, 3, L.row[i].itemId);
        const float a = A * (L.row[i].itemCol == 0x80404040u ? 0.5f : 1.0f);
        if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(Lx + 8.0f * S), snap(ry + (float)i * rowH + 2.0f * S), iz, iz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a)); dSetTex(dev, 0, 0); cs(dev); }
    }
    if (cr >= 0 && L.focused) {
        const float hand = snap(k.tz * 1.75f), cy = B.curY + rowH * 0.5f;
        const float hx = lx - hand * 0.35f + party_cursor_bob(f.t, hand);
        if (g_handTex) menu_hand(dev, g_handTex, hx, cy, hand, 0);
    }
    {   // the mouse : the client's hand follows, a click validates
        const MouseState* ms = f.mouse; int mrow = -1;
        if (L.live && L.focused && ms && ms->focused && ms->x >= Lx && ms->x < Lx + Wx && ms->y >= ry && ms->y < ry + (float)nRows * rowH)
            mrow = L.top + (int)((ms->y - ry) / rowH);
        if (L.live) {
            hit[0] = lx / f.screenW; hit[1] = ly / f.screenH; hit[2] = lw / f.screenW; hit[3] = lh / f.screenH;
            if (mrow >= 0 && mrow + 1 != B.hoverRow && mrow != L.cursor) native_textlist_hover(win, mrow);
            B.hoverRow = mrow + 1;
            if (mrow >= 0 && ms->clicked) native_textlist_pick(win, mrow);
        } else B.hoverRow = 0;
    }
    fo->begin(dev);
    panel_title(fo, dev, Lx, hy, L.title, tz, A, sh, k.ow);
    if (L.counter && L.counter[0]) fo->draw_lc(dev, snap(Lx + Wx - fo->measure(L.counter, tz * 0.85f)), hy, L.counter, tz * 0.85f, with_alpha(L.full ? 0xFFFF8A6Au : 0xFF93A6BEu, A), sh, k.ow);
    if (!L.n) fo->draw_lc(dev, snap(Lx + 8.0f * S), snap(ry + rowH * 0.5f), gtr("No items.", "Aucun objet."), tz, with_alpha(0xFF6E7C8Eu, A), sh, k.ow);
    for (int i = 0; i < nRows; ++i) {
        const NativeItemRow& r = L.row[i];
        const float cy = snap(ry + (float)i * rowH + rowH * 0.5f);
        const char* nm = r.itemId ? (L.shortNames ? item_name(r.itemId) : item_display_name(r.itemId)) : (L.noItem ? L.noItem : 0);
        { char cut[64]; fo->draw_lc(dev, snap(Lx + 8.0f * S + (r.itemId ? iz + 8.0f * S : 0.0f)), cy, fit_text(fo, nm ? nm : "?", tz, fo->measure(ITEM_NAME_REF, tz), cut, sizeof(cut)), tz, with_alpha(item_row_rgb(r.itemCol, i == cr && L.focused), A), sh, k.ow); }
        if (!L.prices && !r.tempRow && r.itemCount > 1) { char n[8]; sprintf(n, "%d", r.itemCount); fo->draw_lc(dev, snap(Lx + Wx - 8.0f * S - fo->measure(n, tz)), cy, n, tz, with_alpha(0xFF93A6BEu, A), sh, k.ow); }
        if (L.prices) {                                               // the price, the gil coin after it ; "?" not asked yet (Sell)
            const float cz = snap(k.capH * 0.95f), colR = snap(Lx + Wx - 8.0f * S - cz - 4.0f * S);
            float x = colR - fo->measure("99,999,999", tz);            // left of the price column : the tax, then the count
            if (r.hasPrice && r.price != -2) {
                char p[24]; if (r.price >= 0) price_text(p, r.price); else strcpy(p, "?");
                const bool off = r.itemCol == 0x80404040u;           // refused (too dear, a requirement, cannot be sold)
                fo->draw_lc(dev, snap(colR - fo->measure(p, tz)), cy, p, tz, with_alpha(r.price < 0 ? 0xFF6E7C8Eu : off ? 0xFF8A8F99u : 0xFFFFDA8Au, A), sh, k.ow);
                g_coinQ[g_coinN < 16 ? g_coinN++ : 15] = { snap(Lx + Wx - 8.0f * S - cz * 0.5f), cy, cz, A * (off || r.price < 0 ? 0.5f : 1.0f) };
                if (L.tax && L.tax[i] >= 0) {                         // the bazaar's tax, as the client : gold, before the price
                    char t[24], q[20]; price_text(q, L.tax[i]); sprintf(t, "+%s", q);
                    x = snap(colR - fo->measure(p, tz) - 6.0f * S - fo->measure(t, tz * 0.85f));
                    fo->draw_lc(dev, x, cy, t, tz * 0.85f, with_alpha(0xFFC8B060u, A), sh, k.ow);
                    x -= 4.0f * S;
                }
            }
            if (r.itemCount > 1) { char n[8]; sprintf(n, "x%d", r.itemCount); fo->draw_lc(dev, snap(x - 10.0f * S - fo->measure(n, tz * 0.85f)), cy, n, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow); }
        }
    }
    if (g_coinN) { for (int i = 0; i < g_coinN; ++i) gil_coin(dev, g_coinQ[i].x, g_coinQ[i].y, g_coinQ[i].z, g_coinQ[i].a); g_coinN = 0; fo->begin(dev); }
    return cr >= 0 ? L.row[cr].itemId : 0;
}
// The main menu's ITEMS : the inventory list TOP LEFT (the client's place), in its colours (blue enchanted and ready, green
// worn, gold usable, grey refused, orange held in Manual Sort ; the Temporary Items first, a hairline under them),
// "used / size" in its header ; the item card ABOVE THE CHAT (card_on_chat). The RECYCLING BIN : the bin top left, the
// inventory (all grey : nothing goes in by hand) beside it. The sort options (itmsort2), Use / Dispose (iuse) and the
// Yes / No (sortyn) are the main menu's blocks (mainmenu_draw). The client does the rest (0x037 / 0x028 / 0x03A / 0x029).
// the quantity box (itemctrl : a stack retrieved from the bin, a synthesis material) : the item, value / max ; the client's
// keys change it. Returns its height.
float qty_box(const Frame& f, const Metrics& k, unsigned qid, int val, int mx, float x, float y, float w, float QA) {
    const UiConfig& C = ui_config(); const float S = k.S, pad = snap(7.0f * S) + k.bi, headH = snap(18.0f * S);
    const float qh = snap(pad + headH + 6.0f * S + k.capH * 1.6f + pad);
    draw_themed_box(f.dev, f.skin, x, y, w, qh, C.muBox, QA, S);
    const float Lq = x + pad, Rq = x + w - pad, hq = snap(y + pad + headH * 0.5f), vq = snap(y + pad + headH + 6.0f * S + k.capH * 0.8f);
    rrect(f.dev, Lq, snap(y + pad + headH), Rq - Lq, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, QA), with_alpha(0x30C8D6EAu, QA));
    const float iz = snap(k.capH * 1.3f);
    if (qid) { const u32 tex = list_icon(f, 3, qid); if (tex) { dTexQuadState(f.dev, tex); tquad(f.dev, Lq, snap(vq - iz * 0.5f), iz, iz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, QA), with_alpha(0xFFFFFFFFu, QA)); dSetTex(f.dev, 0, 0); cs(f.dev); } }
    char q[24]; sprintf(q, "%d / %d", val, mx);
    Font* fo = f.font; const float qz = k.tz * 1.25f, qw = fo->measure(q, qz), ar = 3.5f * S;
    const float ax = snap(Rq - qw - 14.0f * S);
    const u32 ac = with_alpha(0xC0FFDA8Au, QA);
    tri(f.dev, ax, vq - ar * 2.2f, ax - ar, vq - ar * 0.6f, ax + ar, vq - ar * 0.6f, ac);
    tri(f.dev, ax, vq + ar * 2.2f, ax - ar, vq + ar * 0.6f, ax + ar, vq + ar * 0.6f, ac);
    fo->begin(f.dev);
    fo->draw_lc(f.dev, Lq, hq, gtr("Quantity", "Quantit\xC3\xA9"), k.tz * 0.95f, with_alpha(0xFFE8D9B0u, QA), with_alpha(0xC8000000u, QA), k.ow);
    const char* nm = qid ? item_display_name(qid) : 0;
    if (nm) fo->draw_lc(f.dev, snap(Lq + iz + 8.0f * S), vq, nm, k.tz, with_alpha(0xFFE4EAF2u, QA), with_alpha(0xC8000000u, QA), k.ow);
    fo->draw_lc(f.dev, snap(Rq - qw), vq, q, qz, with_alpha(0xFFFFFFFFu, QA), with_alpha(0xC8000000u, QA), k.ow);
    return qh;
}


// ---- a FORM (Search -> Name, Level, Master Level) : the field(s) on one line, OK and Cancel side by side below, as the
// client lays them out (the user, 2026-11-19 : "dans le jeu c'est OK et Cancel et elles sont horizontales"). Fixed size.
bool is_form(const char* n) { return !strcmp(n, "scname") || !strcmp(n, "scchar") || !strcmp(n, "scmlev"); }
void form_size(const Frame& f, const Metrics& k, const NativeEntryMenu& L, float& w, float& h) {
    const float S = k.S, pad = snap(7.0f * S) + k.bi, headH = snap(18.0f * S), fieldH = snap(k.capH + 6.0f * S), btnH = snap(k.capH + 2.0f * S);
    const bool name = !strcmp(L.name, "scname");
    float fw = name ? f.font->measure("Mmmmmmmmmmmmmmm_", k.tz) + 20.0f * S : 2.0f * (f.font->measure("Maximum", k.tz * 0.85f) + f.font->measure("99", k.tz * 1.1f) + 30.0f * S) + 8.0f * S;
    const float hint = f.font->measure(gtr("(press Enter to type)", "(Entr\xC3\xA9""e pour taper)"), k.tz * 0.9f) + 20.0f * S;
    if (name && hint > fw) fw = hint;
    const float bwMin = 2.0f * (f.font->measure(gtr("Cancel", "Annuler"), k.tz) + 32.0f * S) + 8.0f * S;
    w = snap(pad + (fw > bwMin ? fw : bwMin) + pad);
    h = snap(pad + headH + 6.0f * S + fieldH + 6.0f * S + btnH + pad);
}
// returns the ROW (1-based index into L.entry) under the mouse, 0 none
int form_draw(const Frame& f, const Metrics& k, Block& B, const NativeEntryMenu& L, float x, float y, float w, float h, float A) {
    const u32 dev = f.dev; const float S = k.S, pad = snap(7.0f * S) + k.bi, headH = snap(18.0f * S), fieldH = snap(k.capH + 6.0f * S), btnH = snap(k.capH + 2.0f * S);
    Font* fo = f.font; const u32 sh = with_alpha(0xC8000000u, A);
    draw_themed_box(dev, f.skin, x, y, w, h, ui_config().muBox, A, S);
    const bool name = !strcmp(L.name, "scname");
    const float Lx = x + pad, W = w - 2.0f * pad, hy = snap(y + pad + headH * 0.5f);
    rrect(dev, Lx, snap(y + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    const float fy = snap(y + pad + headH + 6.0f * S), by = snap(fy + fieldH + 6.0f * S), bw = snap((W - 8.0f * S) * 0.5f);
    // the elements by ENTRY : name 1 field, 2 OK, 3 Cancel ; level 1 min, 2 max, 3 OK, 4 Cancel
    struct El { int entry; float x, y, w, h; bool field; };
    El el[4]; int ne = 0;
    if (name) el[ne++] = { 1, Lx, fy, W, fieldH, true };
    else { const float hw = snap((W - 8.0f * S) * 0.5f); el[ne++] = { 1, Lx, fy, hw, fieldH, true }; el[ne++] = { 2, snap(Lx + hw + 8.0f * S), fy, hw, fieldH, true }; }
    el[ne++] = { name ? 2 : 3, Lx, by, bw, btnH, false };
    el[ne++] = { name ? 3 : 4, snap(Lx + bw + 8.0f * S), by, bw, btnH, false };
    const MouseState* ms = f.mouse; int hover = 0;
    for (int i = 0; i < ne; ++i) {
        const El& e = el[i]; const float r = e.field ? 5.0f * S : e.h * 0.5f;
        const bool cur = L.cursor == e.entry, editing = L.entMarkKind == 3 && ((L.entMarks >> e.entry) & 1u);
        rrect(dev, e.x, e.y, e.w, e.h, r, with_alpha(e.field ? 0x70101826u : 0x70283040u, A), with_alpha(0x70080C14u, A));
        if (cur) { rrect_clip_begin(dev, e.x, e.y, e.w, e.h, r); party_selframe(dev, e.x, e.y, e.w, e.h, f.t, A, 0); rrect_clip_end(dev); }
        rrect_stroke(dev, e.x, e.y, e.w, e.h, r, with_alpha(editing ? 0xE0FFB45Au : cur ? 0xD8FFDA8Au : 0x40C8D6EAu, A), editing || cur ? 1.5f * S : 1.0f);
        if (ms && ms->focused && ms->x >= e.x && ms->x < e.x + e.w && ms->y >= e.y && ms->y < e.y + e.h)
            for (int r2 = 0; r2 < L.n; ++r2) if (L.entry[r2] == e.entry) hover = r2 + 1;
        if (cur && L.focused) { const float hand = snap(k.tz * 1.75f); if (g_handTex) menu_hand(dev, g_handTex, e.x - hand * 0.35f + party_cursor_bob(f.t, hand), e.y + e.h * 0.5f, hand, 0); }
    }
    fo->begin(dev);
    const char* title = name ? gtr("Name", "Nom") : !strcmp(L.name, "scmlev") ? "Master Level" : gtr("Level", "Niveau");
    panel_title(fo, dev, Lx, hy, title, k.tz, A, sh, k.ow);
    for (int i = 0; i < ne; ++i) {
        const El& e = el[i]; const float cy = snap(e.y + e.h * 0.5f);
        if (e.field) {
            if (name) {
                const bool typing = L.entMarkKind == 3;
                char t[40]; _snprintf(t, sizeof(t), typing ? "%s_" : "%s", L.entName); t[sizeof(t) - 1] = 0;
                if (!t[0]) fo->draw_lc(dev, snap(e.x + 10.0f * S), cy, gtr("(press Enter to type)", "(Entr\xC3\xA9""e pour taper)"), k.tz * 0.9f, with_alpha(0xFF6E7C8Eu, A), sh, k.ow);
                else fo->draw_lc(dev, snap(e.x + 10.0f * S), cy, t, k.tz, with_alpha(typing ? 0xFFFFFFFFu : 0xFFFFDA8Au, A), sh, k.ow);
            } else {
                const char* lb = e.entry == 1 ? gtr("Minimum", "Minimum") : gtr("Maximum", "Maximum");
                fo->draw_lc(dev, snap(e.x + 10.0f * S), cy, lb, k.tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
                char v[8]; if (L.entVal[e.entry] >= 0) sprintf(v, "%d", L.entVal[e.entry]); else strcpy(v, "-");
                fo->draw_lc(dev, snap(e.x + e.w - 10.0f * S - fo->measure(v, k.tz * 1.1f)), cy, v, k.tz * 1.1f, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
            }
        } else {
            const bool ok = (name && e.entry == 2) || (!name && e.entry == 3);
            const char* lb = ok ? "OK" : gtr("Cancel", "Annuler");
            fo->draw_lc(dev, snap(e.x + (e.w - fo->measure(lb, k.tz)) * 0.5f), cy, lb, k.tz, with_alpha(0xFFF2F5FAu, A), sh, k.ow);
        }
    }
    (void)B;
    return hover;
}

// ======== Search -> Edit your comment (`comment`) : 3 lines of 40, the genre, above the chat (the client's place) ========
// The client's editor drives everything (Enter / Down next line, Up previous, Escape SAVES and closes -- no discard) ;
// AioHUD shows the three lines, the one being typed with its caret, and anchors the auto-translate picker on it.
namespace { Block g_cmB; unsigned g_cmMs = 0; }
void comment_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_cmB.vis = 0.0f; g_cmB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_cmMs ? (float)(now - g_cmMs) / 1000.0f : 0.0f; g_cmMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeComment& K0 = native_comment();
    static NativeComment last;
    if (K0.open) last = K0;
    if (!block_ease(g_cmB, K0.open, now, dt) || last.uiW <= 0) return;
    const Metrics k = no_icons(metrics(f));
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, headH = snap(18.0f * S), rowH = snap(k.capH * 1.2f);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_cmB.openMs) / 1000.0f) / 0.08f);
    const float A = g_cmB.vis * tO; if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    // FIXED : 40 characters wide, 3 lines + the hint
    const float lineW = fo->measure("Wwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwwww", tz) * 0.78f;
    const float bw = snap(pad + 14.0f * S + lineW + 14.0f * S + pad), bh = snap(pad + headH + 6.0f * S + 3.0f * rowH + 6.0f * S + k.capH * 0.8f + pad);
    float bx = 0.0f, by = 0.0f;
    if (!place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, bx, by)) {
        const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
        bx = snap((float)last.rx0 * sx); by = snap((float)last.ry0 * sy);
    }
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, W = bw - 2.0f * pad, hy = snap(by + pad + headH * 0.5f), ly = snap(by + pad + headH + 6.0f * S);
    rrect(dev, L, snap(by + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    // the genre : major (comgenre) > sub (sccompar / sccomite / sccomls)
    char genre[96] = "";
    if (last.cmMode == 2) { const int mj = last.cmGenre >> 4, sb = last.cmGenre & 0xF;
      const SubRow* g = sub_row("comgenre", mj); const char* subMenu = mj >= 1 && mj <= 3 ? "sccompar" : mj == 4 ? "sccomite" : mj == 5 ? "sccomls" : 0;
      const SubRow* s2 = subMenu ? sub_row(subMenu, sb) : 0;
      if (g && s2) _snprintf(genre, sizeof(genre), "%s \xE2\x80\xBA %s", gtr(g->en, g->fr), gtr(s2->en, s2->fr)); else if (g) lstrcpynA(genre, gtr(g->en, g->fr), sizeof(genre)); genre[sizeof(genre) - 1] = 0; }
    // the lines' wells ; the one being typed in the party glass
    for (int i = 0; i < 3; ++i) {
        const float y = snap(ly + (float)i * rowH); const bool cur = i == last.cmLine;
        rrect(dev, L, y, W, rowH - 2.0f * S, 4.0f * S, with_alpha(0x60101826u, A), with_alpha(0x60080C14u, A));
        if (cur) { rrect_clip_begin(dev, L, y, W, rowH - 2.0f * S, 4.0f * S); party_selframe(dev, L, y, W, rowH - 2.0f * S, f.t, A, 0); rrect_clip_end(dev); }
        rrect_stroke(dev, L, y, W, rowH - 2.0f * S, 4.0f * S, with_alpha(cur && last.typing ? 0xE0FFB45Au : cur ? 0xC8FFDA8Au : 0x30C8D6EAu, A), cur ? 1.5f * S : 1.0f);
    }
    fo->begin(dev);
    panel_title(fo, dev, L, hy, last.cmMode == 0 ? gtr("Bazaar Comment", "Message du bazar") : gtr("Search Comment", "Commentaire de recherche"), tz, A, sh, k.ow);
    if (genre[0]) fo->draw_lc(dev, snap(L + W - fo->measure(genre, tz * 0.85f)), hy, genre, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
    for (int i = 0; i < 3; ++i) {
        const float cy = snap(ly + (float)i * rowH + (rowH - 2.0f * S) * 0.5f), tx = snap(L + 10.0f * S);
        if (i == last.cmLine && last.typing) {          // the live line : its colours, its caret ; the picker opens on it
            char t[0x170]; unsigned col[0x170]; int caret = 0;
            const int n = chat_input_decode(last.cmLive, last.cmLiveN, t, col, sizeof(t), &caret);
            float x = tx, caretX = tx;
            for (int a = 0; a < n; ) {
                int e = a + 1; while (e < n && col[e] == col[a]) ++e;
                char seg[0x170]; memcpy(seg, t + a, (size_t)(e - a)); seg[e - a] = 0;
                if (caret >= a && caret < e) { char pre[0x170]; memcpy(pre, t + a, (size_t)(caret - a)); pre[caret - a] = 0; caretX = x + fo->measure(pre, tz); }
                fo->draw_lc(dev, snap(x), cy, seg, tz, with_alpha(col[a] | 0xFF000000u, A), sh, k.ow);
                x += fo->measure(seg, tz); a = e;
            }
            if (caret >= n) caretX = x;
            const float p = 0.5f + 0.5f * sinf(f.t * 7.0f);
            rrect(dev, snap(caretX), snap(cy - k.capH * 0.38f), 1.5f * S, snap(k.capH * 0.76f), 0.0f, with_alpha(0xFFFFDA8Au, A * p), with_alpha(0xFFFFDA8Au, A * p));
            fo->begin(dev);
            chat_input_rect_set(L, snap(ly + (float)i * rowH), W, rowH, caretX);
        } else if (last.cmText[i][0]) {
            char out[1][CHAT_TEXT]; unsigned short cc[1][CHAT_TEXT]; int lens[1] = { 0 };
            if (chat_decode(last.cmText[i], out, cc, lens, 1) >= 1) { out[0][lens[0] < CHAT_TEXT ? lens[0] : CHAT_TEXT - 1] = 0; fo->draw_lc(dev, tx, cy, out[0], tz, with_alpha(0xFFE4EAF2u, A), sh, k.ow); }
        }
    }
    const char* hint = gtr("Enter : next line  \xC2\xB7  Up : previous  \xC2\xB7  Esc : save and close", "Entr\xC3\xA9""e : ligne suivante  \xC2\xB7  Haut : pr\xC3\xA9""c\xC3\xA9""dente  \xC2\xB7  \xC3\x89""chap : enregistrer et fermer");
    fo->draw_lc(dev, L, snap(ly + 3.0f * rowH + 6.0f * S + k.capH * 0.4f), hint, tz * 0.8f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
}

// ======== the main menu's LINKSHELL : the linkshell items carried (link5), top left -- the client's icon (LS colour, slot digit), item, LS name ========
namespace { Block g_lsB; unsigned g_lsMs = 0; }
static u32 plate_icons(u32 dev, unsigned long long& have);   // below, with the map's textures (the name plates' HD icons)
static u32 pearl_hd_tex(u32 dev, u32 rgb);                  // ... and the HD pearl in an LS colour
void linkshell_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_lsB.vis = 0.0f; g_lsB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_lsMs ? (float)(now - g_lsMs) / 1000.0f : 0.0f; g_lsMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeLinkshell& L0 = native_linkshell();
    static NativeLinkshell last;
    if (L0.open) last = L0;
    if (!block_ease(g_lsB, L0.open, now, dt) || last.uiW <= 0 || last.vis <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, headH = snap(18.0f * S), rowH = snap(k.tz * 1.75f), iz = snap(rowH - 6.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_lsB.openMs) / 1000.0f) / 0.08f);
    const float A = g_lsB.vis * tO * (last.focused ? 1.0f : 0.8f); if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    // FIXED, the client's 3 columns : the icon (LS1 / LS2 over its top right), the item (its status colour), the LS name (20 chars)
    const float kindW = fo->measure("Linkpearl", tz);
    const float lw = snap(pad + 4.0f * S + iz + 10.0f * S + kindW + 14.0f * S + fo->measure("Wwwwwwwwwwwwwwwwwwww", tz) * 0.8f + pad);
    const int fitRows = last.n < last.vis ? (last.n > 0 ? last.n : 1) : last.vis;   // as tall as its rows (the client's page held 8 for 2)
    const float lh = snap(pad + headH + 6.0f * S + (float)fitRows * rowH + pad);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float lx = snap(16.0f * sx), ly = snap(48.0f * sy);
    if (lx + lw > f.screenW - 4.0f) lx = snap(f.screenW - 4.0f - lw);
    const int jm = menu_place(f, __LINE__, lx, ly, lw, lh);
    ly = snap(ly + (1.0f - tO) * 4.0f * S);
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, lx, ly, lw, lh, C.muBox, A, S);
    const float Lx = lx + pad, Wx = lw - 2.0f * pad, hy = snap(ly + pad + headH * 0.5f), ry = snap(ly + pad + headH + 6.0f * S);
    rrect(dev, Lx, snap(ly + pad + headH), Wx, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    const int nRows = last.n - last.top < last.vis ? last.n - last.top : last.vis;
    const int cr = last.cursor >= last.top && last.cursor < last.top + nRows ? last.cursor - last.top : -1;
    for (int i = 0; i < nRows; ++i) { const float y = snap(ry + (float)i * rowH); if (((i + last.top) & 1) == 0) rrect(dev, Lx, y, Wx, rowH, 3.0f * S, with_alpha(0x14FFFFFFu, A), with_alpha(0x0CFFFFFFu, A)); }
    if (cr >= 0) {
        const float targetY = ry + (float)cr * rowH;
        if (g_lsB.curY < 0.0f) g_lsB.curY = targetY;
        g_lsB.curY += (targetY - g_lsB.curY) * (1.0f - expf(-dt * 30.0f));
        if (fabsf(targetY - g_lsB.curY) < 0.3f) g_lsB.curY = targetY;
        const float y = snap(g_lsB.curY), r = rowH * 0.5f;
        rrect_clip_begin(dev, Lx, y, Wx, rowH, r); party_selframe(dev, Lx, y, Wx, rowH, f.t, A, 0); rrect_clip_end(dev);
        rrect_stroke(dev, Lx, y, Wx, rowH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
        if (last.focused) { const float hand = snap(k.tz * 1.75f); if (g_handTex) menu_hand(dev, g_handTex, lx - hand * 0.35f + party_cursor_bob(f.t, hand), g_lsB.curY + rowH * 0.5f, hand, 0); }
    } else g_lsB.curY = -1.0f;
    // each row : the item's icon tinted with its LS colour (as the client does), the slot (1 / 2) over its top right
    for (int i = 0; i < nRows; ++i) {
        const NativeLsRow& r = last.row[i]; const float y = snap(ry + (float)i * rowH);
        const bool off = r.col == 0x80404040u;
        if (r.itemId) { const float a = A * (off ? 0.5f : 1.0f);
            const u32 tint = r.rgb ? (r.rgb | 0xFF000000u) : 0xFFFFFFFFu;
            // in the LS's colour (2026-11-26 : Inertia's brown came out navy -- the item icon is ALREADY coloured, a tint
            // MULTIPLIED over it gave blue x brown) : the Linkpearl = the HD neutral pearl (the name plates'), tinted ; the
            // shell / the sack = the game's icon recoloured by its luminance (pearl_tex) ; the multiply only as a last resort
            const u32 phd = r.itemId == 514 ? pearl_hd_tex(dev, tint) : 0;
            const float ix = snap(Lx + 4.0f * S), iy = snap(y + 2.0f * S);
            if (phd) {
                dTexQuadState(dev, phd, true, true); tquad(dev, ix, iy, iz, iz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a)); dSetTex(dev, 0, 0); cs(dev);
            } else if (const u32 pt = pearl_tex(dev, (int)r.itemId, tint)) {
                dTexQuadState(dev, pt); tquad(dev, ix, iy, iz, iz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a)); dSetTex(dev, 0, 0); cs(dev);
            } else if (const u32 tex = list_icon(f, 3, r.itemId)) {
                dTexQuadState(dev, tex); tquad(dev, ix, iy, iz, iz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(tint, a), with_alpha(tint, a)); dSetTex(dev, 0, 0); cs(dev);
            } }
    }
    {   // the mouse
        const MouseState* ms = f.mouse; int mrow = -1;
        if (L0.open && L0.focused && ms && ms->focused && ms->x >= Lx && ms->x < Lx + Wx && ms->y >= ry && ms->y < ry + (float)nRows * rowH) mrow = last.top + (int)((ms->y - ry) / rowH);
        if (L0.open) {
            g_hit[10][0] = lx / f.screenW; g_hit[10][1] = ly / f.screenH; g_hit[10][2] = lw / f.screenW; g_hit[10][3] = lh / f.screenH;
            if (mrow >= 0 && mrow + 1 != g_lsB.hoverRow && mrow != L0.cursor) native_textlist_hover("link5", mrow);
            g_lsB.hoverRow = mrow + 1;
            if (mrow >= 0 && ms->clicked) native_textlist_pick("link5", mrow);
        } else g_lsB.hoverRow = 0;
    }
    fo->begin(dev);
    {   // the header : the linkshell under the hand, in its colour (the client's link6)
        const NativeLsRow* h = cr >= 0 ? &last.row[cr] : 0;
        const char* t = h && h->lsName[0] ? h->lsName : "Linkshell";
        fo->draw_lc(dev, Lx, hy, t, tz, with_alpha(h && h->rgb ? (h->rgb | 0xFF000000u) : 0xFFE8D9B0u, A), sh, k.ow);
        char c[16]; sprintf(c, "%d", last.n); fo->draw_lc(dev, snap(Lx + Wx - fo->measure(c, tz * 0.85f)), hy, c, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
    }
    if (!last.n) fo->draw_lc(dev, snap(Lx + 8.0f * S), snap(ry + rowH * 0.5f), gtr("No linkshell items.", "Aucun objet de linkshell."), tz, with_alpha(0xFF6E7C8Eu, A), sh, k.ow);
    for (int i = 0; i < nRows; ++i) {
        const NativeLsRow& r = last.row[i]; const float cy = snap(ry + (float)i * rowH + rowH * 0.5f);
        const u32 nc = r.col == 0x80509050u ? 0xFF7CE07Cu : r.col == 0x80404040u ? 0xFF6E7C8Eu : (i == cr ? 0xFFFFFFFFu : 0xFFE4EAF2u);
        static const char* const KIND[6] = { "Linkshell", "Linkshell", "Pearlsack", "Linkpearl", "Broken", "?" };   // the item (0 : an unopened shell)
        const float kx = snap(Lx + 4.0f * S + iz + 10.0f * S);
        fo->draw_lc(dev, kx, cy, KIND[r.kind < 6 ? r.kind : 5], tz, with_alpha(nc, A), sh, k.ow);
        char nm[48]; lstrcpynA(nm, r.lsName[0] ? r.lsName : (r.kind == 0 ? gtr("New Linkshell", "Nouvelle linkshell") : "?"), sizeof(nm));
        fo->draw_lc(dev, snap(kx + kindW + 14.0f * S), cy, nm, tz, with_alpha(r.col == 0x80404040u ? 0xFF6E7C8Eu : (i == cr ? 0xFFFFFFFFu : 0xFFE4EAF2u), A), sh, k.ow);
        if (r.slot) {   // LS1 / LS2 : the digit over the icon's top right
            const char* d = r.slot == 1 ? "1" : "2"; const float dz = tz * 0.8f;
            fo->draw_lc(dev, snap(Lx + 4.0f * S + iz - fo->measure(d, dz) + 1.0f * S), snap(ry + (float)i * rowH + 2.0f * S + dz * 0.45f), d, dz, with_alpha(0xFFFFDA8Au, A), with_alpha(0xFF000000u, A), k.ow);
        }
    }
}

// ======== the main menu's REGION INFO : over the client's map (cnqframe), top left -- the mode's overview + its points ========
// From the server's answers (0x05E / 0x071), each value matched against the client's panels (2026-11-19) : Conquest = the
// nations' balance of power (+ the alliance) and the conquest points ; Besieged = the orders, the three strongholds, the
// imperial standing ; Campaign = the controlled areas, the allied notes ; Colonization = the bayld. The client's hover
// panels (a region's detail, a stronghold, an area) are still the client's.
namespace { Block g_rgB; unsigned g_rgMs = 0; }
static void fmt_thousands(char* out, unsigned v) {
    char t[16]; sprintf(t, "%u", v); const int n = (int)strlen(t); int o = 0;
    for (int i = 0; i < n; ++i) { out[o++] = t[i]; if ((n - i - 1) % 3 == 0 && i < n - 1) out[o++] = ','; }
    out[o] = 0;
}
void region_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_rgB.vis = 0.0f; g_rgB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_rgMs ? (float)(now - g_rgMs) / 1000.0f : 0.0f; g_rgMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeRegion& R0 = native_region();
    static NativeRegion last;
    const bool up = R0.open && R0.mode >= 0;
    if (up) last = R0;
    if (!block_ease(g_rgB, up, now, dt) || last.uiW <= 0 || last.uiH <= 0 || last.mode < 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, rowH = snap(k.capH * 1.05f), headH = snap(22.0f * S);   // pad : + the frame border
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_rgB.openMs) / 1000.0f) / 0.08f);
    const float A = g_rgB.vis * tO; if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    // the rows : a label (left), a value (right) ; or a gauge (bar >= 0, 0..100) ; an arrow (1 up, 2 down) ; `ally` : joined by the bracket
    struct Row { char l[48]; char v[24]; u32 lc, vc; bool head, ally; int bar, arrow; };
    Row rows[14]; int n = 0;
    auto add = [&](const char* l, const char* v, u32 lc, u32 vc, bool head) -> Row* { if (n >= 14) return 0; Row& r = rows[n++]; lstrcpynA(r.l, l, 48); lstrcpynA(r.v, v ? v : "", 24); r.lc = lc; r.vc = vc; r.head = head; r.ally = false; r.bar = -1; r.arrow = 0; return &r; };
    const u32 TXT = 0xFFE4EAF2u, DIM = 0xFF93A6BEu, GOLD = 0xFFFFDA8Au;
    static const char* const NATION[4] = { "San d'Oria", "Bastok", "Windurst", "Beastmen" };
    static const u32 NCOL[4] = { 0xFFE87878u, 0xFF7FA8F0u, 0xFFE8D060u, 0xFFB894E0u };
    static const char* const RGNAME[19] = { "Ronfaure", "Zulkheim", "Norvallen", "Gustaberg", "Derfland", "Sarutabaruta", "Kolshushu", "Aragoneu",
        "Fauregandi", "Valdeaunia", "Qufim", "Li'Telor", "Kuzotz", "Vollbow", "Elshimo Lowlands", "Elshimo Uplands", "Tu'Lia", "Movapolos", "Tavnazian Archipelago" };
    const char* title = 0; const char* ptsLabel = 0; unsigned pts = 0; bool ptsOk = false; const char* wait = 0;
    char v[24], tl[48];
    const unsigned char* q = last.conq;
    if (last.mode == 0) {
        title = gtr("Conquest", "Conqu\xC3\xAAte"); ptsLabel = gtr("Conquest Points", "Points de conqu\xC3\xAAte");
        if (!last.conqOk) wait = gtr("Waiting for the server...", "En attente du serveur...");
        else if (q[0x98]) wait = gtr("The server is calculating the regional influences.", "Le serveur calcule les influences.");
        else if (last.hover >= 5 && last.hover <= 23) {        // a region under the cursor (the client's conquer1)
            const unsigned char* g = q + 0x06 + last.hover * 4;   // b0 ranking, b2 influence, b3 owner
            title = RGNAME[last.hover - 5];
            add(gtr("Regional Control", "Contr\xC3\xB4le"), 0, DIM, 0, true);
            const int own = g[3];
            if (own >= 1 && own <= 4) add(NATION[own - 1], "", NCOL[own - 1], 0, false);
            else add(own == 0xFF ? "Jeuno" : gtr("None", "Aucun"), "", TXT, 0, false);
            sprintf(tl, gtr("Next tally in %u days", "Prochain d\xC3\xA9""compte : %u jours"), q[0x8C]); add(tl, "", TXT, 0, false);
            add(gtr("Regional Influence", "Influence"), 0, DIM, 0, true);
            if (g[2] & 0x80) add(gtr("No data.", "Aucune donn\xC3\xA9""e."), "", DIM, 0, false);
            else if (last.hover == last.home) {                 // the player's own region : the four gauges (in %)
                const int pct[4] = { (signed char)q[0x86], (signed char)q[0x87], (signed char)q[0x88], (int)q[0x94] };
                for (int nn = 0; nn < 4; ++nn) { if (Row* r = add(NATION[nn], 0, NCOL[nn], 0, false)) r->bar = pct[nn] < 0 ? 0 : pct[nn] > 100 ? 100 : pct[nn]; }
            } else {                                            // elsewhere : each nation's level ; the leader's arrow up
                static const char* const LEVEL[4] = { "Minimal", "Minor", "Major", "Dominant" };
                for (int nn = 0; nn < 3; ++nn) {
                    Row* r = add(NATION[nn], LEVEL[(g[2] >> (2 * nn)) & 3], NCOL[nn], TXT, false);
                    if (r) r->arrow = ((g[0] >> (2 * nn)) & 3) == 1 ? 1 : 2;
                }
                if (g[2] & 0x40) add(gtr("Beastmen hold it", "Tenue par les hommes-b\xC3\xAAtes"), "", NCOL[3], 0, false);
            }
            memcpy(&pts, q + 0x90, 4); ptsOk = true;
        } else {                                                // nothing hovered : the balance of power (the client's conq6sta)
            add(gtr("Balance of Power", "Rapport de force"), 0, DIM, 0, true);
            for (int rank = 1; rank <= 3; ++rank) for (int nn = 0; nn < 3; ++nn) if (((q[4] >> (nn * 2)) & 3) == rank) {
                char l[48]; sprintf(l, "%d.  %s", rank, NATION[nn]);
                if (Row* r = add(l, "", NCOL[nn], DIM, false)) r->ally = ((q[5] >> (nn + 1)) & 1) != 0;   // the client's ']' : the two allied nations
            }
            memcpy(&pts, q + 0x90, 4); ptsOk = true;
        }
    } else if (last.mode == 1) {
        title = "Besieged"; ptsLabel = gtr("Imperial Standing", "Imperial Standing");
        if (!last.conqOk) wait = gtr("Waiting for the server...", "En attente du serveur...");
        else if (!q[0x9C]) wait = gtr("No Besieged data.", "Aucune donn\xC3\xA9""e Besieged.");
        else {
            unsigned bs = 0; memcpy(&bs, q + 0xA0, 4);
            static const char* const ORDERS[4] = { "Defend Al Zahbi", "Intercept Enemy", "Invade Enemy Base", "Recover the Orb" };
            static const char* const STATUS[8] = { "Training", "Advancing", "Attacking", "Retreating", "Defending", "Preparing", "?", "?" };
            static const char* const FORCE[3] = { "Mamool Ja Savages", "Troll Mercenaries", "Undead Swarm" };
            add(gtr("Orders", "Ordres"), 0, DIM, 0, true);
            add(ORDERS[(bs >> 2) & 3], "", GOLD, 0, false);
            add(gtr("Battle Status", "\xC3\x89tat des forces"), 0, DIM, 0, true);
            for (int i = 0; i < 3; ++i) {
                const unsigned lv = (bs >> (4 + 4 * i)) & 0xF, st = (bs >> (16 + 3 * i)) & 7;
                char l[48]; sprintf(l, "%s  Lv %u", FORCE[i], lv);
                add(l, STATUS[st], TXT, st == 2 ? 0xFFFF8A7Au : DIM, false);
            }
            memcpy(&pts, q + 0xB0, 4); ptsOk = true;
            if (last.stronghold >= 0) {                         // a stronghold under the cursor (the client's beseige2)
                static const char* const BASE[3] = { "Mamool Ja Training Grounds", "Halvung", "Arrapago Reef" };
                unsigned d = 0; memcpy(&d, q + 0xA4 + 4 * last.stronghold, 4);   // 0-2 status, 3-10 forces, 11-14 level, 15-18 mirrors, 19-22 prisoners
                n = 0; title = BASE[last.stronghold];
                const unsigned st = d & 7, forces = (d >> 3) & 0xFF;
                add(gtr("Enemy Forces", "Forces ennemies"), 0, DIM, 0, true);
                if (Row* r = add("", 0, 0xFF8FB8E8u, 0, false)) { r->bar = forces > 100 ? 100 : (int)forces; sprintf(r->v, "%u", forces); r->vc = TXT; }
                char l[48]; sprintf(l, "%s  Lv %u", FORCE[last.stronghold], (d >> 11) & 0xF);
                add(l, STATUS[st], TXT, st == 2 ? 0xFFFF8A7Au : DIM, false);
                sprintf(v, "%u", (d >> 15) & 0xF); add("Archaic Mirrors", v, TXT, TXT, false);
                sprintf(v, "%u", (d >> 19) & 0xF); add(gtr("Prisoners", "Prisonniers"), v, TXT, TXT, false);
            }
        }
    } else if (last.mode == 2) {
        title = gtr("Campaign", "Campagne"); ptsLabel = gtr("Allied Notes", "Allied Notes");
        if (!last.campOk) wait = gtr("Waiting for the server...", "En attente du serveur...");
        else {
            unsigned cnt = 0; memcpy(&cnt, last.camp + 0x10, 4);
            add(gtr("Controlled Areas", "Zones contr\xC3\xB4l\xC3\xA9""es"), 0, DIM, 0, true);
            for (int nn = 0; nn < 4; ++nn) { sprintf(v, "%u", (cnt >> (5 * nn)) & 0x1F); add(NATION[nn], v, NCOL[nn], TXT, false); }
            memcpy(&pts, last.camp + 0x0C, 4); ptsOk = true;
            // an area under the cursor (the client's camparea) : the hovered record's ZONE -> the area index (the client's
            // marker table 0x056C26F8 entries 16..41, byte 7)
            static const short AREA_ZONE[26] = { 80, 81, 82, 83, 84, 85, 175, 87, 88, 89, 90, 91, 92, 171, 94, 95, 96, 97, 98, 99, 164, 136, 137, 138, 155, 156 };
            static const char* const AREA_NAME[26] = { "Southern San d'Oria [S]", "East Ronfaure [S]", "Jugner Forest [S]", "Vunkerl Inlet [S]", "Batallia Downs [S]",
                "La Vaule [S]", "The Eldieme Necropolis [S]", "Bastok Markets [S]", "North Gustaberg [S]", "Grauberg [S]", "Pashhow Marshlands [S]",
                "Rolanberry Fields [S]", "Beadeaux [S]", "Crawlers' Nest [S]", "Windurst Waters [S]", "West Sarutabaruta [S]", "Fort Karugo-Narugo [S]",
                "Meriphataud Mountains [S]", "Sauromugue Champaign [S]", "Castle Oztroja [S]", "Garlaige Citadel [S]", "Beaucedine Glacier [S]",
                "Xarcabard [S]", "Castle Zvahl Baileys [S]", "Castle Zvahl Keep [S]", "Throne Room [S]" };
            int ar = -1; for (int a = 0; a < 26; ++a) if (AREA_ZONE[a] == last.hover) { ar = a; break; }
            if (ar >= 0 && last.campAreaOk[ar]) {
                const unsigned char* r = last.campArea[ar]; unsigned d0 = 0, d2 = 0; memcpy(&d0, r, 4); memcpy(&d2, r + 8, 4);
                n = 0; ptsOk = false; title = AREA_NAME[ar];
                const int own = (d0 >> 1) & 7, ow = own > 3 ? 3 : own - 1;
                if (own >= 1) add(NATION[ow], (d0 & 1) ? gtr("battle", "combat") : "", NCOL[ow], 0xFFFF8A7Au, false);
                sprintf(v, "%u / %u", (d0 >> 4) & 0x3FF, d2 & 0x3FF); add(gtr("Fortifications", "Fortifications"), v, TXT, TXT, false);
                sprintf(v, "%u / %u", (d0 >> 14) & 0x3FF, (d2 >> 10) & 0x3FF); add(gtr("Resources", "Ressources"), v, TXT, TXT, false);
                add(gtr("Influence", "Influence"), 0, DIM, 0, true);
                for (int nn = 0; nn < 4; ++nn) { int p = (int)(r[4 + nn] * 0.4f + 0.5f); if (Row* rr = add(NATION[nn], 0, NCOL[nn], 0, false)) rr->bar = p > 100 ? 100 : p; }
            }
        }
    } else {
        title = gtr("Colonization", "Colonisation"); ptsLabel = "Bayld";
        if (!last.coloOk) wait = gtr("Waiting for the server...", "En attente du serveur...");
        else {
            memcpy(&pts, last.colo + 0x38, 4); ptsOk = true;
            if (last.hover == 1) {                              // Adoulin under the cursor : the coalition ranks (the client's colorank ; 6 nibbles of pkt+0x10)
                static const char* const COAL[6] = { "Pioneers'", "Peacekeepers'", "Couriers'", "Scouts'", "Inventors'", "Mummers'" };
                unsigned rk = 0; memcpy(&rk, last.colo + 0x10, 4);
                add(gtr("Coalition Rank", "Rang de coalition"), 0, DIM, 0, true);
                for (int i = 0; i < 6; ++i) { sprintf(v, "%u", (rk >> (4 * i)) & 0xF); add(COAL[i], v, TXT, GOLD, false); }
            }
        }
    }
    // FIXED width (the longest row of every mode) ; the height follows the rows. In the MAIN MENU's place (top right),
    // where the client shows its own overview
    const float colGap = 18.0f * S;
    const float bw = snap(pad + fo->measure("Mamool Ja Savages  Lv 15", tz) + colGap + fo->measure("Retreating", tz) + pad);
    const int lines = n + (wait ? 1 : 0);
    const float bh = snap(pad + headH + 6.0f * S + (float)lines * rowH + (ptsOk ? 8.0f * S + rowH : 0.0f) + pad);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    // the client's rule (cnqframe slot 10) : the cursor on the RIGHT half -> the panel on the left, else on the right ; eased
    static float side = 1.0f;                                   // 1 right, 0 left
    // ... but only for a region's detail (Conquest, a region hovered) : the balance of power stays right, Besieged's and
    // Campaign's overviews stay left -- the client's own places (user 2026-11-19)
    const bool regionDetail = (last.mode == 0 && last.hover >= 5 && last.hover <= 23) || (last.mode == 1 && last.stronghold >= 0)
                           || (last.mode == 2 && n > 0 && !ptsOk) || (last.mode == 3 && last.hover == 1);
    const float want = regionDetail ? (last.curX > last.uiW / 2 ? 0.0f : 1.0f) : (last.mode == 1 || last.mode == 2) ? 0.0f : 1.0f;
    side += (want - side) * (1.0f - expf(-dt * 18.0f)); if (fabsf(want - side) < 0.002f) side = want;
    const float xL = 16.0f * sx, xR = f.screenW - 16.0f * sx - bw;
    float bx = snap(xL + (xR - xL) * side), by = snap(48.0f * sy + (1.0f - tO) * 4.0f * S);
    const int jm = menu_place_at(f, __LINE__, bx, by, bx, snap(48.0f * sy), bw, bh);   // its rest place (no slide)
    static int saidMode = -9, saidHover = -9, saidN = 0; static float saidWant = -1.0f;   // a mode change always ; hovers : the first 20
    if (last.mode != saidMode || ((last.hover != saidHover || want != saidWant) && saidN < 20)) { if (last.mode == saidMode) ++saidN; saidMode = last.mode; saidHover = last.hover; saidWant = want;
        windower::debug::log("NATIVEUI region drawn : mode %d, hover %d (home %d), cursor %d,%d of %d -> %s, %d row(s), box %d,%d %dx%d", last.mode, last.hover, last.home, last.curX, last.curY, last.uiW, want > 0.5f ? "right" : "left", n, (int)bx, (int)by, (int)bw, (int)bh); }
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, W = bw - 2.0f * pad;
    rrect(dev, L, snap(by + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    const float y0 = snap(by + pad + headH + 6.0f * S) + (wait ? rowH : 0.0f);
    if (ptsOk) rrect(dev, L, snap(y0 + (float)n * rowH + 4.0f * S), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    // the gauges, the arrows, the alliance bracket (shapes first, then the text)
    const float gx = snap(L + W * 0.48f), gh = snap(5.0f * S);
    int a0 = -1, a1 = -1;
    for (int i = 0; i < n; ++i) {
        const Row& r = rows[i]; const float cy = snap(y0 + (float)i * rowH + rowH * 0.5f);
        if (r.bar >= 0) {   // a row with no label : the gauge takes the row ; a value : the gauge stops before it
            const float g0 = r.l[0] ? gx : snap(L + 8.0f * S), gwr = snap(L + W - g0 - (r.v[0] ? fo->measure(r.v, tz) + 10.0f * S : 0.0f));
            rrect(dev, g0, snap(cy - gh * 0.5f), gwr, gh, gh * 0.5f, with_alpha(0x40000000u, A), with_alpha(0x40000000u, A));
            if (r.bar > 0) rrect(dev, g0, snap(cy - gh * 0.5f), snap(gwr * (float)r.bar / 100.0f), gh, gh * 0.5f, with_alpha(r.lc, A), with_alpha(r.lc, A));
        }
        if (r.arrow) {
            const float ax = snap(L + W - fo->measure("Dominant", tz) - 14.0f * S), as = 4.0f * S;
            const u32 ac = with_alpha(r.arrow == 1 ? 0xFF7CE07Cu : 0xFFE87878u, A);
            if (r.arrow == 1) fill_tri(dev, ax, cy - as, ax - as, cy + as * 0.7f, ax + as, cy + as * 0.7f, ac);
            else fill_tri(dev, ax, cy + as, ax - as, cy - as * 0.7f, ax + as, cy - as * 0.7f, ac);
        }
        if (r.ally) { if (a0 < 0) a0 = i; a1 = i; }
    }
    if (a0 >= 0 && a1 > a0) {                                   // ']' : the two allied nations
        const float bx2 = snap(L + W - 2.0f * S), t = snap(y0 + (float)a0 * rowH + rowH * 0.5f), b = snap(y0 + (float)a1 * rowH + rowH * 0.5f), lw = 1.0f * S, arm = 6.0f * S;
        const u32 bc = with_alpha(0xC8C8D6EAu, A);
        rrect(dev, bx2, t, lw, b - t + lw, 0.0f, bc, bc);
        rrect(dev, bx2 - arm, t, arm, lw, 0.0f, bc, bc);
        rrect(dev, bx2 - arm, b, arm, lw, 0.0f, bc, bc);
        fo->begin(dev);
        const char* al = gtr("allied", "alli\xC3\xA9s");
        fo->draw_lc(dev, snap(bx2 - arm - 4.0f * S - fo->measure(al, tz * 0.8f)), snap((t + b) * 0.5f), al, tz * 0.8f, with_alpha(DIM, A), sh, k.ow);
    }
    fo->begin(dev);
    fo->draw_lc(dev, L, snap(by + pad + headH * 0.5f), title, tz, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
    if (wait) fo->draw_lc(dev, L, snap(y0 - rowH * 0.5f), wait, tz * 0.9f, with_alpha(DIM, A), sh, k.ow);
    for (int i = 0; i < n; ++i) {
        const Row& r = rows[i]; const float cy = snap(y0 + (float)i * rowH + rowH * 0.5f);
        fo->draw_lc(dev, r.head ? L : snap(L + 8.0f * S), cy, r.l, r.head ? tz * 0.85f : tz, with_alpha(r.lc, A), sh, k.ow);
        if (r.v[0]) fo->draw_lc(dev, snap(L + W - fo->measure(r.v, tz)), cy, r.v, tz, with_alpha(r.vc, A), sh, k.ow);
    }
    if (ptsOk) {
        const float cy = snap(y0 + (float)n * rowH + 8.0f * S + rowH * 0.5f);
        fmt_thousands(v, pts);
        fo->draw_lc(dev, L, cy, ptsLabel, tz, with_alpha(DIM, A), sh, k.ow);
        fo->draw_lc(dev, snap(L + W - fo->measure(v, tz)), cy, v, tz, with_alpha(GOLD, A), sh, k.ow);
    }
}

// ======== the main menu's SYNTHESIS : the grid (tskill1) where the client opens it (top left), History beside it ========
// The crystal, the 8 slots (2 x 4 : the client's entries 1..4 / 5..8), Synthesize / Cancel ; History : the recipes, newest
// first, a gold mark on the favourites. The grid's rect is published for the materials list (items_draw) to sit beside it.
namespace { Block g_synB, g_hisB; unsigned g_synMs = 0; }
float g_synGrid[4] = { 0, 0, 0, 0 };          // the grid drawn this frame (screen px ; w = 0 : none)
void synth_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    g_synGrid[2] = 0.0f;
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_synB.vis = g_hisB.vis = 0.0f; g_synB.wasOpen = g_hisB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_synMs ? (float)(now - g_synMs) / 1000.0f : 0.0f; g_synMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeSynth& Y0 = native_synth();
    static NativeSynth last;
    if (Y0.open && Y0.gridOpen) last = Y0;
    else if (Y0.open) { last.histOpen = Y0.histOpen; }
    const bool gridOn = Y0.open && Y0.gridOpen;
    if (!block_ease(g_synB, gridOn, now, dt) || last.gUiW <= 0) { g_hisB.vis = 0.0f; g_hisB.wasOpen = false; return; }
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, headH = snap(18.0f * S), gap = snap(6.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_synB.openMs) / 1000.0f) / 0.08f);
    const float A0 = g_synB.vis * tO; if (A0 <= 0.0f) return;
    const float A = A0 * (last.gridFocused ? 1.0f : 0.85f);
    const u32 sh = with_alpha(0xC8000000u, A);
    const float cell = snap(30.0f * S), cg = snap(2.0f * S), sep = snap(12.0f * S);
    const char* tSyn = gtr("Synthesize", "Synth\xC3\xA9tiser"); const char* tCan = gtr("Cancel", "Annuler");
    float btnW = fo->measure(tSyn, tz); { const float w2 = fo->measure(tCan, tz); if (w2 > btnW) btnW = w2; } btnW = snap(btnW + 28.0f * S);
    const float gridW = 4.0f * cell + 3.0f * cg, innerH = 2.0f * cell + cg;
    const float bw = snap(pad + cell + sep + gridW + sep + btnW + pad), bh = snap(pad + headH + 6.0f * S + innerH + pad);
    const float sx = f.screenW / (float)last.gUiW, sy = f.screenH / (float)last.gUiH;
    float bx = snap((float)last.gx0 * sx), by = snap((float)last.gy0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float by0 = by;                                    // its rest place : History beside it is placed from it
    by = snap(by + (1.0f - tO) * 4.0f * S);
    g_synGrid[0] = bx; g_synGrid[1] = by; g_synGrid[2] = bw; g_synGrid[3] = bh;
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, hy = snap(by + pad + headH * 0.5f), gy = snap(by + pad + headH + 6.0f * S);
    rrect(dev, L, snap(by + pad + headH), bw - 2.0f * pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    const float cx0 = L, cy0 = snap(gy + (innerH - cell) * 0.5f);      // the crystal, centred on the two rows
    const float sx0 = snap(L + cell + sep), bx0 = snap(sx0 + gridW + sep);
    const float bH = cell, bY0 = gy, bY1 = snap(gy + cell + cg);
    const u32 red = with_alpha(0xD2FF3838u, A);
    {   // THE EQUIPMENT SHEET'S INSET (2026-11-27, the uniform pass) : the crystal and the materials in one sunk pane
        const float ip = snap(5.0f * S), ir = snap(6.0f * S);
        const float ix = snap(cx0 - ip), iy = snap(gy - ip), iw = snap(sx0 + gridW - cx0 + 2.0f * ip), ih = snap(innerH + 2.0f * ip);
        rrect(dev, ix, iy, iw, ih, ir, with_alpha(0x58080C12u, A), with_alpha(0x58101620u, A));
        rrect_stroke(dev, ix, iy, iw, ih, ir, with_alpha(0x34C8D6EAu, A), 1.0f);
        rrect_topcaps(dev, ix + 1.0f, iy + 1.0f, iw - 2.0f, snap(6.0f * S), ir - 1.0f, with_alpha(0x30000000u, A), with_alpha(0x00000000u, A));
    }
    // the cells : the Equipment grid's wells (its radius, its dark, its rim)
    auto well = [&](float x, float y, float w, float h, bool crystal) {
        rrect(dev, x, y, w, h, 6.0f * S, with_alpha(0x80101826u, A), with_alpha(0x80080C14u, A));
        rrect_stroke(dev, x, y, w, h, 6.0f * S, with_alpha(crystal ? 0x40C8D6EAu : 0x22C8D6EAu, A), 1.0f);
    };
    well(cx0, cy0, cell, cell, true);
    for (int i = 0; i < 8; ++i) well(snap(sx0 + (float)(i % 4) * (cell + cg)), snap(gy + (float)(i / 4) * (cell + cg)), cell, cell, false);
    // the buttons
    for (int b = 0; b < 2; ++b) {
        const float y = b ? bY1 : bY0; const bool off = b == 0 && !last.synAllowed;
        rrect(dev, bx0, y, btnW, bH, bH * 0.5f, with_alpha(off ? 0x40202630u : (b ? 0x70283040u : 0x70305040u), A), with_alpha(off ? 0x40101418u : 0x70101826u, A));
        rrect_stroke(dev, bx0, y, btnW, bH, bH * 0.5f, with_alpha(off ? 0x20C8D6EAu : 0x50FFDA8Au, A), 1.0f);
    }
    // the cursor : a slot, or a button
    const int cur = last.gridCursor;
    float curX = 0, curY = 0, curW = 0, curH = 0, curR = 5.0f * S;
    if (cur >= 1 && cur <= 8) { curX = snap(sx0 + (float)((cur - 1) % 4) * (cell + cg)); curY = snap(gy + (float)((cur - 1) / 4) * (cell + cg)); curW = curH = cell; }
    else if (cur == 9 || cur == 10) { curX = bx0; curY = cur == 9 ? bY0 : bY1; curW = btnW; curH = bH; curR = bH * 0.5f; }
    if (curW > 0.0f) {
        rrect_clip_begin(dev, curX, curY, curW, curH, curR);
        party_selframe(dev, curX, curY, curW, curH, f.t, A, 0);
        rrect_clip_end(dev);
        rrect_stroke(dev, curX, curY, curW, curH, curR, with_alpha(0xD8FFDA8Au, A), 1.5f * S);
    }
    // the icons : the crystal, the materials ; what the inventory lacks (History) : dimmed, a red cross
    const float z = snap(cell - 4.0f * S), m = snap(6.0f * S), th = snap(2.5f * S);
    if (last.crystalId) {
        const u32 tex = list_icon(f, 3, last.crystalId); const bool miss = last.gridMode == 2 && !last.crystalHave; const float a = A * (miss ? 0.4f : 1.0f);
        if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(cx0 + 2.0f * S), snap(cy0 + 2.0f * S), z, z, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a)); dSetTex(dev, 0, 0); cs(dev); }
        if (miss) { seg_soft(dev, cx0 + m, cy0 + m, cx0 + cell - m, cy0 + cell - m, th, red); seg_soft(dev, cx0 + cell - m, cy0 + m, cx0 + m, cy0 + cell - m, th, red); }
    }
    for (int i = 0; i < 8; ++i) if (last.slotId[i]) {
        const float x = snap(sx0 + (float)(i % 4) * (cell + cg)), y = snap(gy + (float)(i / 4) * (cell + cg));
        const u32 tex = list_icon(f, 3, last.slotId[i]); const float a = A * (last.slotMiss[i] ? 0.4f : 1.0f);
        if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(x + 2.0f * S), snap(y + 2.0f * S), z, z, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a)); dSetTex(dev, 0, 0); cs(dev); }
        if (last.slotMiss[i]) { seg_soft(dev, x + m, y + m, x + cell - m, y + cell - m, th, red); seg_soft(dev, x + cell - m, y + m, x + m, y + cell - m, th, red); }
    }
    if (curW > 0.0f && last.gridFocused) {
        const float hand = snap(k.tz * 1.75f), hx = curX - hand * 0.35f + party_cursor_bob(f.t, hand);
        if (g_handTex) menu_hand(dev, g_handTex, hx, curY + curH * 0.5f, hand, 0);
    }
    {   // the mouse : the hand follows, a click validates (a slot : the materials list ; Synthesize ; Cancel)
        const MouseState* ms = f.mouse; int ent = 0;
        if (gridOn && Y0.gridFocused && ms && ms->focused) {
            for (int i = 0; i < 8 && !ent; ++i) { const float x = snap(sx0 + (float)(i % 4) * (cell + cg)), y = snap(gy + (float)(i / 4) * (cell + cg)); if (ms->x >= x && ms->x < x + cell && ms->y >= y && ms->y < y + cell) ent = i + 1; }
            if (!ent && ms->x >= bx0 && ms->x < bx0 + btnW) { if (ms->y >= bY0 && ms->y < bY0 + bH) ent = 9; else if (ms->y >= bY1 && ms->y < bY1 + bH) ent = 10; }
        }
        if (gridOn) {
            g_hit[12][0] = bx / f.screenW; g_hit[12][1] = by / f.screenH; g_hit[12][2] = bw / f.screenW; g_hit[12][3] = bh / f.screenH;
            if (ent && ent != g_synB.hoverRow && ent != Y0.gridCursor) native_synth_grid_hover(ent);
            g_synB.hoverRow = ent;
            if (ent && ms->clicked) native_synth_grid_pick(ent);
        } else g_synB.hoverRow = 0;
    }
    fo->begin(dev);
    panel_title(fo, dev, L, hy, gtr("Synthesis", "Synth\xC3\xA8se"), tz, A, sh, k.ow);
    if (last.gridMode == 2) { const char* t = gtr("History", "Historique"); fo->draw_lc(dev, snap(bx + bw - pad - fo->measure(t, tz * 0.85f)), hy, t, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow); }
    if (!last.crystalId) { const char* t = gtr("Crystal", "Cristal"); const float zz = tz * 0.72f; fo->draw_lc(dev, snap(cx0 + (cell - fo->measure(t, zz)) * 0.5f), snap(cy0 + cell * 0.5f), t, zz, with_alpha(0xFF56627Au, A), sh, k.ow); }
    for (int i = 0; i < 8; ++i) if (last.slotId[i] && last.slotQty[i] > 1) {
        const float x = snap(sx0 + (float)(i % 4) * (cell + cg)), y = snap(gy + (float)(i / 4) * (cell + cg));
        char n[8]; sprintf(n, "%d", last.slotQty[i]); const float zz = tz * 0.85f;
        fo->draw_lc(dev, snap(x + cell - 4.0f * S - fo->measure(n, zz)), snap(y + cell - 8.0f * S), n, zz, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
    }
    fo->draw_lc(dev, snap(bx0 + (btnW - fo->measure(tSyn, tz)) * 0.5f), snap(bY0 + bH * 0.5f), tSyn, tz, with_alpha(last.synAllowed ? 0xFFF2F5FAu : 0xFF56627Au, A), sh, k.ow);
    fo->draw_lc(dev, snap(bx0 + (btnW - fo->measure(tCan, tz)) * 0.5f), snap(bY1 + bH * 0.5f), tCan, tz, with_alpha(0xFFE4EAF2u, A), sh, k.ow);
    // ======== History (cmbhlst), beside the grid : the recipes, newest first ; the favourites in gold ========
    unsigned iid = 0;
    if (last.gridFocused && cur >= 1 && cur <= 8) iid = last.slotId[cur - 1];
    if (block_ease(g_hisB, Y0.open && Y0.histOpen, now, dt) && last.hVis > 0) {
        NativeItemRow hr[16];
        for (int i = 0; i < 16; ++i) { hr[i].itemId = last.hItem[i]; hr[i].itemCount = 0; hr[i].itemCol = last.hFav[i] ? 0x80909040u : 0x80808080u; hr[i].tempRow = false; hr[i].hasPrice = false; hr[i].price = 0; hr[i].priceCol = 0; }
        char hc[16]; sprintf(hc, "%d / 10", last.hN);
        ItemsBox HL = { hr, last.hN, last.hTop, last.hVis, last.hCursor, 0, last.histFocused, Y0.open && Y0.histOpen, gtr("History", "Historique"), hc, false };
        const float hw = keep_width(g_hisB, items_box_width(f, k, HL)), hh = snap(pad + headH + 6.0f * S + (float)last.hVis * snap(k.tz * 1.75f) + pad);
        const float th2 = ease_out(((float)(now - g_hisB.openMs) / 1000.0f) / 0.08f);
        float hx = snap(bx + bw - k.bi), hyy = by;                 // glued, border on border (the Equipment sheet's panels)
        if (hx + hw > f.screenW - 4.0f) hx = snap(f.screenW - 4.0f - hw);
        const int jh = menu_place_at(f, __LINE__, hx, hyy, hx, by0, hw, hh);   // glued beside the grid (theme kit)
        g_frameJoin = jh;                                    // items_box_draw draws its box first
        const unsigned h = items_box_draw(f, k, g_hisB, HL, "cmbhlst", hx, snap(hyy + (1.0f - th2) * 4.0f * S), hw, hh, g_hisB.vis * th2 * A0 * (last.histFocused ? 1.0f : 0.85f), dt, g_hit[13]);
        if (last.histFocused) iid = h;
        // the favourites : a small gold star (a diamond) at the row's right
        const float rowH = snap(k.tz * 1.75f), ry = snap(hyy + pad + headH + 6.0f * S);
        const int nRows = last.hN - last.hTop < last.hVis ? last.hN - last.hTop : last.hVis;
        for (int i = 0; i < nRows; ++i) if (last.hFav[i]) {
            const float dcx = snap(hx + hw - pad - 10.0f * S), dcy = snap(ry + (float)i * rowH + rowH * 0.5f), r = 4.0f * S;
            const u32 gc = with_alpha(0xFFFFD23Cu, g_hisB.vis * th2 * A0);
            tri(dev, dcx, dcy - r, dcx - r * 0.75f, dcy, dcx + r * 0.75f, dcy, gc);
            tri(dev, dcx, dcy + r, dcx - r * 0.75f, dcy, dcx + r * 0.75f, dcy, gc);
        }
    } else if (!Y0.histOpen) { g_hisB.hoverRow = 0; }
    // History up and the grid has the hand (Synthesize) : the recipe's result
    if (!iid && last.gridMode == 2 && last.hCursor >= last.hTop && last.hCursor < last.hTop + last.hVis) iid = last.hItem[last.hCursor - last.hTop];
    if (iid && !card_on_chat(f, k, iid, tO, A0)) {
        card_use(0); card_load(dev, iid);
        if (card_ready(iid)) card_draw(f, k, bx, bw > snap(300.0f * S) ? bw : snap(300.0f * S), snap(by + bh + gap), snap(by + bh + gap), tO, A0, false);
    }
}

void items_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_itB.vis = g_binB.vis = 0.0f; g_itB.wasOpen = g_binB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_itMs ? (float)(now - g_itMs) / 1000.0f : 0.0f; g_itMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeItems& I0 = native_items();
    static NativeItems last;
    if (I0.open) last = I0;
    if (!block_ease(g_itB, I0.open, now, dt) || last.uiW <= 0 || last.itVis <= 0) { g_binB.vis = g_qtyB.vis = 0.0f; return; }
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, headH = snap(18.0f * S), gap = snap(6.0f * S);
    const float tO = ease_out(((float)(now - g_itB.openMs) / 1000.0f) / 0.08f);
    const float A = g_itB.vis * tO; if (A <= 0.0f) return;
    const float rowH = snap(k.tz * 1.75f);
    const bool bin = last.binMode && last.binVis > 0 && last.binUiW > 0;
    // the inventory (Synthesis : the crystals, the materials)
    char cnt[24]; if (last.invCap > 0) sprintf(cnt, "%d / %d", last.invUsed, last.invCap); else sprintf(cnt, "%d", last.invUsed);
    static const char* const VBAG_EN[17] = { "Items", "Mog Safe", "Storage", "Temporary", "Mog Locker", "Mog Satchel", "Mog Sack", "Mog Case", "Mog Wardrobe",
                                             "Mog Safe 2", "Mog Wardrobe 2", "Mog Wardrobe 3", "Mog Wardrobe 4", "Mog Wardrobe 5", "Mog Wardrobe 6", "Mog Wardrobe 7", "Mog Wardrobe 8" };
    static const char* const VBAG_FR[17] = { "Objets", "Coffre", "Entrep\xC3\xB4t", "Temporaire", "Casier", "Sacoche", "Sac", "Valise", "Garde-robe",
                                             "Coffre 2", "Garde-robe 2", "Garde-robe 3", "Garde-robe 4", "Garde-robe 5", "Garde-robe 6", "Garde-robe 7", "Garde-robe 8" };
    const int vb = last.viewBag > 0 && last.viewBag < 17 ? last.viewBag : 0;   // View House : the storage listed (read-only)
    const char* title = last.layout ? gtr("Furnishings", "Meubles") : last.synMode == 1 ? gtr("Crystals", "Cristaux") : last.synMode == 2 ? gtr("Materials", "Mat\xC3\xA9riaux") : gtr(VBAG_EN[vb], VBAG_FR[vb]);
    ItemsBox IL = { last.itRow, last.itN, last.itTop, last.itVis, last.itCursor, last.tempRows, last.focused, I0.open,
                    title, (last.synMode || last.layout) ? "" : cnt, !last.synMode && last.invCap > 0 && last.invUsed >= last.invCap };
    const float lw = keep_width(g_itB, items_box_width(f, k, IL)), lh = snap(pad + headH + 6.0f * S + (float)(last.synMode && last.itN > 0 && last.itN < last.itVis ? last.itN : last.itVis) * rowH + pad);   // Synthesis's short pickers : as tall as their rows
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float lx = snap(16.0f * sx), ly = snap(48.0f * sy);       // TOP LEFT, as the client opens it (the bin / the grid push it aside)
    unsigned iid = 0;
    // where the quantity box goes : under the bin, or under the synthesis grid
    float qX = -1.0f, qY = 0.0f, qW = 0.0f; unsigned qid = 0;
    float hintY = 0.0f, hintX = 0.0f;
    if (bin) {
        char bc[24]; if (last.binCap > 0) sprintf(bc, "%d / %d", last.binN, last.binCap); else sprintf(bc, "%d", last.binN);
        static const char* const BAG_EN[18] = { "Inventory", "Mog Safe", "Storage", "Temporary", "Mog Locker", "Mog Satchel", "Mog Sack", "Mog Case", "Mog Wardrobe",
                                                "Mog Safe 2", "Mog Wardrobe 2", "Mog Wardrobe 3", "Mog Wardrobe 4", "Mog Wardrobe 5", "Mog Wardrobe 6", "Mog Wardrobe 7", "Mog Wardrobe 8", "Recycling Bin" };
        static const char* const BAG_FR[18] = { "Inventaire", "Coffre", "Entrep\xC3\xB4""t", "Temporaire", "Casier", "Sacoche", "Sac", "Valise", "Garde-robe",
                                                "Coffre 2", "Garde-robe 2", "Garde-robe 3", "Garde-robe 4", "Garde-robe 5", "Garde-robe 6", "Garde-robe 7", "Garde-robe 8", "Corbeille" };
        const int bg = last.binBag >= 0 && last.binBag < 18 ? last.binBag : 0x11;
        ItemsBox BL = { last.binRow, last.binN, last.binTop, last.binVis, last.binCursor, 0, last.binFocused, I0.open && I0.binMode,
                        gtr(BAG_EN[bg], BAG_FR[bg]), bc, last.binCap > 0 && last.binN >= last.binCap };
        const float bw = keep_width(g_binB, items_box_width(f, k, BL)), bh = snap(pad + headH + 6.0f * S + (float)last.binVis * rowH + pad);
        const float bsx = f.screenW / (float)last.binUiW, bsy = f.screenH / (float)last.binUiH;
        float bx = snap((float)last.bx0 * bsx), by = snap((float)last.by0 * bsy);
        if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f; if (bx < 4.0f) bx = 4.0f;
        const int jb = menu_place(f, __LINE__, bx, by, bw, bh);
        if (block_ease(g_binB, I0.open && I0.binMode, now, dt)) {
            const float tB = ease_out(((float)(now - g_binB.openMs) / 1000.0f) / 0.08f);
            g_frameJoin = jb;
            const unsigned b = items_box_draw(f, k, g_binB, BL, "bank", bx, snap(by + (1.0f - tB) * 4.0f * S), bw, bh, g_binB.vis * tB * A, dt, g_hit[11]);
            if (last.binFocused) iid = b;
        }
        // the Quantity box's item : the list that HAD THE HAND before the quantity box took it (it holds the focus now, so
        // neither list is focused). It was always the bin's cursor -- a tester stored Sparkling Stone from the inventory
        // and the box named the bin's row, Voodoo Schaller (2026-11-28).
        static bool qFromInv = false;
        if (last.focused) qFromInv = true; else if (last.binFocused) qFromInv = false;
        const int cr = qFromInv ? last.itCursor - last.itTop : last.binCursor - last.binTop;
        const NativeItemRow* qRows = qFromInv ? last.itRow : last.binRow; const int qVis = qFromInv ? last.itVis : last.binVis;
        qX = bx; qY = snap(by + bh + gap); qW = bw; qid = cr >= 0 && cr < qVis ? qRows[cr].itemId : 0;
        hintX = bx; hintY = snap(by + bh + 9.0f * S);
        lx = snap(bx + bw + gap); ly = by;
    } else { g_binB.vis = 0.0f; g_binB.wasOpen = false; }
    extern float g_trBox[4];
    if ((C.nuHide & NU_TRADE) && native_trade().open && g_trBox[2] > 0.0f) {   // the TRADE's picker : beside the trade, as the client (200,48)
        lx = snap(g_trBox[0] + g_trBox[2] + gap); ly = g_trBox[1];   // (the user 2026-11-20 : it opened BEHIND the trade, top left)
    }
    if (last.synMode == 2 && g_synGrid[2] > 0.0f) {           // the materials : beside the grid, as the client (200,48)
        lx = snap(g_synGrid[0] + g_synGrid[2] + gap); ly = g_synGrid[1];
        const int cr = last.itCursor - last.itTop;
        qX = g_synGrid[0]; qY = snap(g_synGrid[1] + g_synGrid[3] + gap); qW = g_synGrid[2]; qid = cr >= 0 && cr < last.itVis ? last.itRow[cr].itemId : 0;
    }
    // the QUANTITY (itemctrl)
    if (block_ease(g_qtyB, I0.open && (I0.binMode || I0.synMode) && I0.qtyOk && qX >= 0.0f, now, dt) && qX >= 0.0f) {
        const float tq = ease_out(((float)(now - g_qtyB.openMs) / 1000.0f) / 0.07f);
        const float qh = qty_box(f, k, qid, last.qtyVal, last.qtyMax, qX, snap(qY + (1.0f - tq) * 3.0f * S), qW, g_qtyB.vis * tq * A);
        if (qid) iid = qid;
        if (bin) hintY = snap(qY + qh + 9.0f * S);
    }
    if (bin && last.binBag == 0x11) {   // the hint : what a pick does, and that the bin empties itself (the Recycling Bin only)
        Font* fo = f.font; fo->begin(f.dev);
        const char* h = gtr("Pick an item : back to your inventory. The bin empties on zoning / logout.", "Choisis un objet : il revient dans l'inventaire. La corbeille se vide au changement de zone / \xC3\xA0 la d\xC3\xA9""connexion.");
        fo->draw_lc(f.dev, hintX, hintY, h, k.tz * 0.82f, with_alpha(0xFF93A6BEu, A * g_binB.vis), with_alpha(0xC8000000u, A * g_binB.vis), k.ow);
    }
    if (lx + lw > f.screenW - 4.0f) lx = snap(f.screenW - 4.0f - lw); if (lx < 4.0f) lx = 4.0f;
    if (ly + lh > f.screenH - 4.0f) ly = snap(f.screenH - 4.0f - lh); if (ly < 4.0f) ly = 4.0f;
    const int jl = menu_place(f, __LINE__, lx, ly, lw, lh);  // glued beside the bin / the grid (theme kit)
    ly = snap(ly + (1.0f - tO) * 4.0f * S);
    const float LA = A * (last.focused ? 1.0f : 0.8f);         // the sort options / Use / Dispose / the grid have the hand : it steps back a little
    g_frameJoin = jl;
    const unsigned i2 = items_box_draw(f, k, g_itB, IL, "inventor", lx, ly, lw, lh, LA, dt, g_hit[10]);
    if (last.focused) iid = i2;
    else if (!bin && !last.synMode && !iid && last.itCursor >= last.itTop && last.itCursor < last.itTop + last.itVis) iid = last.itRow[last.itCursor - last.itTop].itemId;   // Use / Dispose up : its item
    // the item card : ABOVE THE CHAT (under the list when no chat box) ; Synthesis's grid draws its own
    if (iid && !card_on_chat(f, k, iid, tO, A)) {
        const float cw = lw > snap(300.0f * S) ? lw : snap(300.0f * S), ctop = snap(ly + lh + gap);
        card_use(0); card_load(f.dev, iid);
        if (card_ready(iid)) card_draw(f, k, lx, cw, ctop, ctop, tO, A, false);
    }
}
// ======== the NPC SHOP (Game UI -> NU_NPC), in the menus' theme, where the client puts its own ========
// Buy / Sell (shopmain) where the client opens it, the list (shop) top left with each row's price and the gil coin, your
// gil in its header, the quantity (itemctrl) under it with the total, the item card above the chat. The client keeps the
// rules (greyed rows, the price query on a first Sell, the 6-yalm close) and sends every packet ; shopbuy / shopsell are
// AioHUD's confirms (dialog_draw).
// a GIL ENTRY : the client's value and its edited digit (its keys change it), your gil under it (red when over it and
// warnOver). The auction's bid / sale price and your bazaar's unit price. Returns its height.
static float gil_entry_box(const Frame& f, const Metrics& k, const char* head, unsigned val, unsigned digit, bool focused, unsigned gil, bool gilOk, bool warnOver,
                           float x, float y, float w, float A) {
    const UiConfig& C = ui_config(); const float S = k.S, pad = snap(7.0f * S) + k.bi, headH = snap(18.0f * S), tz = k.tz;
    const float lineH = snap(k.capH * 1.5f), h = snap(pad + headH + 6.0f * S + lineH + 4.0f * S + k.capH * 1.2f + pad);
    const u32 dev = f.dev, sh = with_alpha(0xC8000000u, A); Font* fo = f.font;
    draw_themed_box(dev, f.skin, x, y, w, h, C.muBox, A, S);
    const float L = x + pad, W = w - 2.0f * pad, hy = snap(y + pad + headH * 0.5f), ly = snap(y + pad + headH + 6.0f * S);
    rrect(dev, L, snap(y + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    rrect(dev, L, ly, W, lineH, 4.0f * S, with_alpha(0x30FFDA8Au, A), with_alpha(0x18FFDA8Au, A));
    rrect_stroke(dev, L, ly, W, lineH, 4.0f * S, with_alpha(focused ? 0xD8FFDA8Au : 0x80FFDA8Au, A), focused ? 1.5f * S : 1.0f * S);
    const float cz = snap(k.capH), vz = tz * 1.1f, vx = snap(L + 10.0f * S + cz), vy = snap(ly + lineH * 0.5f);
    int pos = 0; for (unsigned d = digit; d >= 10 && pos < 9; d /= 10) ++pos;
    char raw[16]; sprintf(raw, "%u", val); const int nd = (int)strlen(raw);
    char dig[16]; const int want = nd > pos + 1 ? nd : pos + 1;
    for (int i = 0; i < want - nd; ++i) dig[i] = '0'; memcpy(dig + (want - nd), raw, (size_t)nd + 1);
    char v[28]; int ci = -1; { int o = 0; for (int i = 0; i < want; ++i) { if (i && (want - i) % 3 == 0) v[o++] = ','; if (want - 1 - i == pos) ci = o; v[o++] = dig[i]; } v[o] = 0; }
    if (ci >= 0 && digit) {   // (digit 0 : no digit edited -- the value only, a confirm asks)
        char pre[28]; lstrcpynA(pre, v, ci + 1); const float ux = fo->measure(pre, vz), cw = fo->measure("0", vz);
        rrect(dev, snap(vx + ux - 1.0f * S), snap(vy - vz * 0.6f), snap(cw + 2.0f * S), snap(vz * 1.2f), 2.0f * S, with_alpha(0x90E86A5Au, A), with_alpha(0x90E86A5Au, A));
        rrect(dev, snap(vx + ux), snap(vy + vz * 0.55f), snap(cw), snap(2.0f * S), 1.0f * S, with_alpha(0xF0FFDA8Au, A), with_alpha(0xF0FFDA8Au, A)); }   // the edited digit : underlined
    gil_coin(dev, snap(L + 5.0f * S + cz * 0.5f), vy, cz, A);
    fo->begin(dev);
    panel_title(fo, dev, L, hy, head, tz, A, sh, k.ow);
    fo->draw_lc(dev, vx, vy, v, vz, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
    if (gilOk) { char g[24], t[48]; price_text(g, (int)(gil > 999999999u ? 999999999u : gil)); _snprintf(t, sizeof(t), "%s %s G", gtr("Your gil", "Tes gils"), g); t[47] = 0;
        fo->draw_lc(dev, snap(L + W - fo->measure(t, tz * 0.85f)), snap(ly + lineH + 4.0f * S + k.capH * 0.6f), t, tz * 0.85f,
                    with_alpha(warnOver && val > gil ? 0xFFFF8A6Au : 0xFF93A6BEu, A), sh, k.ow); }
    return h;
}
namespace { Block g_shMB, g_shLB, g_shQB, g_shPB; unsigned g_shMs = 0; }
void shop_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_shMB.vis = g_shLB.vis = g_shQB.vis = 0.0f; g_shMB.wasOpen = g_shLB.wasOpen = g_shQB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_shMs ? (float)(now - g_shMs) / 1000.0f : 0.0f; g_shMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeShop& S0 = native_shop();
    static NativeShop last;
    if (S0.owner) { const bool keepList = !S0.open && last.open; const NativeShop prev = last; last = S0; if (keepList) { memcpy(last.row, prev.row, sizeof(last.row)); last.n = prev.n; last.top = prev.top; last.vis = prev.vis; last.cursor = prev.cursor; last.rx0 = prev.rx0; last.ry0 = prev.ry0; last.sell = prev.sell; } }
    if (last.uiW <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, headH = snap(18.0f * S), gap = snap(6.0f * S);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    // ---- Buy / Sell ----
    if (block_ease(g_shMB, S0.mainOpen, now, dt)) {
        RowSpec rows[2] = {};
        const bool own = last.owner == 4;                              // your bazaar : 1 Set prices, 2 Comment
        rows[0].label = own ? gtr("Set prices", "Fixer les prix") : gtr("Buy", "Acheter"); rows[0].icon = IC_NONE;
        rows[1].label = own ? gtr("Comment", "Commentaire") : gtr("Sell", "Vendre"); rows[1].icon = IC_NONE;
        const int cur = last.mainCursor == 1 || last.mainCursor == 2 ? last.mainCursor : 0;
        float bw, bh; block_size(f, k, rows, 2, bw, bh);
        float bx = snap((float)last.mx0 * sx), by = snap((float)last.my0 * sy);
        if (last.my0 * 2 > last.uiH) { float cx, cy; if (place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, cx, cy)) { bx = cx; by = cy; } }   // the bottom-left column : above the chat
        // your bazaar's Set prices / Comment : the client stacks it OVER its main menu -- beside ours, on its cursor row
        if (g_mmAt[5] > 0.0f && bx < g_mmAt[2] && bx + bw > g_mmAt[0] && by < g_mmAt[3] && by + bh > g_mmAt[1]) { bx = snap(g_mmAt[0] - snap(3.0f * S) - bw); by = snap(g_mmAt[4]); }
        if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
        if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
        const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
        const float tO = ease_out(((float)(now - g_shMB.openMs) / 1000.0f) / 0.07f);
        by = snap(by + (1.0f - tO) * 3.0f * S);
        const float A = g_shMB.vis * tO * (last.mainFocused || !S0.mainOpen ? 1.0f : 0.62f);   // the list has the hand : it steps back
        if (A > 0.0f) {
            g_frameJoin = jm;
            const int row = block_draw(f, k, g_shMB, rows, 2, cur, last.mainFocused, bx, by, bw, bh, A, dt);
            if (S0.mainOpen) {
                g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH;
                if (S0.mainFocused) {
                    if (row >= 1 && row <= 2 && row != g_shMB.hoverRow && row != S0.mainCursor) native_shopmain_hover(row);
                    g_shMB.hoverRow = row;
                    if (row >= 1 && row <= 2 && f.mouse && f.mouse->clicked) native_shopmain_pick(row);
                } else g_shMB.hoverRow = 0;
            }
        }
    }
    // ---- the list ----
    if (!block_ease(g_shLB, S0.owner && S0.open, now, dt) || last.vis <= 0) { g_shQB.vis = 0.0f; g_shQB.wasOpen = false; return; }
    const float tO = ease_out(((float)(now - g_shLB.openMs) / 1000.0f) / 0.08f);
    const float A = g_shLB.vis * tO; if (A <= 0.0f) return;
    const float rowH = snap(k.tz * 1.75f);
    char gil[24] = ""; if (last.gilOk) { price_text(gil, (int)(last.gil > 999999999u ? 999999999u : last.gil)); strcat(gil, " G"); }
    const char* title = last.owner == 2 ? (last.sell ? gtr("Guild : sell", "Guilde : vendre") : gtr("Guild : buy", "Guilde : acheter"))
                      : last.owner == 3 ? gtr("Bazaar", "Bazar") : last.owner == 4 ? gtr("Your bazaar", "Ton bazar")
                      : last.sell ? gtr("Sell", "Vendre") : gtr("Buy", "Acheter");
    ItemsBox IL = { last.row, last.n, last.top, last.vis, last.cursor, 0, last.focused, S0.open, title, gil, false, true,
                    last.anyTax ? last.tax : 0, gtr("Select from your inventory.", "Choisir dans ton inventaire.") };
    const float lw = keep_width(g_shLB, items_box_width(f, k, IL)), lh = snap(pad + headH + 6.0f * S + (float)last.vis * rowH + pad);
    float lx = snap((float)last.rx0 * sx), ly = snap((float)last.ry0 * sy);
    if (lx + lw > f.screenW - 4.0f) lx = snap(f.screenW - 4.0f - lw); if (lx < 4.0f) lx = 4.0f;
    if (ly + lh > f.screenH - 4.0f) ly = snap(f.screenH - 4.0f - lh); if (ly < 4.0f) ly = 4.0f;
    const int jl = menu_place(f, __LINE__, lx, ly, lw, lh);
    ly = snap(ly + (1.0f - tO) * 4.0f * S);
    g_frameJoin = jl;
    const float LA = A * (last.focused || !S0.open ? 1.0f : 0.8f);   // the quantity / the confirm have the hand
    unsigned iid = items_box_draw(f, k, g_shLB, IL, "shop", lx, ly, lw, lh, LA, dt, g_hit[17]);
    const int cr = last.cursor - last.top;
    const NativeItemRow* cur = cr >= 0 && cr < last.vis ? &last.row[cr] : 0;
    if (!iid && cur) iid = cur->itemId;                                // the quantity / a confirm up : the row they are about
    // ---- the quantity, and what it costs / brings ----
    float under = snap(ly + lh + gap);
    if (block_ease(g_shQB, S0.open && S0.qtyOk, now, dt)) {
        const float tq = ease_out(((float)(now - g_shQB.openMs) / 1000.0f) / 0.07f), QA = g_shQB.vis * tq * A;
        const float qh = qty_box(f, k, cur ? cur->itemId : 0, last.qtyVal, last.qtyMax, lx, snap(under + (1.0f - tq) * 3.0f * S), lw, QA);
        const int unit = cur && cur->price >= 0 ? cur->price + (last.anyTax && cr >= 0 && last.tax[cr] > 0 ? last.tax[cr] : 0) : -1;   // a bazaar : the tax too
        if (cur && unit >= 0 && last.qtyVal > 0) {
            char t[40], p[24]; price_text(p, (int)((long long)unit * last.qtyVal > 999999999LL ? 999999999LL : (long long)unit * last.qtyVal));
            sprintf(t, "%s %s G", last.sell ? gtr("You get", "Tu re\xC3\xA7ois") : gtr("Total", "Total"), p);
            Font* fo = f.font; fo->begin(f.dev);
            fo->draw_lc(f.dev, snap(lx + lw - pad - fo->measure(t, k.tz)), snap(under + qh + 9.0f * S), t, k.tz, with_alpha(0xFFFFDA8Au, QA), with_alpha(0xC8000000u, QA), k.ow);
        }
        under = snap(under + qh + gap);
    }
    // ---- your bazaar : the unit price typed (the client's box was drawn UNDER our list) ----
    // (kept while its confirm -- shopsell -- asks : the price being validated stays in sight)
    static unsigned pVal = 0, pDigit = 1;
    if (S0.priceUp) { pVal = S0.priceVal; pDigit = S0.priceDigit; }
    const bool pConfirm = last.owner == 4 && native_dialog().open && !strcmp(native_dialog().name, "shopsell");
    if (block_ease(g_shPB, S0.open && (S0.priceUp || pConfirm), now, dt)) {
        const float tp = ease_out(((float)(now - g_shPB.openMs) / 1000.0f) / 0.07f), PA = g_shPB.vis * tp * A;
        if (PA > 0.0f) {
            const float ph = gil_entry_box(f, k, gtr("Unit price", "Prix unitaire"), pVal, S0.priceUp ? pDigit : 0, S0.priceUp && last.priceFocused, last.gil, last.gilOk, false,
                                           lx, snap(under + (1.0f - tp) * 3.0f * S), lw, PA);
            under = snap(under + ph + gap);
        }
    }
    // ---- the item card : above the chat (under the list when no chat box) ; a confirm up : none (it sits there) ----
    if (iid && !native_dialog().open && !card_on_chat(f, k, iid, tO, A)) {
        const float cw = lw > snap(300.0f * S) ? lw : snap(300.0f * S), ctop = snap(under + 14.0f * S);
        card_use(0); card_load(f.dev, iid);
        if (card_ready(iid)) card_draw(f, k, lx, cw, ctop, ctop, tO, A, false);
    }
}
// ======== CHECK (`inspect`, Game UI -> NU_ACT) : the target's equipment as our Equipment grid ========
// The name and the job line in the header, the 16 slots (the client's entry order), the linkshell, View wares (entry 17 :
// the target's bazaar, grey without one), the target's comment under it ; the item card above the chat. Hidden while the
// bazaar's list is up (the client opens it OVER the check, at the same place).
namespace { Block g_inB; unsigned g_inMs = 0; }
void inspect_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_ACT) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_inB.vis = 0.0f; g_inB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_inMs ? (float)(now - g_inMs) / 1000.0f : 0.0f; g_inMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeInspect& I0 = native_inspect();
    static NativeInspect last;
    if (I0.open) last = I0;
    const bool bazaarUp = native_shop().owner == 3 && native_shop().open;
    if (!block_ease(g_inB, I0.open && !bazaarUp, now, dt) || last.uiW <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, headH = snap(18.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_inB.openMs) / 1000.0f) / 0.08f);
    const float A = g_inB.vis * tO; if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    static const int SLOT_AT[16] = { 0, 1, 2, 3, 4, 9, 11, 12, 5, 6, 13, 14, 15, 10, 7, 8 };      // Equipment's grid
    static const int ENTRY_OF[16] = { 1, 5, 9, 13, 2, 3, 7, 12, 16, 6, 8, 10, 14, 11, 15, 4 };
    static const char* SLOT_EN[16] = { "Main", "Sub", "Range", "Ammo", "Head", "Body", "Hands", "Legs", "Feet", "Neck", "Waist", "L.Ear", "R.Ear", "L.Ring", "R.Ring", "Back" };
    const float cell = snap(30.0f * S), cg = snap(2.0f * S), gridW = 4.0f * cell + 3.0f * cg;
    const float lineH = snap(k.capH * 1.2f), btnH = snap(k.capH * 1.5f);
    int cmN = 0; char cm[3][CHAT_TEXT];
    if (last.cmOpen) for (int i = 0; i < 3; ++i) if (last.cmText[i][0]) {
        char out[1][CHAT_TEXT]; unsigned short cc[1][CHAT_TEXT]; int lens[1] = { 0 };
        if (chat_decode(last.cmText[i], out, cc, lens, 1) >= 1) { out[0][lens[0] < CHAT_TEXT ? lens[0] : CHAT_TEXT - 1] = 0; strcpy(cm[cmN++], out[0]); }
    }
    float bw = snap(pad + gridW + pad);
    for (int i = 0; i < cmN; ++i) { const float w = snap(pad + fo->measure(cm[i], tz * 0.9f) + pad); if (w > bw) bw = w; }
    { const float w = snap(pad + fo->measure(last.jobs, tz * 0.85f) + pad); if (w > bw) bw = w; }
    const float gridX = 0.0f;                                     // the grid, centred in the box
    const float bh = snap(pad + headH + lineH + 6.0f * S + gridW + 8.0f * S + (last.ls[0] ? lineH : 0.0f) + btnH + (cmN ? 8.0f * S + (float)cmN * lineH : 0.0f) + pad);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, W = bw - 2.0f * pad, hy = snap(by + pad + headH * 0.5f), jy = snap(by + pad + headH + lineH * 0.5f);
    const float gx = snap(L + (W - gridW) * 0.5f + gridX), gy = snap(by + pad + headH + lineH + 6.0f * S);
    rrect(dev, L, snap(by + pad + headH + lineH + 2.0f * S), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    int curCell = -1;
    for (int c = 0; c < 16; ++c) if (ENTRY_OF[SLOT_AT[c]] == last.cursor) curCell = c;
    const MouseState* ms = f.mouse; int ment = 0;
    for (int c = 0; c < 16; ++c) {
        const float cx = snap(gx + (float)(c % 4) * (cell + cg)), cy = snap(gy + (float)(c / 4) * (cell + cg));
        rrect(dev, cx, cy, cell, cell, 5.0f * S, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
        rrect_stroke(dev, cx, cy, cell, cell, 5.0f * S, with_alpha(0x30C8D6EAu, A), 1.0f);
        if (c == curCell && last.focused) {
            rrect_clip_begin(dev, cx, cy, cell, cell, 5.0f * S); party_selframe(dev, cx, cy, cell, cell, f.t, A, 0); rrect_clip_end(dev);
            rrect_stroke(dev, cx, cy, cell, cell, 5.0f * S, with_alpha(0xD8FFDA8Au, A), 1.5f * S);
        }
        const unsigned id = last.id[SLOT_AT[c]];
        if (id) {
            const u32 tex = list_icon(f, 3, id); const float z = snap(cell - 4.0f * S);
            if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(cx + 2.0f * S), snap(cy + 2.0f * S), z, z, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A)); dSetTex(dev, 0, 0); cs(dev); }
        }
        if (ms && ms->focused && ms->x >= cx && ms->x < cx + cell && ms->y >= cy && ms->y < cy + cell) ment = ENTRY_OF[SLOT_AT[c]];
    }
    // the linkshell, then View wares (entry 17)
    float y = snap(gy + gridW + 8.0f * S);
    const float lsY = snap(y + lineH * 0.5f); if (last.ls[0]) y = snap(y + lineH);
    const float btX = L, btW = W, btY = y;
    {   const bool on = last.cursor == 17 && last.focused;
        rrect(dev, btX, btY, btW, btnH, btnH * 0.5f, with_alpha(on ? 0x40FFDA8Au : 0x20FFFFFFu, A), with_alpha(on ? 0x30FFDA8Au : 0x14FFFFFFu, A));
        rrect_stroke(dev, btX, btY, btW, btnH, btnH * 0.5f, with_alpha(on ? 0xD8FFDA8Au : 0x40C8D6EAu, A), on ? 1.5f * S : 1.0f);
        if (ms && ms->focused && ms->x >= btX && ms->x < btX + btW && ms->y >= btY && ms->y < btY + btnH) ment = 17;
    }
    if (curCell >= 0 && last.focused) {
        const float cx = snap(gx + (float)(curCell % 4) * (cell + cg)), cy = snap(gy + (float)(curCell / 4) * (cell + cg));
        const float hand = snap(k.tz * 1.75f);
        if (g_handTex) menu_hand(dev, g_handTex, cx - hand * 0.35f + party_cursor_bob(f.t, hand), cy + cell * 0.5f, hand, 0);
    }
    if (I0.open) {
        g_hit[18][0] = bx / f.screenW; g_hit[18][1] = by / f.screenH; g_hit[18][2] = bw / f.screenW; g_hit[18][3] = bh / f.screenH;
        if (ment && ment != g_inB.hoverRow && ment != I0.cursor && I0.focused && (ment != 17 || I0.waresOk)) native_inspect_hover(ment);
        g_inB.hoverRow = ment;
        if (ment && ms && ms->clicked && (ment != 17 || I0.waresOk)) native_inspect_pick(ment);
    }
    fo->begin(dev);
    panel_title(fo, dev, L, hy, last.name[0] ? last.name : gtr("Check", "Examiner"), tz, A, sh, k.ow);
    if (curCell >= 0 && last.focused) { const char* sn = SLOT_EN[SLOT_AT[curCell]]; fo->draw_lc(dev, snap(L + W - fo->measure(sn, tz * 0.85f)), hy, sn, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow); }
    fo->draw_lc(dev, L, jy, last.jobs, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
    for (int c = 0; c < 16; ++c) if (!last.id[SLOT_AT[c]]) {
        const float cx = snap(gx + (float)(c % 4) * (cell + cg)), cy = snap(gy + (float)(c / 4) * (cell + cg));
        const char* sn = SLOT_EN[SLOT_AT[c]]; const float z = tz * 0.72f;
        fo->draw_lc(dev, snap(cx + (cell - fo->measure(sn, z)) * 0.5f), snap(cy + cell * 0.5f), sn, z, with_alpha(0xFF56627Au, A), sh, k.ow);
    }
    if (last.ls[0]) {                                              // the linkshell : its item's icon in its colour, then its name
        float tx = L;
        if (last.lsItem) {
            const u32 tex = list_icon(f, 3, last.lsItem); const float z = snap(lineH);
            if (tex) { dTexQuadState(dev, tex); tquad(dev, L, snap(lsY - z * 0.5f), z, z, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(last.lsArgb, A), with_alpha(last.lsArgb, A)); dSetTex(dev, 0, 0); cs(dev); fo->begin(dev); }
            tx = snap(L + z + 6.0f * S);
        }
        fo->draw_lc(dev, tx, lsY, last.ls, tz * 0.85f, with_alpha(0xFFC8D6EAu, A), sh, k.ow);
    }
    {   const char* t = gtr("View wares", "Voir le bazar");
        fo->draw_lc(dev, snap(btX + (btW - fo->measure(t, tz)) * 0.5f), snap(btY + btnH * 0.5f), t, tz, with_alpha(last.waresOk ? 0xFFF2F5FAu : 0xFF56627Au, A), sh, k.ow); }
    for (int i = 0; i < cmN; ++i) fo->draw_lc(dev, L, snap(btY + btnH + 8.0f * S + ((float)i + 0.5f) * lineH), cm[i], tz * 0.9f, with_alpha(0xFFE4EAF2u, A), sh, k.ow);
    // the item card : the slot under the cursor
    const unsigned iid = curCell >= 0 && last.focused ? last.id[SLOT_AT[curCell]] : 0;
    if (iid && !card_on_chat(f, k, iid, tO, A)) {
        const float cw = bw > snap(300.0f * S) ? bw : snap(300.0f * S), ctop = snap(by + bh + 14.0f * S);
        card_use(0); card_load(f.dev, iid);
        if (card_ready(iid)) card_draw(f, k, bx, cw, ctop, ctop, tO, A, false);
    }
}
// ======== the MOG HOUSE's menus (Game UI -> NU_NPC) : the client's entry menus, in our menu style, where it puts them ========
// The label is the client's definition text (mogpost's are images : Receive / Send), in French by a small table.
namespace { Block g_mgB[MOG_MENUS]; unsigned g_mgMs = 0; char g_mgName[MOG_MENUS][9]; }
static const char* mog_label(const char* win, int entry, const char* def, char* buf, int cap) {
    static const struct { const char* en; const char* fr; } FR[] = {
        { "Storage", "Rangement" }, { "Delivery Box", "Bo\xC3\xAEte de livraison" }, { "Change Jobs", "Changer de job" }, { "Gardening", "Jardinage" },
        { "Layout", "Am\xC3\xA9nagement" }, { "Open Mog House", "Ouvrir la Mog House" }, { "Remodel", "R\xC3\xA9nover" },
        { "Mog Safe", "Coffre" }, { "Safe 2", "Coffre 2" }, { "Mog Locker", "Casier" }, { "Satchel", "Sacoche" }, { "Mog Sack", "Sac" }, { "Mog Case", "Valise" },
        { "Auto-sort", "Tri auto" }, { "Manual Sort", "Tri manuel" }, { "Switch", "Changer de sac" }, { "Inventory", "Inventaire" },
        { "Main Job", "Job principal" }, { "Support Job", "Job de soutien" } };
    if (!strcmp(win, "bankmenu")) { if (def && !strcmp(def, "Safe 2")) return gtr("Safe 2", "Coffre 2"); if (def && !strcmp(def, "Mog Safe")) return gtr("Mog Safe", "Coffre"); }
    if (!strcmp(win, "mogpost")) return entry == 1 ? gtr("Receive", "Recevoir") : entry == 2 ? gtr("Send", "Envoyer") : "?";
    if (!strcmp(win, "mogdoor") && def && def[0]) return def;          // the door's zone page : the zone's name (the model)
    if (!strcmp(win, "mogdoor")) {                                   // the door : image labels, named from the client's texts (cat 9)
        static const char* const EN[4] = { "Stay in your room", "Area you entered from", "Change floors", "Select an area to exit to" };
        static const char* const FRL[4] = { "Rester dans ta chambre", "Zone d'arriv\xC3\xA9""""e", "Changer d'\xC3\xA9""tage", "Choisir une zone de sortie" };
        return entry >= 1 && entry <= 4 ? gtr(EN[entry - 1], FRL[entry - 1]) : "?";
    }
    // Layout's menus : image labels, named from their help texts (native-menu-items-2026-11-15)
    {   static const char* const MOVE[2] = { "Move", "D\xC3\xA9""placer" }, *CLEAR[2] = { "Clear away", "Ranger" }, *PLACE[2] = { "Place", "Placer" },
                                *ALL[2] = { "Clear all", "Tout ranger" }, *QUIT[2] = { "Quit", "Quitter" }, *MANN[2] = { "Mannequin", "Mannequin" };
        const char* const* L2[4] = { MOVE, CLEAR, PLACE, ALL }; const char* const* L1[3] = { PLACE, ALL, QUIT }; const char* const* L4[5] = { MANN, MOVE, CLEAR, PLACE, ALL };
        if (!strcmp(win, "rmlo2") && entry >= 1 && entry <= 4) return gtr(L2[entry - 1][0], L2[entry - 1][1]);
        if (!strcmp(win, "rmlo1") && entry >= 1 && entry <= 3) return gtr(L1[entry - 1][0], L1[entry - 1][1]);
        if (!strcmp(win, "rmlo4") && entry >= 1 && entry <= 5) return gtr(L4[entry - 1][0], L4[entry - 1][1]);
    }
    if (!def || !def[0]) { _snprintf(buf, cap, "#%d", entry); buf[cap - 1] = 0; return buf; }
    if (!strcmp(win, "storage") || !strcmp(win, "storage2") || !strcmp(win, "mogcont") || !strcmp(win, "itmstora")) {
        if (!strcmp(def, "Storage")) return gtr("Storage", "Entrep\xC3\xB4t");                       // the bag, not the menu
        if (!strncmp(def, "M.Ward.", 7)) { _snprintf(buf, cap, "%s%s", gtr("M.Ward.", "Garde-robe"), def + 7); buf[cap - 1] = 0; return buf; }
    }
    for (size_t i = 0; i < sizeof(FR) / sizeof(FR[0]); ++i) if (!strcmp(def, FR[i].en)) return gtr(FR[i].en, FR[i].fr);
    return def;
}
void mog_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { for (int i = 0; i < MOG_MENUS; ++i) { g_mgB[i].vis = 0.0f; g_mgB[i].wasOpen = false; } return; }
    const unsigned now = GetTickCount();
    float dt = g_mgMs ? (float)(now - g_mgMs) / 1000.0f : 0.0f; g_mgMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeMogMenus& M0 = native_mog_menus();
    static NativeEntryMenu last[MOG_MENUS];
    const Metrics k = metrics(f); const float S = k.S;
    // a slot per menu NAME (its block keeps its fade when another one opens or closes)
    for (int i = 0; i < M0.n; ++i) {
        int s = -1; for (int j = 0; j < MOG_MENUS; ++j) if (!strcmp(g_mgName[j], M0.m[i].name)) s = j;
        if (s < 0) for (int j = 0; j < MOG_MENUS && s < 0; ++j) { bool used = false; for (int q = 0; q < M0.n; ++q) if (!strcmp(g_mgName[j], M0.m[q].name)) used = true; if (!used && g_mgB[j].vis <= 0.0f) { s = j; lstrcpynA(g_mgName[j], M0.m[i].name, 9); g_mgB[j] = Block(); } }
        if (s >= 0) last[s] = M0.m[i];
    }
    // the moogle's menu (myroom / mogext) is the ROOT, drawn first ; its submenus (Storage's bags, Change Jobs' Main /
    // Support, the Delivery Box's Receive / Send) open BESIDE it, to its right, their bottoms level (2026-11-21 : "quand on
    // fait storage il s'ouvre par dessus le menu du moogle" -- the client opens them over it, our rows are taller)
    auto is_root = [](const char* n) { return !strcmp(n, "myroom") || !strcmp(n, "mogext") || !strcmp(n, "mogdoor"); };
    auto is_child = [](const char* n) { return !strcmp(n, "storage") || !strcmp(n, "storage2") || !strcmp(n, "jobchang") || !strcmp(n, "mogpost") || !strcmp(n, "bankmenu"); };
    float rootR = -1.0f, rootB = 0.0f;                                   // the root's right edge and bottom this frame (-1 : not drawn)
    float ynX = -1.0f, ynY = 0.0f, ynW = 0.0f;                           // the storage's sort options : its Yes / No hangs under them
    for (int pass = 0; pass < 2; ++pass)
    for (int s = 0; s < MOG_MENUS; ++s) {
        if (!g_mgName[s][0]) continue;
        if ((pass == 0) != is_root(g_mgName[s])) continue;
        bool open = false; for (int i = 0; i < M0.n; ++i) if (!strcmp(M0.m[i].name, g_mgName[s])) open = true;
        // a bag's list is up : the moogle's menus under it step away (the user 2026-11-21 : "le menu du moogle reste ouvert
        // quand on va dans storage") -- only the list's own sort options stay
        { const NativeItems& It = native_items();
          if (It.open && It.binMode && It.binBag != 0x11 && strcmp(g_mgName[s], "itmsortw") && strcmp(g_mgName[s], "itmstora")) open = false; }
        // the job grid is up : the moogle's menu and Main / Support step away too (2026-11-21 : "les box restent ouvertes en
        // cascade et sont mal placees") -- the grid's title says which job is chosen
        if (native_jobsel().open && (!strcmp(g_mgName[s], "myroom") || !strcmp(g_mgName[s], "mogext") || !strcmp(g_mgName[s], "jobchang"))) open = false;
        if (native_roomlist().open && (!strcmp(g_mgName[s], "myroom") || !strcmp(g_mgName[s], "mogext"))) open = false;   // Remodel's styles : at the same place
        const NativeEntryMenu& L = last[s];
        if (!block_ease(g_mgB[s], open, now, dt) || L.n <= 0 || L.uiW <= 0) { if (!open && g_mgB[s].vis <= 0.0f) g_mgName[s][0] = 0; continue; }
        RowSpec rows[32] = {}; char bufs[32][32]; int cur = 0;
        // the moogle : Layout (5) and Remodel (7) grey while entry 6 is not = your Mog House is OPEN (live 2026-11-21 : states
        // 11/11/11 closed, 5/11/5 open ; 5/5/5 a transition, not "open")
        bool mhOpen = false;
        if (!strcmp(L.name, "myroom")) { int s5 = -1, s6 = -1, s7 = -1;
            for (int i = 0; i < L.n; ++i) { if (L.entry[i] == 5) s5 = L.state[i]; if (L.entry[i] == 6) s6 = L.state[i]; if (L.entry[i] == 7) s7 = L.state[i]; }
            mhOpen = s5 == 5 && s7 == 5 && s6 >= 0 && s6 != 5; }
        for (int i = 0; i < L.n && i < 32; ++i) {
            rows[i].label = mog_label(L.name, L.entry[i], L.label[i], bufs[i], sizeof(bufs[i])); rows[i].icon = IC_NONE;
            if (mhOpen && L.entry[i] == 6) rows[i].label = gtr("Close Mog House", "Fermer la Mog House");   // the client's image toggles
            rows[i].off = L.state[i] == 5;
            row_image(f.dev, L, i, rows[i], mhOpen && L.entry[i] == 6);   // the client's own label image, when it has one
            if (L.entry[i] == L.cursor) cur = i + 1;
        }
        float bw, bh; block_size(f, k, rows, L.n, bw, bh);
        const float sx = f.screenW / (float)L.uiW, sy = f.screenH / (float)L.uiH;
        float bx = snap((float)L.rx0 * sx), by = snap((float)L.ry0 * sy);
        if (L.ry1 > L.ry0 && L.ry0 * 2 > L.uiH) {                    // the client's bottom-left column (it sits ON the chat) :
            by = snap((float)L.ry1 * sy - bh);                            // above AioHUD's chat, as the NPC boxes (2026-11-21 :
            float cx, cy; if (place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, cx, cy)) { bx = cx; by = cy; } }   // "il faut qu'il soit au-dessus du chat comme le reste")
        if (is_child(L.name) && rootR >= 0.0f) { bx = snap(rootR + 6.0f * S); by = snap(rootB - bh); }   // beside the moogle's menu
        if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
        if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
        const int jm = menu_place(f, __LINE__ * 16 + s, bx, by, bw, bh);
        if (is_root(L.name) && open) { rootR = bx + bw; rootB = by + bh; }
        const float tO = ease_out(((float)(now - g_mgB[s].openMs) / 1000.0f) / 0.07f);
        by = snap(by + (1.0f - tO) * 3.0f * S);
        const float A = g_mgB[s].vis * tO * (L.focused || !open ? 1.0f : 0.62f);
        if (A <= 0.0f) continue;
        g_frameJoin = jm;
        const int row = block_draw(f, k, g_mgB[s], rows, L.n, cur, L.focused, bx, by, bw, bh, A, dt);
        if (open && !strcmp(L.name, "itmsortw")) { ynX = bx; ynY = by + bh; ynW = bw; }
        if (open && L.focused) {
            hit_extend(16, by + bh, f.screenH);
            if (g_hit[16][2] <= 0.0f) { g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH; }
            const int ent = (row >= 1 && row <= L.n) ? L.entry[row - 1] : 0;
            if (ent && row != g_mgB[s].hoverRow && ent != L.cursor && L.state[row - 1] != 5) native_mog_hover(L.name, ent);
            g_mgB[s].hoverRow = row;
            if (ent && L.state[row - 1] != 5 && f.mouse && f.mouse->clicked) native_mog_pick(L.name, ent);
        } else g_mgB[s].hoverRow = 0;
    }
    {   // a storage's sort : its confirmation (sortyn) under the sort options, Yes / No (as the items' own, mainmenu_draw)
        static Block g_mgYnB; const NativeEntryMenu& YN = native_main_yn(); static NativeEntryMenu lastY;
        if (YN.open) lastY = YN;
        if (block_ease(g_mgYnB, YN.open && ynX >= 0.0f, now, dt) && lastY.n && ynX >= 0.0f) {
            RowSpec yrows[4] = {}; char ynums[4][12]; int ycur = 0, yn = 0;
            for (int i = 0; i < lastY.n && yn < 4; ++i, ++yn) {
                const int e = lastY.entry[i];
                if (e == 1) yrows[yn].label = gtr("Yes", "Oui"); else if (e == 2) yrows[yn].label = gtr("No", "Non");
                else { sprintf(ynums[yn], "#%d", e); yrows[yn].label = ynums[yn]; }
                yrows[yn].icon = IC_NONE; if (e == lastY.cursor) ycur = yn + 1; }
            float yw, yh; block_size(f, k, yrows, yn, yw, yh);
            const float tY = ease_out(((float)(now - g_mgYnB.openMs) / 1000.0f) / 0.07f);
            float ybx = snap(ynX + ynW - yw), yby = snap(ynY + 3.0f * S + (1.0f - tY) * 3.0f * S);
            const int jy = menu_place_at(f, __LINE__, ybx, yby, ybx, snap(ynY + 3.0f * S), yw, yh);
            const float YA = g_mgYnB.vis * tY;
            if (YA > 0.0f) {
                g_frameJoin = jy;
                const int yrow = block_draw(f, k, g_mgYnB, yrows, yn, ycur, lastY.focused, ybx, yby, yw, yh, YA, dt);
                if (YN.open) {
                    g_hit[8][0] = ybx / f.screenW; g_hit[8][1] = yby / f.screenH; g_hit[8][2] = yw / f.screenW; g_hit[8][3] = yh / f.screenH;
                    const int ent = (yrow >= 1 && yrow <= yn) ? lastY.entry[yrow - 1] : 0;
                    if (ent && yrow != g_mgYnB.hoverRow && ent != YN.cursor) native_main_yn_hover(ent);
                    g_mgYnB.hoverRow = yrow;
                    if (ent && f.mouse && f.mouse->clicked) native_main_yn_pick(ent);
                } else g_mgYnB.hoverRow = 0;
            }
        }
    }
}
// ======== Remodel's styles (`roomlist`, Game UI -> NU_NPC) : the client's text rows, as a menu above the chat ========
namespace { Block g_rmB; unsigned g_rmMs = 0; }
void room_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_rmB.vis = 0.0f; g_rmB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_rmMs ? (float)(now - g_rmMs) / 1000.0f : 0.0f; g_rmMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeRoomList& R0 = native_roomlist();
    static NativeRoomList last;
    if (R0.open) last = R0;
    if (!block_ease(g_rmB, R0.open, now, dt) || last.uiW <= 0 || last.vis <= 0) return;
    const Metrics k = metrics(f); const float S = k.S;
    RowSpec rows[8] = {}; const int n = last.n - last.top < last.vis ? last.n - last.top : last.vis;
    for (int i = 0; i < n; ++i) { rows[i].label = last.label[i]; rows[i].icon = IC_NONE; }
    float bw, bh; block_size(f, k, rows, n, bw, bh);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    { float cx, cy; if (place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, cx, cy)) { bx = cx; by = cy; } }   // above the chat
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float tO = ease_out(((float)(now - g_rmB.openMs) / 1000.0f) / 0.07f);
    by = snap(by + (1.0f - tO) * 3.0f * S);
    const float A = g_rmB.vis * tO * (last.focused || !R0.open ? 1.0f : 0.62f); if (A <= 0.0f) return;
    g_frameJoin = jm;
    const int cur = last.cursor >= last.top && last.cursor < last.top + n ? last.cursor - last.top + 1 : 0;
    const int row = block_draw(f, k, g_rmB, rows, n, cur, last.focused, bx, by, bw, bh, A, dt);
    if (R0.open && R0.focused) {
        hit_extend(16, by + bh, f.screenH);
        if (g_hit[16][2] <= 0.0f) { g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH; }
        if (row >= 1 && row <= n && row != g_rmB.hoverRow && last.top + row - 1 != R0.cursor) native_textlist_hover("roomlist", last.top + row - 1);
        g_rmB.hoverRow = row;
        if (row >= 1 && row <= n && f.mouse && f.mouse->clicked) native_textlist_pick("roomlist", last.top + row - 1);
    } else g_rmB.hoverRow = 0;
}
// ======== the AUCTION HOUSE (Game UI -> NU_NPC) : its menus, the item list, the price history, the price, your items ========
// The menus are images in the client : named here from their help lines (live 2026-11-21). One menu at a time -- the
// deepest open, at the client's top right ; the list top left, the history beside it, the price under the history ; the
// item card above the chat.
namespace { Block g_auMB, g_auLB, g_auHB, g_auPB, g_auIB; unsigned g_auMs = 0; char g_auMName[9]; }
// an entry's label from its HELP line (the client draws an image) : a phrase in the help -> EN / FR ; else the help
// itself, shortened ("View smithing materials on auction." -> "Smithing materials")
static const char* auc_label(const char* help, char* buf, int cap) {
    struct L { const char* key; const char* en; const char* fr; };
    static const L T[] = {
        // scrolls
        { "white magic", "White Magic", "Blanche" }, { "black magic", "Black Magic", "Noire" }, { "summoning", "Summoning", "Invocation" },
        { "ninjutsu", "Ninjutsu", "Ninjutsu" }, { "songs", "Songs", "Chants" }, { "dice", "Dice", "D\xC3\xA9s" }, { "geomanc", "Geomancy", "G\xC3\xA9omancie" },
        // auc1 / auc3 / a sort
        { "all merchandise up for auction", "Bid", "Acheter" }, { "Place unwanted items", "Sell", "Vendre" }, { "currently placed on auction", "Sales Status", "Mes ventes" },
        { "recent sales data", "Price History", "Historique" }, { "Place a bid", "Bid", "Ench\xC3\xA9rir" }, { "Remove merchandise", "Remove", "Retirer" },
        { "Rearrange the order", "Sort", "Trier" }, { "Return to list", "Back", "Retour" },
        { "highest defense", "Defense", "D\xC3\xA9""fense" }, { "elemental resistance", "Resistances", "R\xC3\xA9sistances" },
        { "required level", "Level", "Niveau" }, { "usable by current job", "Your Job", "Ton job" }, { "usable by your race", "Your Race", "Ta race" },
        { "highest damage", "Damage", "D\xC3\xA9g\xC3\xA2ts" }, { "attack delay", "Delay", "D\xC3\xA9lai" },
        // auc2
        { "View weapons", "Weapons", "Armes" }, { "View armor", "Armor", "Armures" }, { "magic scrolls", "Scrolls", "Parchemins" },
        { "View medicines", "Medicines", "Rem\xC3\xA8""des" }, { "View furnishings", "Furnishings", "Mobilier" },
        { "synthesis materials", "Materials", "Mat\xC3\xA9riaux" }, { "View food", "Food", "Nourriture" }, { "View crystals", "Crystals", "Cristaux" },
        { "other miscellaneous", "Others", "Divers" },
        // armor
        { "Shields", "Shields", "Boucliers" }, { "headwear", "Head", "T\xC3\xAAte" }, { "neckwear", "Neck", "Cou" }, { "body armor", "Body", "Corps" },
        { "hands and forearms", "Hands", "Mains" }, { "Belts", "Waist", "Taille" }, { "legwear", "Legs", "Jambes" }, { "footwear", "Feet", "Pieds" },
        { "Capes", "Back", "Dos" }, { "Earrings", "Earrings", "Oreilles" }, { "Rings", "Rings", "Anneaux" },
        // weapons
        { "hand-to-hand", "Hand-to-Hand", "Poings" }, { "Daggers", "Daggers", "Dagues" }, { "One-handed swords", "Swords", "\xC3\x89p\xC3\xA9""es" },
        { "Two-handed swords", "Great Swords", "Gr. \xC3\xA9p\xC3\xA9""es" }, { "One-handed axes", "Axes", "Haches" }, { "Two-handed axes", "Great Axes", "Gr. haches" },
        { "scythes", "Scythes", "Faux" }, { "polearms", "Polearms", "Lances" }, { "One-handed katana", "Katana", "Katana" }, { "Two-handed katana", "Great Katana", "Gr. katana" },
        { "clubs", "Clubs", "Masses" }, { "staves", "Staves", "B\xC3\xA2tons" }, { "ranged weapons", "Ranged", "Distance" },
        { "Musical instruments", "Instruments", "Instruments" }, { "Arrows, bullets", "Ammo", "Munitions" }, { "grips", "Grips", "Poign\xC3\xA9""es" },
        // materials
        { "View smithing", "Smithing", "Forge" }, { "goldsmithing", "Goldsmithing", "Orf\xC3\xA8vrerie" }, { "clothcraft", "Clothcraft", "Couture" },
        { "leatherworking", "Leathercraft", "Tannerie" }, { "bonecraft", "Bonecraft", "Os" }, { "woodworking", "Woodworking", "Menuiserie" },
        { "alchemy materials 2", "Alchemy 2", "Alchimie 2" }, { "alchemy materials", "Alchemy", "Alchimie" },
        // food
        { "View meals", "Meals", "Plats" }, { "View fish ", "Fish", "Poissons" }, { "View ammunition", "Ammunition", "Munitions" },
        { "fishing gear", "Fishing Gear", "P\xC3\xAA""che" }, { "pet items", "Pet Items", "Familiers" }, { "View ingredients", "Ingredients", "Ingr\xC3\xA9""dients" }, { "meat and egg", "Meat & Eggs", "Viandes" },
        { "seafood dishes", "Seafood", "Mer" }, { "vegetable dishes", "Vegetables", "L\xC3\xA9gumes" }, { "soups", "Soups", "Soupes" },
        { "bread and rice", "Breads & Rice", "Pains" }, { "sweets", "Sweets", "Desserts" }, { "drinks", "Drinks", "Boissons" },
    };
    if (!help || !help[0]) { lstrcpynA(buf, "?", cap); return buf; }
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); ++i) {          // a case-insensitive phrase match
        const char* k = T[i].key; const size_t kl = strlen(k);
        for (const char* p = help; *p; ++p) if (!_strnicmp(p, k, kl)) return gtr(T[i].en, T[i].fr);
    }
    // the help, shortened : no "View " / "Display ", no " on auction." / " scrolls." / ".", a capital first
    const char* p = help; if (!_strnicmp(p, "View ", 5)) p += 5; else if (!_strnicmp(p, "Display ", 8)) p += 8;
    lstrcpynA(buf, p, cap); char* e;
    if ((e = strstr(buf, " on auction")) != 0) *e = 0; if ((e = strstr(buf, " up for auction")) != 0) *e = 0;
    size_t l = strlen(buf); while (l && (buf[l - 1] == '.' || buf[l - 1] == ',' || buf[l - 1] == ' ')) buf[--l] = 0;
    for (int i = 0; buf[i]; ++i) if ((i == 0 || buf[i - 1] == ' ') && buf[i] >= 'a' && buf[i] <= 'z') buf[i] = (char)(buf[i] - 32);
    return buf;
}
// the price typed : the client's value and its edited digit (its keys change it), your gil under it. Returns its height.
// ---- the AH list : what YOU can wear, in the client's yellow (2026-11-28 : "les items qu'on peut porter ne sont pas en
// jaune") -- the client's renderer colours the name cell (type 0x1A) itself : green, or yellow for what it flags, the
// row holds no colour to read (auction-re s.3). Same rule here : an equipment piece your main job wears at your level.
// The item's DAT head read once per id (a small cache ; 4 new reads a frame at most ; a failed read retried later).
static bool item_wearable(const Frame& f, unsigned id, int& budget) {
    struct E { unsigned id; signed char ok; unsigned at; };
    static E cache[256]; static int next = 0;
    if (!id || !f.game || !f.game->inGame) return false;
    const int mj = (int)f.game->me.mjob, ml = (int)f.game->me.mlvl;
    if (mj < 1 || mj > 22 || ml < 1) return false;
    for (int i = 0; i < 256; ++i) if (cache[i].id == id) {
        if (cache[i].ok >= 0) {
            const unsigned packed = cache[i].at;             // jobs mask in the low 24 bits, level above
            return (packed & (1u << mj)) && (int)(packed >> 24) <= ml;
        }
        if (GetTickCount() - cache[i].at < 5000u) return false;   // a failed read : retried after 5 s (rule 10)
        cache[i].id = 0; break;
    }
    if (budget <= 0) return false;
    --budget;
    static unsigned char rec[0x2BD]; ItemText t;
    E& e = cache[next]; next = (next + 1) % 256;
    e.id = id;
    if (read_item_record_head(id, rec, sizeof(rec)) && item_text_parse(rec, sizeof(rec), id, t)) {
        e.ok = 1; e.at = (t.level > 0 ? (t.jobs & 0x00FFFFFFu) : 0u) | ((unsigned)(t.level > 255 ? 255 : (t.level > 0 ? t.level : 0)) << 24);
        return (e.at & (1u << mj)) && (int)(e.at >> 24) <= ml;
    }
    e.ok = -1; e.at = GetTickCount();
    return false;
}
static float auc_price_box(const Frame& f, const Metrics& k, const NativeAuction& a, float x, float y, float w, float A) {
    return gil_entry_box(f, k, a.sell ? gtr("Selling price", "Prix de vente") : gtr("Your bid", "Ton ench\xC3\xA8re"), a.priceVal, a.priceDigit, a.priceFocused, a.gil, a.gilOk, !a.sell, x, y, w, A);
}
// the price history : the last ten sales -- the date, the seller -> the buyer, the price
static float auc_hist_width(const Frame& f, const Metrics& k) {
    Font* fo = f.font; const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz;
    return snap(pad + 8.0f * S + fo->measure("00/00/00", tz * 0.85f) + 12.0f * S + 2.0f * fo->measure("Wwwwwwwwwwww", tz * 0.9f) + fo->measure(" > ", tz) + 12.0f * S
                + fo->measure("999,999,999", tz) + 8.0f * S + snap(k.capH) + 8.0f * S + pad);
}
static void auc_hist_draw(const Frame& f, const Metrics& k, const NativeAuction& a, bool live, float x, float y, float w, float h, float A, float dt) {
    const UiConfig& C = ui_config(); const float S = k.S, pad = snap(7.0f * S) + k.bi, headH = snap(18.0f * S), tz = k.tz;
    const u32 dev = f.dev, sh = with_alpha(0xC8000000u, A); Font* fo = f.font;
    const float rowH = snap(k.tz * 1.75f);
    draw_themed_box(dev, f.skin, x, y, w, h, C.muBox, A, S);
    const float L = x + pad, W = w - 2.0f * pad, hy = snap(y + pad + headH * 0.5f), ry = snap(y + pad + headH + 6.0f * S);
    rrect(dev, L, snap(y + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    for (int i = 0; i < a.hn; ++i) if ((i & 1) == 0) rrect(dev, L, snap(ry + (float)i * rowH), W, rowH, 3.0f * S, with_alpha(0x18FFFFFFu, A), with_alpha(0x10FFFFFFu, A));
    const int cr = a.hcursor >= 0 && a.hcursor < a.hn ? a.hcursor : -1;
    if (cr >= 0 && a.histFocused) {
        const float targetY = ry + (float)cr * rowH;
        if (g_auHB.curY < 0.0f) g_auHB.curY = targetY;
        g_auHB.curY += (targetY - g_auHB.curY) * (1.0f - expf(-dt * 30.0f)); if (fabsf(targetY - g_auHB.curY) < 0.3f) g_auHB.curY = targetY;
        const float yy = snap(g_auHB.curY);
        rrect_clip_begin(dev, L, yy, W, rowH, rowH * 0.5f); party_selframe(dev, L, yy, W, rowH, f.t, A, 0); rrect_clip_end(dev);
        rrect_stroke(dev, L, yy, W, rowH, rowH * 0.5f, with_alpha(0xC8FFDA8Au, A), 1.0f);
    } else g_auHB.curY = -1.0f;
    const float cz = snap(k.capH * 0.95f), colR = snap(L + W - 8.0f * S - cz - 4.0f * S);
    int sold = 0;
    for (int i = 0; i < a.hn; ++i) if (a.hist[i].price >= 0 || a.hist[i].seller[0]) { ++sold; gil_coin(dev, snap(L + W - 8.0f * S - cz * 0.5f), snap(ry + (float)i * rowH + rowH * 0.5f), cz, A); }
    const MouseState* ms = f.mouse;
    if (live) {
        int mrow = -1;
        if (a.histFocused && ms && ms->focused && ms->x >= L && ms->x < L + W && ms->y >= ry && ms->y < ry + (float)a.hn * rowH) mrow = (int)((ms->y - ry) / rowH);
        hit_extend(18, y + h, f.screenH);
        if (g_hit[18][2] <= 0.0f) { g_hit[18][0] = x / f.screenW; g_hit[18][1] = y / f.screenH; g_hit[18][2] = w / f.screenW; g_hit[18][3] = h / f.screenH; }
        if (mrow >= 0 && mrow + 1 != g_auHB.hoverRow && mrow != a.hcursor) native_textlist_hover("auchisto", mrow);
        g_auHB.hoverRow = mrow + 1;
    } else g_auHB.hoverRow = 0;
    fo->begin(dev);
    panel_title(fo, dev, L, hy, gtr("Price history", "Historique des prix"), tz, A, sh, k.ow);
    if (!sold) fo->draw_lc(dev, snap(L + 8.0f * S), snap(ry + rowH * 0.5f), gtr("No sales yet.", "Aucune vente."), tz, with_alpha(0xFF6E7C8Eu, A), sh, k.ow);
    const float dW = fo->measure("00/00/00", tz * 0.85f), nW = fo->measure("Wwwwwwwwwwww", tz * 0.9f);
    for (int i = 0; i < a.hn; ++i) {
        const NativeAucHist& r = a.hist[i]; const float cy = snap(ry + (float)i * rowH + rowH * 0.5f);
        if (r.price < 0 && !r.seller[0]) continue;                       // a blank row (an item never sold)
        char d[16] = "--"; { const time_t t = (time_t)r.date; struct tm* tm = r.date ? gmtime(&t) : 0;
            if (tm) { if (ui_config().lang == 1) sprintf(d, "%02d/%02d/%02d", tm->tm_mday, tm->tm_mon + 1, tm->tm_year % 100); else sprintf(d, "%02d/%02d/%02d", tm->tm_mon + 1, tm->tm_mday, tm->tm_year % 100); } }
        float tx = snap(L + 8.0f * S);
        fo->draw_lc(dev, tx, cy, d, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow); tx = snap(tx + dW + 12.0f * S);
        char cut[40];
        fo->draw_lc(dev, tx, cy, fit_text(fo, r.seller, tz * 0.9f, nW, cut, sizeof(cut)), tz * 0.9f, with_alpha(0xFFE4EAF2u, A), sh, k.ow); tx = snap(tx + nW);
        fo->draw_lc(dev, tx, cy, " > ", tz, with_alpha(0xFF6E7C8Eu, A), sh, k.ow); tx = snap(tx + fo->measure(" > ", tz));
        fo->draw_lc(dev, tx, cy, fit_text(fo, r.buyer, tz * 0.9f, nW, cut, sizeof(cut)), tz * 0.9f, with_alpha(0xFFE4EAF2u, A), sh, k.ow);
        char p[24]; price_text(p, r.price);
        fo->draw_lc(dev, snap(colR - fo->measure(p, tz)), cy, p, tz, with_alpha(0xFFFFDA8Au, A), sh, k.ow);
    }
}
void auc_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    Block* all[5] = { &g_auMB, &g_auLB, &g_auHB, &g_auPB, &g_auIB };
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { for (Block* b : all) { b->vis = 0.0f; b->wasOpen = false; } return; }
    const unsigned now = GetTickCount();
    float dt = g_auMs ? (float)(now - g_auMs) / 1000.0f : 0.0f; g_auMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeAuction& A0 = native_auction();
    static NativeAuction last;
    if (A0.up) {   // a list closing keeps its rows while it fades
        const NativeAuction prev = last; last = A0;
        if (!A0.listOpen && prev.listOpen) { memcpy(last.row, prev.row, sizeof(last.row)); last.n = prev.n; last.top = prev.top; last.vis = prev.vis; last.cursor = prev.cursor; last.lx0 = prev.lx0; last.ly0 = prev.ly0; memcpy(last.cat, prev.cat, 9); last.catEntry = prev.catEntry; memcpy(last.catHelp, prev.catHelp, sizeof(last.catHelp)); }
        if (!A0.histOpen && prev.histOpen) { memcpy(last.hist, prev.hist, sizeof(last.hist)); last.hn = prev.hn; last.hcursor = prev.hcursor; }
        if (!A0.invOpen && prev.invOpen) { memcpy(last.invRow, prev.invRow, sizeof(last.invRow)); last.invN = prev.invN; last.invTop = prev.invTop; last.invVis = prev.invVis; last.invCursor = prev.invCursor; last.ix0 = prev.ix0; last.iy0 = prev.iy0; }
        if (!A0.menuOpen && prev.menuOpen) { last.menu = prev.menu; memcpy(last.help, prev.help, sizeof(last.help)); }
    }
    if (last.uiW <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, headH = snap(18.0f * S), gap = snap(6.0f * S), rowH = snap(k.tz * 1.75f);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    // ---- the menu : one, the deepest, at the client's top right ----
    if (A0.menuOpen && strcmp(g_auMName, A0.menu.name)) { lstrcpynA(g_auMName, A0.menu.name, 9); g_auMB.openMs = now; g_auMB.hoverRow = 0; }
    if (block_ease(g_auMB, A0.up && A0.menuOpen, now, dt) && last.menu.n > 0) {
        const NativeEntryMenu& M = last.menu;
        RowSpec rows[16] = {}; int cur = 0; const int n = M.n < 16 ? M.n : 16; static char lb[16][48];
        for (int i = 0; i < n; ++i) { rows[i].label = auc_label(last.help[i], lb[i], sizeof(lb[i])); rows[i].icon = IC_NONE; rows[i].off = M.state[i] == 5; if (M.entry[i] == M.cursor) cur = i + 1; row_image(f.dev, M, i, rows[i]); }
        float bw, bh; block_size(f, k, rows, n, bw, bh);
        float bx = snap((float)M.rx1 * sx - bw), by = snap((float)M.ry0 * sy);   // its right edge where the client's is
        if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
        if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
        const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
        const float tO = ease_out(((float)(now - g_auMB.openMs) / 1000.0f) / 0.07f);
        by = snap(by + (1.0f - tO) * 3.0f * S);
        const float MA = g_auMB.vis * tO * (M.focused || !A0.menuOpen ? 1.0f : 0.62f);
        if (MA > 0.0f) {
            g_frameJoin = jm;
            const int row = block_draw(f, k, g_auMB, rows, n, cur, M.focused, bx, by, bw, bh, MA, dt);
            if (A0.menuOpen && M.focused) {
                g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH;
                const int ent = (row >= 1 && row <= n) ? M.entry[row - 1] : 0;
                if (ent && row != g_auMB.hoverRow && ent != M.cursor && M.state[row - 1] != 5) native_auc_hover(M.name, ent);
                g_auMB.hoverRow = row;
                if (ent && M.state[row - 1] != 5 && f.mouse && f.mouse->clicked) native_auc_pick(M.name, ent);
            } else g_auMB.hoverRow = 0;
        }
    }
    // ---- the left column : the item list (Buy) or your items (Sell) ----
    unsigned iid = 0; float colR = -1.0f, colY = 0.0f, colB = 0.0f;
    if (block_ease(g_auLB, A0.up && A0.listOpen, now, dt) && last.vis > 0) {
        const float tO = ease_out(((float)(now - g_auLB.openMs) / 1000.0f) / 0.08f), LA = g_auLB.vis * tO * (last.listFocused || !A0.listOpen ? 1.0f : 0.8f);
        char tb[48]; const char* title = last.status ? gtr("Your sales", "Tes ventes") : last.catHelp[0] ? auc_label(last.catHelp, tb, sizeof(tb)) : gtr("Auction", "H\xC3\xB4tel des ventes");
        char cnt[16]; sprintf(cnt, "%d", last.n);
        bool salePrices = false; for (int i = 0; i < last.vis && i < 16; ++i) if (last.row[i].hasPrice) salePrices = true;   // Sales status : each sale's price
        if (!salePrices) { int budget = 4;                                // the AH's search list : what you can wear, in the client's yellow
            for (int i = 0; i < last.vis && i < 16; ++i) if (last.row[i].itemCol == 0x80808080u && item_wearable(f, last.row[i].itemId, budget)) last.row[i].itemCol = 0x80909040u; }
        ItemsBox IL = { last.row, last.n, last.top, last.vis, last.cursor, 0, last.listFocused, A0.listOpen, title, cnt, false, salePrices, 0, 0, true };   // the game's short names
        const float lw = keep_width(g_auLB, items_box_width(f, k, IL)), lh = snap(pad + headH + 6.0f * S + (float)last.vis * rowH + pad);
        float lx = snap((float)last.lx0 * sx), ly = snap((float)last.ly0 * sy);
        if (lx + lw > f.screenW - 4.0f) lx = snap(f.screenW - 4.0f - lw); if (lx < 4.0f) lx = 4.0f;
        if (ly + lh > f.screenH - 4.0f) ly = snap(f.screenH - 4.0f - lh); if (ly < 4.0f) ly = 4.0f;
        const int jl = menu_place(f, __LINE__, lx, ly, lw, lh);
        ly = snap(ly + (1.0f - tO) * 4.0f * S);
        if (LA > 0.0f) {
            g_frameJoin = jl;
            const unsigned r = items_box_draw(f, k, g_auLB, IL, "auclist", lx, ly, lw, lh, LA, dt, g_hit[17]);
            const int c = last.cursor - last.top;
            iid = r ? r : (c >= 0 && c < last.vis ? last.row[c].itemId : 0);   // the history / the bid up : the row they are about
            colR = lx + lw; colY = ly; colB = ly + lh;
        }
    }
    if (block_ease(g_auIB, A0.up && A0.sell && A0.invOpen, now, dt) && last.invVis > 0) {
        const float tO = ease_out(((float)(now - g_auIB.openMs) / 1000.0f) / 0.08f), IA = g_auIB.vis * tO * (last.invFocused || !A0.invOpen ? 1.0f : 0.8f);
        char gil[24] = ""; if (last.gilOk) { price_text(gil, (int)(last.gil > 999999999u ? 999999999u : last.gil)); strcat(gil, " G"); }
        ItemsBox IL = { last.invRow, last.invN, last.invTop, last.invVis, last.invCursor, 0, last.invFocused, A0.invOpen, gtr("Sell", "Vendre"), gil, false, false, 0, 0 };
        const float lw = keep_width(g_auIB, items_box_width(f, k, IL)), lh = snap(pad + headH + 6.0f * S + (float)last.invVis * rowH + pad);
        float lx = snap((float)last.ix0 * sx), ly = snap((float)last.iy0 * sy);
        if (colR >= 0.0f) { lx = snap(colR + gap); ly = colY; }
        if (lx + lw > f.screenW - 4.0f) lx = snap(f.screenW - 4.0f - lw); if (lx < 4.0f) lx = 4.0f;
        if (ly + lh > f.screenH - 4.0f) ly = snap(f.screenH - 4.0f - lh); if (ly < 4.0f) ly = 4.0f;
        const int ji = menu_place(f, __LINE__, lx, ly, lw, lh);
        ly = snap(ly + (1.0f - tO) * 4.0f * S);
        if (IA > 0.0f) {
            g_frameJoin = ji;
            const unsigned r = items_box_draw(f, k, g_auIB, IL, "inventor", lx, ly, lw, lh, IA, dt, g_hit[17]);
            const int c = last.invCursor - last.invTop;
            const unsigned ii = r ? r : (c >= 0 && c < last.invVis ? last.invRow[c].itemId : 0);
            if (ii) iid = ii;
            colR = lx + lw; colY = ly; colB = ly + lh;
        }
    }
    // ---- the history beside the column, the price under it ----
    float hx = colR >= 0.0f ? snap(colR + gap) : snap((float)last.hx0 * sx), hy = colR >= 0.0f ? colY : snap((float)last.hy0 * sy);
    const float hw = auc_hist_width(f, k), hh = snap(pad + headH + 6.0f * S + 10.0f * rowH + pad);
    if (hx + hw > f.screenW - 4.0f) hx = snap(f.screenW - 4.0f - hw); if (hx < 4.0f) hx = 4.0f;
    float under = colR >= 0.0f ? snap(colB + gap) : hy;
    if (block_ease(g_auHB, A0.up && A0.histOpen, now, dt)) {
        const int jh = menu_place(f, __LINE__, hx, hy, hw, hh);
        const float tO = ease_out(((float)(now - g_auHB.openMs) / 1000.0f) / 0.08f), HA = g_auHB.vis * tO * (last.histFocused || !A0.histOpen ? 1.0f : 0.85f);
        const float yy = snap(hy + (1.0f - tO) * 4.0f * S);
        if (HA > 0.0f) { g_frameJoin = jh; auc_hist_draw(f, k, last, A0.histOpen, hx, yy, hw, hh, HA, dt); }
        under = snap(hy + hh + gap);
    }
    if (block_ease(g_auPB, A0.up && A0.priceUp, now, dt)) {
        const bool beside = A0.histOpen || g_auHB.vis > 0.0f;            // under the history ; else beside the column
        const float pw = beside ? hw : snap(300.0f * S);
        const float tO = ease_out(((float)(now - g_auPB.openMs) / 1000.0f) / 0.07f), PA = g_auPB.vis * tO;
        float pxx = beside || colR < 0.0f ? hx : snap(colR + gap);
        if (!beside && colR >= 0.0f) under = colY;
        if (pxx + pw > f.screenW - 4.0f) pxx = snap(f.screenW - 4.0f - pw);
        if (PA > 0.0f) {
            const float ph = auc_price_box(f, k, last, pxx, snap(under + (1.0f - tO) * 3.0f * S), pw, PA);
            hit_extend(18, under + ph, f.screenH);
            if (g_hit[18][2] <= 0.0f) { g_hit[18][0] = pxx / f.screenW; g_hit[18][1] = under / f.screenH; g_hit[18][2] = pw / f.screenW; g_hit[18][3] = ph / f.screenH; }
        }
    }
    // ---- the item card : above the chat ----
    if (iid && A0.up && !native_dialog().open) card_on_chat(f, k, iid, 1.0f, g_auLB.vis > g_auIB.vis ? g_auLB.vis : g_auIB.vis);   // (no chat box : no card ; a confirm up : none)
}
// ======== the GENERIC engine's menus (Game UI -> NU_NPC) : any plain one-column menu no module draws ========
// Its label : the definition's text, else its help line (auc_label : a phrase table, else the help shortened). At the
// client's place ; one in the bottom half goes above the chat.
namespace { Block g_gnB[GEN_MENUS]; unsigned g_gnMs = 0; char g_gnName[GEN_MENUS][9]; }
void gen_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { for (int i = 0; i < GEN_MENUS; ++i) { g_gnB[i].vis = 0.0f; g_gnB[i].wasOpen = false; } return; }
    const unsigned now = GetTickCount();
    float dt = g_gnMs ? (float)(now - g_gnMs) / 1000.0f : 0.0f; g_gnMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeGenMenus& G0 = native_gen_menus();
    static NativeEntryMenu last[GEN_MENUS]; static char lastHelp[GEN_MENUS][16][72];
    g_m0At[2] = 0.0f; g_flmAt[2] = 0.0f;
    const bool mmUp = g_mmAt[5] > 0.0f;                  // (mainmenu_draw resets / publishes it each frame, before this)
    const Metrics k = metrics(f); const float S = k.S;
    for (int i = 0; i < G0.n; ++i) {                                   // a slot per menu NAME (its fade survives the others)
        int s = -1; for (int j = 0; j < GEN_MENUS; ++j) if (!strcmp(g_gnName[j], G0.m[i].name)) s = j;
        if (s < 0) for (int j = 0; j < GEN_MENUS && s < 0; ++j) { bool used = false; for (int q = 0; q < G0.n; ++q) if (!strcmp(g_gnName[j], G0.m[q].name)) used = true; if (!used && g_gnB[j].vis <= 0.0f) { s = j; lstrcpynA(g_gnName[j], G0.m[i].name, 9); g_gnB[j] = Block(); } }
        if (s >= 0) { last[s] = G0.m[i]; memcpy(lastHelp[s], G0.help[i], sizeof(lastHelp[s])); }
    }
    for (int s = 0; s < GEN_MENUS; ++s) {
        if (!g_gnName[s][0]) continue;
        bool open = false; for (int i = 0; i < G0.n; ++i) if (!strcmp(G0.m[i].name, g_gnName[s])) open = true;
        // a menu it opened IN ITS PLACE (the client's rect, its top right ; Config -> Windows : Shared / Window 1 / Window 2)
        // and that has the hand REPLACES it, as in the game -- they were drawn one over the other (2026-11-27)
        for (int i = 0; i < G0.n && open; ++i) {
            const NativeEntryMenu& O = G0.m[i];
            if (strcmp(O.name, g_gnName[s]) && O.focused && !last[s].focused && O.ry0 == last[s].ry0 && O.rx1 == last[s].rx1) open = false;
        }
        const NativeEntryMenu& L = last[s];        if (!block_ease(g_gnB[s], open, now, dt) || L.n <= 0 || L.uiW <= 0) { if (!open && g_gnB[s].vis <= 0.0f) g_gnName[s][0] = 0; continue; }
        RowSpec rows[16] = {}; static char bufs[GEN_MENUS][16][48]; int cur = 0; const int n = L.n < 16 ? L.n : 16;
        for (int i = 0; i < n; ++i) {
            rows[i].label = L.label[i][0] ? L.label[i] : auc_label(lastHelp[s][i], bufs[s][i], sizeof(bufs[s][i]));
            rows[i].icon = IC_NONE; rows[i].off = L.state[i] == 5;
            if (L.entry[i] == L.cursor) cur = i + 1;
            if (!L.label[i][0]) row_image(f.dev, L, i, rows[i]);   // the client's image, or a known name in our type
        }
        // a map marker's menu : entry 2 places the marker or removes it -- the client draws keytops3 #29 / #35 over it by
        // the marker's state (map-macro-re s.1.5) ; its definition's own label ("Markers") is not what it does
        if (!strcmp(L.name, "mapv2") && n >= 2 && native_map().v2Used >= 0) {
            const bool used = native_map().v2Used == 1;
            rows[1].label = used ? gtr("Remove", "Retirer") : gtr("Mark", "Placer"); rows[1].ltex = 0;   // the definition's image ("Markers") off
            const int cl = native_client_lang(), ul = ui_config().lang;
            { static int said = 0; const bool img = client_labels_ok() && label_img(f.dev, 2, (unsigned short)((used ? 35 : 29) + 1), rows[1]);
              if (said < 4) { ++said; windower::debug::log("NATIVEUI map marker menu : entry 2 = %s (%s, ui lang %d client %d)", used ? "remove" : "mark", img ? "the client's image" : "text", ul, cl); } }
        }
        float bw, bh; block_size(f, k, rows, n, bw, bh);
        const float sx = f.screenW / (float)L.uiW, sy = f.screenH / (float)L.uiH;
        float bx = snap((float)L.rx0 * sx), by = snap((float)L.ry0 * sy);
        if (L.ry1 > L.ry0 && L.ry0 * 2 > L.uiH) { by = snap((float)L.ry1 * sy - bh); float cx, cy; if (place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, cx, cy)) { bx = cx; by = cy; } }
        if (L.rx0 * 2 > L.uiW) bx = snap((float)L.rx1 * sx - bw);       // a right-side menu : its right edge where the client's is
        // MacroPalette : the book list opens IN PLACE of mcrmenu (not drawn under it) ; the book's options hang beside OUR
        // list, on its row (the client places them beside its own, narrower list -- they covered ours, 2026-11-25)
        if (!strcmp(L.name, "mcrmenu") && (native_macro_books().open || native_equip_sets().open)) continue;
        // a menu the client covers with its sub-menu AT THE SAME PLACE (commenu under flistmai, 2026-11-26 : the two texts
        // showed through each other) : it steps back while the one over it has the hand, as the main menu does
        { bool covered = false;
          for (int j = 0; j < GEN_MENUS && !covered; ++j) { if (j == s || !g_gnName[j][0] || L.focused) continue;
              bool openJ = false; for (int q = 0; q < G0.n; ++q) if (!strcmp(G0.m[q].name, g_gnName[j])) openJ = true;
              const NativeEntryMenu& J = last[j];
              if (openJ && J.rx0 <= L.rx0 + 2 && J.ry0 <= L.ry0 + 2 && J.rx1 >= L.rx1 - 2 && J.ry1 >= L.ry1 - 2
                  && (J.focused || (J.rx1 - J.rx0) * (J.ry1 - J.ry0) > (L.rx1 - L.rx0) * (L.ry1 - L.ry0))) covered = true; }   // the one over it : it has the hand, or it is the bigger
          if (covered) continue; }
        if (!strcmp(L.name, "mcresmn") && g_esAt[2] > 0.0f) { bx = snap(g_esAt[0] - snap(3.0f * S) - bw); by = snap(g_esAt[1]); }
        // a sub-menu the client stacks OVER its main menu (Set Bazaar's Set prices / Comment, 2026-11-26) : beside ours, on its
        // cursor row -- our main menu is wider than the client's, its sub-menus' places were made for the client's
        if (mmUp && bx < g_mmAt[2] && bx + bw > g_mmAt[0] && by < g_mmAt[3] && by + bh > g_mmAt[1]) { bx = snap(g_mmAt[0] - snap(3.0f * S) - bw); by = snap(g_mmAt[4]); }
        if (!strcmp(L.name, "mapv2") && g_mlAt[2] > 0.0f) { bx = snap(g_mlAt[0] - snap(3.0f * S) - bw); by = snap(g_mlAt[1]); }
        if (!strcmp(L.name, "mcrselop") && g_mbkAt[2] > 0.0f) { bx = snap(g_mbkAt[0] - snap(3.0f * S) - bw); by = snap(g_mbkAt[1]); }
        if ((!strcmp(L.name, "mcrbedit") || !strcmp(L.name, "mcrledit")) && !L.focused) continue;   // opened WITH the palette / the macro, idle : shown only when called (the option key)
        if (!strcmp(L.name, "mcrbedit") && g_medAt[0][2] > 0.0f) { bx = snap(g_medAt[0][0] + snap(3.0f * S)); by = snap(g_medAt[0][1]); }
        if (!strcmp(L.name, "mcrledit") && g_medAt[1][2] > 0.0f) { bx = snap(g_medAt[1][0] + snap(3.0f * S)); by = snap(g_medAt[1][1]); }
        if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
        if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
        const int jm = menu_place(f, __LINE__ * 16 + s, bx, by, bw, bh);
        const float tO = ease_out(((float)(now - g_gnB[s].openMs) / 1000.0f) / 0.07f);
        by = snap(by + (1.0f - tO) * 3.0f * S);
        const float A = g_gnB[s].vis * tO * (L.focused || !open ? 1.0f : 0.62f);
        if (A <= 0.0f) continue;
        g_frameJoin = jm;
        const int row = block_draw(f, k, g_gnB[s], rows, n, cur, L.focused, bx, by, bw, bh, A, dt);
        if (!strcmp(L.name, "map0") && open) { g_m0At[0] = bx; g_m0At[1] = by; g_m0At[2] = 1.0f; }
        if (!strcmp(L.name, "flistmai") && open) { g_flmAt[0] = bx; g_flmAt[1] = by; g_flmAt[2] = 1.0f; }   // its TOP : the client opens olstat level with it (y 48)
        if (open && L.focused) {
            hit_extend(16, by + bh, f.screenH);
            if (g_hit[16][2] <= 0.0f) { g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH; }
            const int ent = (row >= 1 && row <= n) ? L.entry[row - 1] : 0;
            static float mv[4][2]; const bool moved = mouse_moved(f.mouse, mv[s & 3]);
            if (ent && moved && row != g_gnB[s].hoverRow && ent != L.cursor && L.state[row - 1] != 5) native_gen_hover(L.name, ent);
            g_gnB[s].hoverRow = row;
            if (ent && L.state[row - 1] != 5 && f.mouse && f.mouse->clicked) native_gen_pick(L.name, ent);
        } else g_gnB[s].hoverRow = 0;
    }
}
// the generic engine's LIST : an item list (icon, name, count, price) when it holds items, else a text list ; the
// title the client's top bar shows ; the item card above the chat
namespace { Block g_glB; unsigned g_glMs = 0; }
void gen_list_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_glB.vis = 0.0f; g_glB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_glMs ? (float)(now - g_glMs) / 1000.0f : 0.0f; g_glMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeGenMenus& G0 = native_gen_menus();
    static NativeGenMenus last; static char title[0xCC];
    if (G0.list) { last = G0; const NativeTopBar& tb = native_topbar(); if (tb.title.text[0]) lstrcpynA(title, tb.title.text, sizeof(title));
                   if (!strcmp(G0.listName, "msglist")) lstrcpynA(title, gtr("Messages", "Messages"), sizeof(title)); }   // its top bar has no title
    if (!block_ease(g_glB, G0.list, now, dt) || last.uiW <= 0 || last.lvis <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, headH = snap(18.0f * S), tz = k.tz, rowH = snap(k.tz * 1.75f);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    const float tO = ease_out(((float)(now - g_glB.openMs) / 1000.0f) / 0.08f), A = g_glB.vis * tO * (last.listFocused || !G0.list ? 1.0f : 0.8f);
    if (A <= 0.0f) return;
    unsigned iid = 0;
    if (last.anyItem) {                                                // an ITEM list : the items box (icon, name, count, price)
        NativeItemRow rows[16]; memset(rows, 0, sizeof(rows));
        for (int i = 0; i < last.lvis; ++i) { rows[i].itemId = last.lrow[i].item; rows[i].itemCount = last.lrow[i].count > 0 ? last.lrow[i].count : 0; rows[i].itemCol = last.lrow[i].col ? last.lrow[i].col : 0x80808080u;
            rows[i].hasPrice = last.anyPrice; rows[i].price = last.lrow[i].price >= 0 ? last.lrow[i].price : -2; }
        ItemsBox IL = { rows, last.ln, last.ltop, last.lvis, last.lcursor, 0, last.listFocused, G0.list, title[0] ? title : "", 0, false, last.anyPrice, 0, 0 };
        const float lw = keep_width(g_glB, items_box_width(f, k, IL)), lh = snap(pad + headH + 6.0f * S + (float)last.lvis * rowH + pad);
        float lx = snap((float)last.lx0 * sx), ly = snap((float)last.ly0 * sy);
        if (lx + lw > f.screenW - 4.0f) lx = snap(f.screenW - 4.0f - lw); if (lx < 4.0f) lx = 4.0f;
        if (ly + lh > f.screenH - 4.0f) ly = snap(f.screenH - 4.0f - lh); if (ly < 4.0f) ly = 4.0f;
        const int jl = menu_place(f, __LINE__, lx, ly, lw, lh); g_frameJoin = jl;
        const unsigned r = items_box_draw(f, k, g_glB, IL, last.listName, lx, snap(ly + (1.0f - tO) * 4.0f * S), lw, lh, A, dt, g_hit[17]);
        const int c = last.lcursor - last.ltop; iid = r ? r : (c >= 0 && c < last.lvis ? last.lrow[c].item : 0);
    } else {                                                           // a TEXT list : one line per row, a number on the right
        RowSpec rows[16] = {}; static char nb[16][24]; int cur = 0; const int n = last.ln - last.ltop < last.lvis ? last.ln - last.ltop : last.lvis;
        for (int i = 0; i < n; ++i) {
            rows[i].label = last.lrow[i].text[0] ? last.lrow[i].text : "-"; rows[i].icon = IC_NONE;
            if (!strcmp(last.listName, "msglist") && last.ltop + i == 0 && !last.lrow[i].text[0]) {   // PlayOnline messages : row 0 = the column titles
                rows[i].label = last.ln <= 1 ? gtr("No messages", "Aucun message") : gtr("From  /  To  /  Type  /  Date", "De  /  \xC3\x80""  /  Type  /  Date"); rows[i].off = true; rows[i].center = last.ln <= 1; }
            {   const unsigned c = last.lrow[i].col;                     // the client's row colour (grids-re s.1) : its meaning, in our palette
                if (c == 0x80509050u) rows[i].tint = 0xFF9CE27Au;           // set / equipped : green
                else if (c == 0x80909040u) rows[i].tint = 0xFFFFDA8Au;      // a command row : gold
                else if (c == 0x80404040u) rows[i].off = true;              // refused : grey
                else if (c == 0x80804020u) rows[i].mark = true; }          // picked as the swap source : the gold rim
            if (last.lrow[i].price >= 0) { price_text(nb[i], last.lrow[i].price); strcat(nb[i], " G"); rows[i].extra = nb[i]; }
            else if (last.lrow[i].count >= 0) { sprintf(nb[i], "%d", last.lrow[i].count); rows[i].extra = nb[i]; }
            if (last.ltop + i == last.lcursor) cur = i + 1;
        }
        float bw, bh; block_size(f, k, rows, n, bw, bh);
        float bx = snap((float)last.lx0 * sx), by = snap((float)last.ly0 * sy);
        if (last.ly0 * 2 > last.uiH) { float cx, cy; if (place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, cx, cy)) { bx = cx; by = cy; } }
        if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
        if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
        const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
        const int row = block_draw(f, k, g_glB, rows, n, cur, last.listFocused, bx, snap(by + (1.0f - tO) * 3.0f * S), bw, bh, A, dt);
        if (G0.list && last.listFocused) {
            g_hit[17][0] = bx / f.screenW; g_hit[17][1] = by / f.screenH; g_hit[17][2] = bw / f.screenW; g_hit[17][3] = bh / f.screenH;
            if (row >= 1 && row <= n && row != g_glB.hoverRow && last.ltop + row - 1 != last.lcursor) native_textlist_hover(last.listName, last.ltop + row - 1);
            g_glB.hoverRow = row;
            if (row >= 1 && row <= n && f.mouse && f.mouse->clicked) native_textlist_pick(last.listName, last.ltop + row - 1);
        } else g_glB.hoverRow = 0;
        (void)tz;
    }
    if (iid && G0.list && !native_dialog().open) card_on_chat(f, k, iid, tO, A);
}
// ======== MacroPalette -> Edit Macro : the BOOK LIST (mcrselec) -- 20 books a page, the one in use in gold, a row being
// renamed shows what is typed ; a header band "Macro Books  < 1 / 2 >" like the main menu's. The client keeps the keys ;
// the mouse hovers / picks a row, a click on an arrow turns the page (its entries 21 / 22). ========
namespace { Block g_mbkB; unsigned g_mbkMs = 0; }
void macro_books_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    g_hit[20][2] = 0.0f; g_mbkAt[2] = 0.0f;
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_mbkB.vis = 0.0f; g_mbkB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_mbkMs ? (float)(now - g_mbkMs) / 1000.0f : 0.0f; g_mbkMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeMacroBooks& B0 = native_macro_books();
    static NativeMacroBooks last;
    if (B0.open) last = B0;
    const bool editing = native_macro_edit().pal || native_macro_edit().ed;   // the editor opens in its place
    if (!block_ease(g_mbkB, B0.open && !editing, now, dt) || last.uiW <= 0 || last.uiH <= 0) return;
    const Metrics k = metrics(f), kN = no_icons(k);
    const float S = k.S;
    RowSpec rows[20]; static char lab[20][24], num[20][8]; int cur = 0;
    for (int i = 0; i < 20; ++i) {
        const int book = last.page * 20 + i;
        if (last.renaming == i + 1) { _snprintf(lab[i], sizeof(lab[i]), "%s%s", last.rename, (now / 500) % 2 ? "_" : " "); lab[i][23] = 0; rows[i].tint = 0xFFFFFFFFu; }
        else { lstrcpynA(lab[i], last.title[i][0] ? last.title[i] : "-", sizeof(lab[i])); if (book == last.current) rows[i].tint = 0xFFFFDA8Au; }
        sprintf(num[i], "%d", book + 1);
        rows[i].label = lab[i]; rows[i].icon = IC_NONE; rows[i].sub = false; rows[i].off = false; rows[i].extra = num[i];
        if (last.cursor == i + 1) cur = i + 1;
    }
    float bw = 0.0f, bh = 0.0f; block_size(f, kN, rows, 20, bw, bh);
    const float tzH = k.tz * 0.92f, headH = snap(k.capH + k.gap);
    const char* title = gtr("Macro Books", "Livres de macros");
    char pg[16]; sprintf(pg, "%d / 2", last.page + 1);
    {   const float need = snap(k.gutter + f.font->measure(title, tzH) + 14.0f * S + f.font->measure("2 / 2", tzH) + 18.0f * S + k.pad) + 2.0f * k.bi;
        if (need > bw) bw = need; }
    bw = keep_width(g_mbkB, bw); bh = snap(bh + headH); g_mbkB.inTop = headH;
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = (last.rx0 * 2 > last.uiW) ? snap((float)last.rx1 * sx - bw) : snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    const float tO = ease_out(((float)(now - g_mbkB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_mbkB.vis * tO * (last.focused || !B0.open ? 1.0f : 0.62f);
    if (A <= 0.0f) return;
    const int row = block_draw(f, kN, g_mbkB, rows, 20, cur, last.focused, bx, by, bw, bh, A, dt);
    g_mbkAt[0] = bx; g_mbkAt[1] = g_mbkB.rowY0 + (float)((last.cursor >= 1 && last.cursor <= 20 ? last.cursor : 1) - 1) * g_mbkB.rowStep; g_mbkAt[2] = B0.open ? 1.0f : 0.0f;
    // the header : the title, the page between its two arrows (the client's entries 21 / 22)
    const u32 dev = f.dev;
    const float hy = by + k.bi + k.pad, hc = snap(hy + (headH - k.gap) * 0.5f);
    rrect(dev, bx + k.bi + k.gutter, snap(hy + headH - k.gap * 0.5f - 1.0f), bw - 2.0f * k.bi - k.gutter - k.pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    const float pw = f.font->measure(pg, tzH), ar = 3.0f * S;
    const float rx = snap(bx + bw - k.bi - k.pad - 4.0f * S), lx = snap(rx - 2.0f * ar - 6.0f * S - pw - 6.0f * S);
    const u32 ac = with_alpha(0xC0FFDA8Au, A);
    tri(dev, rx, hc, rx - 2.0f * ar, hc - ar * 1.2f, rx - 2.0f * ar, hc + ar * 1.2f, ac);
    tri(dev, lx, hc, lx + 2.0f * ar, hc - ar * 1.2f, lx + 2.0f * ar, hc + ar * 1.2f, ac);
    Font* fo = f.font;
    fo->begin(dev);
    fo->draw_lc(dev, snap(bx + k.bi + k.gutter + k.capPadL * 0.5f), hc, title, tzH, with_alpha(0xFFE8D9B0u, A), with_alpha(0xC8000000u, A), k.ow);
    fo->draw_lc(dev, snap(lx + 2.0f * ar + 6.0f * S), hc, pg, tzH, with_alpha(0xFFC9D3E0u, A), with_alpha(0xC8000000u, A), k.ow);
    if (B0.open && last.focused && !last.renaming) {
        g_hit[20][0] = bx / f.screenW; g_hit[20][1] = by / f.screenH; g_hit[20][2] = bw / f.screenW; g_hit[20][3] = bh / f.screenH;
        if (row >= 1 && row <= 20 && row != g_mbkB.hoverRow && row != last.cursor) native_macro_books_hover(row);
        g_mbkB.hoverRow = row;
        if (f.mouse && f.mouse->clicked) {
            if (row >= 1 && row <= 20) native_macro_books_pick(row);
            else {                                                 // the header's arrows : 6 px around each
                const float mx = f.mouse->x, my = f.mouse->y;
                if (fabsf(my - hc) < 8.0f * S) {
                    if (fabsf(mx - (lx + ar)) < 8.0f * S) native_macro_books_pick(21);
                    else if (fabsf(mx - (rx - ar)) < 8.0f * S) native_macro_books_pick(22);
                }
            }
        }
    } else g_mbkB.hoverRow = 0;
}
// ======== Config -> the chat filters (cfilter) / the battle effects (fxfilter) : 14 rows, each a label and its badge (the
// client's : OFF / ON / Hold). The client keeps the keys ; the mouse hovers a row, a click toggles it (the client's validate). ========
namespace { Block g_cfB; unsigned g_cfMs = 0; }
void cfg_filter_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_cfB.vis = 0.0f; g_cfB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_cfMs ? (float)(now - g_cfMs) / 1000.0f : 0.0f; g_cfMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeCfgFilter& F0 = native_cfg_filter();
    static NativeCfgFilter last;
    if (F0.open) last = F0;
    if (!block_ease(g_cfB, F0.open, now, dt) || last.uiW <= 0 || last.n <= 0) return;
    const Metrics k = metrics(f), kN = no_icons(k);
    const float S = k.S;
    static const char* const BADGE[3] = { "OFF", "ON", "Hold" };
    RowSpec rows[14]; int cur = 0;
    for (int i = 0; i < last.n; ++i) {
        rows[i].label = last.label[i]; rows[i].icon = IC_NONE; rows[i].sub = false; rows[i].off = false; rows[i].extra = BADGE[last.state[i] < 3 ? last.state[i] : 0];
        rows[i].tint = last.state[i] == 1 ? 0xFF9CC8FFu : last.state[i] == 2 ? 0xFF9CE27Au : 0;
        if (last.cursor == i + 1) cur = i + 1;
    }
    float bw = 0.0f, bh = 0.0f; block_size(f, kN, rows, last.n, bw, bh);
    const float tzH = k.tz * 0.92f, headH = snap(k.capH + k.gap);
    const char* title = !strcmp(last.name, "fxfilter") ? gtr("Battle Effects", "Effets de combat") : gtr("Chat Filters", "Filtres du chat");
    char pg[24]; sprintf(pg, "%d-%d / %d", last.top + 1, last.top + last.n, last.count);
    {   const float need = snap(k.gutter + f.font->measure(title, tzH) + 14.0f * S + f.font->measure(pg, tzH) + k.pad) + 2.0f * k.bi;
        if (need > bw) bw = need; }
    bw = keep_width(g_cfB, bw); bh = snap(bh + headH); g_cfB.inTop = headH;
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    const float tO = ease_out(((float)(now - g_cfB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_cfB.vis * tO * (last.focused || !F0.open ? 1.0f : 0.62f);
    if (A <= 0.0f) return;
    const int row = block_draw(f, kN, g_cfB, rows, last.n, cur, last.focused, bx, by, bw, bh, A, dt);
    const u32 dev = f.dev;
    const float hy = by + k.bi + k.pad, hc = snap(hy + (headH - k.gap) * 0.5f);
    rrect(dev, bx + k.bi + k.gutter, snap(hy + headH - k.gap * 0.5f - 1.0f), bw - 2.0f * k.bi - k.gutter - k.pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    Font* fo = f.font;
    fo->begin(dev);
    fo->draw_lc(dev, snap(bx + k.bi + k.gutter + k.capPadL * 0.5f), hc, title, tzH, with_alpha(0xFFE8D9B0u, A), with_alpha(0xC8000000u, A), k.ow);
    fo->draw_lc(dev, snap(bx + bw - k.bi - k.pad - fo->measure(pg, tzH)), hc, pg, tzH, with_alpha(0xFFC9D3E0u, A), with_alpha(0xC8000000u, A), k.ow);
    if (F0.open && last.focused) {
        if (row >= 1 && row <= last.n && row != g_cfB.hoverRow && row != last.cursor) native_cfg_filter_hover(row);
        g_cfB.hoverRow = row;
        if (f.mouse && f.mouse->clicked && row >= 1 && row <= last.n) native_cfg_filter_pick(row);
    } else g_cfB.hoverRow = 0;
}
// ======== MacroPalette -> Edit Equip. Set : the SET LIST (mcres20) -- 20 sets a page (10 pages), each with its count of
// pieces ; a row renamed shows what is typed. The client keeps the keys ; the mouse hovers / picks a row. ========
namespace { Block g_esB; unsigned g_esMs = 0; }
void equip_sets_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    g_esAt[2] = 0.0f;
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_esB.vis = 0.0f; g_esB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_esMs ? (float)(now - g_esMs) / 1000.0f : 0.0f; g_esMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeEquipSets& E0 = native_equip_sets();
    static NativeEquipSets last;
    if (E0.open) last = E0;
    const bool editing = native_ui_window_open("mcresed");               // the set's grid opens in its place
    if (!block_ease(g_esB, E0.open && !editing, now, dt) || last.uiW <= 0 || last.uiH <= 0) return;
    const Metrics k = metrics(f), kN = no_icons(k);
    const float S = k.S;
    RowSpec rows[20]; static char lab[20][24], num[20][12]; int cur = 0;
    for (int i = 0; i < 20; ++i) {
        int pieces = 0; for (int s = 0; s < 16; ++s) if (last.item[i][s]) ++pieces;
        if (last.renaming == i + 1) { _snprintf(lab[i], sizeof(lab[i]), "%s%s", last.rename, (now / 500) % 2 ? "_" : " "); lab[i][23] = 0; rows[i].tint = 0xFFFFFFFFu; }
        else lstrcpynA(lab[i], last.name[i][0] ? last.name[i] : "-", sizeof(lab[i]));
        if (pieces) sprintf(num[i], "%d", pieces); else num[i][0] = 0;
        rows[i].label = lab[i]; rows[i].icon = IC_NONE; rows[i].sub = false; rows[i].off = !pieces && last.renaming != i + 1; rows[i].extra = num[i][0] ? num[i] : 0;
        if (last.cursor == i + 1) cur = i + 1;
    }
    float bw = 0.0f, bh = 0.0f; block_size(f, kN, rows, 20, bw, bh);
    const float tzH = k.tz * 0.92f, headH = snap(k.capH + k.gap);
    const char* title = gtr("Equipment Sets", "Sets d'equipement");
    char pg[16]; sprintf(pg, "%d / 10", last.page + 1);
    {   const float need = snap(k.gutter + f.font->measure(title, tzH) + 14.0f * S + f.font->measure("10 / 10", tzH) + 18.0f * S + k.pad) + 2.0f * k.bi;
        if (need > bw) bw = need; }
    bw = keep_width(g_esB, bw); bh = snap(bh + headH); g_esB.inTop = headH;
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = (last.rx0 * 2 > last.uiW) ? snap((float)last.rx1 * sx - bw) : snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    const float tO = ease_out(((float)(now - g_esB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_esB.vis * tO * (last.focused || !E0.open ? 1.0f : 0.62f);
    if (A <= 0.0f) return;
    const int row = block_draw(f, kN, g_esB, rows, 20, cur, last.focused, bx, by, bw, bh, A, dt);
    g_esAt[0] = bx; g_esAt[1] = g_esB.rowY0 + (float)((last.cursor >= 1 && last.cursor <= 20 ? last.cursor : 1) - 1) * g_esB.rowStep; g_esAt[2] = E0.open ? 1.0f : 0.0f;
    const u32 dev = f.dev;
    const float hy = by + k.bi + k.pad, hc = snap(hy + (headH - k.gap) * 0.5f);
    rrect(dev, bx + k.bi + k.gutter, snap(hy + headH - k.gap * 0.5f - 1.0f), bw - 2.0f * k.bi - k.gutter - k.pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    const float pw = f.font->measure(pg, tzH), ar = 3.0f * S;
    const float rx = snap(bx + bw - k.bi - k.pad - 4.0f * S), lx = snap(rx - 2.0f * ar - 6.0f * S - pw - 6.0f * S);
    const u32 ac = with_alpha(0xC0FFDA8Au, A);
    tri(dev, rx, hc, rx - 2.0f * ar, hc - ar * 1.2f, rx - 2.0f * ar, hc + ar * 1.2f, ac);
    tri(dev, lx, hc, lx + 2.0f * ar, hc - ar * 1.2f, lx + 2.0f * ar, hc + ar * 1.2f, ac);
    Font* fo = f.font;
    fo->begin(dev);
    fo->draw_lc(dev, snap(bx + k.bi + k.gutter + k.capPadL * 0.5f), hc, title, tzH, with_alpha(0xFFE8D9B0u, A), with_alpha(0xC8000000u, A), k.ow);
    fo->draw_lc(dev, snap(lx + 2.0f * ar + 6.0f * S), hc, pg, tzH, with_alpha(0xFFC9D3E0u, A), with_alpha(0xC8000000u, A), k.ow);
    if (E0.open && last.focused && !last.renaming) {
        if (row >= 1 && row <= 20 && row != g_esB.hoverRow && row != last.cursor) native_equip_sets_hover(row);
        g_esB.hoverRow = row;
        if (f.mouse && f.mouse->clicked && row >= 1 && row <= 20) native_equip_sets_pick(row);
    } else g_esB.hoverRow = 0;
}
// ======== MacroPalette -> a book -> Edit : the PALETTE (mcr1edlo / mcr2edlo : Ctrl and Alt stacked) and ONE MACRO
// (`macro` : its name, its 6 lines). The client keeps the keys (and the typing) ; the mouse hovers / picks a cell, a
// field, the previous / next arrows. ========
namespace { Block g_mpB, g_meB; unsigned g_medMs = 0; }
void macro_edit_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_mpB.vis = g_meB.vis = 0.0f; g_mpB.wasOpen = g_meB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_medMs ? (float)(now - g_medMs) / 1000.0f : 0.0f; g_medMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeMacroEdit& E0 = native_macro_edit();
    g_medAt[0][2] = g_medAt[1][2] = 0.0f;
    static NativeMacroEdit last;
    if (E0.pal || E0.ed) last = E0;
    if (last.uiW <= 0 || last.uiH <= 0) return;
    const Metrics k = metrics(f), kN = no_icons(k);
    const float S = k.S, tz = k.tz, pad = snap(7.0f * S) + k.bi;
    Font* fo = f.font; const u32 dev = f.dev; const u32 sh0 = 0xC8000000u;
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    const MouseState* ms = f.mouse;
    // ---- the palette : a header, then Ctrl 1..0 and Alt 1..0 ----
    if (block_ease(g_mpB, E0.pal, now, dt)) {
        const float tO = ease_out(((float)(now - g_mpB.openMs) / 1000.0f) / 0.08f);
        const float A = g_mpB.vis * tO * (last.palFocused || !E0.pal ? 1.0f : 0.62f);
        if (A > 0.0f) {
            const u32 sh = with_alpha(sh0, A);
            float bw = snap((float)(last.px1 - last.px0) * sx); if (bw < 520.0f * S) bw = snap(520.0f * S);
            const float cellH = snap(k.capH * 1.55f), headH = snap(k.capH + k.gap), lab = snap(34.0f * S), rg = snap(2.0f * S);
            const float bh = snap(pad + headH + cellH + rg + cellH + pad);
            float bx = snap((float)last.px0 * sx), by = snap((float)last.py0 * sy);
            if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
            if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
            by = snap(by + (1.0f - tO) * 3.0f * S);
            draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
            g_medAt[0][0] = bx + bw; g_medAt[0][1] = by; g_medAt[0][2] = E0.pal ? 1.0f : 0.0f;
            char head[64]; _snprintf(head, sizeof(head), "Macro Set %s (#%d)", last.bookTitle, last.set + 1); head[63] = 0;
            fo->begin(dev);
            fo->draw_lc(dev, snap(bx + pad), snap(by + pad + headH * 0.45f), head, tz * 0.92f, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
            const float L = bx + pad + lab, W = bw - 2.0f * pad - lab, cg = snap(2.0f * S), cw = (W - 9.0f * cg) / 10.0f;
            int hovBar = -1, hovCell = 0;
            for (int bar = 0; bar < 2; ++bar) {
                const float cy0 = snap(by + pad + headH + (float)bar * (cellH + rg));
                const bool active = last.row == bar + 1;
                fo->begin(dev);
                fo->draw_lc(dev, snap(bx + pad), snap(cy0 + cellH * 0.5f), bar ? "Alt" : "Ctrl", tz * 0.85f, with_alpha(active ? 0xFFFFDA8Au : 0xFF93A6BEu, A), sh, k.ow);
                for (int i = 0; i < 10; ++i) {
                    const float cx = snap(L + (float)i * (cw + cg)), cwi = snap(L + (float)(i + 1) * (cw + cg) - cg) - cx;
                    const char* nm = last.name[bar * 10 + i];
                    const bool hand = last.hand[bar] == i + 1, empty = !nm[0], lit = hand && active;
                    const float r = snap(6.0f * S);
                    rrect(dev, cx, cy0, cwi, cellH, r, with_alpha(0x80101826u, A * (empty ? 0.7f : 1.0f)), with_alpha(0x80080C14u, A * (empty ? 0.7f : 1.0f)));   // the macro bar's well
                    rrect_stroke(dev, cx, cy0, cwi, cellH, r, with_alpha(empty ? 0x22C8D6EAu : 0x40C8D6EAu, A), 1.0f);
                    if (lit) { rrect_clip_begin(dev, cx, cy0, cwi, cellH, r); party_selframe(dev, cx, cy0, cwi, cellH, f.t, A, 0); rrect_clip_end(dev); }
                    if (hand) rrect_stroke(dev, cx, cy0, cwi, cellH, r, with_alpha(lit ? 0xC8FFDA8Au : 0x50FFDA8Au, A), 1.0f);
                    char key[4]; _snprintf(key, sizeof(key), "%d", (i + 1) % 10); key[3] = 0;
                    fo->begin(dev);
                    fo->draw_lc(dev, snap(cx + 4.0f * S), snap(cy0 + 7.0f * S), key, tz * 0.72f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
                    if (!empty) {
                        char cut[32]; const char* s = fit_text(fo, nm, tz, cwi - 8.0f * S, cut, sizeof(cut));
                        fo->draw_lc(dev, snap(cx + (cwi - fo->measure(s, tz)) * 0.5f), snap(cy0 + cellH * 0.58f), s, tz, with_alpha(lit ? 0xFFFFFFFFu : 0xFFE4EAF2u, A), sh, k.ow);
                    }
                    if (ms && ms->x >= cx && ms->x < cx + cwi && ms->y >= cy0 && ms->y < cy0 + cellH) { hovBar = bar; hovCell = i + 1; }
                }
            }
            if (E0.pal && last.palFocused) {
                static int lastHov = 0;
                const int key = hovBar >= 0 ? hovBar * 16 + hovCell : 0;
                if (key && key != lastHov && !(hovBar == last.row - 1 && hovCell == last.hand[hovBar])) native_macro_edit_hover(hovBar, hovCell);
                lastHov = key;
                if (key && ms && ms->clicked) native_macro_edit_pick(hovBar, hovCell);
            }
        }
    }
    // ---- one macro : "< Ctrl 1 >", its name, its 6 lines ----
    if (block_ease(g_meB, E0.ed, now, dt)) {
        RowSpec rows[7]; static char lab[7][136]; static const char* const NUM[7] = { "Name", "1", "2", "3", "4", "5", "6" };
        int cur = 0;
        for (int i = 0; i < 7; ++i) {
            const char* src = i == 0 ? last.ename : last.line[i - 1];
            const bool typing = last.typing == i + 3;
            _snprintf(lab[i], sizeof(lab[i]), "%s%s", src[0] || typing ? src : "", typing ? ((now / 500) % 2 ? "_" : " ") : ""); lab[i][135] = 0;
            rows[i].label = lab[i]; rows[i].icon = IC_NONE; rows[i].sub = false; rows[i].off = false; rows[i].extra = NUM[i];
            if (typing) rows[i].tint = 0xFFFFFFFFu; else if (i == 0) rows[i].tint = 0xFFFFDA8Au;
            if (last.cursor == i + 3) cur = i + 1;
        }
        float bw = 0.0f, bh = 0.0f; block_size(f, kN, rows, 7, bw, bh);
        const float minW = snap(420.0f * S); if (bw < minW) bw = minW;
        const float headH = snap(k.capH + k.gap), tzH = tz * 0.92f;
        bw = keep_width(g_meB, bw); bh = snap(bh + headH); g_meB.inTop = headH;
        float bx = snap((float)last.ex0 * sx), by = snap((float)last.ey0 * sy);
        if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
        if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
        const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
        const float tO = ease_out(((float)(now - g_meB.openMs) / 1000.0f) / 0.08f);
        by = snap(by + (1.0f - tO) * 4.0f * S);
        const float A = g_meB.vis * tO * (last.edFocused || !E0.ed ? 1.0f : 0.62f);
        if (A > 0.0f) {
            const int row = block_draw(f, kN, g_meB, rows, 7, cur, last.edFocused, bx, by, bw, bh, A, dt);
            g_medAt[1][0] = bx + bw; g_medAt[1][1] = by; g_medAt[1][2] = E0.ed ? 1.0f : 0.0f;
            const float hy = by + k.bi + k.pad, hc = snap(hy + (headH - k.gap) * 0.5f);
            rrect(dev, bx + k.bi + k.gutter, snap(hy + headH - k.gap * 0.5f - 1.0f), bw - 2.0f * k.bi - k.gutter - k.pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
            char ttl[16]; _snprintf(ttl, sizeof(ttl), "%s %d", last.k >= 10 ? "Alt" : "Ctrl", (last.k % 10 + 1) % 10); ttl[15] = 0;
            const float tw = fo->measure(ttl, tzH), ar = 3.5f * S, cx = snap(bx + bw * 0.5f);
            const float lx = snap(cx - tw * 0.5f - 10.0f * S), rx = snap(cx + tw * 0.5f + 10.0f * S);
            const u32 acL = with_alpha(last.cursor == 1 ? 0xFFFFFFFFu : 0xC0FFDA8Au, A), acR = with_alpha(last.cursor == 2 ? 0xFFFFFFFFu : 0xC0FFDA8Au, A);
            tri(dev, lx - 2.0f * ar, hc, lx, hc - ar * 1.2f, lx, hc + ar * 1.2f, acL);
            tri(dev, rx + 2.0f * ar, hc, rx, hc - ar * 1.2f, rx, hc + ar * 1.2f, acR);
            fo->begin(dev);
            fo->draw_lc(dev, snap(cx - tw * 0.5f), hc, ttl, tzH, with_alpha(0xFFE8D9B0u, A), with_alpha(sh0, A), k.ow);
            if (E0.ed && last.edFocused && !last.typing) {
                if (row >= 1 && row <= 7 && row != g_meB.hoverRow && row + 2 != last.cursor) native_macro_edit_hover(2, row + 2);
                g_meB.hoverRow = row;
                if (ms && ms->clicked) {
                    if (row >= 1 && row <= 7) native_macro_edit_pick(2, row + 2);
                    else if (fabsf(ms->y - hc) < 9.0f * S) {
                        if (fabsf(ms->x - (lx - ar)) < 9.0f * S) native_macro_edit_pick(2, 1);
                        else if (fabsf(ms->x - (rx + ar)) < 9.0f * S) native_macro_edit_pick(2, 2);
                    }
                }
            } else g_meB.hoverRow = 0;
        }
    }
}
// the generic engine's GRID (Config's screens) : the client's layout -- our box at its rect, the frame's static texts
// (its sprite's letters, where the client puts them), each entry a capsule at its rect with its own letters ; the cursor
// gold, a grey entry dimmed. The client keeps the keys ; the mouse hovers / picks an entry.
namespace { Block g_ggB; unsigned g_ggMs = 0; }
void gen_grid_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_ggB.vis = 0.0f; g_ggB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_ggMs ? (float)(now - g_ggMs) / 1000.0f : 0.0f; g_ggMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeGenMenus& G0 = native_gen_menus();
    static NativeGenMenus last; static char title[0xCC];
    if (G0.grid) { last = G0; const NativeTopBar& tb = native_topbar(); if (tb.title.text[0]) lstrcpynA(title, tb.title.text, sizeof(title)); }
    if (!block_ease(g_ggB, G0.grid, now, dt) || last.gm.uiW <= 0) return;
    const NativeEntryMenu& M = last.gm;
    const Metrics k = metrics(f); const float S = k.S; const u32 dev = f.dev; Font* fo = f.font;
    const float sx = f.screenW / (float)M.uiW, sy = f.screenH / (float)M.uiH;
    const float tO = ease_out(((float)(now - g_ggB.openMs) / 1000.0f) / 0.08f), A = g_ggB.vis * tO;
    if (A <= 0.0f) return;
    float bx = snap((float)M.rx0 * sx), by = snap((float)M.ry0 * sy), bw = snap((float)(M.rx1 - M.rx0) * sx), bh = snap((float)(M.ry1 - M.ry0) * sy);
    if (bw < 40.0f || bh < 20.0f) return;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    by = snap(by + (1.0f - tO) * 4.0f * S);
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    // the frame's static texts : its sprite's letters at their place (sprite origin = the window's)
    unsigned fspr = 0;
    if (menu_window_frame(M.name, fspr) && img_has_captions(1, (unsigned short)fspr)) {   // its captions, in OUR type, at their places
        const MenuLabel* ML = menu_label("menu    windowps", (unsigned short)fspr);
        const int ox = ML ? ML->ox : 0, oy = ML ? ML->oy : 0;
        fo->begin(dev);
        bool first = true;
        for (const ImgText& t : IMG_TEXT) if (t.sheet == 1 && t.id == fspr && t.x >= 0) {
            const float tx = snap(bx + (float)(ox + t.x) * sx), ty = snap(by + ((float)(oy + t.y) + (float)t.h * 0.5f) * sy);
            // no larger than the client's letters at that place : the rows keep the client's spacing (Gab 2026-11-27 :
            // Misc. "trop charge", the captions ran into each other)
            const float ctz = fminf(k.tz, snap((float)t.h * sy * 1.30f));
            fo->draw_lc(dev, tx, ty, gtr(t.en, t.fr), ctz, with_alpha(first ? 0xFFE8D9B0u : 0xFFC9D3E0u, A), with_alpha(0xC8000000u, A), k.ow);
            first = false;
        }
        cs(dev);
    } else if (menu_window_frame(M.name, fspr)) { RowSpec fr; if (label_img(dev, 1, (unsigned short)(fspr + 1), fr)) {
        const float x = snap(bx + (float)g_lblOx * sx), y = snap(by + (float)g_lblOy * sy), w = snap(fr.lw * sx), h = snap(fr.lh * sy);
        dTexQuadState(dev, fr.ltex);
        tquad(dev, x + 1.0f * S, y + 1.0f * S, w, h, 0.0f, fr.lu1, 0.0f, fr.lv1, with_alpha(0xC8000000u, A), with_alpha(0xC8000000u, A));
        tquad(dev, x, y, w, h, 0.0f, fr.lu1, 0.0f, fr.lv1, with_alpha(0xFFE8D9B0u, A), with_alpha(0xFFE8D9B0u, A));
        dSetTex(dev, 0, 0); cs(dev); } }
    // the entries
    const MouseState* ms = f.mouse; int ment = 0;
    for (int i = 0; i < M.n && i < 32; ++i) {
        const float x = snap(bx + (float)last.gx[i] * sx), y = snap(by + (float)last.gy[i] * sy), w = snap((float)last.gw[i] * sx), h = snap((float)last.gh[i] * sy);
        if (w < 6.0f || h < 4.0f) continue;
        const bool on = M.entry[i] == M.cursor && last.gridFocused, off = M.state[i] == 5;
        const bool slider = last.gfrac[i] >= 0.0f, chosen = last.gchosen[i] == 1, other = last.gchosen[i] == 0;
        const float a = A * (off ? 0.5f : 1.0f), r = h * 0.5f;
        if (slider) {                                                    // a slider : the track, its fill (value / range), the value
            rrect(dev, x, y, w, h, r, with_alpha(0x70101826u, a), with_alpha(0x70080C14u, a));
            const float fw = snap((w - 4.0f * S) * last.gfrac[i]);
            if (fw > 1.0f) rrect(dev, x + 2.0f * S, y + 2.0f * S, fw, h - 4.0f * S, (h - 4.0f * S) * 0.5f, with_alpha(on ? 0xE0FFDA8Au : 0xB0C8A860u, a), with_alpha(on ? 0xC0E8B860u : 0x90A88848u, a));
            rrect_stroke(dev, x, y, w, h, r, with_alpha(on ? 0xE0FFDA8Au : 0x38C8D6EAu, a), on ? 1.5f * S : 1.0f);
            char t[16]; if (last.gvalText[i][0]) lstrcpynA(t, last.gvalText[i], sizeof(t)); else sprintf(t, "%d", last.gval[i]);
            // the value INSIDE the track, at its right (after it, it ran into the client's "Max" caption -- 2026-11-27)
            fo->begin(dev); fo->draw_lc(dev, snap(x + w - 6.0f * S - fo->measure(t, k.tz * 0.85f)), snap(y + h * 0.5f), t, k.tz * 0.85f, with_alpha(on ? 0xFFFFFFFFu : 0xFFE4EAF2u, a), with_alpha(0xE0000000u, a), k.ow);
            if (ms && ms->focused && ms->x >= x && ms->x < x + w && ms->y >= y && ms->y < y + h) ment = M.entry[i];
            continue;
        }
        rrect(dev, x, y, w, h, r, with_alpha(on ? 0x50FFDA8Au : chosen ? 0x40C8A860u : 0x5A1C2638u, a), with_alpha(on ? 0x38FFDA8Au : chosen ? 0x30A88848u : 0x5A0A0F18u, a));
        rrect_stroke(dev, x, y, w, h, r, with_alpha(on ? 0xE0FFDA8Au : chosen ? 0xB0FFDA8Au : 0x38C8D6EAu, a), on || chosen ? 1.5f * S : 1.0f);
        RowSpec rs; rs.ltex = 0; rs.label = nullptr;
        // a cell with NO label of its own (the client draws a sample beside it : Misc.'s Icon Type, 12 / 13 -- Gab 2026-11-27
        // "Icon Type 1 et 2 invisibles") : its name from this table
        static const char* const DIG[8] = { "1", "2", "3", "4", "5", "6", "7", "8" };   // the client's own : a number in a round button
        if (!M.sheet[i] && !strcmp(M.name, "conf3win") && (M.entry[i] == 12 || M.entry[i] == 13)) rs.label = DIG[M.entry[i] - 12];
        if (!M.sheet[i] && !strcmp(M.name, "conf5win") && M.entry[i] >= 7 && M.entry[i] <= 14) rs.label = DIG[M.entry[i] - 7];
        if (rs.label && !M.sheet[i]) {
            const u32 lc = on ? 0xFFFFFFFFu : chosen ? 0xFFFFE9B0u : other ? 0xFF8A96A8u : 0xFFC9D3E0u;
            fo->begin(dev); fo->draw_c(dev, snap(x + w * 0.5f), snap(y + h * 0.5f), rs.label, k.tz * 0.92f, with_alpha(lc, a), with_alpha(0xC8000000u, a), k.ow); cs(dev);
        } else if (M.sheet[i] && !label_img(dev, M.sheet[i], M.spr[i][0], rs) && rs.label) {   // a known word : OUR type, centred
            const u32 lc = on ? 0xFFFFFFFFu : chosen ? 0xFFFFE9B0u : other ? 0xFF8A96A8u : 0xFFC9D3E0u;
            fo->begin(dev); fo->draw_c(dev, snap(x + w * 0.5f), snap(y + h * 0.5f), rs.label, k.tz * 0.92f, with_alpha(lc, a), with_alpha(0xC8000000u, a), k.ow); cs(dev);
        } else if (rs.ltex) {
            const float ih = h * 0.72f, iw = rs.lh > 0.0f ? rs.lw * ih / rs.lh : 0.0f, ix = snap(x + (w - iw) * 0.5f), iy = snap(y + (h - ih) * 0.5f);
            const u32 lc = on ? 0xFFFFFFFFu : chosen ? 0xFFFFE9B0u : other ? 0xFF8A96A8u : 0xFFC9D3E0u;   // the option in force bright, the others dim
            dTexQuadState(dev, rs.ltex);
            tquad(dev, ix + 1.0f * S, iy + 1.0f * S, snap(iw), snap(ih), 0.0f, rs.lu1, 0.0f, rs.lv1, with_alpha(0xC8000000u, a), with_alpha(0xC8000000u, a));
            tquad(dev, ix, iy, snap(iw), snap(ih), 0.0f, rs.lu1, 0.0f, rs.lv1, with_alpha(lc, a), with_alpha(lc, a));
            dSetTex(dev, 0, 0); cs(dev);
        }
        if (ms && ms->focused && ms->x >= x && ms->x < x + w && ms->y >= y && ms->y < y + h) ment = M.entry[i];
    }
    fo->begin(dev);
    if (title[0]) panel_title(fo, dev, snap(bx + 10.0f * S), snap(by - 10.0f * S), title, k.tz, A, with_alpha(0xC8000000u, A), k.ow);
    if (G0.grid && last.gridFocused) {
        g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH;
        static float mv[2]; const bool moved = mouse_moved(f.mouse, mv);
        if (ment && moved && ment != g_ggB.hoverRow && ment != M.cursor) native_gen_hover(M.name, ment);
        g_ggB.hoverRow = ment;
        if (ment && ms && ms->clicked) native_gen_pick(M.name, ment);
    } else g_ggB.hoverRow = 0;
}
// the generic engine's PANELS (Missions, Quests, Wide Scan... : the text capture) -- AioHUD's own layout, the client's
// CONTENT. The texts it writes are read as lines (top to bottom) and laid out anew :
//   the TITLE (the top line outside every entry)      -> the header band
//   a lone text outside the entries ("Completed:")    -> a SECTION : small gold caps, a hairline, air above
//   a text inside an entry                            -> a ROW (cursor, mouse, greyed as the client greys it) ; its value
//                                                        on the right, a count "12/30" as a progress bar
//   a label + value outside the entries ("Sparks")    -> a STAT tile (two a line, the number large) under the rows
namespace { Block g_gpB[2]; unsigned g_gpMs = 0; char g_gpName[2][9]; float g_gpCurY[2] = { -1.0f, -1.0f }; }
static bool cap_valueish(const char* t, unsigned col) {
    if ((col & 0x01000000u) || (col & 0x00FFFFFFu) == 0x407090u) return true;
    const char* p = t; if (*p == '(' || *p == '[' || *p == '+' || *p == '-') ++p;
    return *p >= '0' && *p <= '9';
}
struct PanelItem { char label[60]; char value[48]; int entry; bool grey, section, stat, pink; unsigned vcol; };   // vcol : the value's own colour (a Config state), 0 the default   // pink : the client drew it in its cursor colour
static int panel_items(const NativeGenMenus::Panel& P, char* title, int tcap, PanelItem* it, int cap) {
    title[0] = 0; int ord[40]; const int n = P.nr < 40 ? P.nr : 40;
    for (int i = 0; i < n; ++i) ord[i] = i;
    for (int i = 1; i < n; ++i) for (int j = i; j > 0; --j) {         // by line (6 px), then x
        const NativeGenMenus::Panel::Run &A = P.run[ord[j - 1]], &B = P.run[ord[j]];
        const bool swap = (B.y < A.y - 6) || (abs(B.y - A.y) <= 6 && B.x < A.x);
        if (!swap) break; const int t = ord[j]; ord[j] = ord[j - 1]; ord[j - 1] = t;
    }
    int m = 0, lineY = -9999, lineFirst = 0;
    for (int q = 0; q < n; ++q) {
        const NativeGenMenus::Panel::Run& U = P.run[ord[q]];
        const bool newLine = abs(U.y - lineY) > 6; if (newLine) { lineY = U.y; lineFirst = m; }
        const int e = U.ent;
        if (P.titleRun >= 0 ? ord[q] == P.titleRun : (P.titleRun == -2 && q == 0 && !e && U.y < 30 && (n < 2 || abs(P.run[ord[1]].y - U.y) > 6))) { lstrcpynA(title, U.s, tcap); continue; }
        if (newLine && m > 0 && e && it[m - 1].entry == e && !it[m - 1].value[0] && cap_valueish(U.s, U.col)) { lstrcpynA(it[m - 1].value, U.s, sizeof(it[m - 1].value)); continue; }   // its value, under it
        if (!newLine && m > lineFirst) {
            PanelItem& L = it[m - 1];
            if (L.entry && (!e || e == L.entry)) {                      // beside a row : that row's value ("Plaudits 200")
                const int lv = lstrlenA(L.value); _snprintf(L.value + lv, sizeof(L.value) - lv, "%s%s", lv ? " " : "", U.s); L.value[sizeof(L.value) - 1] = 0; continue; }
            if (!L.value[0] && cap_valueish(U.s, U.col)) { lstrcpynA(L.value, U.s, sizeof(L.value)); L.section = false; L.stat = !L.entry; continue; }
        }
        if (m >= cap) break;
        PanelItem& I = it[m++]; memset(&I, 0, sizeof(I));
        lstrcpynA(I.label, U.s, sizeof(I.label));
        { char* sp = strstr(I.label, "   ");                            // "Current          12/30" : a label, a value
          if (sp) { const char* v = sp; while (*v == ' ') ++v; lstrcpynA(I.value, v, sizeof(I.value)); *sp = 0; } }
        I.entry = e; I.grey = (U.col & 0x00FFFFFFu) == 0x404040u; I.pink = (U.col & 0x00FFFFFFu) == 0x803040u;
        I.section = !e && !I.value[0]; I.stat = !e && I.value[0];
        if (I.section) { int l = lstrlenA(I.label); while (l && (I.label[l - 1] == ':' || I.label[l - 1] == ' ')) I.label[--l] = 0; }
    }
    // Config's list screens : each entry's state, read from its handler (cfg_badges), is its value ; the title the client
    // draws in another window wins
    for (int i = 0; i < m; ++i) { const int e = it[i].entry; if (e >= 1 && e <= 32 && P.badge[e - 1][0]) {
        lstrcpynA(it[i].value, P.badge[e - 1], sizeof(it[i].value)); it[i].vcol = P.bcol[e - 1]; it[i].section = false; it[i].stat = false; } }
    if (P.ttl[0]) lstrcpynA(title, P.ttl, tcap);
    return m;
}
static bool parse_frac(const char* v, int& a, int& b) { a = b = 0; return v && sscanf(v, "%d/%d", &a, &b) == 2 && b > 0 && a >= 0 && a <= b * 4; }
// the panel's KICKER (the family, small caps above the title) and its title when the client draws none at the top
static void panel_names(const char* nm, const char* title, const char*& kicker, const char*& fallback) {
    kicker = 0; fallback = 0;
    if (!strncmp(nm, "miss", 4)) kicker = gtr("Missions", "Missions");
    else if (!strcmp(nm, "quest00")) { kicker = gtr("Journal", "Journal"); fallback = gtr("Quests", "Quetes"); }
    else if (!strncmp(nm, "quest", 5)) kicker = gtr("Records of Eminence", "Records of Eminence");
    else if (!strcmp(nm, "scanlist")) { kicker = gtr("Wide Scan", "Wide Scan"); fallback = gtr("Nearby", "A proximite"); }
    if (kicker && title && title[0] && !lstrcmpiA(kicker, title)) kicker = 0;
}
// the panel's ACCENT : the nation / the expansion / the family it shows (the title's words, then the window's) -- it tints
// the header band, the kicker, the sections, the bullets and the bars
static u32 panel_accent(const char* nm, const char* title) {
    char b[64]; lstrcpynA(b, title ? title : "", sizeof(b)); CharLowerA(b);
    struct { const char* w; u32 c; } T[] = {
        { "san d'oria", 0xFFE8706Au }, { "bastok", 0xFF6AA8F0u }, { "windurst", 0xFF7CCF7Au }, { "jeuno", 0xFFE8C060u },
        { "zilart", 0xFFE8C060u }, { "promathia", 0xFFA88CF0u }, { "aht urhgan", 0xFFF09A50u }, { "goddess", 0xFF68D0D8u },
        { "adoulin", 0xFF84DCA8u }, { "eminence", 0xFF62BEF8u }, { "objective", 0xFF62BEF8u }, { "unity", 0xFFB48CFFu } };
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); ++i) if (strstr(b, T[i].w)) return T[i].c;
    if (!strcmp(nm, "quest00")) return 0xFFE0B060u;
    if (!strncmp(nm, "quest", 5)) return 0xFF62BEF8u;
    if (!strcmp(nm, "scanlist")) return 0xFFF08A6Au;
    return 0xFFE0B060u;
}
// a stat tile's own colour, by its words
static u32 stat_colour(const char* l, u32 accent) {
    char b[60]; lstrcpynA(b, l, sizeof(b)); CharLowerA(b);
    if (strstr(b, "spark")) return 0xFFFFC857u;
    if (strstr(b, "accolade") || strstr(b, "unity")) return 0xFFC09CFFu;
    if (strstr(b, "deed")) return 0xFF6EC8FFu;
    if (strstr(b, "complet")) return 0xFF8EDB7Au;
    if (strstr(b, "plaudit") || strstr(b, "point")) return 0xFFFFA060u;
    return accent;
}
static u32 with_a(u32 c, u32 a) { return (c & 0x00FFFFFFu) | (a << 24); }
// a section's kind, from its words (the client's EN / FR) : 1 done (a green check), 2 in progress (a gold diamond)
static int section_kind(const char* l) {
    char b[60]; lstrcpynA(b, l, sizeof(b)); CharLowerA(b);
    if (strstr(b, "complet") || strstr(b, "termin") || strstr(b, "accompli")) return 1;
    if (strstr(b, "current") || strstr(b, "en cours") || strstr(b, "actuel")) return 2;
    return 0;
}
static float g_tc1R[4] = { 0 }; static unsigned g_tc1Ms = 0;   // Font Colors' list, where it was drawn
void gen_panel_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { for (int i = 0; i < 2; ++i) { g_gpB[i].vis = 0.0f; g_gpB[i].wasOpen = false; } return; }
    const unsigned now = GetTickCount();
    float dt = g_gpMs ? (float)(now - g_gpMs) / 1000.0f : 0.0f; g_gpMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeGenMenus& G0 = native_gen_menus();
    static NativeGenMenus::Panel last[2];
    for (int i = 0; i < G0.np; ++i) {                                  // a slot per panel NAME
        int s = -1; for (int j = 0; j < 2; ++j) if (!strcmp(g_gpName[j], G0.p[i].name)) s = j;
        if (s < 0) for (int j = 0; j < 2 && s < 0; ++j) { bool used = false; for (int q = 0; q < G0.np; ++q) if (!strcmp(g_gpName[j], G0.p[q].name)) used = true; if (!used && g_gpB[j].vis <= 0.0f) { s = j; lstrcpynA(g_gpName[j], G0.p[i].name, 9); g_gpB[j] = Block(); g_gpCurY[j] = -1.0f; } }
        if (s >= 0) last[s] = G0.p[i];
    }
    bool anyFocused = false; for (int i = 0; i < G0.np; ++i) if (G0.p[i].focused) anyFocused = true;
    const Metrics k = metrics(f); const float S = k.S; const u32 dev = f.dev; Font* fo = f.font; const MouseState* ms = f.mouse;
    // the type scale : rows a touch larger than the menus, the title larger still, the stats' numbers the largest
    const float tz = k.tz, tzS = snap(k.tz * 0.80f), tzK = snap(k.tz * 0.74f), tzT = k.tz, tzV = snap(k.tz * 1.15f);
    const float pad = snap(7.0f * S) + k.bi, rowH = snap(k.tz * 1.75f), secH = snap(tzS * 2.6f), secGap = snap(10.0f * S);
    const float tileH = snap(k.tz * 2.5f), gapT = snap(5.0f * S), bulletW = snap(18.0f * S);   // the Equipment insets' scale
    for (int s = 0; s < 2; ++s) {
        if (!g_gpName[s][0]) continue;
        bool open = false; for (int i = 0; i < G0.np; ++i) if (!strcmp(G0.p[i].name, g_gpName[s])) open = true;
        const NativeGenMenus::Panel& P = last[s];
        if (!strcmp(P.name, "miss00") && (native_missions().ok || native_missions().detailOk)) open = false;   // Missions read as data : missions_draw draws it
        if (!strcmp(P.name, "quest01") && native_journal().ok) open = false;
        // quest00 is ALSO Unity's Info / Ranking window (under ut_menu) : its module draws it -- not twice (2026-11-27)
        if (!strncmp(P.name, "quest0", 6) && (native_unity_info().open || native_unity_rank().open)) open = false;   // quest00 AND its list quest01 (Ranking Results)
        if (!strcmp(P.name, "evitem01") && native_key_items().ok) open = false;   // Key Items' question : key_items_draw asks it, in its own box   // the journal read as data : journal_draw draws it
        const bool shown = open && (P.focused || !anyFocused);              // the panel it opened on top (Quests -> a list) replaces it
        if (!block_ease(g_gpB[s], shown, now, dt) || P.uiW <= 0) { if (!open && g_gpB[s].vis <= 0.0f) g_gpName[s][0] = 0; continue; }
        static char title[2][60]; static PanelItem items[2][32];
        const int n = panel_items(P, title[s], sizeof(title[s]), items[s], 32);
        if (n <= 0) continue;
        static char tval[2][24]; tval[s][0] = 0;
        { char* sp = strstr(title[s], "   "); if (sp) { const char* v = sp; while (*v == ' ') ++v; lstrcpynA(tval[s], v, sizeof(tval[s])); *sp = 0; } }
        const char *kicker = 0, *fb = 0; panel_names(P.name, title[s], kicker, fb);
        const char* ttl = title[s][0] ? title[s] : fb;
        const u32 acc = panel_accent(P.name, ttl);
        const float headH = ttl ? snap((kicker ? tzK * 1.5f : 0.0f) + tzT * 1.6f + 14.0f * S) : 0.0f;
        // ---- each row's kind : its section's (done / in progress), an empty-state line ("No current missions.")
        int kind[32]; bool empty[32]; { int sk = 0; for (int i = 0; i < n; ++i) { const PanelItem& I = items[s][i];
            if (I.section) sk = section_kind(I.label); kind[i] = sk; empty[i] = !I.value[0] && (!strncmp(I.label, "No ", 3) || !strncmp(I.label, "Aucun", 5)); } }
        float rh[32]; bool two[32]; { const float rowH2 = snap(rowH * 1.55f);
            for (int i = 0; i < n; ++i) { int a2, b2; two[i] = items[s][i].entry && parse_frac(items[s][i].value, a2, b2); rh[i] = two[i] ? rowH2 : rowH; } }
        const bool scroll = P.lcount > 0 && P.lvis > 0 && P.lcount > P.lvis;    // a list longer than its page : a scrollbar, a footer
        const float footH = scroll ? snap(tzS * 2.2f) : 0.0f;
        // ---- measure
        float wRow = 0.0f, wStat = 0.0f, h = 0.0f; int nStat = 0; bool firstBody = true;
        for (int i = 0; i < n; ++i) {
            const PanelItem& I = items[s][i];
            if (I.stat) { ++nStat; const float w = fmaxf(fo->measure(I.label, tzS), fo->measure(I.value, tzV)) + snap(28.0f * S); if (w > wStat) wStat = w; continue; }
            if (I.section) { h += (firstBody ? 0.0f : secGap) + secH; wRow = fmaxf(wRow, fo->measure(I.label, tzS) * 1.2f + snap(40.0f * S)); }
            else { int a, b; const float bar = parse_frac(I.value, a, b) ? snap(96.0f * S) : 0.0f;
                   wRow = fmaxf(wRow, bulletW + fo->measure(I.label, tz) + (I.value[0] && !two[i] ? snap(32.0f * S) + fo->measure(I.value, tz) + bar : 0.0f) + snap(24.0f * S)); h += rh[i]; }
            firstBody = false;
        }
        float bw = fmaxf(wRow + 2.0f * pad, 2.0f * wStat + gapT + 2.0f * pad);
        if (ttl) bw = fmaxf(bw, fo->measure(ttl, tzT) + 2.0f * pad + snap(24.0f * S) + (tval[s][0] ? fo->measure(tval[s], tzS) + snap(120.0f * S) : 0.0f));
        bw = keep_width(g_gpB[s], fmaxf(bw, snap(300.0f * S)));            // a journal page : roomy (the user, 2026-11-21)
        const int statLines = (nStat + 1) / 2;
        const float statsH = statLines ? snap(16.0f * S) + statLines * tileH + (statLines - 1) * gapT : 0.0f;
        const float bh = snap((ttl ? headH : 0.0f) + pad + h + statsH + footH + pad);
        // ---- place : where the client's window is (its left / right side)
        const float sx = f.screenW / (float)P.uiW, sy = f.screenH / (float)P.uiH;
        float bx = snap((float)P.rx0 * sx), by = snap((float)P.ry0 * sy);
        if (P.rx0 * 2 > P.uiW) bx = snap((float)P.rx1 * sx - bw);
        if (covers_chat(bx, by, bw, bh)) { float cx, cy; if (place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, cx, cy)) { bx = cx; by = cy; } }   // above the chat, as the client (the Emote List landed ON it, 2026-11-25)
        if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
        if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
        const int jm = menu_place(f, __LINE__ * 4 + s, bx, by, bw, bh); g_frameJoin = jm;
        const float tO = ease_out(((float)(now - g_gpB[s].openMs) / 1000.0f) / 0.09f);
        by = snap(by + (1.0f - tO) * 4.0f * S);
        const float A = g_gpB[s].vis * tO;
        if (A <= 0.0f) continue;
        draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
        if (!strcmp(P.name, "textcol1")) { g_tc1R[0] = bx; g_tc1R[1] = by; g_tc1R[2] = bw; g_tc1R[3] = bh; g_tc1Ms = now; }   // the RGB editor sits beside it
        const float x0 = bx + pad, x1 = bx + bw - pad;
        // ---- the header : the kicker (small caps, gold), the title (large), a hairline ; a band a shade lighter
        float y = by + pad * 0.5f;
        if (ttl) {
            rrect_topcaps(dev, bx + k.bi, by + k.bi, bw - 2.0f * k.bi, headH - k.bi, snap(6.0f * S), with_alpha(with_a(acc, 0x46), A), with_alpha(with_a(acc, 0x0A), A));
            float ky = by + snap(10.0f * S);
            fo->begin(dev);
            if (kicker) { char up[48]; lstrcpynA(up, kicker, sizeof(up)); CharUpperA(up);
                fo->draw_lc(dev, snap(x0), snap(ky + tzK * 0.7f), up, tzK, with_alpha(acc, A), with_alpha(0xA0000000u, A), k.ow); ky += tzK * 1.5f; }
            fo->draw_lc(dev, snap(x0), snap(ky + tzT * 0.8f), ttl, tzT, with_alpha(0xFFF4E8C8u, A), with_alpha(0xC8000000u, A), k.ow);
            if (tval[s][0]) {
                int a2, b2; const bool fr = parse_frac(tval[s], a2, b2);
                const float tw2 = fo->measure(tval[s], tzS), barW = fr ? snap(54.0f * S) : 0.0f, pw = tw2 + barW + (fr ? 34.0f : 20.0f) * S, ph = snap(tzS * 1.8f);
                const float px = snap(x1 - pw), py = snap(by + headH * 0.5f - ph * 0.5f);
                rrect(dev, px, py, pw, ph, ph * 0.5f, with_alpha(with_a(acc, 0x3C), A), with_alpha(with_a(acc, 0x22), A));
                rrect_stroke(dev, px, py, pw, ph, ph * 0.5f, with_alpha(with_a(acc, 0x80), A), 1.0f);
                float tx = px + 10.0f * S;
                if (fr) { const float bh2 = snap(5.0f * S), by2 = snap(py + ph * 0.5f - bh2 * 0.5f);
                    rrect(dev, tx, by2, barW, bh2, bh2 * 0.5f, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
                    const float fw = snap(barW * fminf(1.0f, (float)a2 / (float)b2)); if (fw > 1.0f) rrect(dev, tx, by2, fw, bh2, bh2 * 0.5f, with_alpha(acc, A), with_alpha(with_a(acc, 0xB0), A));
                    tx += barW + 10.0f * S; }
                fo->begin(dev); fo->draw_lc(dev, snap(tx), snap(py + ph * 0.5f), tval[s], tzS, with_alpha(0xFFF4F6FAu, A), with_alpha(0xA0000000u, A), k.ow);
            }
            rrect(dev, bx + k.bi, snap(by + headH - 1.0f), bw - 2.0f * k.bi, 1.5f, 0.0f, with_alpha(with_a(acc, 0x90), A), with_alpha(with_a(acc, 0x90), A));
            y = by + headH + pad * 0.6f;
        } else y = by + pad;
        // ---- the rows' y
        float ry[32]; { float yy = y; bool fb2 = true;
            for (int i = 0; i < n; ++i) { const PanelItem& I = items[s][i]; if (I.stat) { ry[i] = -1.0f; continue; }
                if (I.section) { yy += fb2 ? 0.0f : secGap; ry[i] = yy; yy += secH; } else { ry[i] = yy; yy += rh[i]; } fb2 = false; } }
        // ---- zebra : every other row of a run a faint band (the eye follows the line across the value)
        { int z = 0; for (int i = 0; i < n; ++i) { const PanelItem& I = items[s][i]; if (I.stat) continue; if (I.section) { z = 0; continue; }
            if (z++ & 1) rrect(dev, snap(x0 - 8.0f * S), snap(ry[i]), (x1 - x0) + 16.0f * S, rh[i], snap(4.0f * S), with_alpha(0x0EFFFFFFu, A), with_alpha(0x0EFFFFFFu, A)); } }
        // ---- the cursor : a gold capsule gliding to its row
        // the cursor's row : the one the client draws in its cursor colour (pink) -- the entry ids are a fallback
        int curI = -1; for (int i = 0; i < n; ++i) if (items[s][i].pink && !items[s][i].stat && !items[s][i].section) { curI = i; break; }
        if (curI < 0) for (int i = 0; i < n; ++i) if (items[s][i].entry && items[s][i].entry == P.cursor) { curI = i; break; }
        if (curI >= 0 && (P.focused || (!strcmp(P.name, "textcol1") && native_rgb_edit().open))) {   // (the row being edited : lit too)
            float& cy = g_gpCurY[s]; const float target = ry[curI];
            cy = cy < 0.0f ? target : cy + (target - cy) * fminf(1.0f, dt * 18.0f);
            const float cx = snap(x0 - 3.0f * S), cw = (x1 - x0) + 6.0f * S;
            rrect(dev, cx, snap(cy + 1.0f * S), cw, rh[curI] - 2.0f * S, snap(6.0f * S), with_alpha(0x50FFDA8Au, A), with_alpha(0x2EFFDA8Au, A));
            rrect_stroke(dev, cx, snap(cy + 1.0f * S), cw, rh[curI] - 2.0f * S, snap(6.0f * S), with_alpha(0xC8FFDA8Au, A), 1.5f * S);
        }
        // ---- the sections and the rows
        int ment = 0, mrow = -1;
        for (int i = 0; i < n; ++i) {
            const PanelItem& I = items[s][i]; if (I.stat) continue;
            if (I.section) {
                int cnt = 0; for (int j = i + 1; j < n && !items[s][j].section; ++j) if (!items[s][j].stat && !empty[j]) ++cnt;
                const float cy = snap(ry[i] + secH * 0.58f);
                char up[60]; lstrcpynA(up, I.label, sizeof(up)); CharUpperA(up);
                fo->begin(dev); const float tw = fo->measure(up, tzS);
                fo->draw_lc(dev, snap(x0), cy, up, tzS, with_alpha(acc, A), with_alpha(0xA0000000u, A), k.ow);
                float lineEnd = x1;
                if (cnt > 0) { char c[12]; sprintf(c, "%d", cnt); const float cw2 = fo->measure(c, tzS);       // how many, on the right : a small pill
                    const float pw = cw2 + 14.0f * S, ph = snap(tzS * 1.45f), px = snap(x1 - pw);
                    rrect(dev, px, snap(cy - ph * 0.5f), pw, ph, ph * 0.5f, with_alpha(with_a(acc, 0x38), A), with_alpha(with_a(acc, 0x22), A));
                    fo->begin(dev); fo->draw_lc(dev, snap(px + 7.0f * S), cy, c, tzS, with_alpha(0xFFF4F6FAu, A), with_alpha(0xA0000000u, A), k.ow); lineEnd = px - 8.0f * S; }
                hbar_soft(dev, snap(x0 + tw + 10.0f * S), cy, fmaxf(0.0f, lineEnd - (x0 + tw + 10.0f * S)), 1.0f, acc & 0x00FFFFFFu, 0x60, 0.0f);
                continue;
            }
            const float cy = snap(ry[i] + (two[i] ? rh[i] * 0.34f : rowH * 0.5f));
            const bool on = i == curI && P.focused;
            float lx = x0 + 4.0f * S;
            if (empty[i]) {                                               // an empty state : dim, no bullet
                fo->begin(dev); fo->draw_lc(dev, snap(lx), cy, I.label, tz, with_alpha(on ? 0xFFE6ECF4u : 0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow);
            } else {
                if (kind[i] == 1) {                                       // done : a green check
                    const float c0 = snap(lx + 7.0f * S);
                    seg_soft(dev, c0 - 5.0f * S, cy, c0 - 1.5f * S, cy + 4.0f * S, 2.0f * S, with_alpha(I.grey ? 0xFF5A6474u : 0xFF7FD08Au, A));
                    seg_soft(dev, c0 - 1.5f * S, cy + 4.0f * S, c0 + 6.0f * S, cy - 5.0f * S, 2.0f * S, with_alpha(I.grey ? 0xFF5A6474u : 0xFF7FD08Au, A));
                } else if (kind[i] == 2) {                                // in progress : a gold diamond
                    const float c0 = snap(lx + 7.0f * S), r = 4.5f * S;
                    disc_glow(dev, c0, cy, r * 0.6f, with_alpha(with_a(acc, 0x60), A), 6.0f * S);
                    fill_tri(dev, c0, cy - r, c0 + r, cy, c0 - r, cy, with_alpha(acc, A)); fill_tri(dev, c0 - r, cy, c0 + r, cy, c0, cy + r, with_alpha(acc, A));
                } else if (!I.vcol) {                                     // a plain row : a small dot (a Config setting : none, as Chat Filters)
                    disc(dev, snap(lx + 7.0f * S), cy, 2.6f * S, with_alpha(I.grey ? 0xFF4A5262u : on ? 0xFFFFDA8Au : with_a(acc, 0xC0), A));
                }
                if (!I.vcol) lx += bulletW;
                const u32 lc = I.grey ? 0xFF6E7888u : on ? 0xFFFFFFFFu : I.entry ? (kind[i] == 1 ? 0xFFC9D3E0u : 0xFFE6ECF4u) : 0xFF9AA6B8u;
                fo->begin(dev); fo->draw_lc(dev, snap(lx), cy, I.label, tz, with_alpha(lc, A), with_alpha(0xC8000000u, A), k.ow);
            }
            if (I.value[0] && two[i]) {                                   // a count : its own line -- a bar across, the count at its end
                int a, b; parse_frac(I.value, a, b);
                const float cy2 = snap(ry[i] + rh[i] * 0.72f), vw = fo->measure(I.value, tzS), bx2 = snap(x0 + 4.0f * S + bulletW), bw2 = fmaxf(10.0f, x1 - vw - 12.0f * S - bx2), bh2 = snap(6.0f * S);
                rrect(dev, bx2, snap(cy2 - bh2 * 0.5f), bw2, bh2, bh2 * 0.5f, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
                const float fw = snap(bw2 * fminf(1.0f, (float)a / (float)b));
                if (fw > 1.0f) rrect(dev, bx2, snap(cy2 - bh2 * 0.5f), fw, bh2, bh2 * 0.5f, with_alpha(a >= b ? 0xF09CE27Au : with_a(acc, 0xF0), A), with_alpha(a >= b ? 0xD070B060u : with_a(acc, 0xB0), A));
                fo->begin(dev); fo->draw_lc(dev, snap(x1 - vw), cy2, I.value, tzS, with_alpha(I.grey ? 0xFF6E7888u : a >= b ? 0xFF9CE27Au : 0xFFFFE9B0u, A), with_alpha(0xC8000000u, A), k.ow);
            } else if (I.value[0]) {
                int a, b; const bool frac = parse_frac(I.value, a, b);
                const float vw = fo->measure(I.value, tz), vx = snap(x1 - vw);
                fo->begin(dev); fo->draw_lc(dev, vx, cy, I.value, tz, with_alpha(I.vcol ? I.vcol : I.grey ? 0xFF6E7888u : frac && a >= b ? 0xFF9CE27Au : 0xFFFFE9B0u, A), with_alpha(0xC8000000u, A), k.ow);
                if (frac) {                                              // a count : a bar before it, green when full
                    const float bw2 = snap(84.0f * S), bh2 = snap(6.0f * S), bx2 = snap(vx - 12.0f * S - bw2), by2 = snap(cy - bh2 * 0.5f);
                    rrect(dev, bx2, by2, bw2, bh2, bh2 * 0.5f, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
                    const float fw = snap(bw2 * fminf(1.0f, (float)a / (float)b));
                    if (fw > 1.0f) rrect(dev, bx2, by2, fw, bh2, bh2 * 0.5f, with_alpha(a >= b ? 0xF09CE27Au : with_a(acc, 0xF0), A), with_alpha(a >= b ? 0xD070B060u : with_a(acc, 0xB0), A));
                }
            }
            if (I.entry && ms && ms->focused && ms->x >= x0 - 8.0f * S && ms->x < x1 + 8.0f * S && ms->y >= ry[i] && ms->y < ry[i] + rh[i]) { ment = I.entry; mrow = i; }
        }
        // ---- the stat tiles : two a line, the label small and dim, the number large and warm
        if (nStat) {
            float ty = y; for (int i = 0; i < n; ++i) if (!items[s][i].stat && ry[i] >= 0.0f) ty = fmaxf(ty, ry[i] + (items[s][i].section ? secH : rh[i]));
            ty = snap(ty + 16.0f * S);
            const float tw = snap(((x1 - x0) - gapT) * 0.5f); int c = 0;
            for (int i = 0; i < n; ++i) { const PanelItem& I = items[s][i]; if (!I.stat) continue;
                const float tx = snap(x0 + (c & 1) * (tw + gapT)), tyy = snap(ty + (c / 2) * (tileH + gapT)); ++c;
                const u32 sc = stat_colour(I.label, acc);
                // THE EQUIPMENT SHEET'S INSET (2026-11-27, the uniform pass) : a sunk pane, its rim ; the colour stays the dot's
                rrect(dev, tx, tyy, tw, tileH, snap(6.0f * S), with_alpha(0x58080C12u, A), with_alpha(0x58101620u, A));
                rrect_stroke(dev, tx, tyy, tw, tileH, snap(6.0f * S), with_alpha(0x34C8D6EAu, A), 1.0f);
                char up[60]; lstrcpynA(up, I.label, sizeof(up)); CharUpperA(up);
                disc(dev, snap(tx + 15.0f * S), snap(tyy + tileH * 0.30f), 3.0f * S, with_alpha(sc, A));
                fo->begin(dev);
                fo->draw_lc(dev, snap(tx + 24.0f * S), snap(tyy + tileH * 0.30f), up, tzK, with_alpha(0xFFB4BECCu, A), with_alpha(0xA0000000u, A), k.ow);
                fo->draw_lc(dev, snap(tx + 12.0f * S), snap(tyy + tileH * 0.68f), I.value, tzV, with_alpha(0xFFE4EAF2u, A), with_alpha(0xC8000000u, A), k.ow);
            }
        }
        if (scroll) {
            float r0 = 1e9f, r1 = 0.0f; for (int i = 0; i < n; ++i) if (items[s][i].entry && ry[i] >= 0.0f) { r0 = fminf(r0, ry[i]); r1 = fmaxf(r1, ry[i] + rh[i]); }
            if (r1 > r0) {
                const float tx = snap(bx + bw - pad * 0.45f), tw = snap(3.0f * S), th = r1 - r0;
                rrect(dev, tx, snap(r0), tw, th, tw * 0.5f, with_alpha(0x40FFFFFFu, A), with_alpha(0x40FFFFFFu, A));
                const float kh = fmaxf(12.0f * S, th * (float)P.lvis / (float)P.lcount), ky = r0 + (th - kh) * (float)P.ltop / (float)(P.lcount - P.lvis);
                rrect(dev, tx, snap(ky), tw, snap(kh), tw * 0.5f, with_alpha(acc, A), with_alpha(with_a(acc, 0xC0), A));
            }
            const int last = P.ltop + P.lvis < P.lcount ? P.ltop + P.lvis : P.lcount;
            char ft[48]; sprintf(ft, "%d-%d / %d", P.ltop + 1, last, P.lcount);
            const float fy = snap(by + bh - pad - footH * 0.5f), fw = fo->measure(ft, tzS);
            fo->begin(dev); fo->draw_lc(dev, snap(x1 - fw), fy, ft, tzS, with_alpha(0xFF9AA6B8u, A), with_alpha(0xA0000000u, A), k.ow);
            const float ax = snap(x1 - fw - 16.0f * S), aa = 3.5f * S;
            const u32 cUp = P.ltop > 0 ? with_alpha(acc, A) : with_alpha(0x40FFFFFFu, A), cDn = last < P.lcount ? with_alpha(acc, A) : with_alpha(0x40FFFFFFu, A);
            tri(dev, ax, fy - aa * 2.0f, ax - aa, fy - aa * 0.6f, ax + aa, fy - aa * 0.6f, cUp);
            tri(dev, ax, fy + aa * 2.0f, ax - aa, fy + aa * 0.6f, ax + aa, fy + aa * 0.6f, cDn);
            if (P.ltop > 0 || last < P.lcount) { char mt[48]; sprintf(mt, gtr("%d more", "%d de plus"), P.lcount - (last - P.ltop));
                fo->begin(dev); fo->draw_lc(dev, snap(x0), fy, mt, tzS, with_alpha(0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow); }
        }
        dSetTex(dev, 0, 0); cs(dev);
        if (open && P.focused) {
            g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH;
            static float mv[4][2]; const bool moved = mouse_moved(ms, mv[s & 3]);
            if (ment && moved && mrow != g_gpB[s].hoverRow && ment != P.cursor && !items[s][mrow].grey) native_gen_hover(P.name, ment);
            g_gpB[s].hoverRow = mrow;
            if (ment && !items[s][mrow].grey && ms && ms->clicked) native_gen_pick(P.name, ment);
        } else g_gpB[s].hoverRow = -1;
    }
}
// ======== MISSIONS (miss00 as data : native_missions) -- the STORY, not the client's page of five ========
// The header : MISSIONS / the nation or the expansion, how many are done (a pill) ; the CURRENT mission on a card ; the
// COMPLETED ones as a timeline (numbered in story order, a sub-mission indented under its chapter ; with chapters, the one
// holding the cursor is open, the others folded with their count). The timeline folds itself while the cursor is on the
// current mission and opens when it walks into the completed ones ; a click on its header forces it open / closed. A
// long list scrolls around the cursor ("n more" above / below). The client keeps the keys ; the mouse hovers / picks a
// row of the client's page.
namespace { Block g_msB; unsigned g_msMs = 0; int g_msPin = 0, g_msPinCat = -1; float g_msCurY = -1.0f; }
void missions_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_msB.vis = 0.0f; g_msB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_msMs ? (float)(now - g_msMs) / 1000.0f : 0.0f; g_msMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeMissions& M0 = native_missions();
    static NativeMissions L; const bool up = M0.open && M0.ok;
    if (up) L = M0;
    if (!block_ease(g_msB, up, now, dt) || L.count < 3) { if (!M0.open) { g_msPin = 0; g_msCurY = -1.0f; } return; }
    const NativeGenMenus& G0 = native_gen_menus(); int uiW = 0, uiH = 0; short rx0 = 16, ry0 = 48;
    for (int i = 0; i < G0.np; ++i) if (!strcmp(G0.p[i].name, "miss00")) { uiW = G0.p[i].uiW; uiH = G0.p[i].uiH; rx0 = G0.p[i].rx0; ry0 = G0.p[i].ry0; }
    const Metrics k = metrics(f); const float S = k.S; const u32 dev = f.dev; Font* fo = f.font; const MouseState* ms = f.mouse;
    const float tz = k.tz, tzS = snap(k.tz * 0.80f), tzK = snap(k.tz * 0.74f), tzT = k.tz, tzC = k.tz;
    const float pad = snap(7.0f * S) + k.bi, rowH = snap(k.tz * 1.75f), secH = snap(tzS * 2.6f), indent = snap(18.0f * S);
    const u32 acc = panel_accent("miss00", L.title);
    const char* kicker = gtr("Missions", "Missions");
    const char* title = L.title[0] ? L.title : kicker;
    // ---- the rows : the current one, the completed ones (their chapters)
    const int cur = L.cursor; const bool curOnDone = cur >= 3;
    int done[200], nd = 0; for (int i = 3; i < L.count; ++i) if (L.row[i].value >= 0) done[nd++] = i;
    bool depthAny = false; for (int i = 0; i < nd; ++i) if (L.row[done[i]].depth > 0) depthAny = true;
    // folded / open : the cursor in the completed ones ALWAYS opens it (a fold pinned by a click only holds while the cursor
    // is on Current) ; a pin dies with its category (2026-11-22 : RotZ, the client's cursor walked the list, the box stayed folded)
    if (g_msPinCat != L.cat) { g_msPin = 0; g_msPinCat = L.cat; }
    const bool open = curOnDone || g_msPin > 0;
    // the display list of the timeline : a row index, or a folded chapter (its row, its hidden children's count)
    struct DI { int row; int folded; int num; };
    static DI di[220]; int nDi = 0, curDi = -1;
    if (open) {
        int num = 0;
        for (int q = 0; q < nd; ++q) {
            const int r = done[q]; const bool chapter = L.row[r].depth == 0;
            if (chapter) ++num;
            if (depthAny && chapter) {                                     // a chapter : open when it holds the cursor (or the last one, the cursor elsewhere)
                int last = q; while (last + 1 < nd && L.row[done[last + 1]].depth > 0) ++last;
                const bool holds = cur >= r && cur <= done[last];
                const bool openCh = holds || (!curOnDone && last == nd - 1);
                di[nDi++] = { r, openCh ? 0 : last - q, num }; if (r == cur) curDi = nDi - 1;
                if (!openCh) { if (holds) curDi = nDi - 1; q = last; continue; }
                continue;
            }
            if (nDi < 220) { di[nDi++] = { r, 0, chapter ? num : 0 }; if (r == cur) curDi = nDi - 1; }
        }
    }
    // ---- the viewport : at most what fits (14 rows), scrolled to keep the cursor in sight
    const int maxRows = (int)fmaxf(5.0f, fminf(14.0f, (f.screenH * 0.62f - 6.0f * rowH) / rowH));
    static int vTop = 0; if (!open) vTop = 0;
    if (curDi >= 0) { if (curDi < vTop + 1) vTop = curDi - 1; if (curDi > vTop + maxRows - 2) vTop = curDi - maxRows + 2; }
    if (vTop > nDi - maxRows) vTop = nDi - maxRows; if (vTop < 0) vTop = 0;
    const int nVis = nDi < maxRows ? nDi : maxRows;
    const bool moreUp = open && vTop > 0, moreDn = open && vTop + nVis < nDi;
    // ---- measure
    const float headH = snap(tzK * 1.5f + tzT * 1.6f + 14.0f * S);
    const float cardH = snap(tzS * 1.6f + tzC * 1.5f + 18.0f * S);
    float wMax = fo->measure(title, tzT) + snap(140.0f * S);
    wMax = fmaxf(wMax, fo->measure(L.row[1].name, tzC) + snap(80.0f * S));
    for (int i = 0; i < nDi; ++i) wMax = fmaxf(wMax, indent * (1 + L.row[di[i].row].depth) + fo->measure(L.row[di[i].row].name, tz) + snap(110.0f * S));
    const float bw = keep_width(g_msB, fmaxf(snap(480.0f * S), fminf(wMax + 2.0f * pad, f.screenW * 0.5f)));
    const float listH = open ? (nVis * rowH + (moreUp ? rowH * 0.7f : 0.0f) + (moreDn ? rowH * 0.7f : 0.0f)) : (nd ? rowH : rowH);
    const float bh = snap(headH + pad * 0.6f + secH + cardH + snap(12.0f * S) + secH + listH + pad);
    // ---- place : the client's window's corner
    const float sx = uiW > 0 ? f.screenW / (float)uiW : 1.0f, sy = uiH > 0 ? f.screenH / (float)uiH : 1.0f;
    float bx = snap((float)rx0 * sx), by = snap((float)ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    const float tO = ease_out(((float)(now - g_msB.openMs) / 1000.0f) / 0.09f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_msB.vis * tO; if (A <= 0.0f) return;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float x0 = bx + pad, x1 = bx + bw - pad;
    // ---- the header : the band in the accent, MISSIONS, the title, how many are done
    rrect_topcaps(dev, bx + k.bi, by + k.bi, bw - 2.0f * k.bi, headH - k.bi, snap(6.0f * S), with_alpha(with_a(acc, 0x50), A), with_alpha(with_a(acc, 0x0A), A));
    {   char up[32]; lstrcpynA(up, kicker, sizeof(up)); CharUpperA(up);
        float ky = by + snap(10.0f * S);
        fo->begin(dev);
        if (lstrcmpiA(title, kicker)) { fo->draw_lc(dev, snap(x0), snap(ky + tzK * 0.7f), up, tzK, with_alpha(acc, A), with_alpha(0xA0000000u, A), k.ow); ky += tzK * 1.5f; }
        fo->draw_lc(dev, snap(x0), snap(ky + tzT * 0.8f), title, tzT, with_alpha(0xFFF4E8C8u, A), with_alpha(0xC8000000u, A), k.ow);
        char c[48]; sprintf(c, gtr("%d completed", "%d accomplies"), nd);
        const float cw = fo->measure(c, tzS) + 26.0f * S, ch = snap(tzS * 1.7f), cx = snap(x1 - cw), cy = snap(by + headH * 0.5f - ch * 0.5f);
        rrect(dev, cx, cy, cw, ch, ch * 0.5f, with_alpha(0x3C7FD08Au, A), with_alpha(0x247FD08Au, A));
        rrect_stroke(dev, cx, cy, cw, ch, ch * 0.5f, with_alpha(0x707FD08Au, A), 1.0f);
        const float ckx = cx + 10.0f * S, cky = cy + ch * 0.5f;
        seg_soft(dev, ckx - 3.5f * S, cky, ckx - 1.0f * S, cky + 3.0f * S, 1.6f * S, with_alpha(0xFF9CE27Au, A));
        seg_soft(dev, ckx - 1.0f * S, cky + 3.0f * S, ckx + 4.0f * S, cky - 3.5f * S, 1.6f * S, with_alpha(0xFF9CE27Au, A));
        fo->begin(dev); fo->draw_lc(dev, snap(cx + 18.0f * S), snap(cky), c, tzS, with_alpha(0xFFE6F4E0u, A), with_alpha(0xA0000000u, A), k.ow);
        rrect(dev, bx + k.bi, snap(by + headH - 1.0f), bw - 2.0f * k.bi, 1.5f, 0.0f, with_alpha(with_a(acc, 0x90), A), with_alpha(with_a(acc, 0x90), A));
    }
    auto section = [&](float y, const char* label, int count, int chevron) {   // chevron : 0 none, 1 folded, 2 open
        const float cy = snap(y + secH * 0.58f); char up[48]; lstrcpynA(up, label, sizeof(up));
        int l = lstrlenA(up); while (l && (up[l - 1] == ':' || up[l - 1] == ' ')) up[--l] = 0; CharUpperA(up);
        float tx = x0;
        if (chevron) { const float a = 4.0f * S, c0 = snap(x0 + 5.0f * S);
            if (chevron == 1) tri(dev, c0 + a, cy, c0 - a * 0.6f, cy - a, c0 - a * 0.6f, cy + a, with_alpha(acc, A));
            else tri(dev, c0, cy + a, c0 - a, cy - a * 0.6f, c0 + a, cy - a * 0.6f, with_alpha(acc, A));
            tx = x0 + 16.0f * S; }
        fo->begin(dev); const float tw = fo->measure(up, tzS);
        fo->draw_lc(dev, snap(tx), cy, up, tzS, with_alpha(acc, A), with_alpha(0xA0000000u, A), k.ow);
        float lineEnd = x1;
        if (count >= 0) { char c[12]; sprintf(c, "%d", count); const float cw2 = fo->measure(c, tzS), pw = cw2 + 14.0f * S, ph = snap(tzS * 1.45f), px = snap(x1 - pw);
            rrect(dev, px, snap(cy - ph * 0.5f), pw, ph, ph * 0.5f, with_alpha(with_a(acc, 0x38), A), with_alpha(with_a(acc, 0x22), A));
            fo->begin(dev); fo->draw_lc(dev, snap(px + 7.0f * S), cy, c, tzS, with_alpha(0xFFF4F6FAu, A), with_alpha(0xA0000000u, A), k.ow); lineEnd = px - 8.0f * S; }
        hbar_soft(dev, snap(tx + tw + 10.0f * S), cy, fmaxf(0.0f, lineEnd - (tx + tw + 10.0f * S)), 1.0f, acc & 0x00FFFFFFu, 0x60, 0.0f);
    };
    float y = by + headH + pad * 0.6f;
    // ---- CURRENT : a card
    section(y, L.hCur[0] ? L.hCur : gtr("Current", "En cours"), -1, 0); y += secH;
    int mrow = -1;
    {   const bool none = L.row[1].value < 0, on = cur == 1 && L.focused;
        const float cx = snap(x0 - 3.0f * S), cw = (x1 - x0) + 6.0f * S;
        rrect(dev, cx, snap(y), cw, cardH, snap(8.0f * S), with_alpha(none ? 0x30202A3Cu : with_a(acc, on ? 0x48 : 0x2C), A), with_alpha(0x50101624u, A));
        rrect_stroke(dev, cx, snap(y), cw, cardH, snap(8.0f * S), with_alpha(on ? 0xD0FFDA8Au : none ? 0x30C8D6EAu : with_a(acc, 0x90), A), on ? 1.6f * S : 1.0f);
        const float ly = snap(y + 9.0f * S + tzS * 0.7f), ny = snap(y + cardH - 9.0f * S - tzC * 0.75f);
        if (none) {
            fo->begin(dev); fo->draw_lc(dev, snap(x0 + 10.0f * S), snap(y + cardH * 0.5f), L.row[1].name[0] ? L.row[1].name : gtr("No current mission.", "Aucune mission en cours."), tz, with_alpha(on ? 0xFFE6ECF4u : 0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow);
        } else {
            const float c0 = snap(x0 + 12.0f * S), r = 6.0f * S;
            disc_glow(dev, c0, ny, r * 0.7f, with_alpha(with_a(acc, 0x70), A), 8.0f * S);
            fill_tri(dev, c0, ny - r, c0 + r, ny, c0 - r, ny, with_alpha(acc, A)); fill_tri(dev, c0 - r, ny, c0 + r, ny, c0, ny + r, with_alpha(acc, A));
            char up[40]; lstrcpynA(up, gtr("In progress", "En cours"), sizeof(up)); CharUpperA(up);
            fo->begin(dev);
            fo->draw_lc(dev, snap(x0 + 30.0f * S), ly, up, tzK, with_alpha(0xFF9AA6B8u, A), with_alpha(0xA0000000u, A), k.ow);
            fo->draw_lc(dev, snap(x0 + 30.0f * S), ny, L.row[1].name, tzC, with_alpha(on ? 0xFFFFFFFFu : 0xFFF4E8C8u, A), with_alpha(0xC8000000u, A), k.ow);
        }
        if (ms && ms->focused && ms->x >= cx && ms->x < cx + cw && ms->y >= y && ms->y < y + cardH) mrow = 1;
        y += cardH + snap(12.0f * S);
    }
    // ---- COMPLETED : the header (a chevron, the count ; a click folds / opens), then the timeline or one summary line
    const float secY = y;
    section(y, L.hDone[0] ? L.hDone : gtr("Completed", "Accomplies"), nd, nd ? (open ? 2 : 1) : 0); y += secH;
    if (ms && ms->focused && ms->clicked && nd && ms->x >= x0 && ms->x < x1 && ms->y >= secY && ms->y < secY + secH) g_msPin = open ? -1 : 1;
    if (!nd) {
        const char* t = gtr("No completed missions.", "Aucune mission accomplie."); for (int i = 3; i < L.count; ++i) if (L.row[i].value < 0 && L.row[i].name[0]) t = L.row[i].name;
        fo->begin(dev); fo->draw_lc(dev, snap(x0 + 4.0f * S), snap(y + rowH * 0.5f), t, tz, with_alpha(0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow);
    } else if (!open) {                                                   // folded : the latest one
        char t[120]; _snprintf(t, sizeof(t), "%s  %s", gtr("Latest :", "Derniere :"), L.row[done[nd - 1]].name); t[sizeof(t) - 1] = 0;
        fo->begin(dev); fo->draw_lc(dev, snap(x0 + 4.0f * S), snap(y + rowH * 0.5f), t, tz, with_alpha(0xFF9AA6B8u, A), with_alpha(0xA0000000u, A), k.ow);
    } else {
        if (moreUp) { char t[32]; sprintf(t, gtr("%d more", "%d de plus"), vTop); const float cy = snap(y + rowH * 0.35f);
            tri(dev, x0 + 10.0f * S, cy - 3.0f * S, x0 + 6.0f * S, cy + 2.0f * S, x0 + 14.0f * S, cy + 2.0f * S, with_alpha(0xFF8A96A8u, A));
            fo->begin(dev); fo->draw_lc(dev, snap(x0 + 22.0f * S), cy, t, tzK, with_alpha(0xFF8A96A8u, A), with_alpha(0xA0000000u, A), k.ow); y += rowH * 0.7f; }
        const float lineX = snap(x0 + 9.0f * S);
        // the spine : one hairline through the nodes
        if (nVis > 1) rrect(dev, lineX - 0.75f * S, snap(y + rowH * 0.5f), 1.5f * S, (nVis - 1) * rowH, 0.0f, with_alpha(0x507FD08Au, A), with_alpha(0x507FD08Au, A));
        // the cursor : a gold capsule gliding to its row
        if (curDi >= vTop && curDi < vTop + nVis && L.focused) {
            const float target = y + (curDi - vTop) * rowH; g_msCurY = g_msCurY < 0.0f ? target : g_msCurY + (target - g_msCurY) * fminf(1.0f, dt * 18.0f);
            const float cx = snap(x0 + 20.0f * S), cw = x1 - cx + 6.0f * S;
            rrect(dev, cx, snap(g_msCurY + 1.0f * S), cw, rowH - 2.0f * S, snap(6.0f * S), with_alpha(0x50FFDA8Au, A), with_alpha(0x2EFFDA8Au, A));
            rrect_stroke(dev, cx, snap(g_msCurY + 1.0f * S), cw, rowH - 2.0f * S, snap(6.0f * S), with_alpha(0xC8FFDA8Au, A), 1.5f * S);
        }
        for (int v = 0; v < nVis; ++v) {
            const DI& D = di[vTop + v]; const NativeMissions::Row& R = L.row[D.row];
            const float ry = y + v * rowH, cy = snap(ry + rowH * 0.5f);
            const bool on = vTop + v == curDi && L.focused, chapter = R.depth == 0;
            if (chapter) {                                                // a chapter / a mission : a green node with its check
                disc(dev, lineX, cy, 6.0f * S, with_alpha(0xFF2A4A34u, A));
                rrect_stroke(dev, lineX - 6.0f * S, cy - 6.0f * S, 12.0f * S, 12.0f * S, 6.0f * S, with_alpha(0xFF7FD08Au, A), 1.2f * S);
                seg_soft(dev, lineX - 3.0f * S, cy, lineX - 0.8f * S, cy + 2.6f * S, 1.5f * S, with_alpha(0xFF9CE27Au, A));
                seg_soft(dev, lineX - 0.8f * S, cy + 2.6f * S, lineX + 3.4f * S, cy - 3.0f * S, 1.5f * S, with_alpha(0xFF9CE27Au, A));
            } else disc(dev, lineX, cy, 2.6f * S, with_alpha(0xFF7FD08Au, A));   // a sub-mission : a small node
            float tx = x0 + 26.0f * S + indent * (float)R.depth;
            if (D.folded) { const float a = 3.5f * S; tri(dev, tx + a, cy, tx - a * 0.6f, cy - a, tx - a * 0.6f, cy + a, with_alpha(acc, A)); tx += 12.0f * S; }
            fo->begin(dev);
            fo->draw_lc(dev, snap(tx), cy, R.name, chapter ? tz : snap(tz * 0.94f), with_alpha(on ? 0xFFFFFFFFu : chapter ? 0xFFE6ECF4u : 0xFFB4BECCu, A), with_alpha(0xC8000000u, A), k.ow);
            char rt[24]; rt[0] = 0;
            if (D.folded) sprintf(rt, "+%d", D.folded); else if (D.num) sprintf(rt, "%d", D.num);
            if (rt[0]) { const float w2 = fo->measure(rt, tzS); fo->draw_lc(dev, snap(x1 - w2), cy, rt, tzS, with_alpha(D.folded ? acc : 0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow); }
            if (ms && ms->focused && ms->x >= x0 && ms->x < x1 && ms->y >= ry && ms->y < ry + rowH) mrow = D.row;
        }
        y += nVis * rowH;
        if (moreDn) { char t[32]; sprintf(t, gtr("%d more", "%d de plus"), nDi - vTop - nVis); const float cy = snap(y + rowH * 0.35f);
            tri(dev, x0 + 10.0f * S, cy + 3.0f * S, x0 + 6.0f * S, cy - 2.0f * S, x0 + 14.0f * S, cy - 2.0f * S, with_alpha(0xFF8A96A8u, A));
            fo->begin(dev); fo->draw_lc(dev, snap(x0 + 22.0f * S), cy, t, tzK, with_alpha(0xFF8A96A8u, A), with_alpha(0xA0000000u, A), k.ow); }
    }
    dSetTex(dev, 0, 0); cs(dev);
    // ---- the mouse : a row of the client's page (its entries 1.. are the page's rows top..)
    if (M0.open && L.focused) {
        g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH;
        const int ent = (mrow >= L.top && mrow < L.top + L.vis) ? mrow - L.top + 1 : 0;
        static float mv[2]; const bool moved = mouse_moved(ms, mv);
        if (ent && moved && mrow != g_msB.hoverRow && mrow != cur) native_gen_hover("miss00", ent);
        g_msB.hoverRow = mrow;
        if (ent && ms && ms->clicked) native_gen_pick("miss00", ent);
    } else g_msB.hoverRow = -1;
}
// ======== the JOURNAL (quest01 as data : native_journal) -- quests and Records of Eminence, readable ========
// One page per list : the header (the family, the title -- a quest area with its neighbours for L / R, the objective
// list's path --, how many), the rows (a quest : done / current / repeatable ; a category : its count and a chevron ;
// an objective : its state, its rewards, its progress bar), scrolled around the cursor, and for an objective the DETAIL
// strip : its description and its rewards in full. The client keeps the keys ; the mouse hovers / picks a page row.
namespace { Block g_jrB; unsigned g_jrMs = 0; float g_jrCurY = -1.0f; int g_jrTop = 0; }
static const char* jr_area_name(int a) {
    static const char* EN[11] = { "San d'Oria", "Bastok", "Windurst", "Jeuno", "Other Areas", "Outlands", "Aht Urhgan", "Crystal War", "Abyssea", "Adoulin", "Coalition" };
    return a >= 0 && a < 11 ? EN[a] : "";
}
static u32 jr_area_colour(int a) {
    static const u32 C[11] = { 0xFFE8706Au, 0xFF6AA8F0u, 0xFF7CCF7Au, 0xFFE8C060u, 0xFFB4BECCu, 0xFF9CC28Au, 0xFFF09A50u, 0xFFA88CF0u, 0xFF68D0D8u, 0xFF84DCA8u, 0xFFE0B060u };
    return a >= 0 && a < 11 ? C[a] : 0xFFE0B060u;
}
// greedy word wrap into at most maxL lines (the last one ends with "..." when cut)
static int wrap_lines(Font* fo, const char* t, float size, float w, char out[][120], int maxL) {
    int n = 0; const char* p = t;
    while (*p && n < maxL) {
        while (*p == ' ') ++p; if (!*p) break;
        char line[120]; int L = 0; const char* lastSp = 0; int lastL = 0;
        while (p[0] && L < 118) { line[L] = *p; line[L + 1] = 0;
            if (fo->measure(line, size) > w) { if (lastSp) { p = lastSp + 1; L = lastL; } break; }
            if (*p == ' ') { lastSp = p; lastL = L; } ++L; ++p; }
        line[L] = 0; lstrcpynA(out[n], line, 120); ++n;
        if (n == maxL && *p) { int l2 = lstrlenA(out[n - 1]); if (l2 > 3) lstrcpyA(out[n - 1] + l2 - 3, "..."); }
    }
    return n;
}
void journal_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_jrB.vis = 0.0f; g_jrB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_jrMs ? (float)(now - g_jrMs) / 1000.0f : 0.0f; g_jrMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeJournal& J0 = native_journal();
    static NativeJournal L; const bool up = J0.open && J0.ok;
    if (up) L = J0;
    if (!block_ease(g_jrB, up, now, dt)) { if (!J0.open) { g_jrCurY = -1.0f; g_jrTop = 0; } return; }
    const NativeGenMenus& G0 = native_gen_menus(); int uiW = 0, uiH = 0; short rx0 = 16, ry0 = 48;
    for (int i = 0; i < G0.np; ++i) if (!strcmp(G0.p[i].name, "quest01")) { uiW = G0.p[i].uiW; uiH = G0.p[i].uiH; rx0 = G0.p[i].rx0; ry0 = G0.p[i].ry0; }
    const Metrics k = metrics(f); const float S = k.S; const u32 dev = f.dev; Font* fo = f.font; const MouseState* ms = f.mouse;
    const float tz = k.tz, tzS = snap(k.tz * 0.80f), tzK = snap(k.tz * 0.74f), tzT = k.tz;
    const float pad = snap(7.0f * S) + k.bi, rowH = snap(k.tz * 1.75f), rowH2 = snap(k.tz * 2.6f);
    const bool roe = L.mode >= 2, quests = !roe;
    // ---- the names : family, title, subtitle, accent
    const char* kicker = quests ? gtr("Quests", "Quetes") : L.mode == 4 ? "Vana'Bout" : "Records of Eminence";
    char title[64] = "", subt[64] = "";
    if (quests) { lstrcpynA(title, jr_area_name(L.area), sizeof(title)); const char* c = strchr(L.title, ':'); lstrcpynA(subt, c ? c + 1 + (c[1] == ' ') : (L.mode ? gtr("Completed Quests", "Quetes accomplies") : gtr("Current Quests", "Quetes en cours")), sizeof(subt)); }
    else if (L.mode == 3) { lstrcpynA(title, L.depth > 0 && L.crumb[L.depth][0] ? L.crumb[L.depth] : gtr("Objective List", "Liste des objectifs"), sizeof(title));
        int o = 0; for (int i = 0; i < L.depth && o < 60; ++i) o += _snprintf(subt + o, sizeof(subt) - o, "%s%s", i ? "  >  " : "", i == 0 ? gtr("Objective List", "Liste des objectifs") : L.crumb[i]); subt[63] = 0; }
    else { lstrcpynA(title, L.title, sizeof(title)); char* sp = strstr(title, "   "); if (sp) *sp = 0; if (!title[0]) lstrcpynA(title, L.mode == 4 ? "Vana'Bout" : gtr("Current", "En cours"), sizeof(title)); }
    const u32 acc = quests ? jr_area_colour(L.area) : L.mode == 4 ? 0xFFFFA060u : 0xFF62BEF8u;
    // ---- the viewport
    const int maxRows = (int)fmaxf(5.0f, fminf(roe ? 9.0f : 13.0f, (f.screenH * 0.6f) / (roe ? rowH2 : rowH)));
    if (!L.count) g_jrTop = 0;
    if (L.cursor < g_jrTop + 1) g_jrTop = L.cursor - 1; if (L.cursor > g_jrTop + maxRows - 2) g_jrTop = L.cursor - maxRows + 2;
    if (g_jrTop > L.count - maxRows) g_jrTop = L.count - maxRows; if (g_jrTop < 0) g_jrTop = 0;
    const int nVis = L.count < maxRows ? L.count : maxRows;
    auto rh_of = [&](int r) { const NativeJournal::Row& R = L.row[r]; return roe && !R.category ? rowH2 : rowH; };
    float listH = 0.0f; for (int v = 0; v < nVis; ++v) listH += rh_of(g_jrTop + v);
    // the detail strip : the cursor's objective
    const NativeJournal::Row* CR = L.count ? &L.row[L.cursor] : 0;
    const bool detail = roe && CR && !CR->category && CR->name[0];
    char dl[4][120]; int nDl = 0; const float headH = snap(tzK * 1.5f + tzT * 1.6f + (subt[0] ? tzS * 1.4f : 0.0f) + 14.0f * S);
    const float bw = keep_width(g_jrB, fmaxf(snap(300.0f * S), fminf(f.screenW * 0.30f, snap(380.0f * S))));
    const float x0r = pad, x1r = bw - pad;
    if (detail) nDl = wrap_lines(fo, native_journal_desc((unsigned)CR->value), tzS, x1r - x0r - 4.0f * S, dl, 3);
    const float detH = detail ? snap(12.0f * S + tzS * 1.5f * (float)nDl + tzS * 2.4f + 16.0f * S) : 0.0f;
    const float footH = L.count > nVis ? snap(tzS * 2.2f) : 0.0f;
    const float bh = snap(headH + pad * 0.6f + (L.count ? listH : rowH) + footH + (detail ? snap(12.0f * S) + detH : 0.0f) + pad);
    // ---- place
    const float sx = uiW > 0 ? f.screenW / (float)uiW : 1.0f, sy = uiH > 0 ? f.screenH / (float)uiH : 1.0f;
    float bx = snap((float)rx0 * sx), by = snap((float)ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    const float tO = ease_out(((float)(now - g_jrB.openMs) / 1000.0f) / 0.09f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_jrB.vis * tO; if (A <= 0.0f) return;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float x0 = bx + pad, x1 = bx + bw - pad;
    // ---- the header
    rrect_topcaps(dev, bx + k.bi, by + k.bi, bw - 2.0f * k.bi, headH - k.bi, snap(6.0f * S), with_alpha(with_a(acc, 0x50), A), with_alpha(with_a(acc, 0x0A), A));
    {   char up[48]; lstrcpynA(up, kicker, sizeof(up)); CharUpperA(up);
        float ky = by + snap(10.0f * S);
        fo->begin(dev);
        fo->draw_lc(dev, snap(x0), snap(ky + tzK * 0.7f), up, tzK, with_alpha(acc, A), with_alpha(0xA0000000u, A), k.ow); ky += tzK * 1.5f;
        fo->draw_lc(dev, snap(x0), snap(ky + tzT * 0.8f), title, tzT, with_alpha(0xFFF4E8C8u, A), with_alpha(0xC8000000u, A), k.ow); ky += tzT * 1.6f;
        if (subt[0]) fo->draw_lc(dev, snap(x0), snap(ky + tzS * 0.5f), subt, tzS, with_alpha(0xFFB4BECCu, A), with_alpha(0xA0000000u, A), k.ow);
        // the right : the count (RoE current : n / 30 with a bar) ; a quest area : its neighbours (L / R)
        char c[48]; int a2 = 0, b2 = 0;
        if (L.mode == 2) { sprintf(c, "%d/30", L.accepted); a2 = L.accepted; b2 = 30; }
        else if (L.mode == 3 && L.catOk && L.catTotal > 0) { sprintf(c, gtr("%d/%d done", "%d/%d faits"), L.catDone, L.catTotal); a2 = L.catDone; b2 = L.catTotal; }
        else if (quests) sprintf(c, gtr("%d quests", "%d quetes"), L.count);
        else sprintf(c, "%d", L.count);
        const float barW = b2 ? snap(54.0f * S) : 0.0f, cw = fo->measure(c, tzS) + barW + (b2 ? 34.0f : 20.0f) * S, ch = snap(tzS * 1.8f), cx = snap(x1 - cw), cy = snap(by + snap(10.0f * S));
        rrect(dev, cx, cy, cw, ch, ch * 0.5f, with_alpha(with_a(acc, 0x3C), A), with_alpha(with_a(acc, 0x22), A));
        rrect_stroke(dev, cx, cy, cw, ch, ch * 0.5f, with_alpha(with_a(acc, 0x80), A), 1.0f);
        float tx = cx + 10.0f * S;
        if (b2) { const float bh2 = snap(5.0f * S), by2 = snap(cy + ch * 0.5f - bh2 * 0.5f);
            rrect(dev, tx, by2, barW, bh2, bh2 * 0.5f, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
            const float fw = snap(barW * fminf(1.0f, (float)a2 / (float)b2)); if (fw > 1.0f) rrect(dev, tx, by2, fw, bh2, bh2 * 0.5f, with_alpha(acc, A), with_alpha(with_a(acc, 0xB0), A));
            tx += barW + 10.0f * S; }
        fo->begin(dev); fo->draw_lc(dev, snap(tx), snap(cy + ch * 0.5f), c, tzS, with_alpha(0xFFF4F6FAu, A), with_alpha(0xA0000000u, A), k.ow);
        if (quests) {                                                    // L / R : the previous / next area
            const int pa = (L.area + 10) % 11, na = (L.area + 1) % 11; char lr[80]; _snprintf(lr, sizeof(lr), "<  %s     %s  >", jr_area_name(pa), jr_area_name(na)); lr[79] = 0;
            const float lw = fo->measure(lr, tzK); fo->draw_lc(dev, snap(x1 - lw), snap(by + headH - 10.0f * S - tzK * 0.5f), lr, tzK, with_alpha(0xFF8A96A8u, A), with_alpha(0xA0000000u, A), k.ow);
        }
        rrect(dev, bx + k.bi, snap(by + headH - 1.0f), bw - 2.0f * k.bi, 1.5f, 0.0f, with_alpha(with_a(acc, 0x90), A), with_alpha(with_a(acc, 0x90), A));
    }
    float y = by + headH + pad * 0.6f;
    int mrow = -1;
    if (!L.count) {
        fo->begin(dev); fo->draw_lc(dev, snap(x0 + 4.0f * S), snap(y + rowH * 0.5f), roe ? gtr("No objectives.", "Aucun objectif.") : gtr("No quests here.", "Aucune quete ici."), tz, with_alpha(0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow);
        y += rowH;
    } else {
        // the cursor
        {   float ty = y; for (int r = g_jrTop; r < L.cursor; ++r) ty += rh_of(r);
            if (L.cursor >= g_jrTop && L.cursor < g_jrTop + nVis && L.focused) {
                g_jrCurY = g_jrCurY < 0.0f ? ty : g_jrCurY + (ty - g_jrCurY) * fminf(1.0f, dt * 18.0f);
                const float h = rh_of(L.cursor), cx = snap(x0 - 3.0f * S), cw = (x1 - x0) + 6.0f * S;
                rrect(dev, cx, snap(g_jrCurY + 1.0f * S), cw, h - 2.0f * S, snap(6.0f * S), with_alpha(0x50FFDA8Au, A), with_alpha(0x2EFFDA8Au, A));
                rrect_stroke(dev, cx, snap(g_jrCurY + 1.0f * S), cw, h - 2.0f * S, snap(6.0f * S), with_alpha(0xC8FFDA8Au, A), 1.5f * S); } }
        float ry = y;
        for (int v = 0; v < nVis; ++v) {
            const int r = g_jrTop + v; const NativeJournal::Row& R = L.row[r]; const float h = rh_of(r);
            const bool on = r == L.cursor && L.focused;
            const bool tal = R.category && R.tallyOk && R.objTotal > 0, full = tal && R.objDone >= R.objTotal;   // a category's done / total
            const u32 fc = full ? 0xFF9CE27Au : acc;
            if (!on && (v & 1)) rrect(dev, snap(x0 - 8.0f * S), snap(ry), (x1 - x0) + 16.0f * S, h, snap(4.0f * S), with_alpha(0x0CFFFFFFu, A), with_alpha(0x0CFFFFFFu, A));
            const float cy = snap(ry + (h == rowH2 ? h * 0.33f : h * 0.5f)), ix = snap(x0 + 8.0f * S);
            // the state icon
            if (R.category) {                                             // a folder : a small accent tile
                rrect(dev, ix - 6.0f * S, cy - 5.0f * S, 12.0f * S, 10.0f * S, 2.0f * S, with_alpha(with_a(fc, 0xB0), A), with_alpha(with_a(fc, 0x80), A));
                rrect(dev, ix - 6.0f * S, cy - 7.0f * S, 6.0f * S, 3.0f * S, 1.0f * S, with_alpha(with_a(fc, 0xB0), A), with_alpha(with_a(fc, 0xB0), A));
            } else if (R.ready) {                                         // a reward to claim : a gold disc with a glow
                disc_glow(dev, ix, cy, 4.5f * S, with_alpha(0x90FFDA8Au, A), 7.0f * S); disc(dev, ix, cy, 4.5f * S, with_alpha(0xFFFFDA8Au, A));
            } else if (R.done || R.locked) {                              // done : a green check
                const u32 gc = R.locked ? 0xFF6E8A74u : 0xFF9CE27Au;
                seg_soft(dev, ix - 5.0f * S, cy, ix - 1.5f * S, cy + 4.0f * S, 2.0f * S, with_alpha(gc, A));
                seg_soft(dev, ix - 1.5f * S, cy + 4.0f * S, ix + 6.0f * S, cy - 5.0f * S, 2.0f * S, with_alpha(gc, A));
            } else if (R.current || R.accepted) {                         // in progress : a diamond in the accent
                const float rr = 4.5f * S; fill_tri(dev, ix, cy - rr, ix + rr, cy, ix - rr, cy, with_alpha(acc, A)); fill_tri(dev, ix - rr, cy, ix + rr, cy, ix, cy + rr, with_alpha(acc, A));
            } else disc(dev, ix, cy, 2.5f * S, with_alpha(0xFF6E7A8Cu, A));
            // the name
            const u32 lc = on ? 0xFFFFFFFFu : full ? 0xFFC8F0B4u : R.locked ? 0xFF8A94A4u : R.ready ? 0xFFFFE9B0u : 0xFFE6ECF4u;
            const float nx = snap(x0 + 26.0f * S);
            fo->begin(dev); fo->draw_lc(dev, nx, cy, R.name[0] ? R.name : "...", tz, with_alpha(lc, A), with_alpha(0xC8000000u, A), k.ow);
            // the right of the first line : a category's count, a quest's repeatable mark, an objective's rewards
            float rx = x1;
            auto chip = [&](const char* t, u32 col) { const float w = fo->measure(t, tzK) + 12.0f * S, hh = snap(tzK * 1.6f), px = snap(rx - w);
                rrect(dev, px, snap(cy - hh * 0.5f), w, hh, hh * 0.5f, with_alpha(with_a(col, 0x30), A), with_alpha(with_a(col, 0x1C), A));
                fo->begin(dev); fo->draw_lc(dev, snap(px + 6.0f * S), cy, t, tzK, with_alpha(col, A), with_alpha(0xA0000000u, A), k.ow); rx = px - 6.0f * S; };
            if (R.category) { char t[16]; sprintf(t, "%d", R.children); const float a = 3.5f * S;
                tri(dev, x1, cy, x1 - a * 1.6f, cy - a, x1 - a * 1.6f, cy + a, with_alpha(0xFF8A96A8u, A)); rx = x1 - 12.0f * S;
                if (tal) {                                                // done / total : a chip (green when all done) + a small bar
                    sprintf(t, "%d/%d", R.objDone, R.objTotal); chip(t, fc);
                    const float mw = snap(54.0f * S), mh = snap(4.0f * S), mx = snap(rx - mw), my = snap(cy - mh * 0.5f);
                    rrect(dev, mx, my, mw, mh, mh * 0.5f, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
                    const float fw = snap(mw * fminf(1.0f, (float)R.objDone / (float)R.objTotal));
                    if (fw > 1.0f) rrect(dev, mx, my, fw, mh, mh * 0.5f, with_alpha(with_a(fc, 0xF0), A), with_alpha(with_a(fc, 0xB0), A));
                    rx = mx - 8.0f * S; }
                else if (R.children > 0) chip(t, acc); }
            else if (quests) { if (R.repeatable) chip(gtr("Repeatable", "Repetable"), 0xFF8CC8FFu); if (R.current && R.done) chip(gtr("Again", "A nouveau"), acc); }
            else {
                char t[24];
                if (R.ready) chip(gtr("Claim!", "A recuperer !"), 0xFFFFDA8Au);
                if (R.sparks > 0) { sprintf(t, "%d Sp", R.sparks); chip(t, 0xFFFFC857u); }
                if (R.acc > 0) { sprintf(t, "%d Acc", R.acc); chip(t, 0xFFC09CFFu); }
                if (R.repeatable) chip("R", 0xFF8CC8FFu);
            }
            // an objective's second line : its progress bar and count
            if (h == rowH2) {
                const int req = R.required > 0 ? R.required : 1, pr = R.locked && !R.accepted ? req : R.progress;
                char t[32]; sprintf(t, "%d/%d", pr, req);
                const float cy2 = snap(ry + h * 0.72f), vw = fo->measure(t, tzS), bx2 = nx, bw2 = fmaxf(10.0f, x1 - vw - 12.0f * S - bx2), bh2 = snap(5.0f * S);
                rrect(dev, bx2, snap(cy2 - bh2 * 0.5f), bw2, bh2, bh2 * 0.5f, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
                const float fr = fminf(1.0f, (float)pr / (float)req), fw = snap(bw2 * fr);
                const bool full = pr >= req;
                if (fw > 1.0f) rrect(dev, bx2, snap(cy2 - bh2 * 0.5f), fw, bh2, bh2 * 0.5f, with_alpha(full ? 0xF09CE27Au : R.accepted ? with_a(acc, 0xF0) : 0x90808A9Au, A), with_alpha(full ? 0xD070B060u : R.accepted ? with_a(acc, 0xB0) : 0x70606A7Au, A));
                fo->begin(dev); fo->draw_lc(dev, snap(x1 - vw), cy2, t, tzS, with_alpha(full ? 0xFF9CE27Au : R.accepted ? 0xFFFFE9B0u : 0xFF8A96A8u, A), with_alpha(0xC8000000u, A), k.ow);
            }
            if (ms && ms->focused && ms->x >= x0 - 8.0f * S && ms->x < x1 + 8.0f * S && ms->y >= ry && ms->y < ry + h) mrow = r;
            ry += h;
        }
        y = ry;
        if (L.count > nVis) {                                             // the footer : where, how many more ; a scrollbar
            const int last = g_jrTop + nVis; char ft[48]; sprintf(ft, "%d-%d / %d", g_jrTop + 1, last, L.count);
            const float fy = snap(y + footH * 0.5f), fw = fo->measure(ft, tzS);
            fo->begin(dev); fo->draw_lc(dev, snap(x1 - fw), fy, ft, tzS, with_alpha(0xFF9AA6B8u, A), with_alpha(0xA0000000u, A), k.ow);
            const float ax = snap(x1 - fw - 16.0f * S), aa = 3.5f * S;
            tri(dev, ax, fy - aa * 2.0f, ax - aa, fy - aa * 0.6f, ax + aa, fy - aa * 0.6f, g_jrTop > 0 ? with_alpha(acc, A) : with_alpha(0x40FFFFFFu, A));
            tri(dev, ax, fy + aa * 2.0f, ax - aa, fy + aa * 0.6f, ax + aa, fy + aa * 0.6f, last < L.count ? with_alpha(acc, A) : with_alpha(0x40FFFFFFu, A));
            const float tx = snap(bx + bw - pad * 0.45f), tw = snap(3.0f * S), th = listH, y0l = by + headH + pad * 0.6f;
            rrect(dev, tx, snap(y0l), tw, th, tw * 0.5f, with_alpha(0x40FFFFFFu, A), with_alpha(0x40FFFFFFu, A));
            const float kh = fmaxf(12.0f * S, th * (float)nVis / (float)L.count), ky = y0l + (th - kh) * (float)g_jrTop / (float)(L.count - nVis);
            rrect(dev, tx, snap(ky), tw, snap(kh), tw * 0.5f, with_alpha(acc, A), with_alpha(with_a(acc, 0xC0), A));
            y += footH;
        }
    }
    // ---- the detail strip : the cursor's objective -- its description, its rewards
    if (detail) {
        y += snap(12.0f * S);
        rrect(dev, snap(x0 - 6.0f * S), snap(y), (x1 - x0) + 12.0f * S, detH, snap(7.0f * S), with_alpha(0x50202A3Cu, A), with_alpha(0x60101624u, A));
        rrect_stroke(dev, snap(x0 - 6.0f * S), snap(y), (x1 - x0) + 12.0f * S, detH, snap(7.0f * S), with_alpha(with_a(acc, 0x50), A), 1.0f);
        float ty = y + 10.0f * S;
        fo->begin(dev);
        for (int i = 0; i < nDl; ++i) { fo->draw_lc(dev, snap(x0 + 4.0f * S), snap(ty + tzS * 0.7f), dl[i], tzS, with_alpha(0xFFC9D3E0u, A), with_alpha(0xA0000000u, A), k.ow); ty += tzS * 1.5f; }
        ty += tzS * 0.4f;
        char rw[160]; int o = _snprintf(rw, sizeof(rw), "%s  %d Sparks  .  %d EXP", gtr("Rewards :", "Recompenses :"), CR->sparks, CR->exp);
        if (CR->cap > 0) o += _snprintf(rw + o, sizeof(rw) - o, "  .  %d CAP", CR->cap);
        if (CR->acc > 0) o += _snprintf(rw + o, sizeof(rw) - o, "  .  %d Accolades", CR->acc);
        rw[159] = 0;
        fo->draw_lc(dev, snap(x0 + 4.0f * S), snap(ty + tzS * 0.7f), rw, tzS, with_alpha(0xFFFFE9B0u, A), with_alpha(0xA0000000u, A), k.ow);
        const char* rp = CR->repeatable ? gtr("Repeatable", "Repetable") : gtr("Not repeatable", "Non repetable");
        const float rpw = fo->measure(rp, tzK); fo->draw_lc(dev, snap(x1 - rpw), snap(ty + tzS * 0.7f), rp, tzK, with_alpha(CR->repeatable ? 0xFF8CC8FFu : 0xFF8A96A8u, A), with_alpha(0xA0000000u, A), k.ow);
    }
    dSetTex(dev, 0, 0); cs(dev);
    // ---- the mouse : a row of the client's page
    if (J0.open && L.focused) {
        g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH;
        const int ent = (mrow >= L.top && mrow < L.top + L.vis) ? mrow - L.top + 1 : 0;
        static float mv[2]; const bool moved = mouse_moved(ms, mv);
        if (ent && moved && mrow != g_jrB.hoverRow && mrow != L.cursor) native_gen_hover("quest01", ent);
        g_jrB.hoverRow = mrow;
        if (ent && ms && ms->clicked) native_gen_pick("quest01", ent);
    } else g_jrB.hoverRow = -1;
}
// ======== a MISSION's page (miss00 state 2 : a row validated) -- its name, current / completed, its orders ========
// The client draws the name and the DAT's "Mission Orders" in its 8-row window ; AioHUD : a card in the category's
// accent, the state on a chip, the orders wrapped in full (the DAT's line breaks kept). No keys of its own : the client's
// Cancel goes back to the list.
namespace { Block g_mdB; unsigned g_mdMs = 0; }
void mission_detail_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_mdB.vis = 0.0f; g_mdB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_mdMs ? (float)(now - g_mdMs) / 1000.0f : 0.0f; g_mdMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeMissions& M0 = native_missions();
    static NativeMissions L; const bool up = M0.open && M0.state == 2 && M0.detailOk;
    if (up) L = M0;
    if (!block_ease(g_mdB, up, now, dt) || !L.dName[0]) return;
    const NativeGenMenus& G0 = native_gen_menus(); int uiW = 0, uiH = 0; short rx0 = 16, ry0 = 48;
    for (int i = 0; i < G0.np; ++i) if (!strcmp(G0.p[i].name, "miss00")) { uiW = G0.p[i].uiW; uiH = G0.p[i].uiH; rx0 = G0.p[i].rx0; ry0 = G0.p[i].ry0; }
    const Metrics k = metrics(f); const float S = k.S; const u32 dev = f.dev; Font* fo = f.font;
    const float tz = k.tz, tzS = snap(k.tz * 0.80f), tzK = snap(k.tz * 0.74f), tzT = k.tz;
    const float pad = snap(7.0f * S) + k.bi;
    const u32 acc = panel_accent("miss00", L.title);
    const u32 sc = L.detailCurrent ? acc : 0xFF9CE27Au;
    // ---- the orders : each DAT line wrapped to the box
    const float bw = keep_width(g_mdB, fmaxf(snap(300.0f * S), fminf(f.screenW * 0.30f, snap(380.0f * S))));
    const float tw = bw - 2.0f * pad;
    static char dl[22][120]; int nDl = 0;
    {   const char* p = L.dDesc;
        while (*p && nDl < 22) {
            char para[700]; int n = 0; while (p[n] && p[n] != '\n' && n < 699) { para[n] = p[n]; ++n; } para[n] = 0;
            if (n) nDl += wrap_lines(fo, para, tz, tw, dl + nDl, 22 - nDl);
            p += n; if (*p == '\n') ++p;
        } }
    // no orders in the DAT (the final mission of a finished story : RotZ / CoP "The Last Verse" are an empty line, measured 2026-11-22)
    const char* none = L.detailCurrent ? gtr("No further orders : this story is complete.", "Plus d'ordres : cette histoire est terminee.")
                                       : gtr("No orders recorded for this mission.", "Aucun ordre pour cette mission.");
    const float headH = snap(tzK * 1.5f + tzT * 1.6f + 14.0f * S), chipH = snap(tzS * 1.8f), lineH = snap(tz * 1.45f);
    const float bh = snap(headH + pad * 0.7f + chipH + 12.0f * S + (nDl ? nDl : 1) * lineH + 10.0f * S + tzS * 1.6f + pad);
    // ---- place : the client's window's corner
    const float sx = uiW > 0 ? f.screenW / (float)uiW : 1.0f, sy = uiH > 0 ? f.screenH / (float)uiH : 1.0f;
    float bx = snap((float)rx0 * sx), by = snap((float)ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    const float tO = ease_out(((float)(now - g_mdB.openMs) / 1000.0f) / 0.09f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_mdB.vis * tO; if (A <= 0.0f) return;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float x0 = bx + pad, x1 = bx + bw - pad;
    // ---- the header : MISSIONS / the category, then the mission's name
    rrect_topcaps(dev, bx + k.bi, by + k.bi, bw - 2.0f * k.bi, headH - k.bi, snap(6.0f * S), with_alpha(with_a(acc, 0x50), A), with_alpha(with_a(acc, 0x0A), A));
    float y = by + snap(10.0f * S);
    {   char up[64]; _snprintf(up, sizeof(up), "%s  -  %s", gtr("Missions", "Missions"), L.title[0] ? L.title : ""); up[63] = 0; CharUpperA(up);
        fo->begin(dev);
        fo->draw_lc(dev, snap(x0), snap(y + tzK * 0.7f), up, tzK, with_alpha(acc, A), with_alpha(0xA0000000u, A), k.ow); y += tzK * 1.5f;
        fo->draw_lc(dev, snap(x0), snap(y + tzT * 0.8f), L.dName, tzT, with_alpha(0xFFF4E8C8u, A), with_alpha(0xC8000000u, A), k.ow);
        rrect(dev, bx + k.bi, snap(by + headH - 1.0f), bw - 2.0f * k.bi, 1.5f, 0.0f, with_alpha(with_a(acc, 0x90), A), with_alpha(with_a(acc, 0x90), A)); }
    y = by + headH + pad * 0.7f;
    // ---- the state chip : In progress (a diamond, the accent) / Completed (a check, green)
    {   const char* t = L.detailCurrent ? gtr("In progress", "En cours") : gtr("Completed", "Accomplie");
        const float cw = fo->measure(t, tzS) + 30.0f * S, cy = snap(y + chipH * 0.5f);
        rrect(dev, snap(x0), snap(y), cw, chipH, chipH * 0.5f, with_alpha(with_a(sc, 0x34), A), with_alpha(with_a(sc, 0x1E), A));
        rrect_stroke(dev, snap(x0), snap(y), cw, chipH, chipH * 0.5f, with_alpha(with_a(sc, 0x90), A), 1.0f);
        const float ix = snap(x0 + 12.0f * S);
        if (L.detailCurrent) { const float r = 4.0f * S; fill_tri(dev, ix, cy - r, ix + r, cy, ix - r, cy, with_alpha(sc, A)); fill_tri(dev, ix - r, cy, ix + r, cy, ix, cy + r, with_alpha(sc, A)); }
        else { seg_soft(dev, ix - 3.5f * S, cy, ix - 1.0f * S, cy + 3.0f * S, 1.6f * S, with_alpha(sc, A)); seg_soft(dev, ix - 1.0f * S, cy + 3.0f * S, ix + 4.0f * S, cy - 3.5f * S, 1.6f * S, with_alpha(sc, A)); }
        fo->begin(dev); fo->draw_lc(dev, snap(x0 + 22.0f * S), cy, t, tzS, with_alpha(0xFFF4F6FAu, A), with_alpha(0xA0000000u, A), k.ow);
        y += chipH + 12.0f * S; }
    // ---- the orders : a line starting with a word and ':' (the DAT's "Mission Orders:") in the accent, the rest light
    fo->begin(dev);
    if (!nDl) fo->draw_lc(dev, snap(x0), snap(y + lineH * 0.5f), none, tz, with_alpha(0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow);
    for (int i = 0; i < nDl; ++i) {
        const int l = lstrlenA(dl[i]); const bool head = l > 1 && l < 40 && dl[i][l - 1] == ':';
        fo->draw_lc(dev, snap(x0), snap(y + lineH * 0.5f), dl[i], tz, with_alpha(head ? acc : 0xFFDCE2EAu, A), with_alpha(0xB0000000u, A), k.ow);
        y += lineH; }
    if (!nDl) y += lineH;
    // ---- the hint : the client's Cancel goes back
    y += 10.0f * S;
    fo->draw_lc(dev, snap(x0), snap(y + tzS * 0.6f), gtr("Cancel : back to the list", "Annuler : retour a la liste"), tzS, with_alpha(0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow);
    (void)x1;
    dSetTex(dev, 0, 0); cs(dev);
    if (L.focused) { g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH; }
}
// ======== KEY ITEMS (evitem as data : native_key_items) -- the categories with their tallies, a category's whole list ========
// The header : KEY ITEMS / the category (its colour), how many owned, how many new. The categories : a folder in its
// colour, owned / total with a bar (green when complete), a gold "n new" chip. A category's items : a bullet, a glowing
// gold dot + "New" for one never examined. Under the list : the cursor item's description (the DAT) ; the description
// page (state 3) shows it in full. The client keeps the keys ; the mouse hovers / picks a row of its page.
namespace { Block g_kiB; unsigned g_kiMs = 0; float g_kiCurY = -1.0f; int g_kiTop = 0; }
static u32 ki_colour(int c) {
    static const u32 C[12] = { 0xFFF09A50u, 0xFFE8C060u, 0xFF68D0D8u, 0xFFA88CF0u, 0xFF84DCA8u, 0xFFD8A070u, 0xFF9CD070u, 0xFF6AA8F0u, 0xFFB4BECCu, 0xFFF080B0u, 0xFFE8706Au, 0xFF7CCF7Au };
    return c >= 0 ? C[c % 12] : 0xFFE8C060u;
}
void key_items_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_kiB.vis = 0.0f; g_kiB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_kiMs ? (float)(now - g_kiMs) / 1000.0f : 0.0f; g_kiMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeKeyItems& K0 = native_key_items();
    static NativeKeyItems L; const bool up = K0.open && K0.ok;
    if (up) L = K0;
    if (!block_ease(g_kiB, up, now, dt)) { if (!K0.open) { g_kiCurY = -1.0f; g_kiTop = 0; } return; }
    const Metrics k = metrics(f); const float S = k.S; const u32 dev = f.dev; Font* fo = f.font; const MouseState* ms = f.mouse;
    const float tz = k.tz, tzS = snap(k.tz * 0.80f), tzK = snap(k.tz * 0.74f), tzT = k.tz;
    const float pad = snap(7.0f * S) + k.bi, rowH = snap(k.tz * 1.75f);
    const bool cats = L.state == 1, page = L.state == 3;
    const u32 acc = cats ? 0xFFE8C060u : ki_colour(L.catColour);
    char title[64], subt[96] = "";
    if (cats) { lstrcpynA(title, gtr("Key Items", "Objets cles"), sizeof(title)); _snprintf(subt, sizeof(subt), gtr("%d owned of %d", "%d possedes sur %d"), L.ownedAll, L.totalAll); subt[95] = 0; }
    else { lstrcpynA(title, L.title[0] ? L.title : gtr("Key Items", "Objets cles"), sizeof(title)); _snprintf(subt, sizeof(subt), "%s  >  %s", gtr("Key Items", "Objets cles"), title); subt[95] = 0; }
    // ---- the viewport
    const int maxRows = (int)fmaxf(5.0f, fminf(13.0f, (f.screenH * 0.55f) / rowH));
    if (!L.count) g_kiTop = 0;
    if (L.cursor < g_kiTop + 1) g_kiTop = L.cursor - 1; if (L.cursor > g_kiTop + maxRows - 2) g_kiTop = L.cursor - maxRows + 2;
    if (g_kiTop > L.count - maxRows) g_kiTop = L.count - maxRows; if (g_kiTop < 0) g_kiTop = 0;
    const int nVis = L.count < maxRows ? L.count : maxRows;
    const float listH = (float)(nVis ? nVis : 1) * rowH;
    // ---- the description : under the list (3 lines), or the page in full
    const NativeKeyItems::Row* CR = L.count ? &L.row[L.cursor] : 0;
    const bool detail = !cats && CR && CR->name[0];
    const float bw = keep_width(g_kiB, fmaxf(snap(300.0f * S), fminf(f.screenW * 0.30f, snap(380.0f * S))));
    static char dl[16][120]; int nDl = 0;
    if (detail) { const char* p = L.desc; const int maxL = page ? 16 : 4;
        while (*p && nDl < maxL) { char para[700]; int n = 0; while (p[n] && p[n] != '\n' && n < 699) { para[n] = p[n]; ++n; } para[n] = 0;
            if (n) nDl += wrap_lines(fo, para, tzS, bw - 2.0f * pad - 4.0f * S, dl + nDl, maxL - nDl);
            p += n; if (*p == '\n') ++p; } }
    const float headH = snap(tzK * 1.5f + tzT * 1.6f + tzS * 1.4f + 14.0f * S);
    const float detH = detail ? snap(12.0f * S + tzS * 1.6f + tzS * 1.5f * (float)(nDl ? nDl : 1) + 12.0f * S) : 0.0f;
    const float footH = L.count > nVis ? snap(tzS * 2.2f) : 0.0f;
    const float bh = snap(headH + pad * 0.6f + listH + footH + (detail ? snap(12.0f * S) + detH : 0.0f) + pad);
    // ---- place : the client's window's corner (16,48 of its UI)
    const float sx = L.uiW > 0 ? f.screenW / (float)L.uiW : 1.0f, sy = L.uiH > 0 ? f.screenH / (float)L.uiH : 1.0f;
    float bx = snap((float)L.rx0 * sx), by = snap((float)L.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    const float tO = ease_out(((float)(now - g_kiB.openMs) / 1000.0f) / 0.09f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_kiB.vis * tO; if (A <= 0.0f) return;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float x0 = bx + pad, x1 = bx + bw - pad;
    // ---- the header
    rrect_topcaps(dev, bx + k.bi, by + k.bi, bw - 2.0f * k.bi, headH - k.bi, snap(6.0f * S), with_alpha(with_a(acc, 0x50), A), with_alpha(with_a(acc, 0x0A), A));
    {   char up[48]; lstrcpynA(up, gtr("Key Items", "Objets cles"), sizeof(up)); CharUpperA(up);
        float ky = by + snap(10.0f * S);
        fo->begin(dev);
        fo->draw_lc(dev, snap(x0), snap(ky + tzK * 0.7f), up, tzK, with_alpha(acc, A), with_alpha(0xA0000000u, A), k.ow); ky += tzK * 1.5f;
        fo->draw_lc(dev, snap(x0), snap(ky + tzT * 0.8f), title, tzT, with_alpha(0xFFF4E8C8u, A), with_alpha(0xC8000000u, A), k.ow); ky += tzT * 1.6f;
        fo->draw_lc(dev, snap(x0), snap(ky + tzS * 0.5f), subt, tzS, with_alpha(0xFFB4BECCu, A), with_alpha(0xA0000000u, A), k.ow);
        // the right : how many (a category : its list's size) ; the new ones (gold)
        float rx = x1; const float ch = snap(tzS * 1.8f), cy = snap(by + snap(10.0f * S));
        auto pill = [&](const char* t, u32 col) { const float cw = fo->measure(t, tzS) + 20.0f * S, cx = snap(rx - cw);
            rrect(dev, cx, cy, cw, ch, ch * 0.5f, with_alpha(with_a(col, 0x3C), A), with_alpha(with_a(col, 0x22), A));
            rrect_stroke(dev, cx, cy, cw, ch, ch * 0.5f, with_alpha(with_a(col, 0x80), A), 1.0f);
            fo->begin(dev); fo->draw_lc(dev, snap(cx + 10.0f * S), snap(cy + ch * 0.5f), t, tzS, with_alpha(0xFFF4F6FAu, A), with_alpha(0xA0000000u, A), k.ow); rx = cx - 6.0f * S; };
        char c[32];
        if (cats) { sprintf(c, "%d", L.ownedAll); pill(c, acc); if (L.newAll > 0) { sprintf(c, gtr("%d new", "%d nouveaux"), L.newAll); pill(c, 0xFFFFDA8Au); } }
        else { int nn = 0; for (int i = 0; i < L.count; ++i) if (L.row[i].isNew) ++nn;
            sprintf(c, "%d", L.count); pill(c, acc); if (nn) { sprintf(c, gtr("%d new", "%d nouveaux"), nn); pill(c, 0xFFFFDA8Au); } }
        rrect(dev, bx + k.bi, snap(by + headH - 1.0f), bw - 2.0f * k.bi, 1.5f, 0.0f, with_alpha(with_a(acc, 0x90), A), with_alpha(with_a(acc, 0x90), A));
    }
    float y = by + headH + pad * 0.6f;
    int mrow = -1;
    if (!L.count) { fo->begin(dev); fo->draw_lc(dev, snap(x0 + 4.0f * S), snap(y + rowH * 0.5f), gtr("You do not possess any key items.", "Tu ne possedes aucun objet cle."), tz, with_alpha(0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow); }
    else {
        // the cursor : a gold capsule gliding to its row
        if (L.cursor >= g_kiTop && L.cursor < g_kiTop + nVis && L.focused) {
            const float ty = y + (float)(L.cursor - g_kiTop) * rowH;
            g_kiCurY = g_kiCurY < 0.0f ? ty : g_kiCurY + (ty - g_kiCurY) * fminf(1.0f, dt * 18.0f);
            const float cx = snap(x0 - 3.0f * S), cw = (x1 - x0) + 6.0f * S;
            rrect(dev, cx, snap(g_kiCurY + 1.0f * S), cw, rowH - 2.0f * S, snap(6.0f * S), with_alpha(0x50FFDA8Au, A), with_alpha(0x2EFFDA8Au, A));
            rrect_stroke(dev, cx, snap(g_kiCurY + 1.0f * S), cw, rowH - 2.0f * S, snap(6.0f * S), with_alpha(0xC8FFDA8Au, A), 1.5f * S); }
        for (int v = 0; v < nVis; ++v) {
            const int r = g_kiTop + v; const NativeKeyItems::Row& R = L.row[r]; const float ry = y + (float)v * rowH, cy = snap(ry + rowH * 0.5f), ix = snap(x0 + 8.0f * S);
            const bool on = r == L.cursor && L.focused;
            if (!on && (v & 1)) rrect(dev, snap(x0 - 8.0f * S), snap(ry), (x1 - x0) + 16.0f * S, rowH, snap(4.0f * S), with_alpha(0x0CFFFFFFu, A), with_alpha(0x0CFFFFFFu, A));
            const bool full = R.category && R.total > 0 && R.owned >= R.total;
            const u32 cc = R.category ? (full ? 0xFF9CE27Au : ki_colour(R.cat)) : acc;
            if (R.category) {                                             // a folder in its category's colour
                rrect(dev, ix - 6.0f * S, cy - 5.0f * S, 12.0f * S, 10.0f * S, 2.0f * S, with_alpha(with_a(cc, 0xB0), A), with_alpha(with_a(cc, 0x80), A));
                rrect(dev, ix - 6.0f * S, cy - 7.0f * S, 6.0f * S, 3.0f * S, 1.0f * S, with_alpha(with_a(cc, 0xB0), A), with_alpha(with_a(cc, 0xB0), A));
            } else if (R.isNew) { disc_glow(dev, ix, cy, 4.0f * S, with_alpha(0x90FFDA8Au, A), 7.0f * S); disc(dev, ix, cy, 4.0f * S, with_alpha(0xFFFFDA8Au, A)); }
            else disc(dev, ix, cy, 2.8f * S, with_alpha(with_a(acc, 0xD0), A));
            const u32 lc = on ? 0xFFFFFFFFu : R.isNew ? 0xFFFFE9B0u : full ? 0xFFC8F0B4u : 0xFFE6ECF4u;
            const float nx = snap(x0 + 26.0f * S);
            // the right : a category's owned / total + bar, its new ; an item's "New"
            float rx = x1;
            auto chip = [&](const char* t, u32 col) { const float w = fo->measure(t, tzK) + 12.0f * S, hh = snap(tzK * 1.6f), px = snap(rx - w);
                rrect(dev, px, snap(cy - hh * 0.5f), w, hh, hh * 0.5f, with_alpha(with_a(col, 0x30), A), with_alpha(with_a(col, 0x1C), A));
                fo->begin(dev); fo->draw_lc(dev, snap(px + 6.0f * S), cy, t, tzK, with_alpha(col, A), with_alpha(0xA0000000u, A), k.ow); rx = px - 6.0f * S; };
            char t[32];
            if (R.category) {
                const float a = 3.5f * S; tri(dev, x1, cy, x1 - a * 1.6f, cy - a, x1 - a * 1.6f, cy + a, with_alpha(0xFF8A96A8u, A)); rx = x1 - 12.0f * S;
                sprintf(t, "%d/%d", R.owned, R.total); chip(t, cc);
                const float mw = snap(54.0f * S), mh = snap(4.0f * S), mx = snap(rx - mw), my = snap(cy - mh * 0.5f);
                rrect(dev, mx, my, mw, mh, mh * 0.5f, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
                const float fw = R.total > 0 ? snap(mw * fminf(1.0f, (float)R.owned / (float)R.total)) : 0.0f;
                if (fw > 1.0f) rrect(dev, mx, my, fw, mh, mh * 0.5f, with_alpha(with_a(cc, 0xF0), A), with_alpha(with_a(cc, 0xB0), A));
                rx = mx - 8.0f * S;
                if (R.fresh > 0) { sprintf(t, gtr("%d new", "%d nouv."), R.fresh); chip(t, 0xFFFFDA8Au); }
            } else if (R.isNew) chip(gtr("New", "Nouveau"), 0xFFFFDA8Au);
            { char cut[80]; fo->begin(dev); fo->draw_lc(dev, nx, cy, fit_text(fo, R.name[0] ? R.name : "...", tz, fmaxf(40.0f, rx - nx - 6.0f * S), cut, sizeof(cut)), tz, with_alpha(lc, A), with_alpha(0xC8000000u, A), k.ow); }
            if (ms && ms->focused && ms->x >= x0 - 8.0f * S && ms->x < x1 + 8.0f * S && ms->y >= ry && ms->y < ry + rowH) mrow = r;
        }
    }
    y += listH;
    if (L.count > nVis) {                                                 // the footer : where, how many ; the arrows
        const int last = g_kiTop + nVis; char ft[48]; sprintf(ft, "%d-%d / %d", g_kiTop + 1, last, L.count);
        const float fy = snap(y + footH * 0.5f), fw = fo->measure(ft, tzS);
        fo->begin(dev); fo->draw_lc(dev, snap(x1 - fw), fy, ft, tzS, with_alpha(0xFF9AA6B8u, A), with_alpha(0xA0000000u, A), k.ow);
        const float ax = snap(x1 - fw - 16.0f * S), aa = 3.5f * S;
        tri(dev, ax, fy - aa * 2.0f, ax - aa, fy - aa * 0.6f, ax + aa, fy - aa * 0.6f, g_kiTop > 0 ? with_alpha(acc, A) : with_alpha(0x40FFFFFFu, A));
        tri(dev, ax, fy + aa * 2.0f, ax - aa, fy + aa * 0.6f, ax + aa, fy + aa * 0.6f, last < L.count ? with_alpha(acc, A) : with_alpha(0x40FFFFFFu, A));
        y += footH;
    }
    if (detail && !page) {                                                // the cursor item : its name, its description
        y += snap(12.0f * S);
        rrect(dev, snap(x0 - 6.0f * S), snap(y), (x1 - x0) + 12.0f * S, detH, snap(7.0f * S), with_alpha(with_a(acc, 0x22), A), with_alpha(0x50101624u, A));
        rrect_stroke(dev, snap(x0 - 6.0f * S), snap(y), (x1 - x0) + 12.0f * S, detH, snap(7.0f * S), with_alpha(with_a(acc, 0x60), A), 1.0f);
        float dy = y + 10.0f * S;
        fo->begin(dev); fo->draw_lc(dev, snap(x0 + 2.0f * S), snap(dy + tzS * 0.6f), CR->name, tzS, with_alpha(acc, A), with_alpha(0xA0000000u, A), k.ow); dy += tzS * 1.6f;
        if (!nDl) fo->draw_lc(dev, snap(x0 + 2.0f * S), snap(dy + tzS * 0.6f), gtr("No description.", "Aucune description."), tzS, with_alpha(0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow);
        for (int i = 0; i < nDl; ++i) { fo->draw_lc(dev, snap(x0 + 2.0f * S), snap(dy + tzS * 0.6f), dl[i], tzS, with_alpha(0xFFDCE2EAu, A), with_alpha(0xA0000000u, A), k.ow); dy += tzS * 1.5f; }
    }
    // ---- the description PAGE (state 3, the client waits for Cancel) : a card over the list -- the list is not live
    // under it (2026-11-22 : "je peux pas naviguer tant que je ne fais pas cancel"), so it says so
    if (page && CR) {
        const float ay0 = by + headH, ah = bh - headH - k.bi;
        rrect(dev, bx + k.bi, ay0, bw - 2.0f * k.bi, ah, snap(6.0f * S), with_alpha(0xA0080C14u, A), with_alpha(0xA0080C14u, A));
        const float cx = snap(bx + pad * 0.6f), cw = snap(bw - 1.2f * pad), cy = snap(ay0 + pad * 0.5f), ch = snap(ah - pad);
        rrect(dev, cx, cy, cw, ch, snap(9.0f * S), with_alpha(with_a(acc, 0x38), A), with_alpha(0xF0141C2Au, A));
        rrect_stroke(dev, cx, cy, cw, ch, snap(9.0f * S), with_alpha(with_a(acc, 0xB0), A), 1.5f * S);
        float py = cy + 14.0f * S;
        { char cut[80]; fo->begin(dev); fo->draw_lc(dev, snap(cx + 16.0f * S), snap(py + tzT * 0.6f), fit_text(fo, CR->name, tzT, cw - 32.0f * S, cut, sizeof(cut)), tzT, with_alpha(0xFFF4E8C8u, A), with_alpha(0xC8000000u, A), k.ow); }
        py += tzT * 1.5f;
        rrect(dev, snap(cx + 16.0f * S), snap(py), cw - 32.0f * S, 1.0f, 0.0f, with_alpha(with_a(acc, 0x80), A), with_alpha(with_a(acc, 0x80), A)); py += 10.0f * S;
        fo->begin(dev);
        if (!nDl) fo->draw_lc(dev, snap(cx + 16.0f * S), snap(py + tz * 0.6f), gtr("No description.", "Aucune description."), tz, with_alpha(0xFF7C8594u, A), with_alpha(0xA0000000u, A), k.ow);
        for (int i = 0; i < nDl && py < cy + ch - tz * 2.6f; ++i) { fo->draw_lc(dev, snap(cx + 16.0f * S), snap(py + tz * 0.6f), dl[i], tzS * 1.08f, with_alpha(0xFFDCE2EAu, A), with_alpha(0xA0000000u, A), k.ow); py += tzS * 1.6f; }
        const char* hint = gtr("Cancel : back to the list", "Annuler : retour a la liste");
        fo->draw_lc(dev, snap(cx + cw - 16.0f * S - fo->measure(hint, tzS)), snap(cy + ch - 12.0f * S - tzS * 0.5f), hint, tzS, with_alpha(0xFF9AA6B8u, A), with_alpha(0xA0000000u, A), k.ow);
    }
    // ---- the question on an item never examined (evitem01) : a card over the list, Yes / No (the client's cursor)
    int askRow = 0;
    if (L.ask) {
        rrect(dev, bx + k.bi, by + headH, bw - 2.0f * k.bi, bh - headH - k.bi, snap(6.0f * S), with_alpha(0x90080C14u, A), with_alpha(0x90080C14u, A));
        const float cw = snap(fminf(bw - 2.0f * pad, 380.0f * S)), bH = snap(tz * 2.0f), ch = snap(tz * 2.2f + 16.0f * S + bH + 18.0f * S);
        const float cx = snap(bx + (bw - cw) * 0.5f), cy = snap(by + headH + (bh - headH - ch) * 0.45f);
        rrect(dev, cx, cy, cw, ch, snap(9.0f * S), with_alpha(with_a(acc, 0x40), A), with_alpha(0xF0141C2Au, A));
        rrect_stroke(dev, cx, cy, cw, ch, snap(9.0f * S), with_alpha(with_a(acc, 0xB0), A), 1.5f * S);
        { char cut[120]; fo->begin(dev); const char* q = fit_text(fo, L.askText, tz, cw - 24.0f * S, cut, sizeof(cut));
          fo->draw_lc(dev, snap(cx + (cw - fo->measure(q, tz)) * 0.5f), snap(cy + 14.0f * S + tz * 0.6f), q, tz, with_alpha(0xFFF4E8C8u, A), with_alpha(0xC8000000u, A), k.ow); }
        const float gap = snap(12.0f * S), btW = snap((cw - 3.0f * gap) * 0.5f), btY = snap(cy + ch - 14.0f * S - bH);
        for (int b = 1; b <= 2; ++b) {
            const float btX = snap(cx + gap + (float)(b - 1) * (btW + gap)); const bool on = L.askCursor == b;
            const u32 bc = b == 1 ? 0xFF9CE27Au : 0xFFB4BECCu;
            rrect(dev, btX, btY, btW, bH, snap(6.0f * S), with_alpha(with_a(on ? 0xFFFFDA8Au : bc, on ? 0x50 : 0x24), A), with_alpha(with_a(on ? 0xFFFFDA8Au : bc, on ? 0x30 : 0x12), A));
            rrect_stroke(dev, btX, btY, btW, bH, snap(6.0f * S), with_alpha(on ? 0xD0FFDA8Au : with_a(bc, 0x70), A), on ? 1.5f * S : 1.0f);
            const char* t = b == 1 ? gtr("Yes", "Oui") : gtr("No", "Non");
            fo->begin(dev); fo->draw_lc(dev, snap(btX + (btW - fo->measure(t, tz)) * 0.5f), snap(btY + bH * 0.5f), t, tz, with_alpha(on ? 0xFFFFFFFFu : 0xFFE6ECF4u, A), with_alpha(0xC8000000u, A), k.ow);
            if (ms && ms->focused && ms->x >= btX && ms->x < btX + btW && ms->y >= btY && ms->y < btY + bH) askRow = b;
        }
    }
    dSetTex(dev, 0, 0); cs(dev);
    if (K0.open && L.ask && L.askFocused) {                               // the question's mouse : Yes / No
        g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH;
        static float mq[2]; static int lastAsk = 0; const bool moved = mouse_moved(ms, mq);
        if (askRow && moved && askRow != lastAsk && askRow != L.askCursor) native_key_ask_hover(askRow);
        lastAsk = askRow;
        if (askRow && ms && ms->clicked) native_key_ask_pick(askRow);
        return;
    }
    // ---- the mouse : a row of the client's page (entries 1.. = the page's rows top..)
    if (K0.open && L.focused && !page) {
        g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH;
        const int ent = (mrow >= L.top && mrow < L.top + L.vis) ? mrow - L.top + 1 : 0;
        static float mv[2]; const bool moved = mouse_moved(ms, mv);
        if (ent && moved && mrow != g_kiB.hoverRow && mrow != L.cursor) native_key_hover(ent);
        g_kiB.hoverRow = mrow;
        if (ent && ms && ms->clicked) native_key_pick(ent);
    } else g_kiB.hoverRow = -1;
}
// ======== the DELIVERY BOX (Game UI -> NU_NPC) : receive (post1 + post2) / send (delivery + stringdl) ========
// The 8 slots in the client's grid (4 x 2, entries 1..8) and colours (receive : shown in states 6, 7, 0xA..0xE, usable in 7,
// 0xB, 0xD ; send : white 1, 5, 9, 0x10, grey 2, 3, 4, 8, 0xE, 0xF), the gil line (receive 9, send 11), Send / Cancel (send 9 /
// 10) ; under the box : the sender and Take / Dispose / Return, or the recipient and Name / OK / Cancel ; the inventory beside.
namespace { Block g_dvB, g_dsB, g_diB; unsigned g_dvMs = 0; }
void dlv_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_dvB.vis = g_dsB.vis = g_diB.vis = 0.0f; g_dvB.wasOpen = g_dsB.wasOpen = g_diB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_dvMs ? (float)(now - g_dvMs) / 1000.0f : 0.0f; g_dvMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeDelivery& D0 = native_delivery();
    static NativeDelivery last;
    if (D0.box) last = D0;
    if (!block_ease(g_dvB, D0.box != 0, now, dt) || last.uiW <= 0 || !last.box) { g_dsB.vis = g_diB.vis = 0.0f; return; }
    const bool recv = last.box == 1;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, headH = snap(18.0f * S), gap = snap(6.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_dvB.openMs) / 1000.0f) / 0.08f);
    const float A = g_dvB.vis * tO * (last.focused || !D0.box ? 1.0f : 0.85f); if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    const float cell = snap(30.0f * S), cg = snap(2.0f * S), gridW = 4.0f * cell + 3.0f * cg, lineH = snap(k.capH * 1.4f), btnH = snap(k.capH * 1.5f);
    const float bw = snap(pad + gridW + pad), bh = snap(pad + headH + 6.0f * S + lineH + 4.0f * S + 2.0f * cell + cg + (recv ? 0.0f : 8.0f * S + btnH) + pad);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, hy = snap(by + pad + headH * 0.5f), gly = snap(by + pad + headH + 6.0f * S), gy = snap(gly + lineH + 4.0f * S);
    rrect(dev, L, snap(by + pad + headH), gridW, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    auto shown = [&](unsigned st) { return recv ? (st == 6 || st == 7 || (st >= 0xA && st <= 0xE)) : (st == 1 || st == 5 || st == 9 || st == 0x10 || st == 2 || st == 3 || st == 4 || st == 8 || st == 0xE || st == 0xF); };
    auto bright = [&](unsigned st) { return recv ? (st == 7 || st == 0xB || st == 0xD) : (st == 1 || st == 5 || st == 9 || st == 0x10); };
    unsigned gilSum = 0; for (int i = 0; i < 8; ++i) if (last.slot[i].item == 0xFFFF && shown(last.slot[i].state)) gilSum += last.slot[i].count;
    const int gilEnt = recv ? 9 : 11;
    const MouseState* ms = f.mouse; int ment = 0;
    // the gil line (an entry)
    {   const bool on = last.cursor == gilEnt && last.focused;
        if (on) { rrect_clip_begin(dev, L, gly, gridW, lineH, lineH * 0.5f); party_selframe(dev, L, gly, gridW, lineH, f.t, A, 0); rrect_clip_end(dev); rrect_stroke(dev, L, gly, gridW, lineH, lineH * 0.5f, with_alpha(0xD8FFDA8Au, A), 1.5f * S); }
        gil_coin(dev, snap(L + 6.0f * S + k.capH * 0.5f), snap(gly + lineH * 0.5f), snap(k.capH), A);
        if (ms && ms->focused && ms->x >= L && ms->x < L + gridW && ms->y >= gly && ms->y < gly + lineH) ment = gilEnt;
    }
    for (int i = 0; i < 8; ++i) {
        const float cx = snap(L + (float)(i % 4) * (cell + cg)), cy = snap(gy + (float)(i / 4) * (cell + cg));
        rrect(dev, cx, cy, cell, cell, 5.0f * S, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
        rrect_stroke(dev, cx, cy, cell, cell, 5.0f * S, with_alpha(0x30C8D6EAu, A), 1.0f);
        if (last.cursor == i + 1 && last.focused) {
            rrect_clip_begin(dev, cx, cy, cell, cell, 5.0f * S); party_selframe(dev, cx, cy, cell, cell, f.t, A, 0); rrect_clip_end(dev);
            rrect_stroke(dev, cx, cy, cell, cell, 5.0f * S, with_alpha(0xD8FFDA8Au, A), 1.5f * S);
        }
        const NativeDlvSlot& w = last.slot[i];
        if (w.item && shown(w.state)) {
            const float a = A * (bright(w.state) ? 1.0f : 0.45f), z = snap(cell - 4.0f * S);
            if (w.item == 0xFFFF) gil_coin(dev, snap(cx + cell * 0.5f), snap(cy + cell * 0.5f), z * 0.8f, a);
            else { const u32 tex = list_icon(f, 3, w.item); if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(cx + 2.0f * S), snap(cy + 2.0f * S), z, z, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a)); dSetTex(dev, 0, 0); cs(dev); } }
        }
        if (ms && ms->focused && ms->x >= cx && ms->x < cx + cell && ms->y >= cy && ms->y < cy + cell) ment = i + 1;
    }
    // Send / Cancel (the send box)
    const float btY = snap(gy + 2.0f * cell + cg + 8.0f * S), btW = snap((gridW - gap) * 0.5f);
    if (!recv) for (int b = 0; b < 2; ++b) {
        const float x = snap(L + (float)b * (btW + gap)); const bool on = last.cursor == 9 + b && last.focused;
        rrect(dev, x, btY, btW, btnH, btnH * 0.5f, with_alpha(on ? 0x40FFDA8Au : 0x20FFFFFFu, A), with_alpha(on ? 0x30FFDA8Au : 0x14FFFFFFu, A));
        rrect_stroke(dev, x, btY, btW, btnH, btnH * 0.5f, with_alpha(on ? 0xD8FFDA8Au : 0x40C8D6EAu, A), on ? 1.5f * S : 1.0f);
        if (ms && ms->focused && ms->x >= x && ms->x < x + btW && ms->y >= btY && ms->y < btY + btnH) ment = 9 + b;
    }
    if (D0.box) {
        g_hit[17][0] = bx / f.screenW; g_hit[17][1] = by / f.screenH; g_hit[17][2] = bw / f.screenW; g_hit[17][3] = bh / f.screenH;
        if (D0.focused) {
            if (ment && ment != g_dvB.hoverRow && ment != D0.cursor) native_dlv_hover(ment);
            g_dvB.hoverRow = ment;
            if (ment && ms->clicked) native_dlv_pick(ment);
        } else g_dvB.hoverRow = 0;
    }
    fo->begin(dev);
    panel_title(fo, dev, L, hy, recv ? gtr("Delivery box", "Bo\xC3\xAEte de r\xC3\xA9""ception") : gtr("Send", "Envoi"), tz, A, sh, k.ow);
    if (!recv && last.recipient[0]) { char t[48]; _snprintf(t, sizeof(t), "%s %s", gtr("To", "\xC3\x80"), last.recipient); t[47] = 0; fo->draw_lc(dev, snap(L + gridW - fo->measure(t, tz * 0.85f)), hy, t, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow); }
    if (last.gilUp && !recv) {                                        // the gil to send : the client's value, its edited digit (its keys)
        const float vz = tz * 1.05f, vx = snap(L + 12.0f * S + k.capH), gyy = snap(gly + lineH * 0.5f);
        rrect(dev, snap(vx - 4.0f * S), gly, snap(L + gridW - vx + 4.0f * S), lineH, 4.0f * S, with_alpha(0x30FFDA8Au, A), with_alpha(0x18FFDA8Au, A));
        rrect_stroke(dev, snap(vx - 4.0f * S), gly, snap(L + gridW - vx + 4.0f * S), lineH, 4.0f * S, with_alpha(0xC0FFDA8Au, A), 1.0f * S);
        int pos = 0; for (unsigned d = last.gilDigit; d >= 10 && pos < 9; d /= 10) ++pos;
        char raw[16]; sprintf(raw, "%u", last.gilVal); const int nd = (int)strlen(raw);
        char dig[16]; const int want = nd > pos + 1 ? nd : pos + 1;
        for (int i = 0; i < want - nd; ++i) dig[i] = '0'; memcpy(dig + (want - nd), raw, (size_t)nd + 1);
        char v[28]; int ci = -1; { int o = 0; for (int i = 0; i < want; ++i) { if (i && (want - i) % 3 == 0) v[o++] = ','; if (want - 1 - i == pos) ci = o; v[o++] = dig[i]; } v[o] = 0; }
        if (ci >= 0) { char pre[28]; lstrcpynA(pre, v, ci + 1); const float ux = fo->measure(pre, vz), cw = fo->measure("0", vz);
            rrect(dev, snap(vx + ux - 1.0f * S), snap(gyy - vz * 0.6f), snap(cw + 2.0f * S), snap(vz * 1.2f), 2.0f * S, with_alpha(0x60E86A5Au, A), with_alpha(0x60E86A5Au, A)); }
        fo->begin(dev); fo->draw_lc(dev, vx, gyy, v, vz, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
        char mx[32], mt[40]; price_text(mx, (int)(last.gilMax > 999999999u ? 999999999u : last.gilMax)); _snprintf(mt, sizeof(mt), "max %s", mx); mt[39] = 0;
        fo->draw_lc(dev, snap(L + gridW - 6.0f * S - fo->measure(mt, tz * 0.75f)), gyy, mt, tz * 0.75f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
    } else {
        char g[24], t[40]; price_text(g, (int)(gilSum > 999999999u ? 999999999u : gilSum)); _snprintf(t, sizeof(t), "%s G", g); t[39] = 0;
        fo->draw_lc(dev, snap(L + 12.0f * S + k.capH), snap(gly + lineH * 0.5f), t, tz, with_alpha(gilSum ? 0xFFFFDA8Au : 0xFF6E7C8Eu, A), sh, k.ow); }
    for (int i = 0; i < 8; ++i) {
        const NativeDlvSlot& w = last.slot[i];
        if (!w.item || w.item == 0xFFFF || !shown(w.state) || w.count <= 1) continue;
        const float cx = snap(L + (float)(i % 4) * (cell + cg)), cy = snap(gy + (float)(i / 4) * (cell + cg));
        char n[12]; sprintf(n, "%u", w.count > 9999 ? 9999 : w.count);
        fo->draw_lc(dev, snap(cx + cell - 3.0f * S - fo->measure(n, tz * 0.8f)), snap(cy + cell - 7.0f * S), n, tz * 0.8f, with_alpha(0xFFF2F5FAu, A), sh, k.ow);
    }
    if (!recv) for (int b = 0; b < 2; ++b) {
        const char* t = b ? gtr("Cancel", "Annuler") : gtr("Send", "Envoyer");
        fo->draw_lc(dev, snap(L + (float)b * (btW + gap) + (btW - fo->measure(t, tz)) * 0.5f), snap(btY + btnH * 0.5f), t, tz, with_alpha(0xFFF2F5FAu, A), sh, k.ow);
    }
    // ---- under it : the count (a stack placed), then the sender + Take / Dispose / Return, or the recipient + Name / OK / Cancel ----
    float under = snap(by + bh + gap);
    if (last.qtyUp && D0.box && D0.qtyUp) {
        const int ic = last.invCursor - last.invTop; const unsigned qid = ic >= 0 && ic < last.invVis ? last.invRow[ic].itemId : 0;
        under = snap(under + qty_box(f, k, qid, last.qtyVal, last.qtyMax, bx, under, bw, A) + gap);
    }
    if (block_ease(g_dsB, D0.box && D0.subOpen, now, dt)) {
        RowSpec rows[3] = {}; char nameRow[48];
        const int sc = last.cursor >= 1 && last.cursor <= 8 ? last.cursor - 1 : -1;
        if (recv) {
            rows[0].label = gtr("Take", "Prendre"); rows[1].label = gtr("Dispose", "Jeter"); rows[2].label = gtr("Return to sender", "Renvoyer");
        } else {
            char lv[0x170] = ""; unsigned lc[0x170]; int lcar = 0;
            if (last.liveN > 0) { const int n = chat_input_decode(last.live, last.liveN, lv, lc, sizeof(lv), &lcar); lv[n < (int)sizeof(lv) ? n : (int)sizeof(lv) - 1] = 0; }
            _snprintf(nameRow, sizeof(nameRow), "%s : %s", gtr("Name", "Nom"), lv[0] ? lv : last.typed[0] ? last.typed : last.recipient[0] ? last.recipient : "-"); nameRow[47] = 0;
            rows[0].label = nameRow; rows[1].label = "OK"; rows[2].label = gtr("Cancel", "Annuler");
        }
        for (int i = 0; i < 3; ++i) { rows[i].icon = IC_NONE; rows[i].off = last.subGrey[i + 1] != 0; }
        float ow, oh; block_size(f, k, rows, 3, ow, oh); if (ow < bw) ow = bw;
        const float headLine = snap(lineH);
        const float tq = ease_out(((float)(now - g_dsB.openMs) / 1000.0f) / 0.07f), SA = g_dsB.vis * tq * A;
        const float oy = snap(under + headLine);
        const int cur = last.subCursor >= 1 && last.subCursor <= 3 ? last.subCursor : 0;
        if (!recv && last.typing) rows[0].label = " ";                  // the live line is drawn over it, below
        const int row = block_draw(f, k, g_dsB, rows, 3, cur, last.subFocused || last.typing, bx, oy, ow, oh, SA, dt);
        fo->begin(dev);
        if (!recv && last.typing && g_dsB.rowStep > 0.0f) {             // the name being typed : its text and caret, as the comment's line
            const float cy = snap(g_dsB.rowY0 + g_dsB.capH * 0.5f), tx = snap(g_dsB.capX > 0.0f ? g_dsB.capX + 10.0f * S : bx + pad + 10.0f * S);   // (block_draw's row 1 : absolute)
            char t[0x170]; unsigned col[0x170]; int caret = 0;
            const int n = chat_input_decode(last.live, last.liveN, t, col, sizeof(t), &caret);
            char nm[0x170]; _snprintf(nm, sizeof(nm), "%s : ", gtr("Name", "Nom")); nm[sizeof(nm) - 1] = 0;
            fo->draw_lc(dev, tx, cy, nm, tz, with_alpha(0xFF93A6BEu, SA), with_alpha(0xC8000000u, SA), k.ow);
            float x = tx + fo->measure(nm, tz), caretX = x;
            for (int a = 0; a < n; ) {
                int e = a + 1; while (e < n && col[e] == col[a]) ++e;
                char seg[0x170]; memcpy(seg, t + a, (size_t)(e - a)); seg[e - a] = 0;
                if (caret >= a && caret < e) { char pre[0x170]; memcpy(pre, t + a, (size_t)(caret - a)); pre[caret - a] = 0; caretX = x + fo->measure(pre, tz); }
                fo->draw_lc(dev, snap(x), cy, seg, tz, with_alpha(col[a] | 0xFF000000u, SA), with_alpha(0xC8000000u, SA), k.ow);
                x += fo->measure(seg, tz); a = e;
            }
            if (caret >= n) caretX = x;
            const float p = 0.5f + 0.5f * sinf(f.t * 7.0f);
            rrect(dev, snap(caretX), snap(cy - k.capH * 0.38f), 1.5f * S, snap(k.capH * 0.76f), 0.0f, with_alpha(0xFFFFDA8Au, SA * p), with_alpha(0xFFFFDA8Au, SA * p));
            fo->begin(dev);
        }
        {   char t[64];
            if (recv) _snprintf(t, sizeof(t), "%s %s", gtr("Sender :", "Exp\xC3\xA9""diteur :"), sc >= 0 && last.slot[sc].name[0] ? last.slot[sc].name : "-");
            else _snprintf(t, sizeof(t), "%s", gtr("Recipient", "Destinataire"));
            t[63] = 0; fo->draw_lc(dev, snap(bx + pad), snap(under + headLine * 0.5f), t, tz * 0.9f, with_alpha(0xFFE8D9B0u, SA), with_alpha(0xC8000000u, SA), k.ow); }
        if (D0.subOpen && D0.subFocused) {
            if (row >= 1 && row <= 3 && row != g_dsB.hoverRow && row != D0.subCursor && !last.subGrey[row]) native_dlvsub_hover(row);
            g_dsB.hoverRow = row;
            if (row >= 1 && row <= 3 && !last.subGrey[row] && f.mouse && f.mouse->clicked) native_dlvsub_pick(row);
        } else g_dsB.hoverRow = 0;
        hit_extend(17, oy + oh, f.screenH);
        under = snap(oy + oh + gap);
    }
    // ---- the inventory beside it ----
    unsigned iid = 0;
    if (block_ease(g_diB, D0.box && D0.invOpen, now, dt) && last.invVis > 0) {
        char cnt[16]; sprintf(cnt, "%d", last.invN);
        ItemsBox IL = { last.invRow, last.invN, last.invTop, last.invVis, last.invCursor, 0, last.invFocused, D0.box && D0.invOpen, gtr("Items", "Objets"), cnt, false };
        const float rowH = snap(k.tz * 1.75f);
        const float lw = keep_width(g_diB, items_box_width(f, k, IL)), lh = snap(pad + headH + 6.0f * S + (float)last.invVis * rowH + pad);
        float lx = snap(bx + bw + gap), ly = by;
        if (lx + lw > f.screenW - 4.0f) lx = snap(f.screenW - 4.0f - lw);
        const float tI = ease_out(((float)(now - g_diB.openMs) / 1000.0f) / 0.08f);
        const unsigned r = items_box_draw(f, k, g_diB, IL, "inventor", lx, snap(ly + (1.0f - tI) * 4.0f * S), lw, lh, g_diB.vis * tI * A * (last.invFocused ? 1.0f : 0.8f), dt, g_hit[18]);
        if (last.invFocused) iid = r;
    }
    // ---- the item card : the slot under the cursor (not gil), or the inventory's row ----
    if (!iid && last.focused && last.cursor >= 1 && last.cursor <= 8) { const NativeDlvSlot& w = last.slot[last.cursor - 1]; if (w.item && w.item != 0xFFFF && shown(w.state)) iid = w.item; }
    if (iid && !card_on_chat(f, k, iid, tO, A)) {
        const float cw = bw > snap(300.0f * S) ? bw : snap(300.0f * S), ctop = snap(under + 8.0f * S);
        card_use(0); card_load(f.dev, iid);
        if (card_ready(iid)) card_draw(f, k, bx, cw, ctop, ctop, tO, A, false);
    }
}
// ======== CHANGE JOBS (`jobcselu`, Game UI -> NU_NPC) : the 22 jobs in the client's pairs (2 columns x 11) ========
// Each cell : the job's emblem in its role colour, its name, its level (grey : the client refuses it) ; the main / support
// job marked. The client does the change.
namespace { Block g_jsB; unsigned g_jsMs = 0; }
void jobsel_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_jsB.vis = 0.0f; g_jsB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_jsMs ? (float)(now - g_jsMs) / 1000.0f : 0.0f; g_jsMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeJobSel& J0 = native_jobsel();
    static NativeJobSel last;
    if (J0.open) last = J0;
    if (!block_ease(g_jsB, J0.open, now, dt) || last.uiW <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, headH = snap(18.0f * S), gap = snap(6.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_jsB.openMs) / 1000.0f) / 0.08f);
    const float A = g_jsB.vis * tO; if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    const float rowH = snap(k.capH * 1.35f), iz = snap(rowH - 4.0f * S);
    const float colW = snap(8.0f * S + iz + 8.0f * S + fo->measure("WAR", tz) + 14.0f * S + fo->measure("Lv.99", tz * 0.9f) + 20.0f * S);
    const float bw = snap(pad + 2.0f * colW + gap + pad), bh = snap(pad + headH + 6.0f * S + 11.0f * rowH + pad);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    { float cx, cy; if (place_on_chat(bw, bh, snap(4.0f * S), f.screenW, f.screenH, cx, cy)) { bx = cx; by = cy; } }   // above the chat (2026-11-21 : "comme le reste")
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, hy = snap(by + pad + headH * 0.5f), gy = snap(by + pad + headH + 6.0f * S);
    rrect(dev, L, snap(by + pad + headH), bw - 2.0f * pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    const MouseState* ms = f.mouse; int ment = 0;
    const u32 t = ensure_raw_tex(dev, g_jobTex, g_jobR, plugin_path_r("assets\\job_icons.raw"), 512, 192);
    for (int e = 1; e <= 22; ++e) {
        const int c = (e - 1) & 1, r = (e - 1) >> 1;
        const float x = snap(L + (float)c * (colW + gap)), y = snap(gy + (float)r * rowH);
        if ((r & 1) == 0) rrect(dev, x, y, colW, rowH, 3.0f * S, with_alpha(0x14FFFFFFu, A), with_alpha(0x0CFFFFFFu, A));
        const bool isMain = last.jobs.mjob == e, isSub = last.jobs.sjob == e;
        if (isMain || isSub) {                                        // your current jobs : a tinted row, a firm rim (2026-11-21 : "trop discret") --
            const u32 tc = isMain ? 0xFF6BE08Au : 0xFF7FC4F0u;        // main GREEN (the cursor is gold), support blue
            rrect(dev, x, y, colW, rowH, rowH * 0.5f, with_alpha((tc & 0x00FFFFFFu) | 0x40000000u, A), with_alpha((tc & 0x00FFFFFFu) | 0x24000000u, A));
            rrect_stroke(dev, x, y, colW, rowH, rowH * 0.5f, with_alpha((tc & 0x00FFFFFFu) | 0xD8000000u, A), 2.0f * S);
        }
        if (last.cursor == e && last.focused) {
            rrect_clip_begin(dev, x, y, colW, rowH, rowH * 0.5f); party_selframe(dev, x, y, colW, rowH, f.t, A, 0); rrect_clip_end(dev);
            rrect_stroke(dev, x, y, colW, rowH, rowH * 0.5f, with_alpha(0xD8FFDA8Au, A), 1.5f * S);
        }
        if (t) {                                                       // the emblem in its role colour (the party's atlas : 8 x 3 of 64)
            const float a = A * (last.grey[e] ? 0.4f : 1.0f), m = 6.0f / 64.0f;
            const float u0 = (float)((e - 1) % 8) * 64.0f / 512.0f, v0 = (float)((e - 1) / 8) * 64.0f / 192.0f, du = 64.0f / 512.0f, dv = 64.0f / 192.0f;
            const u32 tint = (job_role_color(e) & 0x00FFFFFFu) | 0xFF000000u;
            dTexQuadState(dev, t);
            tquad(dev, snap(x + 6.0f * S), snap(y + 2.0f * S), iz, iz, u0 + du * m, u0 + du * (1.0f - m), v0 + dv * m, v0 + dv * (1.0f - m), with_alpha(tint, a), with_alpha(tint, a));
            dSetTex(dev, 0, 0); cs(dev);
        }
        if (ms && ms->focused && ms->x >= x && ms->x < x + colW && ms->y >= y && ms->y < y + rowH) ment = e;
    }
    if (J0.open) {
        g_hit[18][0] = bx / f.screenW; g_hit[18][1] = by / f.screenH; g_hit[18][2] = bw / f.screenW; g_hit[18][3] = bh / f.screenH;
        if (J0.focused) {
            if (ment && ment != g_jsB.hoverRow && ment != J0.cursor && !J0.grey[ment]) native_jobsel_hover(ment);
            g_jsB.hoverRow = ment;
            if (ment && !J0.grey[ment] && ms->clicked) native_jobsel_pick(ment);
        } else g_jsB.hoverRow = 0;
    }
    fo->begin(dev);
    panel_title(fo, dev, L, hy, last.sub ? gtr("Support job", "Job de soutien") : gtr("Main job", "Job principal"), tz, A, sh, k.ow);
    for (int e = 1; e <= 22; ++e) {
        const int c = (e - 1) & 1, r = (e - 1) >> 1;
        const float x = snap(L + (float)c * (colW + gap)), cy = snap(gy + (float)r * rowH + rowH * 0.5f);
        const bool g = last.grey[e] != 0;
        fo->draw_lc(dev, snap(x + 6.0f * S + iz + 8.0f * S), cy, job_abbr(e), tz, with_alpha(g ? 0xFF56627Au : 0xFFF2F5FAu, A), sh, k.ow);
        const int lv = last.jobs.lvl[e];
        if (lv > 0) { char l[12]; sprintf(l, "Lv.%d", lv); fo->draw_lc(dev, snap(x + colW - 8.0f * S - fo->measure(l, tz * 0.9f)), cy, l, tz * 0.9f, with_alpha(g ? 0xFF56627Au : lv >= 99 ? 0xFFFFDA8Au : 0xFFC8D6EAu, A), sh, k.ow); }
    }
}
// ======== TREASURE (`loot` / `lootope` / `lnowin`, Game UI -> NU_ACT) ========
// The pool as the client lists it (by drop time) : the icon, the name in YOUR state's colour (gold lotted, grey passed),
// the quantity, the time left (the Treasure box's timer, by pool index), the best lot and who holds it, your own lot.
// Lot / Pass beside the picked row, Pass all under the list. The client sends 0x041 / 0x042.
namespace { Block g_ltB, g_loB; unsigned g_ltMs = 0; }
void loot_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_ACT) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_ltB.vis = g_loB.vis = 0.0f; g_ltB.wasOpen = g_loB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_ltMs ? (float)(now - g_ltMs) / 1000.0f : 0.0f; g_ltMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeLoot& X0 = native_loot();
    static NativeLoot last;
    if (X0.open) last = X0;
    if (!block_ease(g_ltB, X0.open, now, dt) || last.uiW <= 0 || last.n <= 0) { g_loB.vis = 0.0f; g_loB.wasOpen = false; return; }
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz, headH = snap(18.0f * S), gap = snap(6.0f * S);
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_ltB.openMs) / 1000.0f) / 0.08f);
    const float A = g_ltB.vis * tO * (last.focused || !X0.open ? 1.0f : 0.85f); if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    const float rowH = snap(k.capH * 1.45f), iz = snap(rowH - 4.0f * S), btnH = snap(k.capH * 1.5f);
    const float wName = fo->measure(ITEM_NAME_REF, tz), wTime = fo->measure("00:00", tz * 0.9f), wBest = fo->measure("Mmmmmmmmmmmmmmm 999", tz * 0.85f), wOwn = fo->measure("999", tz);
    const float bw = snap(pad + 8.0f * S + iz + 8.0f * S + wName + 14.0f * S + wTime + 14.0f * S + wBest + 14.0f * S + wOwn + 8.0f * S + pad);
    const float bh = snap(pad + headH + 6.0f * S + (float)last.n * rowH + (last.allOpen ? 8.0f * S + btnH : 0.0f) + pad);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float L = bx + pad, W = bw - 2.0f * pad, hy = snap(by + pad + headH * 0.5f), ry = snap(by + pad + headH + 6.0f * S);
    rrect(dev, L, snap(by + pad + headH), W, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    for (int i = 0; i < last.n; ++i) if ((i & 1) == 0) rrect(dev, L, snap(ry + (float)i * rowH), W, rowH, 3.0f * S, with_alpha(0x18FFFFFFu, A), with_alpha(0x10FFFFFFu, A));
    const MouseState* ms = f.mouse; int mrow = -1;
    if (last.cursor >= 0 && last.cursor < last.n) {
        const float y = snap(ry + (float)last.cursor * rowH), r = rowH * 0.5f;
        rrect_clip_begin(dev, L, y, W, rowH, r); party_selframe(dev, L, y, W, rowH, f.t, A, 0); rrect_clip_end(dev);
        rrect_stroke(dev, L, y, W, rowH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
        if (last.focused && g_handTex) { const float hand = snap(k.tz * 1.75f); menu_hand(dev, g_handTex, bx - hand * 0.35f + party_cursor_bob(f.t, hand), y + rowH * 0.5f, hand, 0); }
    }
    for (int i = 0; i < last.n; ++i) {
        const u32 tex = list_icon(f, 3, last.row[i].item);
        const float a = A * (last.row[i].ownLot < 0 ? 0.5f : 1.0f);
        if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(L + 8.0f * S), snap(ry + (float)i * rowH + 2.0f * S), iz, iz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, a), with_alpha(0xFFFFFFFFu, a)); dSetTex(dev, 0, 0); cs(dev); }
        if (ms && ms->focused && ms->x >= L && ms->x < L + W && ms->y >= ry + (float)i * rowH && ms->y < ry + (float)(i + 1) * rowH) mrow = i;
    }
    // Pass all : a button under the list
    const float btY = snap(ry + (float)last.n * rowH + 8.0f * S); bool mAll = false;
    if (last.allOpen) {
        const bool on = last.allFocused;
        rrect(dev, L, btY, W, btnH, btnH * 0.5f, with_alpha(on ? 0x40FFDA8Au : 0x20FFFFFFu, A), with_alpha(on ? 0x30FFDA8Au : 0x14FFFFFFu, A));
        rrect_stroke(dev, L, btY, W, btnH, btnH * 0.5f, with_alpha(on ? 0xD8FFDA8Au : 0x40C8D6EAu, A), on ? 1.5f * S : 1.0f);
        mAll = ms && ms->focused && ms->x >= L && ms->x < L + W && ms->y >= btY && ms->y < btY + btnH;
    }
    if (X0.open) {
        g_hit[19][0] = bx / f.screenW; g_hit[19][1] = by / f.screenH; g_hit[19][2] = bw / f.screenW; g_hit[19][3] = bh / f.screenH;
        if (X0.focused) {
            if (mrow >= 0 && mrow + 1 != g_ltB.hoverRow && mrow != X0.cursor) native_loot_hover(mrow);
            g_ltB.hoverRow = mrow + 1;
            if (mrow >= 0 && ms->clicked) native_loot_pick(mrow);
        } else g_ltB.hoverRow = 0;
        if (mAll && ms->clicked) native_lootall_pick();
    }
    const TreasureItem* pool = party().treasure_slots();
    const unsigned unow = (unsigned)time(0);
    fo->begin(dev);
    panel_title(fo, dev, L, hy, gtr("Treasure", "Tr\xC3\xA9sor"), tz, A, sh, k.ow);
    {   char c[16]; sprintf(c, "%d / 10", last.n); fo->draw_lc(dev, snap(L + W - fo->measure(c, tz * 0.85f)), hy, c, tz * 0.85f, with_alpha(0xFF93A6BEu, A), sh, k.ow); }
    const float xName = snap(L + 8.0f * S + iz + 8.0f * S), xTime = snap(xName + wName + 14.0f * S), xBest = snap(xTime + wTime + 14.0f * S), xOwnR = snap(L + W - 8.0f * S);
    for (int i = 0; i < last.n; ++i) {
        const NativeLootRow& r = last.row[i];
        const float cy = snap(ry + (float)i * rowH + rowH * 0.5f);
        const u32 nc = r.ownLot < 0 ? 0xFF8A8F99u : r.ownLot > 0 ? 0xFFFFC870u : 0xFFF2F5FAu;   // passed grey, lotted gold
        { const char* nm = item_display_name(r.item); char cut[64], q[72];
          if (r.qty > 1) { _snprintf(q, sizeof(q), "%s x%d", nm ? nm : "?", r.qty); q[71] = 0; } else lstrcpynA(q, nm ? nm : "?", sizeof(q));
          fo->draw_lc(dev, xName, cy, fit_text(fo, q, tz, wName, cut, sizeof(cut)), tz, with_alpha(nc, A), sh, k.ow); }
        if (r.pool < 10 && pool[r.pool].itemId == r.item && pool[r.pool].expireUnix > unow) {   // the time left (the Treasure box's)
            const unsigned rem = pool[r.pool].expireUnix - unow; char t[8]; sprintf(t, "%02u:%02u", (rem / 60) % 100, rem % 60);
            fo->draw_lc(dev, xTime, cy, t, tz * 0.9f, with_alpha(rem < 60 ? 0xFFF06060u : rem > 180 ? 0xFF6BE06Bu : 0xFFF0A030u, A), sh, k.ow);
        }
        if (r.hiLot && r.lotter[0]) { char b[40]; _snprintf(b, sizeof(b), "%s %u", r.lotter, r.hiLot); b[39] = 0; fo->draw_lc(dev, xBest, cy, b, tz * 0.85f, with_alpha(0xFF7AD8F0u, A), sh, k.ow); }
        {   char o[16]; u32 oc;
            if (r.ownLot < 0) { strcpy(o, gtr("Pass", "Pass\xC3\xA9")); oc = 0xFF8A8F99u; } else if (r.ownLot > 0) { sprintf(o, "%d", r.ownLot); oc = 0xFFFFC870u; } else { strcpy(o, "-"); oc = 0xFF56627Au; }
            fo->draw_lc(dev, snap(xOwnR - fo->measure(o, tz)), cy, o, tz, with_alpha(oc, A), sh, k.ow); }
    }
    if (last.allOpen) { const char* t = gtr("Pass all", "Tout passer"); fo->draw_lc(dev, snap(L + (W - fo->measure(t, tz)) * 0.5f), snap(btY + btnH * 0.5f), t, tz, with_alpha(0xFFF2F5FAu, A), sh, k.ow); }
    // Lot / Pass : beside the picked row (the client opens it at the row's right edge)
    if (block_ease(g_loB, X0.open && X0.opeOpen, now, dt)) {
        RowSpec rows[2] = {};
        rows[0].label = gtr("Cast lots", "Lancer les d\xC3\xA9s"); rows[0].icon = IC_NONE; rows[0].off = !last.opeLotOk;
        rows[1].label = gtr("Pass", "Passer"); rows[1].icon = IC_NONE;
        float ow, oh; block_size(f, k, rows, 2, ow, oh);
        const int rr = last.cursor >= 0 ? last.cursor : 0;
        float ox = snap(bx + bw + gap), oy = snap(ry + (float)rr * rowH);
        if (ox + ow > f.screenW - 4.0f) ox = snap(bx - gap - ow); if (oy + oh > f.screenH - 4.0f) oy = snap(f.screenH - 4.0f - oh);
        const float tq = ease_out(((float)(now - g_loB.openMs) / 1000.0f) / 0.07f), OA = g_loB.vis * tq;
        const int cur = last.opeCursor == 1 || last.opeCursor == 2 ? last.opeCursor : 0;
        const int row = block_draw(f, k, g_loB, rows, 2, cur, last.opeFocused, ox, snap(oy + (1.0f - tq) * 3.0f * S), ow, oh, OA, dt);
        if (X0.opeOpen && X0.opeFocused) {
            if (row >= 1 && row <= 2 && row != g_loB.hoverRow && row != X0.opeCursor && (row != 1 || X0.opeLotOk)) native_lootope_hover(row);
            g_loB.hoverRow = row;
            if (row >= 1 && row <= 2 && (row != 1 || X0.opeLotOk) && f.mouse && f.mouse->clicked) native_lootope_pick(row);
        } else g_loB.hoverRow = 0;
        hit_extend(19, oy + oh, f.screenH);
    }
    // the item card : the row under the cursor
    const unsigned iid = last.cursor >= 0 && last.cursor < last.n ? last.row[last.cursor].item : 0;
    if (iid && !card_on_chat(f, k, iid, tO, A)) {
        const float cw = bw > snap(300.0f * S) ? bw : snap(300.0f * S), ctop = snap(by + bh + 14.0f * S);
        card_use(0); card_load(f.dev, iid);
        if (card_ready(iid)) card_draw(f, k, bx, cw, ctop, ctop, tO, A, false);
    }
}
// ======== Status -> PROFILE (Game UI -> NU_MAIN), in the menus' theme, where the client puts its own ========
// The fields the client's panel shows, each from a MEASURED source (native_profile : the 0x061 mirror + the self
// entity, 2026-11-18). Not yet here (no source proven) : Mentor, Monstrosity's rank and Prestige.
namespace { Block g_profB; unsigned g_profMs = 0; }
void profile_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativeProfile& P = native_profile();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_profB.vis = 0.0f; g_profB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_profMs ? (float)(now - g_profMs) / 1000.0f : 0.0f; g_profMs = now; if (dt > 0.1f) dt = 0.1f;
    static NativeProfile last;
    const bool on = P.open && P.ok && !native_currencies().open && !native_unity_info().open && !native_search().open && !native_job_points().open && !native_faith().open && !native_celestite().open && !native_merit_cat().open;     // Currencies opens in its place (the client hides it)
    if (on) last = P;
    if (!block_ease(g_profB, on, now, dt) || !last.ok || last.uiW <= 0 || last.uiH <= 0) return;
    const Metrics k = metrics(f);
    const float S = k.S;
    // COMPACT, at the client's own size (2026-11-18, "compacte le profil" -- like the stat panels) : its rect, the lines
    // fitted into it, the text a touch smaller when a line asks for it ; wider only if a line would not fit
    const bool mon = last.monOk;                                             // the Monstrosity section : header + 2 rows
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH, vpad = snap(5.0f * S) + k.bi;   // + the frame border
    float bh = snap((float)(last.ry1 - last.ry0) * sy); if (bh < 150.0f * S) bh = snap(150.0f * S);
    bh += 2.0f * k.bi;                                                       // the client's height + the frame border
    const int nLines = 7 + (mon ? 3 : 0);                                    // header, 6 rows, [header, 2 rows]
    float tz = k.tz;
    // the text sets the rows (2026-11-28, the uniform pass -- it was capped to the client's rows, the one Status panel
    // below the menus' text size) : the panel grows when the client's height cannot hold nLines of k.tz
    float lh = (bh - 2.0f * vpad - (mon ? 4.0f * S : 0.0f)) / (float)nLines;
    { const float lhTxt = snap(tz * 1.5f); if (lhTxt > lh) { lh = lhTxt; bh = snap((float)nLines * lh) + 2.0f * vpad + (mon ? 4.0f * S : 0.0f); } }
    const float headH = lh;
    // THE CLIENT'S LAYOUT (the user's reading of it, 2026-11-18) : a "Profile" section --
    //   Nation : [flag] name / Race / Home Point / Rank : n  .. "Rank Points" with its bar under it /
    //   Mastery Rank : n  .. Mentor : [flag]
    // then a "Monstrosity" section (Gladiator Rank, Prestige) -- that one and Mentor once their source is proven.
    static const char* NAT[3] = { "San d'Oria", "Bastok", "Windurst" };
    static const u32 NATC[3] = { 0xFFE0524Au, 0xFF4A86E0u, 0xFF52C46Au };
    static const char* RACE_EN[9] = { "?", "Hume", "Hume", "Elvaan", "Elvaan", "Tarutaru", "Tarutaru", "Mithra", "Galka" };
    const char* lNat = gtr("Nation", "Nation");
    const char* lRace = gtr("Race", "Race");
    const char* lHome = gtr("Home Point", "Home Point");
    const char* lRank = gtr("Rank", "Rang");
    const char* lPts = gtr("Rank Points", "Rank Points");
    const char* lMas = gtr("Mastery Rank", "Mastery Rank");
    char rk[16], ms[16]; sprintf(rk, "%d", last.rank); sprintf(ms, "%d", last.mastery);
    const char* hp = zone_name(last.home);
    const char* vNat = NAT[last.nation % 3];
    const char* vRace = RACE_EN[last.race >= 1 && last.race <= 8 ? last.race : 0];
    const char* vHome = hp ? hp : "?";
    Font* fo = f.font;
    const char* labs[4] = { lNat, lRace, lHome, lRank };
    float lw = fo->measure(lMas, tz);
    for (int i = 0; i < 4; ++i) { const float w = fo->measure(labs[i], tz); if (w > lw) lw = w; }
    const float pad = snap(6.0f * S) + k.bi, flag = snap(lh * 0.95f), colon = 10.0f * S;   // pad : + the frame border
    const float vx = pad + lw + colon;                                       // the values' column (from the box's left)
    float wNat = flag + 4.0f * S + fo->measure(vNat, tz), wHome = fo->measure(vHome, tz);
    const float wRight = fo->measure(lPts, tz) + 8.0f * S;                  // "Rank Points" + its bar, on the right half
    float bw = vx + (wNat > wHome ? wNat : wHome) + pad;
    const float rankRow = vx + fo->measure(rk, tz) + 24.0f * S + wRight + pad;
    if (rankRow > bw) bw = rankRow;
    { const float nW = (float)(last.rx1 - last.rx0) * sx + 2.0f * k.bi; if (bw < nW) bw = nW; }
    bw = snap(bw);
    const int rows = 6;                                                      // nation, race, home, rank, the bar, mastery
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float tO = ease_out(((float)(now - g_profB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_profB.vis * tO; if (A <= 0.0f) return;
    const u32 dev = f.dev;
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    // the section header : its title, a hairline under it
    const float hc = snap(by + vpad + headH * 0.5f);
    rrect(dev, bx + pad, snap(by + vpad + headH - 1.0f), bw - 2.0f * pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    const float y0 = by + vpad + headH, X = snap(bx + vx);
    auto rowC = [&](int i) { return snap(y0 + (float)i * lh + lh * 0.5f); };
    // Nation : the FLAG, the game's own picture (items 181..183 San d'Orian / Bastokan / Windurstian Flag, the item DAT) ;
    // until it is decoded, a dot in its colour
    {
        const u32 ft = list_icon(f, 3, 181u + (unsigned)(last.nation % 3));
        const float fy = snap(rowC(0) - flag * 0.5f);
        if (ft) { dTexQuadState(dev, ft); tquad(dev, X - 2.0f * S, fy, flag, flag, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A)); dSetTex(dev, 0, 0); cs(dev); }
        else disc(dev, X + flag * 0.5f - 2.0f * S, rowC(0), 3.6f * S, with_alpha(NATC[last.nation % 3], A));
    }
    // Rank Points : the label on the right half of the Rank row, its bar on the row under it (full = 0xFFF, the cap)
    const float rpX = snap(bx + bw - pad - wRight + 8.0f * S), rpW = snap(bx + bw - pad - rpX);
    {
        const float ry = snap(rowC(4) - 2.0f * S), fr = (float)last.rankPts / 4095.0f;
        rrect(dev, rpX, ry, rpW, 4.0f * S, 2.0f * S, with_alpha(0x40FFFFFFu, A), with_alpha(0x30FFFFFFu, A));
        if (fr > 0.0f) rrect(dev, rpX, ry, snap(rpW * (fr > 1.0f ? 1.0f : fr)), 4.0f * S, 2.0f * S, with_alpha(0xE0FFDA8Au, A), with_alpha(0xC0E8B860u, A));
    }
    const u32 cl = with_alpha(0xFF93A6BEu, A), cv = with_alpha(0xFFE4EAF2u, A), sh = with_alpha(0xC8000000u, A);
    fo->begin(dev);
    fo->draw_lc(dev, snap(bx + pad), hc, gtr("Profile", "Profil"), tz * 0.92f, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
    fo->draw_lc(dev, snap(bx + pad), rowC(0), lNat, tz, cl, sh, k.ow);  fo->draw_lc(dev, snap(X + flag + 4.0f * S), rowC(0), vNat, tz, cv, sh, k.ow);
    fo->draw_lc(dev, snap(bx + pad), rowC(1), lRace, tz, cl, sh, k.ow); fo->draw_lc(dev, X, rowC(1), vRace, tz, cv, sh, k.ow);
    fo->draw_lc(dev, snap(bx + pad), rowC(2), lHome, tz, cl, sh, k.ow); fo->draw_lc(dev, X, rowC(2), vHome, tz, cv, sh, k.ow);
    fo->draw_lc(dev, snap(bx + pad), rowC(3), lRank, tz, cl, sh, k.ow); fo->draw_lc(dev, X, rowC(3), rk, tz, cv, sh, k.ow);
    fo->draw_lc(dev, rpX, rowC(3), lPts, tz, cl, sh, k.ow);
    fo->draw_lc(dev, snap(bx + pad), rowC(5), lMas, tz, cl, sh, k.ow); fo->draw_lc(dev, X, rowC(5), ms, tz, cv, sh, k.ow);
    // MENTOR : on the Mastery Rank row, right half -- its flag (bronze / silver / gold), "--" when not a mentor
    if (last.mentor >= 0) {
        const char* lMen = gtr("Mentor", "Mentor");
        fo->draw_lc(dev, rpX, rowC(5), lMen, tz, cl, sh, k.ow);
        const float mx = snap(rpX + fo->measure(lMen, tz) + 8.0f * S), my = rowC(5);
        if (last.mentor == 0) fo->draw_lc(dev, mx, my, "--", tz, cv, sh, k.ow);
        else {
            static const u32 MC[4] = { 0, 0xFFE0A060u, 0xFFD8DEE8u, 0xFFFFD45Au };   // bronze, silver, gold
            const u32 c = with_alpha(MC[last.mentor], A), pole = with_alpha(0xFFB8A890u, A);
            const float h = lh * 0.78f, t = my - h * 0.5f;
            rrect(dev, mx, snap(t), snap(1.6f * S), snap(h), 0.0f, pole, pole);                 // the pole
            tri(dev, mx + 1.6f * S, t, mx + 1.6f * S + h * 0.85f, t + h * 0.26f, mx + 1.6f * S, t + h * 0.52f, c);   // the pennant
            fo->begin(dev);
        }
    }
    if (mon) {   // MONSTROSITY : the client's own words for the rank (its table : "Gla", "CG", "HCG")
        const float my0 = y0 + (float)rows * lh + 4.0f * S;
        const float mhc = snap(my0 + headH * 0.5f);
        rrect(dev, bx + pad, snap(my0 + headH - 1.0f), bw - 2.0f * pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
        fo->begin(dev);
        fo->draw_lc(dev, snap(bx + pad), mhc, "Monstrosity", tz * 0.92f, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
        char pr[16]; sprintf(pr, "%d", last.prestige);
        const char* lG = gtr("Gladiator Rank", "Gladiator Rank");
        const char* lP = gtr("Prestige", "Prestige");
        const float ry1 = snap(my0 + headH + lh * 0.5f), ry2 = snap(my0 + headH + lh * 1.5f);
        const float gx = snap(bx + pad + (fo->measure(lG, tz) > lw ? fo->measure(lG, tz) : lw) + colon);
        fo->draw_lc(dev, snap(bx + pad), ry1, lG, tz, cl, sh, k.ow); fo->draw_lc(dev, gx, ry1, last.gladName, tz, cv, sh, k.ow);
        fo->draw_lc(dev, snap(bx + pad), ry2, lP, tz, cl, sh, k.ow); fo->draw_lc(dev, gx, ry2, pr, tz, cv, sh, k.ow);
    }
}

// ======== the MAIN menu (Game UI -> NU_MAIN) : the client's two pages `menuwind` / `socialme`, mirrored ========
// The client keeps its menu (parked off-screen), its input and every window it opens ; this draws its rows, its cursor
// and its page in the menus' theme. Rows by ENTRY index (the definition's order, = the cursor's numbering ; shown in
// screen order by native_ui) ; the labels are the ones the client DRAWS (its images : "Magic", "Bazaar", "Macros" --
// the definition's texts say "Magic List", "Set Bazaar", "MacroPalette"), from the user's screenshots 2026-11-18.
namespace {
const SubRow MAIN1[12] = {
    { "Status",      "Statut",                         false, IC_LENS    },
    { "Equipment",   "\xC3\x89quipement",              false, IC_SWORD   },
    { "Magic",       "Magie",                          false, IC_STAR    },
    { "Items",       "Objets",                         false, IC_BAG     },
    { "Abilities",   "Aptitudes",                      false, IC_BOLT    },
    { "Party",       "Groupe",                         false, IC_DUO     },
    { "Trade",       "\xC3\x89""changer",              false, IC_SWAP    },
    { "Search",      "Rechercher",                     false, IC_LENS    },
    { "Linkshell",   "Linkshell",                      false, IC_BUBBLE  },
    { "Synthesis",   "Synth\xC3\xA8se",                false, IC_NONE    },
    { "Region Info", "Infos r\xC3\xA9gions",           false, IC_RETICLE },
    { "Map",         "Carte",                          false, IC_RETICLE },
};
const SubRow MAIN2[12] = {
    { "Missions",      "Missions",                     false, IC_STAR    },
    { "Quests",        "Qu\xC3\xAAtes",                false, IC_STAR    },
    { "Key Items",     "Objets cl\xC3\xA9s",           false, IC_BAG     },
    { "View House",    "Voir la maison",               false, IC_NONE    },
    { "Bazaar",        "Bazar",                        false, IC_BAG     },
    { "Macros",        "Macros",                       false, IC_NONE    },
    { "Config",        "Config",                       false, IC_NONE    },
    { "Help Desk",     "Help Desk",                    false, IC_BUBBLE  },
    { "Communication", "Communication",                false, IC_BUBBLE  },
    { "Current Time",  "Heure",                        false, IC_NONE    },
    { "Shut Down",     "Quitter le jeu",               false, IC_NONE    },
    { "Log Out",       "D\xC3\xA9""connexion",         false, IC_NONE    },
};
Block g_mainMB, g_mainSubB, g_mainListB, g_mainSortB, g_mainYnB;
unsigned g_mainLastMs = 0;
// a row the client's definition names in English : the French of the action menu's same row when there is one
const char* fr_of(const char* en) {
    if (!en || !en[0]) return en;
    for (int i = 0; i < (int)(sizeof(MAGSELEC) / sizeof(MAGSELEC[0])); ++i) if (!strcmp(MAGSELEC[i].en, en)) return gtr(MAGSELEC[i].en, MAGSELEC[i].fr);
    for (int i = 0; i < (int)(sizeof(ABISELEC) / sizeof(ABISELEC[0])); ++i) if (!strcmp(ABISELEC[i].en, en)) return gtr(ABISELEC[i].en, ABISELEC[i].fr);
    return en;
}
}

void mainmenu_draw(const Frame& f) {
    g_mmAt[5] = 0.0f;   // republished below when drawn (the sub-menus that hang beside it read it after)
    const UiConfig& C = ui_config();
    const NativeEntryMenu& M = native_main_menu();
    g_hit[5][2] = 0.0f;
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_mainMB.vis = 0.0f; g_mainMB.wasOpen = false; g_mainMB.w = 0.0f; return; }
    const unsigned now = GetTickCount();
    float dt = g_mainLastMs ? (float)(now - g_mainLastMs) / 1000.0f : 0.0f; g_mainLastMs = now;
    if (dt > 0.1f) dt = 0.1f;
    static NativeEntryMenu last;                         // the last menu seen : it fades out with its own rows
    if (M.open) last = M;
    const bool chain = (M.open || native_main_sub().open || native_main_sort().open)   // the menu stays drawn under what it opened
                    && !native_region().open;                                       // ... but the Region Info map hides it (the client's do)
    if (!block_ease(g_mainMB, chain, now, dt) || !last.n || last.uiW <= 0 || last.uiH <= 0) return;
    const Metrics k = metrics(f), kN = no_icons(k);
    const float S = k.S;
    const bool page2 = !strcmp(last.name, "socialme");
    const SubRow* T = page2 ? MAIN2 : MAIN1;
    RowSpec rows[32]; char nums[32][12]; int cur = 0;   // 32 = NativeEntryMenu's capacity : every row passed on is filled
    for (int i = 0; i < last.n && i < 32; ++i) {
        const int e = last.entry[i];
        if (e >= 1 && e <= 12) { rows[i].label = gtr(T[e - 1].en, T[e - 1].fr); rows[i].icon = T[e - 1].icon; }
        else { sprintf(nums[i], "#%d", e); rows[i].label = nums[i]; rows[i].icon = IC_NONE; }
        rows[i].sub = false; rows[i].off = false;
        if (e == last.cursor) cur = i + 1;
    }
    // ONE width for both pages (the widest of the 24 labels) : turning the page never resizes the box
    float bw = 0.0f, bh = 0.0f;
    {
        RowSpec one[1]; one[0].sub = false; one[0].off = false;
        for (int i = 0; i < 24; ++i) {
            const SubRow& r = i < 12 ? MAIN1[i] : MAIN2[i - 12];
            one[0].label = gtr(r.en, r.fr); one[0].icon = r.icon;
            float w1, h1; block_size(f, kN, one, 1, w1, h1); if (w1 > bw) bw = w1;
        }
        float w2; block_size(f, kN, rows, last.n, w2, bh);
    }
    // the header band : the title on the left, the page on the right (< 1 / 2 >) ; left / right turn it, as in the game
    const float tzH = k.tz * 0.92f, headH = snap(k.capH + k.gap);
    const char* title = gtr("Commands", "Commandes");
    const char* pg = page2 ? "2 / 2" : "1 / 2";
    {
        const float need = snap(k.gutter + f.font->measure(title, tzH) + 14.0f * S + f.font->measure(pg, tzH) + 18.0f * S + k.pad) + 2.0f * k.bi;
        if (need > bw) bw = need;
    }
    bh = snap(bh + headH);
    g_mainMB.inTop = headH;
    // place : the game's (its top-left corner, in its UI units) or the top left (the client's own left margin)
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = C.muMainPos == 1 ? snap(16.0f * sx) : snap((float)last.rx1 * sx - bw);
    float by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    // Magic's categories open IN PLACE of this menu (the client swaps them, as the action menu's Abilities) : while they
    // are up this menu is not drawn (2026-11-18, "le sous menu remplace le main menu plutot que de se mettre a cote")
    const NativeGenMenus& GM = native_gen_menus();             // ... and so does a generic window it opened (Config & co, 2026-11-21)
    // ... and the Mog House's menus it opens (View House -> mogcont, 2026-11-22 "le menu principal reste affiche derriere"), the panels
    const bool subUp = native_main_sub().open || native_main_sort().open || native_main_native_child() || (!last.focused && (GM.n > 0 || GM.grid || GM.list || GM.np > 0 || native_mog_menus().n > 0));
    const int jm = subUp ? 0 : menu_place(f, __LINE__, bx, by, bw, bh);   // recorded only while drawn (theme kit)
    const float by0 = by;                                    // its rest place : what opens in its place is placed from it
    const float tOpen = ease_out(((float)(now - g_mainMB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tOpen) * 4.0f * S);
    const float A = subUp ? 0.0f : g_mainMB.vis * tOpen * (last.focused ? 1.0f : 0.62f);   // a window it opened on top : steps back
    if (A > 0.0f) {
        g_frameJoin = jm;
        const int row = block_draw(f, kN, g_mainMB, rows, last.n, cur, last.focused, bx, by, bw, bh, A, dt);
        g_mmAt[0] = bx; g_mmAt[1] = by; g_mmAt[2] = bx + bw; g_mmAt[3] = by + bh;
        g_mmAt[4] = g_mainMB.rowY0 + (float)((cur >= 1 ? cur : 1) - 1) * g_mainMB.rowStep; g_mmAt[5] = 1.0f;
        // the header : a hairline under it, the title, the page between its two arrows
        const u32 dev = f.dev;
        const float hy = by + k.bi + k.pad, hc = snap(hy + (headH - k.gap) * 0.5f);   // inside the frame border
        rrect(dev, bx + k.bi + k.gutter, snap(hy + headH - k.gap * 0.5f - 1.0f), bw - 2.0f * k.bi - k.gutter - k.pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
        const float pw = f.font->measure(pg, tzH), ar = 3.0f * S;
        const float rx = snap(bx + bw - k.bi - k.pad - 4.0f * S), lx = snap(rx - 2.0f * ar - 6.0f * S - pw - 6.0f * S);
        const u32 ac = with_alpha(0xC0FFDA8Au, A);
        tri(dev, rx, hc, rx - 2.0f * ar, hc - ar * 1.2f, rx - 2.0f * ar, hc + ar * 1.2f, ac);
        tri(dev, lx, hc, lx + 2.0f * ar, hc - ar * 1.2f, lx + 2.0f * ar, hc + ar * 1.2f, ac);
        Font* fo = f.font;
        fo->begin(dev);
        fo->draw_lc(dev, snap(bx + k.bi + k.gutter + k.capPadL * 0.5f), hc, title, tzH, with_alpha(0xFFE8D9B0u, A), with_alpha(0xC8000000u, A), k.ow);
        fo->draw_lc(dev, snap(lx + 2.0f * ar + 6.0f * S), hc, pg, tzH, with_alpha(0xFFC9D3E0u, A), with_alpha(0xC8000000u, A), k.ow);
        if (M.open) {
            g_hit[5][0] = bx / f.screenW; g_hit[5][1] = by / f.screenH; g_hit[5][2] = bw / f.screenW; g_hit[5][3] = bh / f.screenH;
            // the MOUSE : hover moves the client's cursor, a click validates -- the client's own events (native_ui)
            const int ent = (row >= 1 && row <= last.n) ? last.entry[row - 1] : 0;
            if (ent && row != g_mainMB.hoverRow && ent != M.cursor) native_main_hover(ent);
            g_mainMB.hoverRow = row;
            if (ent && f.mouse && f.mouse->clicked) native_main_pick(ent);
        } else g_mainMB.hoverRow = 0;
    } else g_mainMB.hoverRow = 0;

    // ======== what it opens, in the same style : Magic's categories (mgcmenu), then the spell list ========
    // The categories IN PLACE of the menu ; the list where the action menu's goes (above the chat). The list is the
    // action menu's own (native_list : parked by Game UI -> Action menu).
    const bool leftward = bx + bw * 0.5f > f.screenW * 0.5f;
    const float gap = snap(3.0f * S);
    float nextX = leftward ? bx - gap : bx + bw + gap;           // the next block's near edge
    const NativeEntryMenu& SM = native_main_sub();
    static NativeEntryMenu lastS;
    if (SM.open) lastS = SM;
    g_hit[6][2] = g_hit[7][2] = g_hit[8][2] = 0.0f;
    // the spell list's SORT options (mgcsortw) : open with the list, in the menu's corner -- in place of the categories
    // (2026-11-18, "on voit Options: + :Sort - Auto - Manual" ; X or numpad + gives them the cursor)
    const NativeEntryMenu& SO = native_main_sort();
    static NativeEntryMenu lastO;
    if (SO.open) lastO = SO;
    // AUTO-SORT first : the client puts its cursor back on the option used last (Manual Sort) -- each time the options
    // take the cursor, it goes on Auto-sort (2026-11-18, "c'est manual qui est selectionne par defaut, on veut auto")
    {
        static bool wasF = false;
        const bool nowF = SO.open && SO.focused;
        if (nowF && !wasF && SO.cursor != 1) native_main_sort_hover(1);
        wasF = nowF;
    }
    // Items -> a row's Use / Dispose (iuse) : in the sort options' place while it is up
    const bool iuseUp = SM.open && !strcmp(SM.name, "iuse");
    float ynX = -1.0f, ynY = 0.0f, ynW = 0.0f;               // where Yes / No hangs : under the block it answers
    if (block_ease(g_mainSortB, SO.open && !iuseUp, now, dt) && lastO.n) {
        RowSpec orows[32]; char onums[32][12]; int ocur = 0;   // 32 = NativeEntryMenu's capacity
        for (int i = 0; i < lastO.n && i < 32; ++i) {
            const int e = lastO.entry[i];
            if (e == 1 && !strcmp(lastO.name, "abisortw")) orows[i].label = gtr("Manual Sort", "Tri manuel");   // its only entry
            else if (e == 1) orows[i].label = gtr("Auto-sort", "Tri automatique");
            else if (e == 2) orows[i].label = gtr("Manual Sort", "Tri manuel");
            else if (e == 3 && !strcmp(lastO.name, "blusortw")) orows[i].label = gtr("Blue Magic", "Magie bleue");   // set the spells
            else if (e == 3 && !strcmp(lastO.name, "itmsort2")) orows[i].label = gtr("Recycling Bin", "Corbeille");
            else if (lastO.label[i][0]) orows[i].label = lastO.label[i];
            else { sprintf(onums[i], "#%d", e); orows[i].label = onums[i]; }
            orows[i].icon = IC_NONE; orows[i].sub = false; orows[i].off = lastO.state[i] == 5;
            if (e == lastO.cursor) ocur = i + 1;
        }
        float ow, oh; block_size(f, kN, orows, lastO.n, ow, oh);
        const float tzH = k.tz * 0.92f, headH = snap(k.capH + k.gap);
        const char* ot = gtr("Sort", "Tri");
        const char* hint = gtr("X / +", "X / +");
        const float need = snap(k.gutter + f.font->measure(ot, tzH) + 14.0f * S + f.font->measure(hint, tzH * 0.9f) + k.pad + 4.0f * S) + 2.0f * k.bi;
        if (need > ow) ow = need;
        oh = snap(oh + headH); g_mainSortB.inTop = headH;
        const float tS = ease_out(((float)(now - g_mainSortB.openMs) / 1000.0f) / 0.07f);
        float obx = C.muMainPos == 1 ? bx : snap(bx + bw - ow), oby = snap(by + (1.0f - tS) * 3.0f * S);
        // in the menu's place (hidden then) ; recorded while open only : fading out it must not push what replaces it
        const int jo = SO.open && !iuseUp ? menu_place_at(f, __LINE__, obx, oby, obx, by0, ow, oh) : 0;
        const float OA = g_mainSortB.vis * tS * (lastO.focused ? 1.0f : 0.62f);
        if (OA > 0.0f) {
            g_frameJoin = jo;
            const int orow = block_draw(f, kN, g_mainSortB, orows, lastO.n, lastO.focused ? ocur : 0, lastO.focused, obx, oby, ow, oh, OA, dt);
            const float hc = snap(oby + k.bi + k.pad + (headH - k.gap) * 0.5f);   // inside the frame border
            rrect(f.dev, obx + k.bi + k.gutter, snap(oby + k.bi + k.pad + headH - k.gap * 0.5f - 1.0f), ow - 2.0f * k.bi - k.gutter - k.pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, OA), with_alpha(0x30C8D6EAu, OA));
            f.font->begin(f.dev);
            f.font->draw_lc(f.dev, snap(obx + k.bi + k.gutter + k.capPadL * 0.5f), hc, ot, tzH, with_alpha(0xFFE8D9B0u, OA), with_alpha(0xC8000000u, OA), k.ow);
            const float hw = f.font->measure(hint, tzH * 0.9f);
            f.font->draw_lc(f.dev, snap(obx + ow - k.bi - k.pad - 4.0f * S - hw), hc, hint, tzH * 0.9f, with_alpha(0xFF93A6BEu, OA), with_alpha(0xC8000000u, OA), k.ow);
            if (SO.open) {
                g_hit[6][0] = obx / f.screenW; g_hit[6][1] = oby / f.screenH; g_hit[6][2] = ow / f.screenW; g_hit[6][3] = oh / f.screenH;
                const int ent = (orow >= 1 && orow <= lastO.n) ? lastO.entry[orow - 1] : 0;
                if (ent && orow != g_mainSortB.hoverRow && ent != SO.cursor) native_main_sort_hover(ent);
                g_mainSortB.hoverRow = orow;
                if (ent && f.mouse && f.mouse->clicked) native_main_sort_pick(ent);
            } else g_mainSortB.hoverRow = 0;
        }
        if (OA > 0.0f) { ynX = obx; ynY = oby + oh; ynW = ow; }
    }
    if (block_ease(g_mainSubB, SM.open && (!SO.open || iuseUp) && !native_scoption().open, now, dt) && lastS.n) {   // a player's options replace it
        RowSpec srows[32]; char snums[32][12]; char svals[32][32]; int scur = 0;
        for (int i = 0; i < lastS.n && i < 32; ++i) {
            const SubRow* r = sub_row(lastS.name, lastS.entry[i]);
            if (r) { srows[i].label = gtr(r->en, r->fr); srows[i].icon = r->icon; }
            else if (lastS.label[i][0]) { srows[i].label = fr_of(lastS.label[i]); srows[i].icon = IC_STAR; }
            else { sprintf(snums[i], "#%d", lastS.entry[i]); srows[i].label = snums[i]; srows[i].icon = IC_STAR; }
            srows[i].sub = false; srows[i].off = lastS.state[i] == 5;
            // Mode Switch : the client greys the CURRENT mode -- shown as the one selected instead (the user, 2026-11-18)
            if (!strcmp(lastS.name, "merit2") && lastS.state[i] == 5) {
                srows[i].off = false; srows[i].mark = true; srows[i].tint = 0xFFFFDA8Au; srows[i].extra = gtr("current", "actuel");
            }
            // Party : a toggle that is ON (Seek Party, Autogroup, Request), the language(s) / the alarm chosen
            if (lastS.entMarkKind && lastS.entry[i] < 32 && ((lastS.entMarks >> lastS.entry[i]) & 1u)) {
                srows[i].tint = 0xFFFFDA8Au; srows[i].extra = lastS.entMarkKind == 1 ? gtr("ON", "actif") : gtr("chosen", "choisi");
            }
            if (!strcmp(lastS.name, "searchma") && lastS.entry[i] == 13) srows[i].tint = 0xFFE8806Eu;   // Monstrosity : reddish, as the client draws it
            // Search : the value each criterion holds (Refine Search), the level fields (scchar / scmlev)
            if (search_value(lastS, lastS.entry[i], svals[i], sizeof(svals[i]))) { srows[i].extra = svals[i]; srows[i].tint = 0xFFFFDA8Au; }
            if (lastS.entMarkKind == 3 && lastS.entry[i] < 32 && ((lastS.entMarks >> lastS.entry[i]) & 1u)) srows[i].tint = 0xFFFFB45Au;   // the field being edited
            if (lastS.entry[i] == lastS.cursor) scur = i + 1;
        }
        float sw, sh; block_size(f, kN, srows, lastS.n, sw, sh);
        const bool form = is_form(lastS.name);
        if (form) form_size(f, kN, lastS, sw, sh);   // a fixed form : the field(s), OK / Cancel side by side
        const float tS = ease_out(((float)(now - g_mainSubB.openMs) / 1000.0f) / 0.07f);
        // in place : the menu's corner (its right edge at the game's place, its left edge on the left), its own size
        float sbx = C.muMainPos == 1 ? bx : snap(bx + bw - sw), sby = snap(by + (1.0f - tS) * 3.0f * S);
        if (sby + sh > f.screenH - 4.0f) sby = snap(f.screenH - 4.0f - sh); if (sby < 4.0f) sby = 4.0f;
        float suy = by0; if (suy + sh > f.screenH - 4.0f) suy = snap(f.screenH - 4.0f - sh); if (suy < 4.0f) suy = 4.0f;   // its rest place
        const int js = SM.open ? menu_place_at(f, __LINE__, sbx, sby, sbx, suy, sw, sh) : 0;   // in the menu's place (hidden then) ; while open only
        const float SA = g_mainSubB.vis * tS * (lastS.focused ? 1.0f : 0.62f);
        if (SA > 0.0f) {
            g_frameJoin = js;                                // form_draw / block_draw draw their box first
            const int srow = form ? form_draw(f, kN, g_mainSubB, lastS, sbx, sby, sw, sh, SA) : block_draw(f, kN, g_mainSubB, srows, lastS.n, scur, lastS.focused, sbx, sby, sw, sh, SA, dt);
            g_subXY[0] = sbx; g_subXY[1] = sby;
            if (!strcmp(lastS.name, "iuse")) { ynX = sbx; ynY = sby + sh; ynW = sw; }
            if (SM.open) {
                g_hit[6][0] = sbx / f.screenW; g_hit[6][1] = sby / f.screenH; g_hit[6][2] = sw / f.screenW; g_hit[6][3] = sh / f.screenH;
                const int ent = (srow >= 1 && srow <= lastS.n) ? lastS.entry[srow - 1] : 0;
                if (ent && srow != g_mainSubB.hoverRow && ent != SM.cursor) native_main_sub_hover(ent);
                g_mainSubB.hoverRow = srow;
                if (ent && f.mouse && f.mouse->clicked) native_main_sub_pick(ent);
            } else g_mainSubB.hoverRow = 0;
        }
        nextX = leftward ? sbx - gap : sbx + sw + gap;
    }
    {
    // the confirmation (sortyn : Auto-sort, Dispose) : Yes / No, under the block it answers, right edges level (the client's place)
    const NativeEntryMenu& YN = native_main_yn();
    static NativeEntryMenu lastY;
    if (YN.open) lastY = YN;
    if (block_ease(g_mainYnB, YN.open && ynX >= 0.0f, now, dt) && lastY.n && ynX >= 0.0f) {
        RowSpec yrows[4]; char ynums[4][12]; int ycur = 0; int yn = 0;
        for (int i = 0; i < lastY.n && yn < 4; ++i, ++yn) {
            const int e = lastY.entry[i];
            if (e == 1) yrows[yn].label = gtr("Yes", "Oui");
            else if (e == 2) yrows[yn].label = gtr("No", "Non");
            else { sprintf(ynums[yn], "#%d", e); yrows[yn].label = ynums[yn]; }
            yrows[yn].icon = IC_NONE; yrows[yn].sub = false; yrows[yn].off = false;
            if (e == lastY.cursor) ycur = yn + 1;
        }
        float yw, yh; block_size(f, kN, yrows, yn, yw, yh);
        const float tY = ease_out(((float)(now - g_mainYnB.openMs) / 1000.0f) / 0.07f);
        float ybx = C.muMainPos == 1 ? ynX : snap(ynX + ynW - yw), yby = snap(ynY + 3.0f * S + (1.0f - tY) * 3.0f * S);
        const int jy = menu_place_at(f, __LINE__, ybx, yby, ybx, snap(ynY + 3.0f * S), yw, yh);   // glued under the block it answers (theme kit)
        const float YA = g_mainYnB.vis * tY;
        if (YA > 0.0f) {
            g_frameJoin = jy;
            const int yrow = block_draw(f, kN, g_mainYnB, yrows, yn, ycur, lastY.focused, ybx, yby, yw, yh, YA, dt);
            if (YN.open) {
                g_hit[8][0] = ybx / f.screenW; g_hit[8][1] = yby / f.screenH; g_hit[8][2] = yw / f.screenW; g_hit[8][3] = yh / f.screenH;
                const int ent = (yrow >= 1 && yrow <= yn) ? lastY.entry[yrow - 1] : 0;
                if (ent && yrow != g_mainYnB.hoverRow && ent != YN.cursor) native_main_yn_hover(ent);
                g_mainYnB.hoverRow = yrow;
                if (ent && f.mouse && f.mouse->clicked) native_main_yn_pick(ent);
            } else g_mainYnB.hoverRow = 0;
        }
    }
    }
    // the list : only while no action menu is up (that one draws it beside itself)
    const NativeList& NL = native_list();
    static NativeList lastL;
    const bool mine = NL.open && chain && !native_action_menu().open;
    if (mine) lastL = NL;
    if (block_ease(g_mainListB, mine, now, dt)) {
        RowSpec lrows[32]; char mps[32][8]; float lw, lh;
        list_build(f, k, lastL, lrows, mps, lw, lh);
        const float tL = ease_out(((float)(now - g_mainListB.openMs) / 1000.0f) / 0.07f);
        // WHERE THE ACTION MENU'S LIST GOES (the client opens White Magic... at the same place from both menus -- user
        // 2026-11-18, "s'affiche au meme endroit que le menu magie du menu action") : above AioHUD's chat ; no chat box
        // shown : beside the categories
        float lx = 0.0f, ly = 0.0f;
        if (!place_on_chat(lw, lh, snap(4.0f * S), f.screenW, f.screenH, lx, ly)) { lx = leftward ? snap(nextX - lw) : snap(nextX); ly = by; }
        float luy = ly;                                      // its rest place (no slide), kept on screen as below
        ly = snap(ly + (1.0f - tL) * 3.0f * S);
        if (lx < 4.0f) lx = 4.0f; if (lx + lw > f.screenW - 4.0f) lx = snap(f.screenW - 4.0f - lw);
        if (ly + lh > f.screenH - 4.0f) ly = snap(f.screenH - 4.0f - lh); if (ly < 4.0f) ly = 4.0f;
        if (luy + lh > f.screenH - 4.0f) luy = snap(f.screenH - 4.0f - lh); if (luy < 4.0f) luy = 4.0f;
        const int jl = mine ? menu_place_at(f, __LINE__, lx, ly, lx, luy, lw, lh) : 0;   // while open only (theme kit)
        list_paint(f, k, g_mainListB, lastL, lrows, mine, lx, ly, lw, lh, g_mainListB.vis * tL, tL, dt, g_hit[7], jl);
        // ABILITIES' description : the client writes it to its HELP LINE -- shown by the top bar (topbar_draw), not in a box
        // above the list any more (the user 2026-11-20, "option 2" : one place for it, as in the game)
    }
}

void item_card_fold(const Frame& f) { card_fold(f); }   // hud.cpp, after every screen (the card is drawn by several)

// ======== THE TOP BAR (NU_HELP) : the client's titlewin + helpwind, in AioHUD's style (the user 2026-11-20 : "garde en
// haut, style AioHUD"). One box across the top : the menu name (gold) | the help line. The client's own behaviour : a
// spinner while it waits for the server, an over-wide line scrolls, the bar fades out ~3 s after its last text ========
namespace {
// the top bar's height (the macro bar hangs right under it)
float topbar_height(const Metrics& k) { const float pad = snap(7.0f * k.S) + k.bi;   /* the standard pad (2026-11-27) */ return snap(k.capH + 2.0f * pad - 2.0f * k.S); }
// ---- YOUR BUFF ICONS (the client's `buff`, NU_BUFF) : the party's icon set (the shared status atlas), where the client
// puts its own -- under the top bar, from its left (the user 2026-11-20 : "remplace-la avec nos icones de buff"). The
// game's order, 16 a row ; the name of the one under the mouse in a tip under it.
// //aio buffpreview (dev) : a full row set of 32 fake buffs in place of yours (the layout at its biggest)
bool g_buffPreview = false;
const unsigned short FAKE_BUFFS[32] = { 40, 41, 33, 42, 43, 116, 37, 36, 39, 251, 253, 195, 196, 197, 198, 199,
                                        214, 215, 216, 217, 218, 219, 220, 221, 222, 223, 180, 181, 182, 183, 184, 185 };
void buffbar_paint(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_BUFF) || !f.game || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) return;
    const NativeBuffWin& W = native_buffwin();
    const bool wOk = W.open && W.uiW > 0 && W.uiH > 0;
    if (!wOk && !g_buffPreview) return;
    const GameState& g = *f.game;
    const unsigned short* ids = g_buffPreview ? FAKE_BUFFS : g.buffs;
    const int nb = g_buffPreview ? 32 : g.nbuff;
    if (!g_buffPreview && (!g.inGame || nb <= 0)) return;
    const u32 tex = buff_atlas_tex(f.dev); if (!tex) return;
    const Metrics k = metrics(f);
    const float S = k.S;
    const float z = 24.0f, gap = 2.0f;   // 3/4 of the atlas' 32 px cells, tight (the user 2026-11-20 : 1:1 "trop espaces", then "un peu plus petites")
    const int perRow = 16;
    // the client's place (its record : 142,48 units when it is not up) ; under AioHUD's top bar when that one is taller
    const float sx = wOk ? f.screenW / (float)W.uiW : 1.0f, sy = wOk ? f.screenH / (float)W.uiH : 1.0f;
    const float x0 = wOk ? snap((float)W.rx0 * sx) : snap(156.0f * S);
    float y0 = wOk ? snap((float)W.ry0 * sy) : snap(52.0f * S);
    if (C.nuHide & NU_HELP) { const float tb = snap(topbar_height(k) + 4.0f * S); if (y0 < tb) y0 = tb; }
    const u32 dev = f.dev; const MouseState* ms = f.mouse;
    float au, av, u0, v0; int hov = -1; float hx = 0.0f, hy = 0.0f;
    dTexQuadState(dev, tex);
    // THE PARTY'S ORDER (the user 2026-11-20 : "le meme rangement que ce qu'on a defini dans party") : the configured
    // group order, inside a group the arranged / built-in priority, the game's order where nothing is stated.
    // NOTHING hidden : this bar replaces the game's, which shows them all (2026-11-20 : Stoneskin, hidden from the party strip, vanished here too) -- the same keys as party.cpp. src[] keeps each icon's GAME index (the cursor).
    unsigned short ord[32], key[32]; int src[32], nOrd = 0;
    for (int j = 0; j < nb && j < 32; ++j) {
        const unsigned short id = ids[j]; if (id >= BUFF_COLS * BUFF_ATLAS_ROWS) continue;
        const unsigned char gq = buff_group(id);
        const unsigned short kk = (unsigned short)(((unsigned)C.buff_group_rank(gq) << 8) | buff_pri_effective(C, id));
        int q = nOrd++;
        for (; q > 0 && key[q - 1] > kk; --q) { key[q] = key[q - 1]; ord[q] = ord[q - 1]; src[q] = src[q - 1]; }
        key[q] = kk; ord[q] = id; src[q] = j;
    }
    // ... READ AS THE PARTY'S : the party lays a row from its RIGHT end (the first status nearest the name, party.cpp
    // "cell j's left edge = xr - (j+1)*bs") -> each row of 16 reversed here, so left to right reads the same (the user
    // 2026-11-20 : "ils sont pas ranges comme ceux de party"). The cursor's order is this drawn one.
    {   unsigned short o2[32]; int s2[32];
        for (int r0 = 0; r0 < nOrd; r0 += perRow) {
            const int c = nOrd - r0 < perRow ? nOrd - r0 : perRow;
            for (int q = 0; q < c; ++q) { o2[r0 + q] = ord[r0 + c - 1 - q]; s2[r0 + q] = src[r0 + c - 1 - q]; }
        }
        for (int q = 0; q < nOrd; ++q) { ord[q] = o2[q]; src[q] = s2[q]; }
    }
    // the time left under each icon : the server's own timers (0x063 type 9), the n-th timer of a status for its n-th
    // icon (two Marches = two timers). None (or a lasting one) : no text.
    int left[32]; for (int j = 0; j < 32; ++j) left[j] = -1;
    if (g_buffPreview) { static const int FL[8] = { 3540, 1712, 905, 300, 178, 61, 42, 7 }; for (int j = 0; j < nb && j < 32; ++j) left[j] = (j % 5 == 4) ? -1 : FL[j % 8]; }
    else {
        int nt = 0; const BuffTimer* bt = party().buff_timers(nt); const unsigned nowT = ffxi_now_tick();
        bool used[32] = { false };
        for (int j = 0; j < nb && j < 32; ++j)
            for (int t = 0; t < nt && t < 32; ++t) if (!used[t] && bt[t].id == ids[j]) {
                used[t] = true; const int d = (int)(bt[t].expiry - nowT);
                if (d > 0 && d < 60 * 60 * 60 * 24) left[j] = ticks_to_sec_ceil(d);
                break;
            }
    }
    Font* fo = f.font; const float lz = snap(k.tz * 0.86f), lh = snap(lz * 1.25f);
    const float tg = snap(7.0f * S), pitchY = z + tg + lh + gap;   // the time clear of the cursor's halo (the user 2026-11-20 : "trop pres")
    // the client's buff cursor (X / numpad +) : its GAME index -> where that icon sits in OUR order ; the order handed to
    // the model (its left / right walk it) -- only when every game icon is drawn (nothing hidden), else the client's own
    const bool curUp = !g_buffPreview && W.open && W.focused && W.cursor >= 0;
    if (!g_buffPreview) { if (nOrd == nb) native_buff_set_order(src, nOrd); else native_buff_set_order(0, 0); }
    int hovSrc = -1, curPos = -1;
    for (int i = 0; i < nOrd; ++i) {
        const int id = ord[i];
        const float x = snap(x0 + (float)(i % perRow) * (z + gap)), y = snap(y0 + (float)(i / perRow) * pitchY);
        buff_cell_uv(id, au, av, u0, v0);
        tquad(dev, x, y, z, z, u0, u0 + au, v0, v0 + av, 0xFFFFFFFFu, 0xFFFFFFFFu);
        if (ms && ms->focused && ms->x >= x && ms->x < x + z && ms->y >= y && ms->y < y + z + lh) { hov = id; hx = x; hy = y + z + tg + lh; hovSrc = src[i]; }
        if (curUp && src[i] == W.cursor) curPos = i;
        else if (g_buffPreview && i == ((int)f.t) % (nOrd > 0 ? nOrd : 1)) curPos = i;   // the preview : the cursor walks, one a second
    }
    dSetTex(dev, 0, 0); cs(dev);
    if (curPos >= 0) {                                                   // the cursor : the party's selection frame + a gold ring
        const float x = snap(x0 + (float)(curPos % perRow) * (z + gap)), y = snap(y0 + (float)(curPos / perRow) * pitchY);
        // GRAPHIC on any background (the user 2026-11-20 : "pas visible sur des fonds tres clairs") : a dark halo, a
        // thick gold ring pulsing (no hand : the user 2026-11-20, "la petite fleche blanche on n'en veut pas")
        const float o = snap(3.0f * S), bw = z + 2.0f * o, pul = 0.5f + 0.5f * sinf(f.t * 6.0f);
        rrect_stroke(dev, x - o - 2.0f * S, y - o - 2.0f * S, bw + 4.0f * S, bw + 4.0f * S, 6.0f * S, 0xD0000000u, 3.0f * S);
        rrect_clip_begin(dev, x - o, y - o, bw, bw, 4.0f * S); party_selframe(dev, x - o, y - o, bw, bw, f.t, 0.55f, 0); rrect_clip_end(dev);
        rrect_stroke(dev, x - o, y - o, bw, bw, 4.0f * S, with_alpha(0xFFFFD45Au, 0.75f + 0.25f * pul), 2.5f * S);
        rrect_stroke(dev, x - o + 2.5f * S, y - o + 2.5f * S, bw - 5.0f * S, bw - 5.0f * S, 3.0f * S, 0x90000000u, 1.0f * S);
        if (hov < 0) { hov = ord[curPos]; hx = x; hy = y + z + tg + lh; }   // its name, as the client shows it
    }
    {   static int wasCur = -2, said = 0;
        if (curUp && W.cursor != wasCur && said < 40) { ++said;
            char li[160]; int o = 0; for (int j = 0; j < nb && j < 32 && o < 140; ++j) o += _snprintf(li + o, 160 - o, "%s%u", j ? "," : "", ids[j]); li[159] = 0;
            char lo[160]; int p = 0; for (int j = 0; j < nOrd && p < 140; ++j) p += _snprintf(lo + p, 160 - p, "%s%u@%d", j ? "," : "", ord[j], src[j]); lo[159] = 0;
            const NativeTopBar& TB = native_topbar();
            windower::debug::log("BUFMAP cursor %d of %d : game list [%s] ; ours [%s] ; we ring pos %d (id %u) ; the game's help '%s'",
                W.cursor, W.count, li, lo, curPos, curPos >= 0 ? ord[curPos] : 0, TB.ok ? TB.help.text : "?"); }
        if (curUp) wasCur = W.cursor; else wasCur = -2; }
    // the mouse, while the cursor is up : over an icon -> the client's cursor there ; a click -> the client's cancel
    if (curUp && hovSrc >= 0) {
        if (hovSrc != W.cursor) native_buff_hover(hovSrc);
        if (ms->clicked) native_buff_pick(hovSrc);
    }
    if (curUp && nOrd > 0) {                                             // the bar takes the clicks while the cursor is up
        const int rows = (nOrd + perRow - 1) / perRow, cols = nOrd < perRow ? nOrd : perRow;
        g_hit[15][0] = x0 / f.screenW; g_hit[15][1] = y0 / f.screenH;
        g_hit[15][2] = ((float)cols * (z + gap)) / f.screenW; g_hit[15][3] = ((float)rows * pitchY) / f.screenH;
    }
    char tt[32][16]; bool has[32];
    for (int i = 0; i < nOrd; ++i) {                                     // the pills first (one pass), then the text
        const int sec = left[src[i]]; has[i] = sec >= 0; if (!has[i]) continue;
        if (sec >= 3600) _snprintf(tt[i], 16, "%dh", sec / 3600);
        else if (sec >= 60) _snprintf(tt[i], 16, "%dm", sec / 60);
        else _snprintf(tt[i], 16, "%d", sec);
        tt[i][15] = 0;
        const float x = snap(x0 + (float)(i % perRow) * (z + gap)), y = snap(y0 + (float)(i / perRow) * pitchY);
        rrect(dev, x, snap(y + z + tg), z, snap(lh - 1.0f * S), 3.0f * S, 0xC8080B10u, 0xC8080B10u);
    }
    fo->begin(dev);
    for (int i = 0; i < nOrd; ++i) {
        if (!has[i]) continue;
        const int sec = left[src[i]];
        const float x = snap(x0 + (float)(i % perRow) * (z + gap)), y = snap(y0 + (float)(i / perRow) * pitchY);
        const u32 col = sec <= 10 ? 0xFFFF6A5Au : sec < 60 ? 0xFFFFDA8Au : 0xFFFFFFFFu;   // red the last 10 s, gold the last minute
        fo->draw_lc(dev, snap(x + (z - fo->measure(tt[i], lz)) * 0.5f), snap(y + z + tg + lh * 0.5f), tt[i], lz, col, 0xFF000000u, k.ow * 1.6f);
    }
    if (hov >= 0) {                                                      // the tip : the status's name
        const char* nm = buff_status_name_real((unsigned)hov); if (!nm || !nm[0]) return;
        const float tz = k.tz * 0.9f, pad = snap(6.0f * S);
        const float tw = snap(fo->measure(nm, tz) + 2.0f * pad), th = snap(k.capH + pad);
        float tx = hx; if (tx + tw > f.screenW - 4.0f) tx = snap(f.screenW - 4.0f - tw);
        const float ty = snap(hy + 4.0f * S);
        rrect(dev, tx, ty, tw, th, 5.0f * S, 0xE0141A24u, 0xE00C1018u);
        rrect_stroke(dev, tx, ty, tw, th, 5.0f * S, 0x50C8D6EAu, 1.0f);
        fo->begin(dev); fo->draw_lc(dev, snap(tx + pad), snap(ty + th * 0.5f), nm, tz, 0xFFE4EAF2u, 0xC8000000u, k.ow);
    }
}
// //aio netpreview (dev) : a SCRIPTED DEMO of the box, a 16 s loop telling a zone-in (the user 2026-11-25 : "everything,
// like a demo", for a GIF) : 0-3 s both bags and gear loading, no signal yet ; 3-5.5 the bags alone, weak ; 5.5-8 all
// loaded, fair, the FPS ; 8-11 three mails arrive ; 11-14 a GM notice joins them ; 14-16 back to the FPS, good signal.
// g_netDemoSocial : how much of the notice (vs the FPS) the demo shows now, faded over 0.35 s at each switch.
bool g_netPreview = false; float g_netDemoSocial = -1.0f;
NativeNet net_shown(const Frame& f) {
    NativeNet N = native_net();
    g_netDemoSocial = -1.0f;
    if (!g_netPreview) return N;
    const float t = fmodf(f.t, 16.0f);
    N.ok = true; N.loadOk = true;
    N.bagsLoading = t < 5.5f; N.gearLoading = t < 3.0f;
    N.score  = t < 3.0f ? 0 : (t < 5.5f ? 20 : (t < 14.0f ? 45 : 100));
    N.pingMs = t < 3.0f ? -1 : (t < 5.5f ? 520 : (t < 14.0f ? 310 : 140));
    N.mail = t >= 8.0f ? 3 : 0; N.gm = t >= 11.0f ? 1 : 0;
    const float fd = 0.35f;
    g_netDemoSocial = t < 8.0f ? 0.0f : (t < 8.0f + fd ? (t - 8.0f) / fd : (t < 14.0f - fd ? 1.0f : (t < 14.0f ? (14.0f - t) / fd : 0.0f)));
    return N;
}
// the counts' text : "Mail n", "GM n", or both ; false when there is none
bool net_counts(const NativeNet& N, char* out, int cap) {
    if (N.mail > 0 && N.gm > 0) _snprintf(out, cap, "Mail %d  GM %d", N.mail, N.gm);
    else if (N.gm > 0) _snprintf(out, cap, "GM %d", N.gm);
    else if (N.mail > 0) _snprintf(out, cap, "Mail %d", N.mail);
    else { out[0] = 0; return false; }
    out[cap - 1] = 0; return true;
}
// the connection box's width : what it shows, no more (the user 2026-11-20 : "un espace a droite, pourquoi ?") -- the
// signal, the ping (room for "000 ms" : steady while it moves), the mail / GM count only when there is one
float netbox_inset(const Metrics& k) { return snap(4.0f * k.S); }   // the gap between the box and the screen's right edge
float netbox_width(const Frame& f, const Metrics& k) {
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz;
    const NativeNet N = net_shown(f);
    float w = pad + 4.0f * (snap(4.0f * S) + snap(2.0f * S)) + 6.0f * S;
    char sc[16]; if (N.pingMs >= 1000) sprintf(sc, "%d ms", N.pingMs); else sprintf(sc, "000 ms");
    w += f.font ? f.font->measure(sc, tz) : 60.0f * S;
    // the ping's room is FIXED ("000 ms" : steady while it moves) ; the rest follows the content, below
    // what the box shows NOW (the user 2026-11-25 : "on a encore plein de place" -- the fixed room for 200 mails + 99 GM
    // notices stood empty almost always) : the FPS alone, or, while a notice is up, the envelope / GM bubble with their
    // REAL counts (or the FPS if wider : the two alternate, the box must not breathe every 4 s). The width EASES to it
    // (~0.25 s) and the right edge stays on the screen's : the capsule stretches leftwards when a mail arrives.
    const float isz = snap(tz * 1.45f), nz = tz * 0.95f;
    const float fpsw = f.font ? f.font->measure("000 fps", nz) : 60.0f * S;
    float icons = 0.0f;
    for (int q = 0; q < 2; ++q) {
        const int n = q == 0 ? N.mail : N.gm;
        if (n <= 0) continue;
        char nb[8]; sprintf(nb, "%d", n);
        if (icons > 0.0f) icons += 6.0f * S;
        icons += (q == 0 ? snap(isz * 1.15f) : snap(isz * 1.3f)) + 2.0f * S + (f.font ? f.font->measure(nb, nz) : 10.0f * S);
    }
    w += 8.0f * S + (icons > fpsw ? icons : fpsw) + pad;
    static float cur = 0.0f, lastT = -1.0f;
    if (cur <= 0.0f) cur = w;
    if (f.t != lastT) {                                        // one step per frame (the top bar asks too)
        const float dt = lastT < 0.0f ? 0.0f : f.t - lastT; lastT = f.t;
        const float kk = dt > 0.0f ? 1.0f - expf(-dt * 14.0f) : 0.0f;
        cur += (w - cur) * kk;
        if (fabsf(w - cur) < 0.5f) cur = w;
    }
    return snap(cur);
}
Block g_tbB; unsigned g_tbMs = 0, g_tbLastText = 0;
char g_tbShown[2][0xCC]; float g_tbScrollT0 = 0.0f;
// one line of text in [x, x+w] at height cy : fits -> as is ; wider -> after a 1.5 s pause it scrolls, looping
void tb_text_line(const Frame& f, const Metrics& k, const char* s, float x, float cy, float w, float tz, u32 col, float A, float t0) {
    Font* fo = f.font; const u32 dev = f.dev; const u32 sh = with_alpha(0xC8000000u, A);
    const float tw = fo->measure(s, tz);
    if (tw <= w) { fo->begin(dev); fo->draw_lc(dev, x, cy, s, tz, with_alpha(col, A), sh, k.ow); return; }
    const float gapW = snap(40.0f * k.S), loop = tw + gapW, speed = 45.0f * k.S, el = f.t - t0 - 1.5f;
    const float off = el > 0.0f ? fmodf(el * speed, loop) : 0.0f;
    const float h = snap(tz * 1.6f);
    rrect_clip_begin(dev, x, cy - h * 0.5f, w, h, 0.0f);
    fo->begin(dev);
    fo->draw_lc(dev, snap(x - off), cy, s, tz, with_alpha(col, A), sh, k.ow);
    fo->draw_lc(dev, snap(x - off + loop), cy, s, tz, with_alpha(col, A), sh, k.ow);
    rrect_clip_end(dev);
}
// the client's "busy" spinner : three dots pulsing in turn
void tb_spinner(const Frame& f, float x, float cy, float S, float A) {
    for (int i = 0; i < 3; ++i) {
        const float ph = f.t * 3.0f - (float)i * 0.35f, p = 0.5f + 0.5f * sinf(ph * 3.14159f);
        const float r = snap(2.5f * S);
        rrect(f.dev, snap(x + (float)i * 9.0f * S), snap(cy - r), 2.0f * r, 2.0f * r, r, with_alpha(0xFFFFDA8Au, A * (0.35f + 0.65f * p)), with_alpha(0xFFFFDA8Au, A * (0.35f + 0.65f * p)));
    }
}
}
void buffbar_draw(const Frame& f) { buffbar_paint(f); }   // (the paint lives in the anon namespace, beside topbar_height)
void topbar_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_HELP) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_tbB.vis = 0.0f; g_tbB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_tbMs ? (float)(now - g_tbMs) / 1000.0f : 0.0f; g_tbMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeTopBar& T = native_topbar();
    const bool any = T.ok && (T.title.up || T.help.up) && (T.title.text[0] || T.help.text[0] || T.title.busy || T.help.busy);
    if (any) g_tbLastText = now;
    const bool up = T.ok && g_tbLastText && now - g_tbLastText < 3000;   // the client's idle fade : ~3 s after its last text
    if (T.ok && (strcmp(g_tbShown[0], T.title.text) || strcmp(g_tbShown[1], T.help.text))) {   // a new text : its scroll starts over
        lstrcpynA(g_tbShown[0], T.title.text, sizeof(g_tbShown[0])); lstrcpynA(g_tbShown[1], T.help.text, sizeof(g_tbShown[1])); g_tbScrollT0 = f.t;
    }
    if (!block_ease(g_tbB, up, now, dt)) return;
    const Metrics k = metrics(f);
    const float S = k.S, tz = k.tz, pad = snap(7.0f * S) + k.bi;
    const u32 dev = f.dev;
    const float A = g_tbB.vis; if (A <= 0.0f) return;
    // the very top of the screen, its whole width (the user 2026-11-20 : "tout en haut, toute la largeur")
    // ... less the connection box on its right when AioHUD draws it (the user 2026-11-20 : "a droite de la barre d'infos")
    const float bx = 0.0f, by = 0.0f, bh = topbar_height(k);
    const float bw = snap(f.screenW - ((C.nuHide & NU_NET) && net_shown(f).ok ? netbox_width(f, k) + netbox_inset(k) + 2.0f * S : 0.0f));
    if (bw < 200.0f * S) return;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const float cy = snap(by + bh * 0.5f);
    // the menu name (titlewin) : a fixed column, as wide as the client's (cut with its scroll when longer)
    const float titleW = snap(130.0f * S), L = bx + pad;
    const NativeTopLine& tl = T.title; const NativeTopLine& hl = T.help;
    if (tl.busy) tb_spinner(f, L, cy, S, A);
    else if (tl.text[0]) tb_text_line(f, k, tl.text, L, cy, titleW, tz, 0xFFE8D9B0u, A, g_tbScrollT0);   // the standard panel title
    // the separator, then the help line (helpwind)
    const float sepX = snap(L + titleW + 8.0f * S);
    rrect(dev, sepX, snap(by + pad), 1.0f, snap(bh - 2.0f * pad), 0.0f, with_alpha(0x40C8D6EAu, A), with_alpha(0x40C8D6EAu, A));
    const float hx = snap(sepX + 10.0f * S), hw = bx + bw - pad - hx;
    if (hl.busy) tb_spinner(f, hx, cy, S, A);
    else if (hl.text[0]) tb_text_line(f, k, hl.text, hx, cy, hw, tz, 0xFFE4EAF2u, A, g_tbScrollT0);
}

// ======== THE CONNECTION BOX (NU_NET) : the client's netstat, top right, beside the top bar. Always shown (it is a
// status, not a help line) : the signal (4 bars, the client's bands 0 / < 30 / < 60 / >= 60), the score, and the
// PlayOnline mail / GM notice counts when there are any ========
// The FPS hand-over to the updater addon : plugins\AioHud\data\fps_<character>.txt holds a counter rewritten every 5 s
// while this box shows the FPS ; addons\aioupdate sends "showfps 0" while it keeps moving and "showfps 1" once it stops
// (box off, plugin unloaded, or crashed : a counter that no longer moves for 15 s is stale). Per character : dual-box
// clients share the data folder. File I/O only every 5 s, or when the state flips.
void net_fps_flag(const Frame& f, bool on) {
    static bool was = false; static unsigned lastW = 0, ctr = 0;
    const unsigned now = GetTickCount();
    if (on) {
        if (was && now - lastW < 5000) return;
        const char* nm = (f.game && f.game->me.name[0]) ? f.game->me.name : 0;
        if (!nm) return;
        char rel[64]; _snprintf(rel, sizeof(rel), "data\\fps_%s.txt", nm); rel[sizeof(rel) - 1] = 0;
        strncpy(g_fpsFile, plugin_path_r(rel), sizeof(g_fpsFile) - 1);
        FILE* fp = fopen(g_fpsFile, "w");
        if (fp) { fprintf(fp, "%u\n", ++ctr); fclose(fp); was = true; lastW = now; }
        return;
    }
    if (!was) return;
    if (g_fpsFile[0]) remove(g_fpsFile);
    was = false;
}

void netbox_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NET) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { net_fps_flag(f, false); return; }
    const NativeNet N = net_shown(f);
    if (!N.ok) { net_fps_flag(f, false); return; }
    const Metrics k = metrics(f);
    const float S = k.S, tz = k.tz, pad = snap(7.0f * S) + k.bi;
    Font* fo = f.font; const u32 dev = f.dev; const float A = 1.0f; const u32 sh = with_alpha(0xC8000000u, A);
    // inset from the screen's right edge : flush, the frame's right side was off-screen (the user 2026-11-25 : "coupe a droite")
    const float bw = netbox_width(f, k), bh = topbar_height(k), bx = snap(f.screenW - bw - netbox_inset(k)), by = 0.0f;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const int band = N.score <= 0 ? 0 : (N.score < 30 ? 1 : (N.score < 60 ? 2 : 3));
    static const u32 COL[4] = { 0xFF6E7C8Eu, 0xFFE86A5Au, 0xFFE8C45Au, 0xFF7FD67Fu };   // none, weak, fair, good
    // the signal : 4 bars rising ; the lit ones = the band (+1 bar at 100)
    const int lit = band == 0 ? 0 : (N.score >= 100 ? 4 : band);
    const float bwid = snap(4.0f * S), bgap = snap(2.0f * S), maxH = snap(bh - 2.0f * pad + 2.0f * S), x0 = snap(bx + pad), yb = snap(by + bh - pad + 1.0f * S);
    for (int i = 0; i < 4; ++i) {
        const float h = snap(maxH * (0.35f + 0.65f * (float)i / 3.0f));
        const u32 c = i < lit ? COL[band] : 0x40FFFFFFu;
        rrect(dev, snap(x0 + (float)i * (bwid + bgap)), snap(yb - h), bwid, h, 1.0f * S, with_alpha(c, A), with_alpha(c, A));
    }
    // the PING (the user 2026-11-20 : "j'aimerais bien le ping") : green < 200 ms, yellow < 400, red beyond ; "--" unknown
    const float cy = snap(by + bh * 0.5f);
    float tx = snap(x0 + 4.0f * (bwid + bgap) + 6.0f * S);
    char sc[16]; if (N.pingMs >= 0) sprintf(sc, "%d ms", N.pingMs); else sprintf(sc, "-- ms");
    const u32 pc = N.pingMs < 0 ? 0xFF93A6BEu : (N.pingMs < 200 ? 0xFF7FD67Fu : (N.pingMs < 400 ? 0xFFE8C45Au : 0xFFE86A5Au));
    fo->begin(dev);
    fo->draw_lc(dev, tx, cy, sc, tz, with_alpha(pc, A), sh, k.ow);
    tx = snap(tx + fo->measure(N.pingMs >= 1000 ? sc : "000 ms", tz) + 8.0f * S);
    // the PlayOnline MAIL waiting and the GM notices : the envelope / the "GM" bubble, their count beside (the client's
    // own icons, netstat page 0) ; the plain text when the icon atlas is not loaded yet
    const u32 netTex = ensure_raw_tex_mip(dev, g_netTex, g_netR, plugin_path_r("assets\\net_icons.raw"), 512, 128);
    const u32 metal = with_alpha(box_style_border_color(dev, f.skin, C.muBox) | 0xFF000000u, A);
    auto niCell = [&](int cell, float x, float y, float sz, float ang, u32 col) {   // one cell of the atlas, centred
        const float u0 = (float)(cell % 8) / 8.0f, v0 = (float)(cell / 8) / 2.0f;
        tquad_rot_uv(dev, snap(x), snap(y), sz, sz, ang, u0, v0, u0 + 0.125f, v0 + 0.5f, col);
    };
    const float isz = snap(tz * 1.45f);
    // THE FPS (the user 2026-11-24 : Windower's own counter sat in this corner -- it moves in here, and the updater addon
    // hides Windower's while this box is up, net_fps_flag) : frames counted over half a second. With a mail / GM
    // notice it ALTERNATES with the notice, 4 s each, crossfaded.
    static unsigned fpsT0 = 0, fpsN = 0; static int fpsShown = 0;
    { const unsigned now = GetTickCount(); ++fpsN;
      if (!fpsT0) fpsT0 = now;
      else if (now - fpsT0 >= 500) { fpsShown = (int)((fpsN * 1000u + (now - fpsT0) / 2) / (now - fpsT0)); fpsN = 0; fpsT0 = now; } }
    const bool social = N.mail > 0 || N.gm > 0;
    // 0..4 s the notice, 4..8 s the FPS, each fading in / out over 0.35 s ; no notice -> the FPS alone
    const float ph = fmodf(f.t, 8.0f), half = ph < 4.0f ? ph : ph - 4.0f, fd = 0.35f;
    const float env = half < fd ? half / fd : (half > 4.0f - fd ? (4.0f - half) / fd : 1.0f);
    float aS = social ? (ph < 4.0f ? env : 0.0f) : 0.0f;
    float aFin = social ? (ph >= 4.0f ? env : 0.0f) : 1.0f;
    if (g_netDemoSocial >= 0.0f) {                             // the demo's own script : OUT, then IN (a crossfade overlapped "3" and "58 fps")
        const float v = social ? g_netDemoSocial : 0.0f;
        aS = v > 0.5f ? (v - 0.5f) * 2.0f : 0.0f; aFin = v < 0.5f ? 1.0f - v * 2.0f : 0.0f;
    }
    if (aFin > 0.0f && fpsShown > 0) {
        char fs[16]; sprintf(fs, "%d fps", fpsShown);
        const u32 fc = fpsShown >= 50 ? 0xFFD8E0EAu : (fpsShown >= 30 ? 0xFFE8C45Au : 0xFFE86A5Au);   // ~60 fine ; under 30 red
        fo->begin(dev);
        fo->draw_lc(dev, tx, cy, fs, tz * 0.95f, with_alpha(fc, A * aFin), with_alpha(0xC8000000u, A * aFin), k.ow);
    }
    const float AS = A * aS;
    if (AS > 0.0f && netTex) {
        float sx = tx;
        for (int q = 0; q < 2; ++q) {
            const int n = q == 0 ? N.mail : N.gm;
            if (n <= 0) continue;
            const u32 fillC = with_alpha(q == 0 ? 0xFF8FC8FFu : 0xFFFFB98Au, AS);
            // the GM bubble : its letters live in the FRAME layer, so the bubble is filled DARK and the frame takes the
            // bright colour (a light fill under metal letters read as a blank bubble) ; and a size up, the letters are small
            const float s1 = q == 0 ? snap(isz * 1.15f) : snap(isz * 1.3f);   // the flat envelope reads smaller than the round bubble
            dTexQuadState(dev, netTex, true, true);
            niCell(q == 0 ? 0 : 2, sx + s1 * 0.5f, cy, s1, 0.0f, q == 0 ? fillC : with_alpha(0xFF3C2414u, AS));
            niCell(q == 0 ? 1 : 3, sx + s1 * 0.5f, cy, s1, 0.0f, q == 0 ? with_alpha(metal, AS) : fillC);
            dSetTex(dev, 0, 0);
            char nb[8]; sprintf(nb, "%d", n);
            fo->begin(dev);
            fo->draw_lc(dev, snap(sx + s1 + 2.0f * S), cy, nb, tz * 0.95f, fillC, with_alpha(0xC8000000u, AS), k.ow);
            sx = snap(sx + s1 + 2.0f * S + fo->measure(nb, tz * 0.95f) + 6.0f * S);
        }
    } else if (AS > 0.0f) {
        char m[24];
        if (net_counts(N, m, sizeof(m)))
            fo->draw_lc(dev, tx, cy, m, tz * 0.95f, with_alpha(N.gm > 0 ? 0xFFFFB98Au : 0xFF8FC8FFu, AS), with_alpha(0xC8000000u, AS), k.ow);
    }
    net_fps_flag(f, true);
    // THE ZONE-IN LOADING MARKS, just LEFT of the box (where the client puts them, at the end of its help bar, which
    // NU_HELP hides ; the user 2026-11-24) : a bag while no item bag has finished loading, a sword while the equipment has not. Shown only
    // while loading, pulsing amber -- the client's own animated icons say "not ready yet" the same way.
    if (N.loadOk && (N.bagsLoading || N.gearLoading)) {
        // each mark is a small WATCH SUBDIAL, of a piece with the minimap's Dial (the user 2026-11-25 : "with the quality of
        // our map module, can't you do better ?") : a soft drop shadow, a rim in the box theme's metal (lit on top, in
        // shade below), a recessed dark face with its inner shadow, a faint track, a gold COMET sweeping it whose head
        // glows, and the bag / sword at the centre, breathing. All vector (colour-quad state) but the icon.
        const float cell = snap(bh - 2.0f * S), z = 0.72f * cell, R = cell * 0.5f, gap = snap(3.0f * S);
        const float p = 0.80f + 0.20f * sinf(f.t * 3.2f);
        const u32 c = with_alpha(0xFFE8C45Au, A * p);
        auto mixc = [](u32 x, u32 y, float t) -> u32 {            // RGB blend x -> y (alpha from x)
            const float u = 1.0f - t; u32 o = x & 0xFF000000u;
            for (int sh2 = 0; sh2 < 24; sh2 += 8) o |= (u32)((float)((x >> sh2) & 0xFF) * u + (float)((y >> sh2) & 0xFF) * t + 0.5f) << sh2;
            return o;
        };
        const u32 mBase = metal | 0xFF000000u, mLite = mixc(mBase, 0xFFFFFFFFu, 0.45f), mDark = mixc(mBase, 0xFF000000u, 0.55f);
        float ix = snap(bx - gap - R);                                 // OUTSIDE, left of the box : the end of the help bar, as the client
        for (int m = 0; m < 2; ++m) {
            if (m == 0 ? !N.bagsLoading : !N.gearLoading) continue;
            if (netTex) {
                const float rim = 1.6f * S, rf = R - rim;               // the rim's width, the face's radius
                disc_glow(dev, ix, cy + 1.0f * S, R - 0.5f * S, with_alpha(0x70000000u, A), 3.0f * S);   // drop shadow
                disc(dev, ix, cy, R, with_alpha(mDark, A));                                              // the rim, in shade
                ring_sector(dev, ix, cy, rf, R, 3.1416f + 0.25f, 6.2832f - 0.25f, with_alpha(mLite, A * 0.85f));   // lit from above
                ring_sector(dev, ix, cy, rf, R, 0.55f, 3.1416f - 0.55f, with_alpha(mixc(mBase, 0xFF000000u, 0.75f), A * 0.8f));
                disc(dev, ix, cy, rf, with_alpha(0xFF10141Au, A));                                       // the recessed face
                ring_sector(dev, ix, cy, rf - 2.2f * S, rf, 3.1416f, 6.2832f, with_alpha(0x66000000u, A));   // its inner shadow
                // the track and the comet (250 degrees, overlapping sectors tail-first : no seams), then the glowing head
                const float ro = rf - 1.2f * S, ri = ro - 2.2f * S, head = f.t * 4.2f + (float)m * 1.6f;
                ring_sector(dev, ix, cy, ri, ro, 0.0f, 6.2832f, with_alpha(0x1EFFFFFFu, A));
                for (int g = 0; g < 12; ++g) {
                    const float u1 = (float)(g + 1) / 12.0f, span = 4.36f;
                    ring_sector(dev, ix, cy, ri, ro, head - span * (1.0f - (float)g / 12.0f), head, with_alpha(0xFFE8B850u, A * 0.15f * u1));
                }
                const float hr = (ri + ro) * 0.5f, hx = ix + hr * cosf(head), hy = cy + hr * sinf(head);
                disc_glow(dev, hx, hy, 1.1f * S, with_alpha(0xB0FFD98Au, A), 3.5f * S);
                disc(dev, hx, hy, 1.3f * S, with_alpha(0xFFFFF4D6u, A));
                dTexQuadState(dev, netTex, true, true);
                niCell(m == 0 ? 4 : 6, ix, cy, cell * 0.50f, 0.0f, c);
                niCell(m == 0 ? 5 : 7, ix, cy, cell * 0.50f, 0.0f, with_alpha(mLite, A));
                dSetTex(dev, 0, 0);
            } else draw_icon(dev, m == 0 ? IC_BAG : IC_SWORD, ix, cy, z, S, c);
            ix = snap(ix - cell - gap);
        }
    }
}
bool net_preview_toggle() { g_netPreview = !g_netPreview; return g_netPreview; }
bool buff_preview_toggle() { g_buffPreview = !g_buffPreview; return g_buffPreview; }

// ======== THE PLAYER TRADE (NU_TRADE) -- ONE PANEL (the user 2026-11-20 : "moderne, propre" ; side by side ; the gil
// typed ; OK held back after a partner's change). The client's windows (trade, gift, itemctrl, moneyctr, money,
// iteminfo) stay open and parked : this panel shows their state and drives them with their OWN events, so the game
// pad / keyboard keep working and the client's cursor is always shown (the column it is in is ringed).
//   header  : "Trade with <partner>" ; a warning when the partner changed something (3 s)
//   columns : You | <partner> -- the name + a status pill (In progress / Accepted), the 8 slots (icon, count ; a slot the
//             partner just changed glows ; hover a filled one of yours : x = remove), the gil (yours : a click opens it,
//             then it is a FIELD : the digits typed, or the client's value with its edited digit, - / +)
//   footer  : your balance (or the typing hint), Cancel / OK (OK greyed for 1 s after a partner's change -- mouse only)
//   the quantity : a bubble under the slot being filled (- value / max +, 1, All) ; the item card : a tooltip on the
//   slot under the mouse (or the client's cursor), only when it holds an item ; the end : a summary for 6 s
namespace {
Block g_trB; unsigned g_trMs = 0; NativeTrade g_trLast;
char g_tgQ[12] = { 0 }; volatile long g_tgQn = 0, g_tgKeysOn = 0, g_tgEnter = 0;   // the gil typed (key thread -> draw)
bool g_tgAte[256] = { false };
unsigned g_trPeerMs = 0, g_trSlotMs[9] = { 0 }; NativeTradeSlot g_trPrev[9]; bool g_trPrevOk = false;
unsigned g_trToastMs = 0; NativeTrade g_trToast; bool g_trWasOpen = false;
}
float g_trBox[4] = { 0, 0, 0, 0 };   // the panel as drawn (last frame) : the Items picker docks beside it
bool trade_key(int dik, unsigned ch, bool pressed, bool mod) {
    if (!pressed) { if (dik >= 0 && dik < 256 && g_tgAte[dik]) { g_tgAte[dik] = false; return true; } return false; }
    if (!g_tgKeysOn || mod) return false;
    if (dik >= 0x47 && dik <= 0x53) return false;                       // the numpad : the game's cursor keys
    long n = g_tgQn; bool mine = false;
    if (ch >= '0' && ch <= '9') { if (n < 10 && !(n == 0 && ch == '0')) { g_tgQ[n++] = (char)ch; g_tgQ[n] = 0; } mine = true; }
    else if (dik == 0x0E) { if (n > 0) { g_tgQ[--n] = 0; mine = true; } }                      // Backspace
    else if (dik == 0x01) { if (n > 0) { n = 0; g_tgQ[0] = 0; mine = true; } }                  // Esc : clears the typing first
    else if ((dik == 0x1C || dik == 0x9C) && n > 0) { g_tgEnter = 1; mine = true; }            // Enter : the draw writes it and validates
    if (!mine) return false;
    g_tgQn = n;
    if (dik >= 0 && dik < 256) g_tgAte[dik] = true;
    return true;
}
void trade_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_TRADE) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_trB.vis = 0.0f; g_trB.wasOpen = false; g_tgKeysOn = 0; return; }
    const unsigned now = GetTickCount();
    float dt = g_trMs ? (float)(now - g_trMs) / 1000.0f : 0.0f; g_trMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeTrade& T0 = native_trade();
    // the partner's changes : which slots, when (no flash for what was there at the opening)
    if (T0.open) {
        if (!g_trWasOpen || !g_trPrevOk) { memcpy(g_trPrev, T0.theirs, sizeof(g_trPrev)); g_trPrevOk = true; for (int s = 0; s < 9; ++s) g_trSlotMs[s] = 0; g_trPeerMs = 0; }
        for (int s = 0; s < 9; ++s) if (T0.theirs[s].id != g_trPrev[s].id || T0.theirs[s].count != g_trPrev[s].count) { g_trSlotMs[s] = now; g_trPeerMs = now; g_trPrev[s] = T0.theirs[s]; }
    }
    // the end : completed (P state 7, the last 0x022 type 9) -> the summary of the last state seen
    if (g_trWasOpen && !T0.open) {
        const NativeTradeEnd& E = native_trade_end();
        // (an NPC trade has no such end : no summary)
        if (!g_trLast.npc && E.state == 7 && E.lastType == 9) { g_trToast = g_trLast; g_trToastMs = now; windower::debug::log("NATIVEUI trade : completed with '%s'", g_trLast.partner); }
        g_trPrevOk = false; g_tgQn = 0; g_tgQ[0] = 0;
    }
    g_trWasOpen = T0.open;
    if (T0.open) g_trLast = T0;
    const Metrics k = metrics(f);
    const float S = k.S, pad = snap(7.0f * S) + k.bi, tz = k.tz;
    Font* fo = f.font; const u32 dev = f.dev;
    const u32 GOLD = 0xFFFFDA8Au, DIM = 0xFF93A6BEu, TXT = 0xFFE4EAF2u, GREEN = 0xFF7FD67Fu, WARN = 0xFFFFB45Au;
    // ---- the summary, after a completed trade (6 s, fading) ----
    if (g_trToastMs && now - g_trToastMs < 6000u && !T0.open) {
        const float a = (now - g_trToastMs) > 5000u ? 1.0f - (float)(now - g_trToastMs - 5000u) / 1000.0f : 1.0f;
        const NativeTrade& Q = g_trToast;
        char got[200] = "", gave[200] = ""; int go = 0, gv = 0;
        auto list = [&](const NativeTradeSlot* sl, char* out, int& o) {
            if (sl[0].count) { char g[24]; fmt_thousands(g, sl[0].count); o += _snprintf(out + o, 200 - o, "%s G", g); }
            for (int s = 1; s <= 8 && o < 180; ++s) if (sl[s].id) { const char* nm = item_display_name(sl[s].id); o += _snprintf(out + o, 200 - o, "%s%s%s", o ? ", " : "", nm ? nm : "?", ""); if (sl[s].count > 1 && o < 190) o += _snprintf(out + o, 200 - o, " x%u", sl[s].count); }
            if (!o) o = _snprintf(out, 200, "%s", gtr("nothing", "rien"));
            out[199] = 0;
        };
        list(Q.theirs, got, go); list(Q.mine, gave, gv);
        const float sx0 = Q.uiW > 0 ? f.screenW / (float)Q.uiW : 1.0f, sy0 = Q.uiH > 0 ? f.screenH / (float)Q.uiH : 1.0f;
        const float tx = snap((float)Q.rx0 * sx0), ty = snap((float)Q.ry0 * sy0), tw = snap(420.0f * S), th = snap(pad * 2.0f + k.capH * 3.2f);
        draw_themed_box(dev, f.skin, tx, ty, tw, th, C.muBox, a, S);
        const u32 sh = with_alpha(0xC8000000u, a);
        char head[64]; _snprintf(head, sizeof(head), gtr("Trade with %s : done", "\xC3\x89""change avec %s : termin\xC3\xA9"), Q.partner); head[sizeof(head) - 1] = 0;
        char l1[230], l2[230]; _snprintf(l1, sizeof(l1), gtr("Received : %s", "Re\xC3\xA7u : %s"), got); _snprintf(l2, sizeof(l2), gtr("Given : %s", "Donn\xC3\xA9 : %s"), gave); l1[229] = l2[229] = 0;
        char c1[96], c2[96]; fo->begin(dev);
        fo->draw_lc(dev, tx + pad, snap(ty + pad + k.capH * 0.5f), head, tz, with_alpha(GREEN, a), sh, k.ow);
        fo->draw_lc(dev, tx + pad, snap(ty + pad + k.capH * 1.6f), fit_text(fo, l1, tz * 0.92f, tw - 2.0f * pad, c1, sizeof(c1)), tz * 0.92f, with_alpha(TXT, a), sh, k.ow);
        fo->draw_lc(dev, tx + pad, snap(ty + pad + k.capH * 2.6f), fit_text(fo, l2, tz * 0.92f, tw - 2.0f * pad, c2, sizeof(c2)), tz * 0.92f, with_alpha(DIM, a), sh, k.ow);
    }
    if (!block_ease(g_trB, T0.open, now, dt) || g_trLast.uiW <= 0 || g_trLast.uiH <= 0) { g_tgKeysOn = 0; return; }
    const NativeTrade& T = g_trLast;
    const float tO = ease_out(((float)(now - g_trB.openMs) / 1000.0f) / 0.08f);
    const float A = g_trB.vis * tO; if (A <= 0.0f) { g_tgKeysOn = 0; return; }
    const u32 sh = with_alpha(0xC8000000u, A);
    const MouseState* ms = f.mouse;
    const bool live = T0.open && T0.focused;
    auto over = [&](float x, float y, float w, float h) { return ms && ms->focused && ms->x >= x && ms->x < x + w && ms->y >= y && ms->y < y + h; };
    // ---- the gil typed : the key thread fills g_tgQ while the gil box is up ; written each frame, Enter validates ----
    g_tgKeysOn = (T0.open && T0.gilUp) ? 1 : 0;
    if (!T0.gilUp && g_tgQn) { g_tgQn = 0; g_tgQ[0] = 0; }
    if (T0.gilUp && g_tgQn > 0) {
        char q[12]; lstrcpynA(q, g_tgQ, sizeof(q)); const unsigned v = (unsigned)strtoul(q, 0, 10);
        native_trade_set_gil(v);
        if (g_tgEnter) { native_trade_box_event(1, 5); g_tgEnter = 0; g_tgQn = 0; g_tgQ[0] = 0; }
    } else g_tgEnter = 0;
    // ---- geometry : the panel where the client puts `trade` (top left) ----
    const float cell = snap(30.0f * S), cg = snap(2.0f * S), colW = 4.0f * cell + 3.0f * cg, colGap = snap(24.0f * S);
    const float headH = snap(k.capH * 1.1f), rowH = snap(k.capH * 1.1f), btnH = snap(k.capH * 1.35f), gap = snap(7.0f * S);
    const int nCols = T.npc ? 1 : 2;                                  // an NPC trade (handover) : your column only
    const float colsW = (float)nCols * colW + (float)(nCols - 1) * colGap;
    // the other side's name : the partner, or the NPC you trade to (your target -- the client trades the one you target)
    const char* pname = T.npc ? ((f.game && f.game->target.valid && f.game->target.name[0]) ? f.game->target.name : gtr("NPC", "PNJ")) : (T.partner[0] ? T.partner : "?");
    char head[64]; _snprintf(head, sizeof(head), T.npc ? gtr("Trade to %s", "Donner \xC3\xA0 %s") : gtr("Trade with %s", "\xC3\x89""change avec %s"), pname); head[sizeof(head) - 1] = 0;
    char bal[48] = ""; if (T.myGilOk) { char g[24]; fmt_thousands(g, T.myGil); _snprintf(bal, sizeof(bal), gtr("Balance %s G", "Solde %s G"), g); bal[sizeof(bal) - 1] = 0; }
    const char* hint = gtr("Type an amount, Enter", "Tape un montant, Entr\xC3\xA9""e");
    // wide enough for the header AND what sits on its right (2026-11-20, "Donner a Ephemeral Moogle" : the balance ran over
    // it) ; capped, the name is cut past that. A single column (NPC) is centred in the wider panel.
    float rightW = fo->measure(hint, tz * 0.85f); if (bal[0]) { const float b = fo->measure(bal, tz * 0.85f); if (b > rightW) rightW = b; }
    float innerW = fo->measure(head, tz * 1.05f) + snap(16.0f * S) + rightW;
    const float innerMax = snap(f.screenW * 0.45f);
    if (innerW > innerMax) innerW = innerMax;
    if (innerW < colsW + (T.npc ? 12.0f * S : 0.0f)) innerW = colsW + (T.npc ? 12.0f * S : 0.0f);
    const float pw = snap(2.0f * pad + innerW);
    const float sx = f.screenW / (float)T.uiW, sy = f.screenH / (float)T.uiH;
    float px = snap((float)T.rx0 * sx), py = snap((float)T.ry0 * sy + (1.0f - tO) * 4.0f * S);
    // the gil ABOVE the slots (the user 2026-11-20 : "gil au-dessus ... pense en ligne") : name, gil, the 2 rows, the buttons
    const float colTop = snap(py + pad + headH + gap), gilTop = snap(colTop + rowH + gap), gridTop = snap(gilTop + rowH + gap);
    // YOUR FRAME holds everything you act on (the user 2026-11-20 : "bloque dans ce cadre avec cancel et ok") : the 8
    // slots, the gil under them, then Cancel / OK ; the partner's frame the same, its status where your buttons are
    const float footTop = snap(gridTop + 2.0f * cell + cg + gap), ph = snap(footTop + btnH + pad + 4.0f * S - py);
    if (T0.giftFocused) native_trade_keep_own();                  // the partner's side never keeps the focus
    if (px + pw > f.screenW - 4.0f) px = snap(f.screenW - 4.0f - pw); if (px < 4.0f) px = 4.0f;
    draw_themed_box(dev, f.skin, px, py, pw, ph, C.muBox, A, S);
    g_trBox[0] = px; g_trBox[1] = py; g_trBox[2] = pw; g_trBox[3] = ph;
    if (T0.open) { g_hit[13][0] = px / f.screenW; g_hit[13][1] = py / f.screenH; g_hit[13][2] = pw / f.screenW; g_hit[13][3] = ph / f.screenH; }
    const float L = px + pad, R = px + pw - pad;
    const float C0 = snap(L + (R - L - colsW) * 0.5f);              // the columns' left : centred in the panel
    // ---- header ----
    {   const float hy = snap(py + pad + headH * 0.5f);
        char hc[64]; const float headMax = R - L - snap(16.0f * S) - rightW;
        fo->begin(dev);
        fo->draw_lc(dev, L, hy, fit_text(fo, head, tz * 1.05f, headMax > 0.0f ? headMax : R - L, hc, sizeof(hc)), tz * 1.05f, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
        // the right of the header : the partner's change (3 s) > the typing hint (the gil box up) > your balance
        if (g_trPeerMs && now - g_trPeerMs < 3000u) {
            const float pulse = 0.6f + 0.4f * sinf((float)(now - g_trPeerMs) * 0.012f);
            char w[64]; _snprintf(w, sizeof(w), gtr("%s changed the trade", "%s a modifi\xC3\xA9 l'\xC3\xA9""change"), T.partner); w[sizeof(w) - 1] = 0;
            fo->draw_lc(dev, snap(R - fo->measure(w, tz * 0.9f)), hy, w, tz * 0.9f, with_alpha(WARN, A * pulse), sh, k.ow);
        } else if (T.gilUp) {
            fo->draw_lc(dev, snap(R - fo->measure(hint, tz * 0.85f)), hy, hint, tz * 0.85f, with_alpha(GOLD, A), sh, k.ow);
        } else if (bal[0]) {
            fo->draw_lc(dev, snap(R - fo->measure(bal, tz * 0.85f)), hy, bal, tz * 0.85f, with_alpha(DIM, A), sh, k.ow);
        }
        rrect(dev, L, snap(py + pad + headH), R - L, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    }
    int hoverEnt = 0; int tipSide = -1, tipSlot = 0;                       // the entry under the mouse ; the slot whose card shows
    // ---- the two columns ----
    for (int c = 0; c < nCols; ++c) {
        const bool mine = c == 0;
        const float cx = snap(C0 + (float)c * (colW + colGap));
        const NativeTradeSlot* sl = mine ? T.mine : T.theirs;
        const bool ok = mine ? T.own == 4 : T.peer == 4;
        // its frame (a soft inset) ; yours ringed in gold while the client's cursor is in it
        {   const float fx = snap(cx - 6.0f * S), fy = snap(colTop - 5.0f * S), fw = snap(colW + 12.0f * S), fh = snap(footTop + btnH - colTop + 10.0f * S);
            rrect(dev, fx, fy, fw, fh, 7.0f * S, with_alpha(0x14FFFFFFu, A), with_alpha(0x08FFFFFFu, A));
            if (mine && T.focused) rrect_stroke(dev, fx, fy, fw, fh, 7.0f * S, with_alpha(0x80FFDA8Au, A), 1.0f * S);
            else rrect_stroke(dev, fx, fy, fw, fh, 7.0f * S, with_alpha(0x28C8D6EAu, A), 1.0f); }
        // the name and its status pill
        const float ny = snap(colTop + rowH * 0.5f);
        const char* nm = mine ? (T.me[0] ? T.me : gtr("You", "Toi")) : (T.partner[0] ? T.partner : "?");
        // (the status is the OK button / the partner's line at the bottom of each frame : the name only turns green)
        fo->begin(dev);
        fo->draw_lc(dev, cx, ny, nm, tz, with_alpha(ok ? GREEN : TXT, A), sh, k.ow);
        // the 8 slots
        for (int s = 1; s <= 8; ++s) {
            const float x = snap(cx + (float)((s - 1) % 4) * (cell + cg)), y = snap(gridTop + (float)((s - 1) / 4) * (cell + cg));
            const bool cur = mine ? (T.focused && T.cursor == s) : (T.giftFocused && T.giftCursor == s);
            const bool hov = over(x, y, cell, cell);
            if (hov && mine && live) hoverEnt = s;
            if (hov && sl[s].id) { tipSide = c; tipSlot = s; }
            rrect(dev, x, y, cell, cell, 5.0f * S, with_alpha(0x22FFFFFFu, A), with_alpha(0x12FFFFFFu, A));
            if (!mine && g_trSlotMs[s] && now - g_trSlotMs[s] < 3000u) {     // the partner just changed it
                const float g = 1.0f - (float)(now - g_trSlotMs[s]) / 3000.0f;
                rrect(dev, x, y, cell, cell, 5.0f * S, with_alpha(0x60FFB45Au, A * g), with_alpha(0x30FFB45Au, A * g));
                rrect_stroke(dev, x, y, cell, cell, 5.0f * S, with_alpha(0xFFFFB45Au, A * g), 1.5f * S);
            }
            if (cur) { rrect_clip_begin(dev, x, y, cell, cell, 5.0f * S); party_selframe(dev, x, y, cell, cell, f.t, A, 0); rrect_clip_end(dev);
                       rrect_stroke(dev, x, y, cell, cell, 5.0f * S, with_alpha(0xD8FFDA8Au, A), 1.5f * S); }
            else if (hov && (sl[s].id || mine)) rrect_stroke(dev, x, y, cell, cell, 5.0f * S, with_alpha(0x80FFDA8Au, A), 1.0f * S);
            if (sl[s].id) {
                const u32 tex = list_icon(f, 3, sl[s].id); const float z = snap(cell - 4.0f * S);
                if (tex) { dTexQuadState(dev, tex); tquad(dev, snap(x + 2.0f * S), snap(y + 2.0f * S), z, z, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A)); dSetTex(dev, 0, 0); cs(dev); }
                if (sl[s].count > 1) { char n[12]; sprintf(n, "%u", sl[s].count); fo->begin(dev);
                    fo->draw_lc(dev, snap(x + cell - 2.0f * S - fo->measure(n, tz * 0.8f)), snap(y + cell - tz * 0.5f), n, tz * 0.8f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xF0000000u, A), k.ow * 1.4f); }
                if (mine && hov && live) {                                   // yours, under the mouse : a click takes it back
                    const float r = snap(6.0f * S), bx2 = snap(x + cell - r - 2.0f * S), by2 = snap(y + r + 2.0f * S);
                    disc(dev, bx2, by2, r, with_alpha(0xE0C04848u, A));
                    fo->begin(dev); fo->draw_lc(dev, snap(bx2 - fo->measure("x", tz * 0.75f) * 0.5f), by2, "x", tz * 0.75f, with_alpha(0xFFFFFFFFu, A), 0, 0.0f);
                }
            }
        }
        // the gil
        const float gy = snap(gilTop + rowH * 0.5f), cr = snap(rowH * 0.5f);   // the gil icon, as tall as the row
        gil_coin(dev, snap(cx + cr), gy, 2.0f * cr, A);
        const float vx0 = snap(cx + 2.0f * cr + 6.0f * S);
        if (mine && T.gilUp) {                                               // the FIELD : typed digits, or the client's value + its edited digit
            const float fx = snap(vx0 - 4.0f * S), fw = snap(cx + colW - fx), fh = rowH;
            rrect(dev, fx, gilTop, fw, fh, 4.0f * S, with_alpha(0x30FFDA8Au, A), with_alpha(0x18FFDA8Au, A));
            rrect_stroke(dev, fx, gilTop, fw, fh, 4.0f * S, with_alpha(0xC0FFDA8Au, A), 1.0f * S);
            const float bz = snap(fh - 6.0f * S), bmx = snap(fx + fw - 2.0f * bz - 6.0f * S), bpx = snap(fx + fw - bz - 3.0f * S), bby = snap(gilTop + 3.0f * S);
            for (int b = 0; b < 2; ++b) {                                    // - / + : the client's steps
                const float bx2 = b ? bpx : bmx; const bool hb = over(bx2, bby, bz, bz);
                rrect(dev, bx2, bby, bz, bz, 3.0f * S, with_alpha(hb ? 0x50FFDA8Au : 0x26FFFFFFu, A), with_alpha(hb ? 0x30FFDA8Au : 0x14FFFFFFu, A));
                const char* g = b ? "+" : "-"; fo->begin(dev);
                fo->draw_lc(dev, snap(bx2 + (bz - fo->measure(g, tz)) * 0.5f), snap(bby + bz * 0.5f), g, tz, with_alpha(TXT, A), sh, k.ow);
                if (hb && ms && ms->clicked) { g_tgQn = 0; g_tgQ[0] = 0; native_trade_box_event(1, b ? 2 : 1); }
            }
            const float vz = tz * 1.05f, vx = snap(vx0);
            fo->begin(dev);
            if (g_tgQn > 0) {                                                // typing : the digits, a blinking caret
                char q[12]; lstrcpynA(q, g_tgQ, sizeof(q)); char v[24]; fmt_thousands(v, (unsigned)strtoul(q, 0, 10));
                fo->draw_lc(dev, vx, gy, v, vz, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
                if (((now / 500u) & 1u) == 0) { const float cxr = snap(vx + fo->measure(v, vz) + 2.0f * S); rrect(dev, cxr, snap(gy - vz * 0.55f), snap(1.5f * S), snap(vz * 1.1f), 0.0f, with_alpha(GOLD, A), with_alpha(GOLD, A)); }
            } else {                                                         // the client's value, leading zeros up to its edited digit
                int pos = 0; for (unsigned d = T.gilDigit; d >= 10 && pos < 9; d /= 10) ++pos;
                char raw[16]; sprintf(raw, "%u", T.gilVal); const int nd = (int)strlen(raw);
                char dig[16]; const int want = nd > pos + 1 ? nd : pos + 1;
                for (int i = 0; i < want - nd; ++i) dig[i] = '0'; memcpy(dig + (want - nd), raw, (size_t)nd + 1);
                char v[28]; int ci = -1; { int o = 0; for (int i = 0; i < want; ++i) { if (i && (want - i) % 3 == 0) v[o++] = ','; if (want - 1 - i == pos) ci = o; v[o++] = dig[i]; } v[o] = 0; }
                if (ci >= 0) { char pre[28]; lstrcpynA(pre, v, ci + 1); const float ux = fo->measure(pre, vz), cw = fo->measure("0", vz);
                    rrect(dev, snap(vx + ux - 1.0f * S), snap(gy - vz * 0.6f), snap(cw + 2.0f * S), snap(vz * 1.2f), 2.0f * S, with_alpha(0x60E86A5Au, A), with_alpha(0x60E86A5Au, A)); }
                fo->begin(dev); fo->draw_lc(dev, vx, gy, v, vz, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
            }
        } else {
            char g[24]; fmt_thousands(g, sl[0].count); lstrcpynA(g + strlen(g), " G", 4);
            const bool cur = mine && T.focused && T.cursor == 11, hov = mine && live && over(cx, gilTop, colW, rowH);
            if (hov) hoverEnt = 11;
            if (cur || hov) rrect(dev, snap(vx0 - 4.0f * S), gilTop, snap(cx + colW - vx0 + 4.0f * S), rowH, 4.0f * S, with_alpha(cur ? 0x40FFDA8Au : 0x22FFDA8Au, A), with_alpha(cur ? 0x28FFDA8Au : 0x14FFDA8Au, A));
            if (!mine && g_trSlotMs[0] && now - g_trSlotMs[0] < 3000u) rrect_stroke(dev, snap(vx0 - 4.0f * S), gilTop, snap(cx + colW - vx0 + 4.0f * S), rowH, 4.0f * S, with_alpha(WARN, A * (1.0f - (float)(now - g_trSlotMs[0]) / 3000.0f)), 1.5f * S);
            fo->begin(dev); fo->draw_lc(dev, vx0, gy, g, tz, with_alpha(sl[0].count ? 0xFFFFE08Au : 0xFF6E7C8Eu, A), sh, k.ow);
        }
    }
    // ---- your Cancel / OK, in your frame ; the partner's status in theirs ----
    {   const float fy = snap(footTop + btnH * 0.5f);
        const bool hold = g_trPeerMs && now - g_trPeerMs < 1000u;           // OK held back a moment after a partner's change
        static const int ENT[2] = { 10, 9 };
        const char* LB[2] = { gtr("Cancel", "Annuler"), gtr("OK", "OK") };
        const float bw2 = snap((colW - 6.0f * S) * 0.5f);
        if (!T.npc) {   const float pcx = snap(C0 + colW + colGap);           // the partner's : "Waiting" / "Accepted", centred
            const bool pok = T.peer == 4;
            const char* st = pok ? gtr("Accepted", "Valid\xC3\xA9") : gtr("Waiting", "En attente");
            rrect(dev, pcx, footTop, colW, btnH, btnH * 0.5f, with_alpha(pok ? 0x407FD67Fu : 0x12FFFFFFu, A), with_alpha(pok ? 0x287FD67Fu : 0x0AFFFFFFu, A));
            fo->begin(dev); fo->draw_lc(dev, snap(pcx + (colW - fo->measure(st, tz)) * 0.5f), fy, st, tz, with_alpha(pok ? GREEN : DIM, A), sh, k.ow); }
        for (int i = 0; i < 2; ++i) {
            const float bx2 = snap(C0 + (float)i * (bw2 + 6.0f * S));
            const bool isOk = ENT[i] == 9, done = isOk && T.own == 4, dis = isOk && hold;
            const bool cur = T.focused && T.cursor == ENT[i], hov = live && over(bx2, footTop, bw2, btnH);
            if (hov && !dis) hoverEnt = ENT[i];
            const float ba = dis ? A * 0.4f : A;
            const u32 c1 = done ? 0x507FD67Fu : (isOk ? 0x38FFDA8Au : 0x22FFFFFFu), c2 = done ? 0x307FD67Fu : (isOk ? 0x20FFDA8Au : 0x14FFFFFFu);
            rrect(dev, bx2, footTop, bw2, btnH, btnH * 0.5f, with_alpha(c1, ba), with_alpha(c2, ba));
            if (cur) { rrect_clip_begin(dev, bx2, footTop, bw2, btnH, btnH * 0.5f); party_selframe(dev, bx2, footTop, bw2, btnH, f.t, ba, 0); rrect_clip_end(dev);
                       rrect_stroke(dev, bx2, footTop, bw2, btnH, btnH * 0.5f, with_alpha(0xD8FFDA8Au, ba), 1.5f * S); }
            else if (hov && !dis) rrect_stroke(dev, bx2, footTop, bw2, btnH, btnH * 0.5f, with_alpha(0x80FFDA8Au, A), 1.0f * S);
            const char* lb = done ? gtr("Accepted", "Valid\xC3\xA9") : LB[i];
            fo->begin(dev);
            fo->draw_lc(dev, snap(bx2 + (bw2 - fo->measure(lb, tz)) * 0.5f), fy, lb, tz, with_alpha(done ? GREEN : TXT, ba), sh, k.ow);
        }
    }
    // ---- the quantity : a bubble under the slot being filled ----
    if (T.qtyUp) {
        const int s = T.cursor >= 1 && T.cursor <= 8 ? T.cursor : 1;
        const float sxl = snap(C0 + (float)((s - 1) % 4) * (cell + cg));
        const NativeList& NL = native_list(); unsigned qid = 0;
        if (NL.open && NL.kind == 3 && NL.cursor >= NL.top && NL.cursor < NL.top + NL.rows) qid = NL.id[NL.cursor - NL.top];
        // UNDER the trade box, as wide as its content (2026-11-28 : "le bouton -/+ overlap la fenetre de trade" -- it sat
        // over the box's bottom row, its buttons past its fixed width)
        const float bhq = snap(btnH + 2.0f * 7.0f * S + k.bi * 2.0f);
        const float ip = snap(7.0f * S) + k.bi, iz = snap(bhq - 2.0f * ip);
        const float bzq = snap(iz * 0.9f), allW = snap(fo->measure(gtr("All", "Tout"), tz * 0.85f) + 12.0f * S);
        char vq[16]; sprintf(vq, "%d / %d", T.qtyVal, T.qtyMax);
        const float needW = snap(2.0f * ip + (qid ? iz + 6.0f * S : 0.0f) + 3.0f * (bzq + 3.0f * S) + fo->measure(vq, tz * 1.05f) + 13.0f * S + allW);
        const float bwq = fmaxf(snap(4.0f * cell + 3.0f * cg), needW);
        float bxq = snap(sxl - cell), byq = snap(py + ph + 4.0f * S);
        if (bxq < px) bxq = px; if (bxq + bwq > px + pw) bxq = snap(px + pw - bwq);
        if (byq + bhq > f.screenH - 4.0f) byq = snap(py - bhq - 4.0f * S);   // no room under : above it
        draw_themed_box(dev, f.skin, bxq, byq, bwq, bhq, C.muBox, A, S);
        const float cy = snap(byq + bhq * 0.5f);
        float x = snap(bxq + ip);
        if (qid) { const u32 tex = list_icon(f, 3, qid); if (tex) { dTexQuadState(dev, tex); tquad(dev, x, snap(cy - iz * 0.5f), iz, iz, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A)); dSetTex(dev, 0, 0); cs(dev); } x = snap(x + iz + 6.0f * S); }
        // - value / max + ; 1 ; All  (the client's events 1 / 2 / 3 / 4 ; the value validates)
        const float bz = snap(iz * 0.9f);
        struct QB { const char* t; int ev; float w; } QBs[4] = { { "-", 1, bz }, { "+", 2, bz }, { "1", 3, bz }, { gtr("All", "Tout"), 4, snap(fo->measure(gtr("All", "Tout"), tz * 0.85f) + 12.0f * S) } };
        char v[16]; sprintf(v, "%d / %d", T.qtyVal, T.qtyMax);
        const float vw = snap(fo->measure(v, tz * 1.05f) + 10.0f * S);
        float bx2 = x;
        auto qbtn = [&](const char* t, float w, int ev) {
            const bool hb = over(bx2, snap(cy - bz * 0.5f), w, bz);
            rrect(dev, bx2, snap(cy - bz * 0.5f), w, bz, 3.0f * S, with_alpha(hb ? 0x50FFDA8Au : 0x26FFFFFFu, A), with_alpha(hb ? 0x30FFDA8Au : 0x14FFFFFFu, A));
            fo->begin(dev); fo->draw_lc(dev, snap(bx2 + (w - fo->measure(t, tz * 0.85f)) * 0.5f), cy, t, tz * 0.85f, with_alpha(TXT, A), sh, k.ow);
            if (hb && ms && ms->clicked) native_trade_box_event(0, ev);
            bx2 = snap(bx2 + w + 3.0f * S);
        };
        qbtn(QBs[0].t, QBs[0].w, QBs[0].ev);
        {   const bool hv = over(bx2, snap(cy - bz * 0.5f), vw, bz);          // the value : a click validates it
            if (hv) rrect(dev, bx2, snap(cy - bz * 0.5f), vw, bz, 3.0f * S, with_alpha(0x30FFDA8Au, A), with_alpha(0x18FFDA8Au, A));
            fo->begin(dev); fo->draw_lc(dev, snap(bx2 + 5.0f * S), cy, v, tz * 1.05f, with_alpha(0xFFFFFFFFu, A), sh, k.ow);
            if (hv && ms && ms->clicked) native_trade_box_event(0, 5);
            bx2 = snap(bx2 + vw + 3.0f * S); }
        qbtn(QBs[1].t, QBs[1].w, QBs[1].ev); qbtn(QBs[2].t, QBs[2].w, QBs[2].ev); qbtn(QBs[3].t, QBs[3].w, QBs[3].ev);
    }
    // ---- the item card : a tooltip on the slot under the mouse, else on the client's cursor ; only with an item ----
    if (tipSide < 0) {
        if (T.focused && T.cursor >= 1 && T.cursor <= 8 && T.mine[T.cursor].id) { tipSide = 0; tipSlot = T.cursor; }
        else if (T.giftFocused && T.giftCursor >= 1 && T.giftCursor <= 8 && T.theirs[T.giftCursor].id) { tipSide = 1; tipSlot = T.giftCursor; }
    }
    if (tipSide >= 0 && !T.qtyUp && !T.gilUp) {
        const unsigned iid = (tipSide ? T.theirs : T.mine)[tipSlot].id;
        if (iid && iid != 0xFFFF) {
            const float cx = snap(C0 + (float)tipSide * (colW + colGap) + (float)((tipSlot - 1) % 4) * (cell + cg));
            const float cyb = snap(gridTop + (float)((tipSlot - 1) / 4) * (cell + cg) + cell + 4.0f * S);
            card_use(0); card_load(f.dev, iid);
            if (card_ready(iid)) card_draw(f, k, cx, snap(300.0f * S), cyb, cyb, 1.0f, A, false);
        }
    }
    // ---- the mouse : hover moves the client's cursor, a click validates that entry (the client's own events) ----
    static int lastHover = 0;
    if (live && hoverEnt && hoverEnt != lastHover && hoverEnt != T.cursor) native_trade_hover(hoverEnt);
    lastHover = hoverEnt;
    if (live && hoverEnt && ms && ms->clicked) native_trade_pick(hoverEnt);
}

// ======== THE YES / NO CONFIRMS (NU_DIALOG) : every generic confirm of the client (dispose, linkshell, Level Sync,
// raise, shop buy / sell, merits ...) in one AioHUD box where the client puts its own : the title (when the asker gives
// one), the question, then Yes | No SIDE BY SIDE (left / right move between them -- the event hook -- ; up / down too, the
// client's own). The client's cursor is shown ; the mouse hovers / validates with the client's own events ========
namespace { Block g_dlB; unsigned g_dlMs = 0; NativeDialog g_dlLast; }
void dialog_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_DIALOG) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_dlB.vis = 0.0f; g_dlB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_dlMs ? (float)(now - g_dlMs) / 1000.0f : 0.0f; g_dlMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeDialog& D0 = native_dialog();
    if (D0.open) g_dlLast = D0;
    if (!block_ease(g_dlB, D0.open, now, dt) || g_dlLast.uiW <= 0 || g_dlLast.uiH <= 0) return;
    const NativeDialog& D = g_dlLast;
    const Metrics k = metrics(f);
    const float S = k.S, tz = k.tz;
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_dlB.openMs) / 1000.0f) / 0.08f);
    const float A = g_dlB.vis * tO; if (A <= 0.0f) return;
    // shopbuy / shopsell are not a question : a 2-row MENU (the user 2026-11-20 : "dans le jeu c'est juste un menu avec
    // Sell / Cancel") -- drawn as AioHUD's menus, above the chat
    if (!strncmp(D.name, "shop", 4)) {
        const Metrics kN = no_icons(k);
        RowSpec rows[2] = {};
        rows[0].label = !strcmp(D.name, "shopbuy") ? gtr("Buy", "Acheter") : native_shop().owner == 4 ? gtr("Put on sale", "Mettre en vente") : gtr("Sell", "Vendre");
        rows[1].label = gtr("Cancel", "Annuler");
        for (int i = 0; i < 2; ++i) { rows[i].icon = IC_NONE; rows[i].sub = false; rows[i].off = false; }
        float mw, mh; block_size(f, kN, rows, 2, mw, mh);
        if (mw < snap(360.0f * S)) mw = snap(360.0f * S);                 // the confirm's width : the two boxes of a sale line up (2026-11-20)
        float mx = 16.0f * S, my = snap(f.screenH * 0.5f);
        {   float cax = 0.0f, caw = 0.0f, ctop = 0.0f, cbot = 0.0f;
            if (chat_anchor(cax, caw, ctop, cbot)) { mx = snap(cax); my = snap(ctop - 6.0f * S - mh); } }
        my = snap(my + (1.0f - tO) * 3.0f * S);
        if (my < 4.0f) my = 4.0f;
        const int row = block_draw(f, kN, g_dlB, rows, 2, D.cursor, D.focused, mx, my, mw, mh, A, dt);
        if (D0.open) { g_hit[14][0] = mx / f.screenW; g_hit[14][1] = my / f.screenH; g_hit[14][2] = mw / f.screenW; g_hit[14][3] = mh / f.screenH; }
        static int lastRow = 0;
        if (D0.open && D0.focused && row >= 1 && row <= 2 && row != lastRow && row != D.cursor) native_dialog_hover(row);
        lastRow = row;
        if (D0.open && D0.focused && row >= 1 && row <= 2 && f.mouse && f.mouse->clicked) native_dialog_pick(row);
        return;
    }
    // Yes | No SIDE BY SIDE, Yes on the left, as the client lays them out (2026-11-28 : rows one above the other were
    // tried -- "c'est yes a gauche et no a droite")
    const float pad = snap(7.0f * S) + k.bi;
    const u32 sh = with_alpha(0xC8000000u, A);
    const u32 GOLD = 0xFFFFDA8Au, TXT = 0xFFE4EAF2u, DIM = 0xFF93A6BEu;
    const float sx = f.screenW / (float)D.uiW, sy = f.screenH / (float)D.uiH;
    float bw = snap((float)(D.rx1 - D.rx0) * sx); if (bw < snap(360.0f * S)) bw = snap(360.0f * S);
    // the question : its own lines (\n), each wrapped to the box
    char lines[10][160]; int nl = 0;
    // no question of its own (shopbuy / shopsell, live 2026-11-20 : "") : the client says it on its help line -- the top bar
    const char* qtext = D.text[0] ? D.text : native_topbar().help.text;
    {   char para[400]; const char* p = qtext;
        while (*p && nl < 10) {
            int n = 0; while (p[n] && p[n] != '\n' && n < (int)sizeof(para) - 1) { para[n] = p[n]; ++n; } para[n] = 0;
            if (n) nl += wrap_lines(fo, para, tz, bw - 2.0f * pad, lines + nl, 10 - nl);
            p += n; if (*p == '\n') ++p;
        }
        if (!nl) { lstrcpynA(lines[0], "?", sizeof(lines[0])); nl = 1; }
    }
    const float lineH = snap(tz * 1.35f), titleH = D.title[0] ? snap(k.capH * 1.1f) : 0.0f, btnH = snap(k.capH * 1.4f), gap = snap(10.0f * S);
    const float bh = snap(pad + titleH + (titleH > 0.0f ? gap * 0.6f : 0.0f) + (float)nl * lineH + gap + btnH + pad + (D.cancelOk || D.hold ? lineH * 0.9f : 0.0f));
    float bx = snap((float)D.rx0 * sx), by = snap((float)D.ry0 * sy);
    // ABOVE AioHUD's CHAT, its left edge (the user 2026-11-20 : the client's place -- anchored to the bottom -- put it IN
    // the chat), as the NPC windows ; no chat box : the client's place
    {   float cax = 0.0f, caw = 0.0f, ctop = 0.0f, cbot = 0.0f;
        if (chat_anchor(cax, caw, ctop, cbot)) { bx = snap(cax); by = snap(ctop - 6.0f * S - bh); } }
    by = snap(by + (1.0f - tO) * 4.0f * S);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    if (D0.open) { g_hit[14][0] = bx / f.screenW; g_hit[14][1] = by / f.screenH; g_hit[14][2] = bw / f.screenW; g_hit[14][3] = bh / f.screenH; }
    const float L = bx + pad, R = bx + bw - pad;
    float y = by + pad;
    fo->begin(dev);
    if (titleH > 0.0f) {
        fo->draw_lc(dev, L, snap(y + titleH * 0.5f), D.title, tz * 1.05f, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
        y += titleH; rrect(dev, L, snap(y), R - L, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A)); y += gap * 0.6f;
        fo->begin(dev);
    }
    for (int i = 0; i < nl; ++i) { fo->draw_lc(dev, L, snap(y + lineH * 0.5f), lines[i], tz, with_alpha(TXT, A), sh, k.ow); y += lineH; }
    y = snap(y + gap);
    // Yes | No
    const MouseState* ms = f.mouse;
    const bool live = D0.open && D0.focused;
    const float bwid = snap((R - L - 10.0f * S) * 0.5f);
    int hov = 0;
    for (int e = 1; e <= 2; ++e) {
        const float x = snap(L + (float)(e - 1) * (bwid + 10.0f * S));
        const bool cur = D.cursor == e, h = live && ms && ms->focused && ms->x >= x && ms->x < x + bwid && ms->y >= y && ms->y < y + btnH;
        if (h) hov = e;
        const u32 c1 = e == 1 ? 0x30FFDA8Au : 0x22FFFFFFu, c2 = e == 1 ? 0x18FFDA8Au : 0x14FFFFFFu;
        rrect(dev, x, y, bwid, btnH, btnH * 0.5f, with_alpha(c1, A), with_alpha(c2, A));
        if (cur) { rrect_clip_begin(dev, x, y, bwid, btnH, btnH * 0.5f); party_selframe(dev, x, y, bwid, btnH, f.t, A, 0); rrect_clip_end(dev);
                   rrect_stroke(dev, x, y, bwid, btnH, btnH * 0.5f, with_alpha(0xD8FFDA8Au, A), 1.5f * S); }
        else if (h) rrect_stroke(dev, x, y, bwid, btnH, btnH * 0.5f, with_alpha(0x80FFDA8Au, A), 1.0f * S);
        const char* lb = e == 1 ? gtr("Yes", "Oui") : gtr("No", "Non");
        fo->begin(dev);
        fo->draw_lc(dev, snap(x + (bwid - fo->measure(lb, tz * 1.05f)) * 0.5f), snap(y + btnH * 0.5f), lb, tz * 1.05f, with_alpha(cur ? 0xFFFFFFFFu : TXT, A), sh, k.ow);
    }
    // the hints : Escape answers No (when the asker allows it) ; a protected answer is HELD to confirm (the client's gauge)
    if (D.cancelOk || D.hold) {
        char hint[96]; hint[0] = 0;
        if (D.hold) lstrcpynA(hint, gtr("Hold the button to confirm", "Maintiens la touche pour confirmer"), sizeof(hint));
        else lstrcpynA(hint, gtr("Esc : No", "\xC3\x89""chap : Non"), sizeof(hint));
        fo->begin(dev);
        fo->draw_lc(dev, snap(R - fo->measure(hint, tz * 0.8f)), snap(y + btnH + lineH * 0.55f), hint, tz * 0.8f, with_alpha(D.hold ? GOLD : DIM, A), sh, k.ow);
    }
    static int lastHov = 0;
    if (live && hov && hov != lastHov && hov != D.cursor) native_dialog_hover(hov);
    lastHov = hov;
    if (live && hov && ms && ms->clicked) native_dialog_pick(hov);
}

// ======== THE CLIENT'S SMALL GAUGES, REDRAWN (Gab 2026-11-27 : "on les veut toujours mais refaits") : at the client's place
// (top-left), the Equipment sheet's gauges -- Casting Time while casting (its percent), HP / MP / TP while engaged ========
namespace { Block g_cgB, g_hpgB; unsigned g_cgMs = 0; }
void gauges_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    const NativeGauges& G0 = native_gauges();
    if (!C.partyShow || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_cgB.vis = g_hpgB.vis = 0.0f; return; }
    const unsigned now = GetTickCount();
    float dt = g_cgMs ? (float)(now - g_cgMs) / 1000.0f : 0.0f; g_cgMs = now; if (dt > 0.1f) dt = 0.1f;
    static NativeGauges last; if (G0.cast || G0.gauge) last = G0;
    const bool live = f.game && f.game->inGame;
    const Metrics k = metrics(f); const float S = k.S;
    Font* fo = f.font; const u32 dev = f.dev; const u32 sh = 0xC8000000u;
    // THE CLIENT'S SIZE (2026-11-28 : "beaucoup trop gros, regarde le jeu") : its rect -- Casting Time 128 x 24, HP / MP / TP
    // 128 x 44 (UI px) -- a small type, the bars inline
    const float sx = last.uiW > 0 ? f.screenW / (float)last.uiW : 1.0f, sy = last.uiH > 0 ? f.screenH / (float)last.uiH : 1.0f;
    const float bw = snap(fmaxf(120.0f * S, (float)(last.rx1 - last.rx0) * sx));
    const float pad = snap(4.0f * S) + k.bi, tz = snap(k.tz * 0.82f), gh = snap(4.0f * S);
    auto place = [&](float bh, float& bx, float& by) {
        bx = snap((float)last.rx0 * sx); by = snap((float)last.ry0 * sy);
        if (C.nuHide & NU_HELP) { const float tb = snap(topbar_height(k) + 4.0f * S); if (by < tb) by = tb; }   // under AioHUD's top bar
        if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
        if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); };
    auto bar = [&](float x, float y, float w, float fr, u32 c0, u32 c1, float A) {
        const float r = gh * 0.5f; fr = fminf(1.0f, fmaxf(0.0f, fr));
        rrect(dev, x, y, w, gh, r, with_alpha(0xC0080C12u, A), with_alpha(0xC0141A22u, A));
        if (fr > 0.0f) { const float fw = snap(fmaxf(gh, w * fr)); rrect(dev, x, y, fw, gh, r, with_alpha(c0, A), with_alpha(c1, A));
            rrect_topcaps(dev, x + 1.0f, y + 0.5f, fw - 2.0f, snap(gh * 0.45f), r - 0.5f, with_alpha(0x50FFFFFFu, A), with_alpha(0x00FFFFFFu, A)); }
        rrect_stroke(dev, x, y, w, gh, r, with_alpha(0x40000000u, A), 1.0f); };
    // ---- Casting Time : the name and the percent on one line, the bar under them ----
    const float lh = snap(tz * 1.15f), castH = snap(pad + lh + 2.0f * S + gh + pad);
    if (block_ease(g_cgB, G0.cast, now, dt) && last.uiW > 0) {
        const float A = g_cgB.vis;
        float bx, by; place(castH, bx, by);
        draw_themed_box(dev, f.skin, bx, by, bw, castH, C.muBox, A, S);
        const float L = bx + pad, R = bx + bw - pad, y = by + pad;
        char pc[12]; sprintf(pc, "%d%%", last.castPct);
        fo->begin(dev);
        fo->draw_lc(dev, L, snap(y + lh * 0.5f), gtr("Casting Time", "Incantation"), tz, with_alpha(0xFFE8D9B0u, A), with_alpha(sh, A), k.ow);
        fo->draw_lc(dev, snap(R - fo->measure(pc, tz)), snap(y + lh * 0.5f), pc, tz, with_alpha(0xFFE4EAF2u, A), with_alpha(sh, A), k.ow);
        cs(dev); bar(L, snap(y + lh + 2.0f * S), R - L, (float)last.castPct / 100.0f, 0xFFE89A6Au, 0xFFB8603Au, A);
    }
    // ---- HP / MP / TP : one line each -- the name, the bar, the value (as the client) ----
    if (block_ease(g_hpgB, G0.gauge && live, now, dt) && last.uiW > 0 && live) {
        const float A = g_hpgB.vis; const float rowH = snap(tz * 1.2f), bh = snap(pad + 3.0f * rowH + pad);
        float bx, by; place(bh, bx, by);
        if (g_cgB.vis > 0.0f) by = snap(by + castH + 3.0f * S);           // under the cast gauge when both
        draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
        const float L = bx + pad, R = bx + bw - pad; float y = by + pad;
        const float nameW = snap(fo->measure("MP", tz) + 5.0f * S), valW = snap(fo->measure("9999", tz) + 5.0f * S);
        const auto& me = f.game->me;
        struct Row { const char* n; int v; float fr; u32 c0, c1, nc; } rows[3] = {
            { "HP", (int)me.hp, (float)me.hpp / 100.0f, 0xFF6ED36Au, 0xFF3E9E44u, 0xFF9CE27Au },
            { "MP", (int)me.mp, (float)me.mpp / 100.0f, 0xFF6AA8F0u, 0xFF3A6CC0u, 0xFF8AB8F4u },
            { "TP", (int)me.tp, (float)me.tp / 3000.0f, 0xFFF0C850u, 0xFFB8901Cu, 0xFFF0D480u } };
        for (int i = 0; i < 3; ++i) {
            char v[12]; sprintf(v, "%d", rows[i].v);
            const float cy = snap(y + rowH * 0.5f);
            cs(dev); bar(snap(L + nameW), snap(cy - gh * 0.5f), R - L - nameW - valW, rows[i].fr, rows[i].c0, rows[i].c1, A);
            fo->begin(dev);
            fo->draw_lc(dev, L, cy, rows[i].n, tz, with_alpha(rows[i].nc, A), with_alpha(sh, A), k.ow);
            fo->draw_lc(dev, snap(R - fo->measure(v, tz)), cy, v, tz, with_alpha(0xFFE4EAF2u, A), with_alpha(sh, A), k.ow);
            y = snap(y + rowH);
        }
    }
    cs(dev);
}

// ======== FONT COLORS' RGB EDITOR (textcol3, 2026-11-28 : "Font color tu n'as pas fait") : at the client's place, the
// row's title and its colour as a sample, then R / G / B as Config's sliders (the value inside the bar), then OK | Cancel
// as Config's options ; the client's cursor lit, the channel held brighter ========
namespace { Block g_reB; unsigned g_reMs = 0; NativeRgbEdit g_reLast; }
void rgbedit_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_NPC) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_reB.vis = 0.0f; g_reB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_reMs ? (float)(now - g_reMs) / 1000.0f : 0.0f; g_reMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeRgbEdit& E0 = native_rgb_edit();
    if (E0.open) g_reLast = E0;
    if (!block_ease(g_reB, E0.open, now, dt) || g_reLast.uiW <= 0) return;
    const NativeRgbEdit& E = g_reLast;
    const Metrics k = metrics(f); const float S = k.S, tz = k.tz, pad = snap(7.0f * S) + k.bi;
    Font* fo = f.font; const u32 dev = f.dev;
    const float rowH = snap(tz * 1.75f), trackH = snap(tz * 1.15f), labW = snap(22.0f * S), gap = snap(6.0f * S);
    const float bw = snap(300.0f * S), headH = snap(tz * 1.9f);
    const float bh = snap(pad + headH + 3.0f * rowH + gap + rowH + pad);
    const float sx = f.screenW / (float)E.uiW, sy = f.screenH / (float)E.uiH;
    float bx = snap((float)E.rx0 * sx), by = snap((float)E.ry0 * sy);
    // the client puts it over its list's header strip ; ours is taller : BESIDE the list, its top level (the row edited
    // stays in sight)
    if (g_tc1Ms && now - g_tc1Ms < 300u && g_tc1R[2] > 0.0f) { bx = snap(g_tc1R[0] + g_tc1R[2] + 4.0f * S); by = snap(g_tc1R[1]); }
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    const float tO = ease_out(((float)(now - g_reB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_reB.vis * tO; if (A <= 0.0f) return;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    const u32 sh = with_alpha(0xC8000000u, A);
    const float L = bx + pad, R = bx + bw - pad;
    const u32 col = 0xFF000000u | ((u32)E.rgb[0] << 16) | ((u32)E.rgb[1] << 8) | (u32)E.rgb[2];
    // the header : the row's title, its colour as a sample on the right ; a hairline
    float y = by + pad;
    fo->begin(dev);
    const char* sample = gtr("Sample", "Exemple"); const float sw = fo->measure(sample, tz);
    char ttl[60]; lstrcpynA(ttl, E.title[0] ? E.title : gtr("Text color", "Couleur du texte"), sizeof(ttl));
    fo->draw_lc(dev, L, snap(y + headH * 0.45f), ttl, tz, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
    fo->draw_lc(dev, snap(R - sw), snap(y + headH * 0.45f), sample, tz, with_alpha(col, A), sh, k.ow);
    rrect(dev, L, snap(y + headH - 4.0f * S), R - L, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    y += headH;
    // R / G / B : Config's sliders
    static const char* const CH[3] = { "R", "G", "B" };
    static const u32 FILL[3] = { 0xE0E86A6Au, 0xE06AD27Au, 0xE06A9AF0u };
    for (int c = 0; c < 3; ++c) {
        const bool on = E.cursor == c + 1 && E.focused, held = E.held == c + 1;
        const float ty = snap(y + (rowH - trackH) * 0.5f), tx = snap(L + labW), tw = R - tx, r = trackH * 0.5f;
        fo->begin(dev); fo->draw_lc(dev, L, snap(y + rowH * 0.5f), CH[c], tz, with_alpha(on ? 0xFFFFFFFFu : 0xFFC9D3E0u, A), sh, k.ow);
        rrect(dev, tx, ty, tw, trackH, r, with_alpha(0x70101826u, A), with_alpha(0x70080C14u, A));
        const float fw = snap((tw - 4.0f * S) * (float)E.rgb[c] / 255.0f);
        if (fw > 1.0f) rrect(dev, tx + 2.0f * S, ty + 2.0f * S, fw, trackH - 4.0f * S, (trackH - 4.0f * S) * 0.5f, with_alpha(held ? (FILL[c] | 0xFF000000u) : FILL[c], A), with_alpha(held ? (FILL[c] | 0xFF000000u) : (FILL[c] & 0x00FFFFFFu) | 0xA0000000u, A));
        rrect_stroke(dev, tx, ty, tw, trackH, r, with_alpha(on ? 0xE0FFDA8Au : 0x38C8D6EAu, A), on ? 1.5f * S : 1.0f);
        char v[8]; sprintf(v, "%d", E.rgb[c]);
        fo->begin(dev); fo->draw_lc(dev, snap(tx + tw - 6.0f * S - fo->measure(v, tz * 0.85f)), snap(ty + trackH * 0.5f), v, tz * 0.85f, with_alpha(on ? 0xFFFFFFFFu : 0xFFE4EAF2u, A), with_alpha(0xE0000000u, A), k.ow);
        y += rowH;
    }
    y += gap;
    // OK | Cancel : Config's options
    const float ow = snap((R - L - 10.0f * S) * 0.5f), oh = trackH, oy = snap(y + (rowH - oh) * 0.5f);
    for (int e = 4; e <= 5; ++e) {
        const float ox = snap(L + (float)(e - 4) * (ow + 10.0f * S));
        const bool on = E.cursor == e && E.focused;
        rrect(dev, ox, oy, ow, oh, oh * 0.5f, with_alpha(on ? 0x50FFDA8Au : 0x5A1C2638u, A), with_alpha(on ? 0x38FFDA8Au : 0x5A0A0F18u, A));
        rrect_stroke(dev, ox, oy, ow, oh, oh * 0.5f, with_alpha(on ? 0xE0FFDA8Au : 0x38C8D6EAu, A), on ? 1.5f * S : 1.0f);
        const char* lb = e == 4 ? "OK" : gtr("Cancel", "Annuler");
        fo->begin(dev); fo->draw_c(dev, snap(ox + ow * 0.5f), snap(oy + oh * 0.5f), lb, tz * 0.92f, with_alpha(on ? 0xFFFFFFFFu : 0xFFC9D3E0u, A), sh, k.ow);
    }
    cs(dev);
}

// ======== THE MACRO BAR (NU_MACRO) : the client's Ctrl / Alt palette, AioHUD's style, shown exactly when the client
// shows its own (the user 2026-11-20 : "macros comme le jeu"). Where the client puts it (its rect, long or short) : a
// header (the book's title, the set, Ctrl / Alt), then the 10 macros (key + name) ; the hand (mouse / pad) on its slot,
// a short flash on the macro just run ========
namespace {
Block g_mbB; unsigned g_mbMs = 0; NativeMacro g_mcLast; int g_mcRunSeen[2] = { -2, -2 }; unsigned g_mcRunMs[2] = { 0, 0 };
}
void macrobar_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MACRO) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_mbB.vis = 0.0f; g_mbB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_mbMs ? (float)(now - g_mbMs) / 1000.0f : 0.0f; g_mbMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeMacro& M0 = native_macro();
    // a macro run : remember when (the flash) -- the first reading only sets the baseline
    if (M0.ok) for (int b = 0; b < 2; ++b) {
        if (g_mcRunSeen[b] == -2) g_mcRunSeen[b] = M0.lastRun[b];
        else if (M0.lastRun[b] != g_mcRunSeen[b]) { g_mcRunSeen[b] = M0.lastRun[b]; g_mcRunMs[b] = now; }   // the SAME slot twice : no change to see (known limit)
    }
    const bool up = M0.ok && M0.open >= 1 && M0.uiW > 0 && M0.uiH > 0;
    if (up) g_mcLast = M0;
    if (!block_ease(g_mbB, up, now, dt) || g_mcLast.uiW <= 0 || g_mcLast.open < 1) return;
    const NativeMacro& M = g_mcLast;
    const Metrics k = metrics(f);
    const float S = k.S, tz = k.tz, pad = snap(7.0f * S) + k.bi;
    Font* fo = f.font; const u32 dev = f.dev;
    const float tO = ease_out(((float)(now - g_mbB.openMs) / 1000.0f) / 0.08f);
    const float A = g_mbB.vis * tO; if (A <= 0.0f) return;
    const u32 sh = with_alpha(0xC8000000u, A);
    const int bar = M.open - 1;                                          // 0 Ctrl, 1 Alt
    // the client's rect (its long / short width, where its code put it) ; our own height : a header + one row of cells
    const float sx = f.screenW / (float)M.uiW, sy = f.screenH / (float)M.uiH;
    float bw = snap((float)(M.rx1 - M.rx0) * sx);
    const float cellH = snap(k.capH * 1.55f);
    const float bh = snap(pad + cellH + pad);                              // the cells only (the user 2026-11-20 : no book / set header)
    if (bw < 300.0f * S) bw = snap(300.0f * S);
    // the client's COMPACT palette (its short width) : the names as the client cuts them -- their first letters, a smaller
    // type, no "..." -- and cells wide enough for five of them (Gab 2026-11-27 : "C... H... R..." unreadable)
    const float nameTzFull = tz, nameTzC = snap(tz * 0.86f), cgap = snap(2.0f * S);
    const bool compact = (bw - 2.0f * pad - 9.0f * cgap) / 10.0f < fo->measure("Phalanx", nameTzFull) + 8.0f * S;
    const float nameTz = compact ? nameTzC : nameTzFull;
    if (compact) { const float need = snap(2.0f * pad + 9.0f * cgap + 10.0f * (fo->measure("Refre", nameTz) + 10.0f * S)); if (bw < need) bw = need; }
    // RIGHT UNDER THE TOP BAR, its left edge (the user 2026-11-20 : "en dessous de la barre d'infos") ; the client's
    // own place only when AioHUD's top bar is off
    float bx = snap((float)M.rx0 * sx), by = snap((float)M.ry0 * sy);
    if (C.nuHide & NU_HELP) { bx = 0.0f; by = snap(topbar_height(k) + 2.0f * S); }
    by = snap(by + (1.0f - tO) * 3.0f * S);
    (void)sy;
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    // the 10 cells : key (1..9, 0) + the macro's name ; empty ones dimmed
    const float L = bx + pad, W = bw - 2.0f * pad;
    const float cy0 = snap(by + pad), cg = snap(2.0f * S), cw = (W - 9.0f * cg) / 10.0f;
    const float flashT = (float)(now - g_mcRunMs[bar]) / 1000.0f;
    for (int i = 0; i < 10; ++i) {
        const float cx = snap(L + (float)i * (cw + cg)), cwi = snap(L + (float)(i + 1) * (cw + cg) - cg) - cx;
        const char* nm = M.name[bar * 10 + i];
        const bool hand = M.hand == i + 1, empty = !nm[0];
        const float r = snap(6.0f * S);   // the Equipment grid's well (2026-11-27, the uniform pass)
        rrect(dev, cx, cy0, cwi, cellH, r, with_alpha(0x80101826u, A * (empty ? 0.7f : 1.0f)), with_alpha(0x80080C14u, A * (empty ? 0.7f : 1.0f)));
        rrect_stroke(dev, cx, cy0, cwi, cellH, r, with_alpha(empty ? 0x22C8D6EAu : 0x40C8D6EAu, A), 1.0f);
        if (g_mcRunMs[bar] && M.lastRun[bar] == i && flashT < 0.6f) {        // just run : a gold flash fading out
            const float fa = A * (1.0f - flashT / 0.6f);
            rrect(dev, cx, cy0, cwi, cellH, r, with_alpha(0x70FFDA8Au, fa), with_alpha(0x30FFDA8Au, fa));
        }
        if (hand) {
            rrect_clip_begin(dev, cx, cy0, cwi, cellH, r);
            party_selframe(dev, cx, cy0, cwi, cellH, f.t, A, 0);
            rrect_clip_end(dev);
            rrect_stroke(dev, cx, cy0, cwi, cellH, r, with_alpha(0xC8FFDA8Au, A), 1.0f);
        }
        char key[4]; _snprintf(key, sizeof(key), "%d", (i + 1) % 10); key[sizeof(key) - 1] = 0;
        fo->begin(dev);
        fo->draw_lc(dev, snap(cx + 4.0f * S), snap(cy0 + 7.0f * S), key, tz * 0.72f, with_alpha(0xFF93A6BEu, A), sh, k.ow);
        if (!empty) {
            char cut[32]; const float nw = cwi - 8.0f * S;
            const char* s = nm;
            if (compact) {                                               // the client's way : as many letters as fit, no "..."
                lstrcpynA(cut, nm, sizeof(cut)); int l = lstrlenA(cut);
                while (l > 1 && fo->measure(cut, nameTz) > nw) cut[--l] = 0;
                s = cut;
            } else s = fit_text(fo, nm, nameTz, nw, cut, sizeof(cut));
            fo->draw_lc(dev, snap(cx + (cwi - fo->measure(s, nameTz)) * 0.5f), snap(cy0 + cellH * 0.58f), s, nameTz, with_alpha(hand ? 0xFFFFFFFFu : 0xFFE4EAF2u, A), sh, k.ow);
        }
    }
}

// ---- the MAP (mapframe : the client paints it across the whole screen ; native_map) -- AioHUD's, in the client's own
// view : its zoom and scroll place the image, so the client's pan / zoom keys and its cursor still drive it. Drawn
// BEFORE the HUD's widgets (the client's map sat under them too). The image : the zone's map DAT (the minimap's
// decoder), a texture of its own keyed by file id, bounded retry (rule 10) ; forgotten on a device change.
namespace {
u32 g_mapTex = 0; int g_mapTexW = 512, g_mapTexH = 512; unsigned g_mapTexId = 0; int g_mapTries = 0; unsigned g_mapNext = 0; Block g_mapB; unsigned g_mapMs = 0;
NativeMap g_mapLast; float g_mapA = 0.0f;                   // the map last read + its shown alpha (the cartouche, drawn later)
u32 g_mkAtlas = 0; TexRetry g_mkAtlasR; char g_mkPath[260] = "";
u32 g_stIco = 0; TexRetry g_stIcoR;
u32 g_plIco = 0; TexRetry g_plIcoR; unsigned long long g_plHave = 0; bool g_plHaveRead = false;
struct PearlHd { u32 rgb, tex; unsigned char tries; unsigned nextMs; };   // the HD pearl, recoloured per LS colour (8 kept)
PearlHd g_phd[8]; int g_phdNext = 0; unsigned char g_phdSrc[128 * 128 * 4]; int g_phdSrcOk = 0;   // its source (assets/pearl_hd.raw) : 0 unread, 1 ok, -n failed reads   // the name plates' icons, HD (assets/plate_icons.raw)   // the PlayOnline status icons, HD (assets/status_icons.raw, scripts/gen_status_icons.py) : 4 x 4 cells of 128   // the minimap's marker atlas, a copy of our own (device-owned)
}
bool map_screen_up() { return g_mapA > 0.0f; }
// RELEASE them at the unload (2026-11-28, measured : TEXLIVE "2 texture(s) alive after unload, 512x512, creator
// load_raw_texture_mip" -- the status / name-plate icon atlases, 2.7 MB each //unload ; only a FORGET existed)
void map_screen_dispose() {
    u32* T[4] = { &g_mapTex, &g_mkAtlas, &g_stIco, &g_plIco };
    for (u32* t : T) if (*t) { release_texture(*t); *t = 0; }
    for (PearlHd& P : g_phd) if (P.tex) { release_texture(P.tex); P.tex = 0; }
    map_screen_forget();
}
void map_screen_forget() { g_mapTex = 0; g_mapTexId = 0; g_mapTries = 0; g_mapNext = 0; g_mkAtlas = 0; g_mkAtlasR = TexRetry{}; g_stIco = 0; g_stIcoR = TexRetry{}; g_plIco = 0; g_plIcoR = TexRetry{};
                           for (PearlHd& P : g_phd) P = PearlHd(); }
// the linkshell pearl in an LS's colour (0xRRGGBB), HD : its LIGHTING MAP (a smooth dome, soft top-left light, a broad soft
// sheen -- scripts/gen_plate_icons.py) coloured : body light x the colour, then towards white by the sheen (a tint
// multiplied over a painted pearl dulled it, its own light made a hard white dot -- 2026-11-26). 0 when the source is missing (the caller keeps its fallback) ; a failed read is retried, bounded
static u32 pearl_hd_tex(u32 dev, u32 rgb) {
    if (!dev) return 0;
    rgb &= 0x00FFFFFFu;
    for (PearlHd& P : g_phd) if (P.tex && P.rgb == rgb) return P.tex;
    if (g_phdSrcOk <= 0 && g_phdSrcOk > -8) {
        bool ok = false; if (FILE* fp = fopen(plugin_path_r("assets\\pearl_hd.raw"), "rb")) { ok = fread(g_phdSrc, 1, sizeof(g_phdSrc), fp) == sizeof(g_phdSrc); fclose(fp); }
        g_phdSrcOk = ok ? 1 : g_phdSrcOk - 1;
        if (!ok && g_phdSrcOk == -8) windower::debug::log("ACTMENU the HD pearl (assets\\pearl_hd.raw) could not be read -- the drawn pearl stays");
    }
    if (g_phdSrcOk != 1) return 0;
    PearlHd& P = g_phd[g_phdNext]; g_phdNext = (g_phdNext + 1) & 7;
    if (P.tex) release_texture(P.tex);
    P = PearlHd(); P.rgb = rgb;
    static u32 px[128 * 128];
    // as the CLIENT tints its own pearl (a multiply by the LS colour, measured 2026-11-26), a hair toward pearl white (12 %)
    // so a pure LS green is not a fluo ball ; the lighting map carries the client's look (sky cap, dark belt, ground bounce)
    float cr = (float)((rgb >> 16) & 255), cg = (float)((rgb >> 8) & 255), cb = (float)(rgb & 255);
    { const float lum = cr * 0.299f + cg * 0.587f + cb * 0.114f, w = lum * 0.4f + 255.0f * 0.6f, p = 0.12f;
      cr = cr * (1.0f - p) + w * p; cg = cg * (1.0f - p) + w * p; cb = cb * (1.0f - p) + w * p; }
    for (int i = 0; i < 128 * 128; ++i) {
        const unsigned char* q = g_phdSrc + i * 4;   // B G R A : R the body light (x1.25), G the sheen (scripts/gen_plate_icons.py)
        if (!q[3]) { px[i] = 0; continue; }
        const float body = (float)q[2] / 255.0f * 1.3f, sh = (float)q[1] / 255.0f;   // ChatGPT's pearl : its own shading x the colour, its sheen white
        auto ch = [&](float c) { float v = c * body; if (v > 255.0f) v = 255.0f; v = v + (255.0f - v) * sh; return (u32)(v > 255.0f ? 255.0f : v); };
        px[i] = ((u32)q[3] << 24) | (ch(cr) << 16) | (ch(cg) << 8) | ch(cb);
    }
    P.tex = make_texture_argb_mip(dev, 128, 128, px);
    return P.tex;
}
// the name plates' HD icons (scripts/gen_plate_icons.py) : 8 x 8 cells of 64 px, a glyph's cell = its code - 0x8E. Which cells
// hold an icon : read ONCE from the file (an empty cell = not redrawn yet -> the plate's fallback) ; a file that cannot
// be read leaves the mask empty and is tried again with the texture's own retry
static u32 plate_icons(u32 dev, unsigned long long& have) {
    const char* path = plugin_path_r("assets\\plate_icons.raw");
    if (!g_plHaveRead) {
        if (FILE* fp = fopen(path, "rb")) {
            static unsigned char row[512 * 4]; unsigned long long m = 0; bool ok = true;
            for (int y = 0; y < 512 && ok; ++y) { ok = fread(row, 1, sizeof(row), fp) == sizeof(row);
                for (int x = 0; ok && x < 512; x += 4) if (row[x * 4 + 3] > 32) m |= 1ull << ((y / 64) * 8 + x / 64); }
            fclose(fp); if (ok) { g_plHave = m; g_plHaveRead = true; }
        }
    }
    have = g_plHave;
    return g_plHave ? ensure_raw_tex_mip(dev, g_plIco, g_plIcoR, path, 512, 512) : 0;
}
// cells : 0 online, 1 away, 2 invisible (Online Status) ; 3 online, 4 away, 5 status 3, 6 status 4, 7 unknown, 8 unread (the friend list)
static u32 status_icons(u32 dev) { return ensure_raw_tex_mip(dev, g_stIco, g_stIcoR, plugin_path_r("assets\\status_icons.raw"), 512, 512); }
void map_screen_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    g_mapA = 0.0f;
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_mapB.vis = 0.0f; g_mapB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_mapMs ? (float)(now - g_mapMs) / 1000.0f : 0.0f; g_mapMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeMap& M0 = native_map();
    NativeMap& last = g_mapLast;
    const bool up = M0.open && M0.fileId != 0;
    if (up) last = M0;
    g_mapA = 0.0f;
    const u32 dev = f.dev;
    // the texture : (re)loaded when the file changes ; a miss retried every 2 s, never given up, said once then every 10th
    if (up && last.fileId != g_mapTexId) { if (g_mapTex) release_texture(g_mapTex); g_mapTex = 0; g_mapTexId = last.fileId; g_mapTries = 0; g_mapNext = now; }
    if (up && !g_mapTex && (int)(now - g_mapNext) >= 0) {
        u32* px = 0; int w = 0, h = 0; MapLoadDiag md;
        if (load_zone_map(g_mapTexId, px, w, h, &md)) { g_mapTex = make_texture_argb_mip(dev, w, h, px); free_map_image(px); if (g_mapTex) { g_mapTexW = w; g_mapTexH = h; } }
        ++g_mapTries; g_mapNext = now + 2000;
        if (g_mapTex) { if (g_mapTries > 1) windower::debug::log("NATIVEUI map screen : file 0x%04X loaded on try %d", g_mapTexId, g_mapTries); }
        else if (g_mapTries == 1 || g_mapTries % 10 == 0) windower::debug::log("NATIVEUI map screen : file 0x%04X NOT loaded (try %d, step %d) -- retrying every 2 s", g_mapTexId, g_mapTries, md.step);
    }
    if (!block_ease(g_mapB, up, now, dt) || last.uiW <= 0 || last.uiH <= 0) return;
    const float A = g_mapB.vis * (1.0f - (float)last.fade / 255.0f); if (A <= 0.0f) return;
    g_mapA = A;
    const Metrics k = metrics(f); Font* fo = f.font;
    const float S = f.screenH / 1000.0f;                       // the map's icons follow the SCREEN, not the menus' size (Game UI -> Menus)
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    auto SX = [&](float mx) { return ((mx - (float)last.icoX - last.scrollX) * last.zoom) * sx; };   // icons : map px -> screen
    auto SY = [&](float my) { return ((my - (float)last.icoY - last.scrollY) * last.zoom) * sy; };
    // the world dimmed, then the parchment : its own colours, a soft drop under it
    cs(dev);
    rrect(dev, 0.0f, 0.0f, f.screenW, f.screenH, 0.0f, with_alpha(0xB4080A0Eu, A), with_alpha(0xC8080A0Eu, A), 0.0f);
    const float ix = (((float)last.imgX - last.scrollX) * last.zoom) * sx, iy = (((float)last.imgY - last.scrollY) * last.zoom) * sy;
    const float iw = 512.0f * last.zoom * sx, ih = 512.0f * last.zoom * sy;   // the sprite is 512 map px whatever its texture (the world map : 2048)
    if (g_mapTex) {
        const float x0 = ix > 0.0f ? ix : 0.0f, y0 = iy > 0.0f ? iy : 0.0f;
        const float x1 = ix + iw < f.screenW ? ix + iw : f.screenW, y1 = iy + ih < f.screenH ? iy + ih : f.screenH;
        if (x1 > x0 && y1 > y0) {
            rrect_glow(dev, snap(x0), snap(y0), snap(x1) - snap(x0), snap(y1) - snap(y0), 0.0f, with_alpha(0x70000000u, A), 18.0f * S);
            cs(dev);
            dTexQuadState(dev, g_mapTex, true, true);
            const float u0 = (x0 - ix) / iw, u1 = (x1 - ix) / iw, v0 = 1.0f - (y0 - iy) / ih, v1 = 1.0f - (y1 - iy) / ih;   // V flipped (the DAT's rows)
            tquad(dev, snap(x0), snap(y0), snap(x1) - snap(x0), snap(y1) - snap(y0), u0, u1, v0, v1, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A));
            dSetTex(dev, 0, 0); cs(dev);
            rrect_stroke(dev, snap(ix), snap(iy), snap(iw), snap(ih), 0.0f, with_alpha(0x90302410u, A), 1.0f);
        }
    }
    const u32 sh = with_alpha(0xE0000000u, A);
    const float lz = k.tz * 0.82f;
    // the icons : the MINIMAP's atlas (map_markers.raw, 8 x 4 cells) -- the same arrow, pins and dots on both maps ;
    // without it, plain discs (the atlas has its own bounded retry)
    const bool atl = ensure_raw_tex_mip(dev, g_mkAtlas, g_mkAtlasR, g_mkPath[0] ? g_mkPath : (plugin_path(g_mkPath, 260, "assets\\map_markers.raw"), g_mkPath), 512, 256) != 0;
    auto cell = [&](int c, float x, float y, float sz, float ang, u32 col) {
        const float u0 = (float)(c % 8) / 8.0f, v0 = (float)(c / 8) / 4.0f;
        tquad_rot_uv(dev, snap(x), snap(y), sz, sz, ang, u0, v0, u0 + 0.125f, v0 + 0.25f, col);
    };
    enum { ME_FILL = 0, ME_FRAME = 1, MOB_FILL = 2, MOB_FRAME = 3, PARTY_FILL = 5, PARTY_FRAME = 6, ALLY_FILL = 7, ALLY_FRAME = 8,
           TGT_FILL = 13, TGT_FRAME = 14, PIN_FILL = 15, PIN_FRAME = 16, PC_OTHER = 17, NPC_DOT = 18 };
    const float IS = 1.25f;                                     // the full map's icons : a quarter bigger than the minimap's
    for (int i = 0; i < last.nIcons; ++i) {
        const NativeMapIcon& I = last.icon[i];
        const float a = A * (I.alpha >= 0x80 ? 1.0f : (float)I.alpha / 128.0f); if (a <= 0.02f) continue;
        const float x = snap(SX(I.x)), y = snap(SY(I.y));
        int fill = -1, frame = -1; u32 col = 0xFFFFFFFFu, fcol = 0xFFFFFFFFu; float sz = 15.0f; bool pin = false, ring = false;
        if (last.kind == 1) {   // Region Info : sprite = owner + 3 (2 Jeuno, 3 nobody, 4 San d'Oria, 5 Bastok, 6 Windurst, 7 beastmen, 8 unknown)
            static const u32 OWN[7] = { 0xFFF2F2F2u, 0xFFB8B0A0u, 0xFFE87878u, 0xFF7FA8F0u, 0xFFE8D060u, 0xFFB894E0u, 0xFF9AA0A8u };
            const bool hov = last.hover >= 1 && last.iconIdx[i] == last.hover - 1;
            col = I.sprite >= 2 && I.sprite <= 8 ? OWN[I.sprite - 2] : 0xFFE8D9B0u;
            const float psz = (hov ? 26.0f : 20.0f) * S * IS, py = y - psz * 0.5f;
            if (hov) { const float t = (float)(now % 1200) / 1200.0f, rr = (10.0f + 8.0f * t) * S * IS;
                ring_sector(dev, x, y, rr - 1.6f * S, rr, 0.0f, 6.2831853f, with_alpha(col, a * (1.0f - t))); }
            if (atl) { dTexQuadState(dev, g_mkAtlas, true, true);
                cell(PIN_FRAME, x, py + 1.0f, psz * 1.12f, 0.0f, with_alpha(0x8C000000u, a)); cell(PIN_FILL, x, py, psz, 0.0f, with_alpha(col, a)); cell(PIN_FRAME, x, py, psz, 0.0f, with_alpha(hov ? 0xFFFFE08Au : 0xFFFFFFFFu, a));
                dSetTex(dev, 0, 0); cs(dev); }
            else { disc(dev, x, py, psz * 0.32f + 1.4f * S, with_alpha(0xD0000000u, a)); disc(dev, x, py, psz * 0.32f, with_alpha(col, a)); }
            if (I.label[0]) { const float lzz = hov ? lz * 1.12f : lz; fo->begin(dev);
                fo->draw_cc(dev, x, snap(py - psz * 0.5f - lzz * 0.6f), I.label, lzz, with_alpha(hov ? 0xFFFFE8B0u : 0xFFF4ECD8u, a), sh, k.ow); cs(dev); }
            continue;
        }
        switch (I.sprite) {
            case 3:  fill = PIN_FILL; frame = PIN_FRAME; col = 0xFFFFC85Au; sz = 20.0f; pin = true; break;     // your own marker
            case 4:  fill = PIN_FILL; frame = PIN_FRAME; col = 0xFFFF6A5Au; sz = 20.0f; pin = true; break;     // an event marker
            case 5:  fill = PARTY_FILL; frame = PARTY_FRAME; col = 0xFF5AB4FFu; break;                         // a party member
            case 6:  fill = ALLY_FILL; frame = ALLY_FRAME; col = 0xFFB48CFFu; break;                           // the alliance / others
            case 8:  fill = PC_OTHER; col = 0xFFD8DEE6u; sz = 10.0f; break;                                    // Wide Scan : a player
            case 9:  fill = NPC_DOT; col = 0xFF5ED37Cu; sz = 10.0f; break;                                     //             an NPC
            case 10: fill = MOB_FILL; frame = MOB_FRAME; col = 0xFFFFE600u; fcol = 0xFF4A3A22u; sz = 13.0f; break;   // an enemy
            case 11: ring = true; break;                                                                       // the selected row
            default: fill = NPC_DOT; col = 0xFFE8D9B0u; sz = 10.0f; break;
        }
        sz *= S * IS;
        const float cy = pin ? y - sz * 0.5f : y;              // a pin's point ON the spot
        if (ring) {
            const float t = (float)(now % 1200) / 1200.0f, rr = (8.0f + 6.0f * t) * S * IS;
            ring_sector(dev, x, y, rr - 1.6f * S, rr, 0.0f, 6.2831853f, with_alpha(0xFFFFE08Au, a * (1.0f - t)));
            ring_sector(dev, x, y, 6.0f * S * IS, 7.6f * S * IS, 0.0f, 6.2831853f, with_alpha(0xFFFFE08Au, a));
        } else if (atl && fill >= 0) {
            dTexQuadState(dev, g_mkAtlas, true, true);
            if (frame >= 0) cell(frame, x, cy + 1.0f, sz * 1.12f, 0.0f, with_alpha(0x8C000000u, a));
            cell(fill, x, cy, sz, 0.0f, with_alpha(col, a));
            if (frame >= 0) cell(frame, x, cy, sz, 0.0f, with_alpha(fcol, a));
            dSetTex(dev, 0, 0); cs(dev);
        } else {
            disc(dev, x, cy, sz * 0.32f + 1.4f * S, with_alpha(0xD0000000u, a));
            disc(dev, x, cy, sz * 0.32f, with_alpha(col, a));
        }
        if (I.label[0] && !(I.flags & 0x08)) { fo->begin(dev); fo->draw_lc(dev, snap(x + sz * 0.5f + 4.0f * S), snap(cy), I.label, lz, with_alpha(0xFFF4ECD8u, a), sh, k.ow); cs(dev); }
    }
    // the tracked target : the minimap's target ring, pulsing
    if (last.target) {
        const float x = snap(SX(last.tx)), y = snap(SY(last.ty)), t = (float)(now % 1000) / 1000.0f, sz = 18.0f * S * IS;
        ring_sector(dev, x, y, (8.0f + 9.0f * t) * S * IS, (9.6f + 9.0f * t) * S * IS, 0.0f, 6.2831853f, with_alpha(0xFFFF5A4Au, A * (1.0f - t)));
        if (atl) { dTexQuadState(dev, g_mkAtlas, true, true); cell(TGT_FILL, x, y, sz, 0.0f, with_alpha(0xFFFF5A4Au, A)); cell(TGT_FRAME, x, y, sz, 0.0f, with_alpha(0xFFFFFFFFu, A)); dSetTex(dev, 0, 0); cs(dev); }
        else disc(dev, x, y, 4.0f * S, with_alpha(0xFFFF5A4Au, A));
    }
    // you : the minimap's arrow, turned by your heading (the minimap's convention : heading + pi/2 on an up-pointing cell)
    if (last.player) {
        const float x = snap(SX(last.px)), y = snap(SY(last.py)), ang = last.heading + 1.5708f, sz = 24.0f * S;
        disc(dev, x, y, sz * 0.95f, with_alpha(0x26FFD878u, A));
        if (atl) {
            dTexQuadState(dev, g_mkAtlas, true, true);
            cell(ME_FRAME, x, y + 1.0f, sz * 1.14f, ang, with_alpha(0x8C000000u, A));
            cell(ME_FILL, x, y, sz, ang, with_alpha(0xFFFFFFFFu, A));
            cell(ME_FRAME, x, y, sz, ang, with_alpha(0xFFFFFFFFu, A));
            dSetTex(dev, 0, 0); cs(dev);
        } else {
            const float fx = cosf(last.heading), fy = sinf(last.heading), L = sz * 0.55f, nx = -fy, ny = fx, W = sz * 0.35f;
            fill_tri(dev, x + fx * L, y + fy * L, x - fx * L * 0.5f + nx * W, y - fy * L * 0.5f + ny * W, x - fx * L * 0.5f - nx * W, y - fy * L * 0.5f - ny * W, with_alpha(0xFFFFD878u, A));
        }
    }
    // the map cursor (placing a marker / the remote-scan centre) : a crosshair at the client's own cursor
    if (last.cursorMode) {
        const float x = snap((float)last.cx * sx), y = snap((float)last.cy * sy), r = 9.0f * S;
        const u32 cc = with_alpha(last.cursorMode == 7 ? 0xFF8CE8FFu : 0xFFFFC85Au, A);
        ring_sector(dev, x, y, r - 1.5f * S, r, 0.0f, 6.2831853f, cc);
        rrect(dev, x - r - 5.0f * S, y - 0.75f * S, 7.0f * S, 1.5f * S, 0.0f, cc, cc, 0.6f); rrect(dev, x + r - 2.0f * S, y - 0.75f * S, 7.0f * S, 1.5f * S, 0.0f, cc, cc, 0.6f);
        rrect(dev, x - 0.75f * S, y - r - 5.0f * S, 1.5f * S, 7.0f * S, 0.0f, cc, cc, 0.6f); rrect(dev, x - 0.75f * S, y + r - 2.0f * S, 1.5f * S, 7.0f * S, 0.0f, cc, cc, 0.6f);
    }
    static unsigned said = 0;
    if (said != last.fileId) { said = last.fileId;
        windower::debug::log("NATIVEUI map screen drawn : file 0x%04X tex %s, image %d,%d %dx%d on %dx%d, player %d at %d,%d ; zone '%s' w %d", last.fileId, g_mapTex ? "ok" : "MISSING",
                             (int)ix, (int)iy, (int)iw, (int)ih, (int)f.screenW, (int)f.screenH, last.player, (int)SX(last.px), (int)SY(last.py), zone_name(last.zone) ? zone_name(last.zone) : "(null)", (int)fo->measure("Port Jeuno", k.tz * 1.15f)); }
}

// ======== Communication -> Friend List : the groups (online / offline / ignored / pending, folded or not), each friend's
// status, PlayOnline name, character and zone. The client keeps the keys (validate a header : fold it) ; the mouse too ========
static u32 status_icons(u32 dev);   // below, with the map's textures (one device-change forget)
namespace { Block g_frB; unsigned g_frMs = 0; }
void friends_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_frB.vis = 0.0f; g_frB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_frMs ? (float)(now - g_frMs) / 1000.0f : 0.0f; g_frMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeFriends& F0 = native_friends();
    static NativeFriends last;
    if (F0.open) last = F0;
    if (!block_ease(g_frB, F0.open, now, dt) || last.uiW <= 0) return;
    const Metrics k = metrics(f), kN = no_icons(k);
    const float S = k.S;
    static const char* const GRP_EN[5] = { "Online", "Offline", "Ignore List", "Pending", "" };
    static const char* const GRP_FR[5] = { "En ligne", "Hors ligne", "Ignor\xC3\xA9s", "En attente", "" };
    static const u32 STAT[7] = { 0xFF9AA3AEu, 0xFF8CE08Cu, 0xFFFFD36Au, 0xFFE8806Eu, 0xFFB8B8C8u, 0xFFB8B8C8u, 0xFFFFDA8Au };   // offline, online, away, busy, invisible, ?, unread / unknown
    RowSpec rows[16]; char lab[16][48]; int n = last.n > 0 ? last.n : 1, cur = 0;
    const u32 ico = status_icons(f.dev);
    for (int i = 0; i < n; ++i) {
        RowSpec& R = rows[i]; R.icon = IC_NONE; R.sub = false; R.off = false;
        if (!last.n) { R.label = gtr("No friends", "Aucun ami"); R.center = true; R.off = true; continue; }
        const NativeFriendRow& w = last.row[i];
        if (w.header) {
            const char* g = w.group < 5 ? gtr(GRP_EN[w.group], GRP_FR[w.group]) : "";
            sprintf(lab[i], "%s", g[0] ? g : "\xE2\x80\x94"); R.label = lab[i]; R.tint = 0xFFE8D9B0u;
            R.extra = w.collapsed ? gtr("hidden", "masqu\xC3\xA9") : 0;
        } else {
            if (w.chr[0] && _stricmp(w.chr, w.name)) _snprintf(lab[i], sizeof(lab[i]), "%s  (%s)", w.name, w.chr); else lstrcpynA(lab[i], w.name, sizeof(lab[i]));
            lab[i][sizeof(lab[i]) - 1] = 0; R.label = lab[i];
            R.tint = STAT[w.status < 7 ? w.status : 6]; R.off = w.status == 0;
            static const int CELL[7] = { -1, 3, 4, 5, 6, 7, 8 };   // the client's keytops3 #64 #65 #66 #177 (#67 / #158 : unknown / unread)
            if (ico && CELL[w.status < 7 ? w.status : 6] >= 0) { set_cell(R, ico, CELL[w.status < 7 ? w.status : 6], 4, 128, 512, 512, 0.0f); R.texTint = w.status == 0 ? 0xA0FFFFFFu : 0xFFFFFFFFu; }
            R.extra = w.zone[0] ? w.zone : 0;
        }
        if (last.cursor == i + 1) cur = i + 1;
    }
    const Metrics kF = ico ? k : kN;   // the icon column : only with the icons
    float bw = 0.0f, bh = 0.0f; block_size(f, kF, rows, n, bw, bh);
    const float tzH = k.tz * 0.92f, headH = snap(k.capH + k.gap);
    const char* title = gtr("Friend List", "Liste d'amis");
    char pg[24]; sprintf(pg, "%d", last.count);
    {   const float need = snap(k.gutter + f.font->measure(title, tzH) + 14.0f * S + f.font->measure(pg, tzH) + k.pad) + 2.0f * k.bi;
        if (need > bw) bw = need; }
    bw = keep_width(g_frB, bw); bh = snap(bh + headH); g_frB.inTop = headH;
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx0 * sx), by = snap((float)last.ry0 * sy);
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    const float tO = ease_out(((float)(now - g_frB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_frB.vis * tO * (last.focused || !F0.open ? 1.0f : 0.62f);
    if (A <= 0.0f) return;
    const int row = block_draw(f, kF, g_frB, rows, n, cur, last.focused, bx, by, bw, bh, A, dt);
    const u32 dev = f.dev;
    const float hy = by + k.bi + k.pad, hc = snap(hy + (headH - k.gap) * 0.5f);
    rrect(dev, bx + k.bi + k.gutter, snap(hy + headH - k.gap * 0.5f - 1.0f), bw - 2.0f * k.bi - k.gutter - k.pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    Font* fo = f.font;
    fo->begin(dev);
    fo->draw_lc(dev, snap(bx + k.bi + k.gutter + k.capPadL * 0.5f), hc, title, tzH, with_alpha(0xFFE8D9B0u, A), with_alpha(0xC8000000u, A), k.ow);
    fo->draw_lc(dev, snap(bx + bw - k.bi - k.pad - fo->measure(pg, tzH)), hc, pg, tzH, with_alpha(0xFFC9D3E0u, A), with_alpha(0xC8000000u, A), k.ow);
    if (F0.open && last.focused && last.n) {
        if (row >= 1 && row <= n && row != g_frB.hoverRow && row != last.cursor) native_friends_hover(row);
        g_frB.hoverRow = row;
        if (f.mouse && f.mouse->clicked && row >= 1 && row <= n) native_friends_pick(row);
    } else g_frB.hoverRow = 0;
}

// ======== Friend List -> Online Status (olstat) : as the client, THREE ICON BUTTONS IN A ROW -- Online (a lit green orb),
// Away (an amber clock), Invisible (a dashed grey ring) -- the hand on one, the status chosen marked under its icon (the
// client's mark). The client keeps the keys ; the mouse hovers / picks a button ========
namespace { Block g_osB; unsigned g_osMs = 0; float g_osSel = -1.0f; }
void olstat_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_osB.vis = 0.0f; g_osB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_osMs ? (float)(now - g_osMs) / 1000.0f : 0.0f; g_osMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeOlstat& O0 = native_olstat();
    static NativeOlstat last;
    if (O0.open) last = O0;
    if (!block_ease(g_osB, O0.open, now, dt) || last.uiW <= 0) return;
    const Metrics k = metrics(f); const float S = k.S; Font* fo = f.font; const u32 dev = f.dev;
    static const char* const EN[3] = { "Online", "Away", "Invisible" };
    static const char* const FR[3] = { "En ligne", "Absent", "Invisible" };
    float lw = 0.0f; for (int i = 0; i < 3; ++i) { const float w = fo->measure(gtr(EN[i], FR[i]), k.tz * 0.9f); if (w > lw) lw = w; }
    const float pad = snap(7.0f * S) + k.bi, tw = snap((lw > 46.0f * S ? lw : 46.0f * S) + 14.0f * S), th = snap(58.0f * S), gap = snap(5.0f * S);
    const float bw = snap(pad * 2.0f + tw * 3.0f + gap * 2.0f), bh = snap(pad * 2.0f + th);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.rx1 * sx - bw), by = snap((float)last.ry0 * sy);           // the client's place : its right edge ...
    if (g_flmAt[2] > 0.0f) { bx = snap(g_flmAt[0] - snap(3.0f * S) - bw); by = snap(g_flmAt[1]); }   // ... or beside the Friend List's menu (the client's sat over it)
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh);
    const float tO = ease_out(((float)(now - g_osB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_osB.vis * tO * (last.focused || !O0.open ? 1.0f : 0.62f); if (A <= 0.0f) return;
    g_frameJoin = jm;
    draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
    // the hand glides between the buttons
    const float x0 = bx + pad, y0 = by + pad;
    const float want = last.cursor >= 1 ? (float)(last.cursor - 1) : -1.0f;
    if (g_osSel < 0.0f || want < 0.0f) g_osSel = want; else g_osSel += (want - g_osSel) * (1.0f - expf(-dt * 24.0f));
    int hov = 0;
    for (int i = 0; i < 3; ++i) {
        const float tx = snap(x0 + (float)i * (tw + gap));
        rrect(dev, tx, y0, tw, th, 6.0f * S, with_alpha(0x40101826u, A), with_alpha(0x40080C14u, A));
        rrect_stroke(dev, tx, y0, tw, th, 6.0f * S, with_alpha(0x30C8D6EAu, A), 1.0f);
        if (f.mouse && f.mouse->x >= tx && f.mouse->x < tx + tw && f.mouse->y >= y0 && f.mouse->y < y0 + th) hov = i + 1;
    }
    if (g_osSel >= 0.0f) {                                         // the selection : the party glass, as every menu row
        const float sxp = snap(x0 + g_osSel * (tw + gap));
        rrect_clip_begin(dev, sxp, y0, tw, th, 6.0f * S); party_selframe(dev, sxp, y0, tw, th, f.t, A, 0); rrect_clip_end(dev);
        rrect_stroke(dev, sxp, y0, tw, th, 6.0f * S, with_alpha(last.focused ? 0xC8FFDA8Au : 0x60FFDA8Au, A), 1.5f * S);
    }
    cs(dev);
    for (int i = 0; i < 3; ++i) {
        const float tx = snap(x0 + (float)i * (tw + gap)), cx = snap(tx + tw * 0.5f), cy = snap(y0 + th * 0.38f), r = 10.0f * S;
        const bool cur = last.current == i + 1;
        const u32 hd = status_icons(dev);
        if (hd) {                                                  // the client's icons (keytops3 #97 / #98 / #96), redrawn in HD
            const float z = snap(r * 2.6f), u0 = (float)i * 0.25f;
            dTexQuadState(dev, hd, true, true); tquad(dev, snap(cx - z * 0.5f), snap(cy - z * 0.5f), z, z, u0, u0 + 0.25f, 0.0f, 0.25f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A));
            dSetTex(dev, 0, 0); cs(dev);
        } else {
            // the client's own icons (keytops3 #97 / #98 / #96) : a pale blue disc ringed in dark blue -- a pulse line, three
            // dots, a question mark (the user 2026-11-26 : no liberties ; HD versions to come, IconsHD_ChatGPT/)
            disc(dev, cx, cy, r + 1.6f * S, with_alpha(0xFF0E3A62u, A)); disc(dev, cx, cy, r, with_alpha(0xFFD8E8F6u, A));
            const u32 ink = with_alpha(0xFF2A6496u, A);
            if (i == 0) {                                              // Online : a pulse line
                const float px[6] = { -0.80f, -0.35f, -0.12f, 0.12f, 0.34f, 0.80f }, py[6] = { 0.0f, 0.0f, -0.55f, 0.55f, 0.0f, 0.0f };
                for (int q = 0; q < 5; ++q) seg_soft(dev, cx + px[q] * r, cy + py[q] * r, cx + px[q + 1] * r, cy + py[q + 1] * r, 2.2f * S, ink);
            } else if (i == 1) {                                       // Away : three dots
                for (int q = -1; q <= 1; ++q) disc(dev, cx + (float)q * r * 0.52f, cy, r * 0.2f, ink);
            }
        }
        if (cur) {                                                 // the status chosen : the client's mark under the icon, in gold
            const float my = snap(cy + r + 5.0f * S);
            rrect(dev, snap(cx - 9.0f * S), my, snap(18.0f * S), snap(2.0f * S), 1.0f * S, with_alpha(0xFFFFDA8Au, A), with_alpha(0xFFFFDA8Au, A));
        }
    }
    fo->begin(dev);
    if (!status_icons(dev)) { const float tx = snap(x0 + 2.0f * (tw + gap));            // Invisible's question mark (no HD icons)
      fo->draw_cc(dev, snap(tx + tw * 0.5f), snap(y0 + th * 0.38f), "?", 15.0f * S, with_alpha(0xFF2A6496u, A), 0, 0.0f); }
    fo->begin(dev);
    for (int i = 0; i < 3; ++i) {
        const float tx = snap(x0 + (float)i * (tw + gap));
        const bool cur = last.current == i + 1;
        fo->draw_cc(dev, snap(tx + tw * 0.5f), snap(y0 + th * 0.80f), gtr(EN[i], FR[i]), k.tz * 0.9f, with_alpha(cur ? 0xFFFFDA8Au : 0xFFE4EAF2u, A), with_alpha(0xC8000000u, A), k.ow);
    }
    if (O0.open && last.focused) {
        g_hit[16][0] = bx / f.screenW; g_hit[16][1] = by / f.screenH; g_hit[16][2] = bw / f.screenW; g_hit[16][3] = bh / f.screenH;
        if (hov && hov != g_osB.hoverRow && hov != last.cursor) native_olstat_hover(hov);
        g_osB.hoverRow = hov;
        if (hov && f.mouse && f.mouse->clicked) native_olstat_pick(hov);
    } else g_osB.hoverRow = 0;
}

// the map's MARKERS list (mapv3) : a page of rows -- your own markers (10, empty ones blank), the event markers, the party,
// the alliance ; a pin (gold placed / dim not) ; the row renamed shows what is typed. The client keeps the keys (left /
// right turn the page) ; the mouse hovers / picks a row.
namespace { Block g_mlB; unsigned g_mlMs = 0; }
void map_list_draw(const Frame& f) {
    const UiConfig& C = ui_config();
    g_mlAt[2] = 0.0f;
    if (!(C.nuHide & NU_MAIN) || !f.font || f.screenH <= 0.0f || f.screenW <= 0.0f) { g_mlB.vis = 0.0f; g_mlB.wasOpen = false; return; }
    const unsigned now = GetTickCount();
    float dt = g_mlMs ? (float)(now - g_mlMs) / 1000.0f : 0.0f; g_mlMs = now; if (dt > 0.1f) dt = 0.1f;
    const NativeMap& M0 = native_map();
    static NativeMap last;
    const bool up = M0.open && M0.fileId && M0.listOpen;
    if (up) last = M0;
    if (!block_ease(g_mlB, up, now, dt) || last.uiW <= 0) return;
    const Metrics k = metrics(f), kN = no_icons(k);
    const float S = k.S;
    RowSpec rows[10]; char lab[10][24]; int n = last.listN > 0 ? last.listN : 1, cur = 0;
    for (int i = 0; i < n; ++i) {
        RowSpec& R = rows[i]; R.icon = IC_NONE; R.sub = false; R.off = false;
        if (!last.listN) { R.label = gtr("No one", "Personne"); R.center = true; R.off = true; continue; }
        if (last.renameRow == i + 1) { sprintf(lab[i], "%s_", last.renameText); R.label = lab[i]; R.tint = 0xFFFFDA8Au; }
        else if (last.listName[i][0]) { R.label = last.listName[i]; }
        else { sprintf(lab[i], gtr("Marker %d", "Rep\xC3\xA8re %d"), i + 1); R.label = lab[i]; R.off = true; }
        R.extra = last.listPlaced[i] ? "\xE2\x97\x8F" : 0;     // a dot : placed on the map
        if (last.listPlaced[i]) R.tint = R.tint ? R.tint : (last.page == 2 ? 0xFF9CC8FFu : last.page == 3 ? 0xFFC8B0FFu : 0xFFFFE3A0u);
        if (last.listCursor == i + 1) cur = i + 1;
    }
    float bw = 0.0f, bh = 0.0f; block_size(f, kN, rows, n, bw, bh);
    const float tzH = k.tz * 0.92f, headH = snap(k.capH + k.gap);
    static const char* const TITLE_EN[4] = { "Markers", "Event Markers", "Party", "Alliance" };
    static const char* const TITLE_FR[4] = { "Rep\xC3\xA8res", "Rep\xC3\xA8res d'\xC3\xA9v\xC3\xA9nement", "Groupe", "Alliance" };
    const int pg = last.page >= 0 && last.page < 4 ? last.page : 0;
    const char* title = gtr(TITLE_EN[pg], TITLE_FR[pg]);
    char pgs[12]; sprintf(pgs, "%d / 4", pg + 1);
    {   const float need = snap(k.gutter + f.font->measure(title, tzH) + 14.0f * S + f.font->measure(pgs, tzH) + k.pad) + 2.0f * k.bi;
        if (need > bw) bw = need; }
    bw = keep_width(g_mlB, bw); bh = snap(bh + headH); g_mlB.inTop = headH;
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    float bx = snap((float)last.lx1 * sx - bw), by = snap((float)last.ly0 * sy);   // the client's place : its right edge ...
    if (g_m0At[2] > 0.0f) { bx = snap(g_m0At[0] - snap(3.0f * S) - bw); by = snap(g_m0At[1]); }   // ... or beside the map's menu (the client stacks it OVER map0)
    if (bx + bw > f.screenW - 4.0f) bx = snap(f.screenW - 4.0f - bw); if (bx < 4.0f) bx = 4.0f;
    if (by + bh > f.screenH - 4.0f) by = snap(f.screenH - 4.0f - bh); if (by < 4.0f) by = 4.0f;
    const int jm = menu_place(f, __LINE__, bx, by, bw, bh); g_frameJoin = jm;
    const float tO = ease_out(((float)(now - g_mlB.openMs) / 1000.0f) / 0.08f);
    by = snap(by + (1.0f - tO) * 4.0f * S);
    const float A = g_mlB.vis * tO * (last.listFocused || !M0.open ? 1.0f : 0.62f);
    if (A <= 0.0f) return;
    const int row = block_draw(f, kN, g_mlB, rows, n, cur, last.listFocused, bx, by, bw, bh, A, dt);
    g_mlAt[0] = bx; g_mlAt[1] = g_mlB.rowY0 + (float)((cur >= 1 ? cur : 1) - 1) * g_mlB.rowStep; g_mlAt[2] = M0.open ? 1.0f : 0.0f;
    const u32 dev = f.dev;
    const float hy = by + k.bi + k.pad, hc = snap(hy + (headH - k.gap) * 0.5f);
    rrect(dev, bx + k.bi + k.gutter, snap(hy + headH - k.gap * 0.5f - 1.0f), bw - 2.0f * k.bi - k.gutter - k.pad, 1.0f, 0.0f, with_alpha(0x30C8D6EAu, A), with_alpha(0x30C8D6EAu, A));
    Font* fo = f.font;
    fo->begin(dev);
    fo->draw_lc(dev, snap(bx + k.bi + k.gutter + k.capPadL * 0.5f), hc, title, tzH, with_alpha(0xFFE8D9B0u, A), with_alpha(0xC8000000u, A), k.ow);
    fo->draw_lc(dev, snap(bx + bw - k.bi - k.pad - fo->measure(pgs, tzH)), hc, pgs, tzH, with_alpha(0xFFC9D3E0u, A), with_alpha(0xC8000000u, A), k.ow);
    if (M0.open && last.listFocused && last.listN) {
        if (row >= 1 && row <= n && row != g_mlB.hoverRow && row != last.listCursor) native_map_list_hover(row);
        g_mlB.hoverRow = row;
        if (f.mouse && f.mouse->clicked && row >= 1 && row <= n) native_map_list_pick(row);
    } else g_mlB.hoverRow = 0;
}

// ======== the NAME PLATES over the characters (nameplate-re-2026-11-26) : what the client was about to draw (its own
// filters, colours, icons, distance size) -- projected with its own camera, drawn AioHUD's way : the name in the client's
// colour (brightened), the icons before it (Away / the linkshell pearl in its colour / Bazaar), the Master Level stars
// above. Under the widgets. While drawn, the client's are skipped (native_plates_drawn) ========
static void star5(u32 dev, float cx, float cy, float r, u32 col) {
    float xy[20];
    for (int i = 0; i < 10; ++i) { const float a = -1.5707963f + (float)i * 0.6283185f, rr = (i & 1) ? r * 0.45f : r; xy[2 * i] = cx + cosf(a) * rr; xy[2 * i + 1] = cy + sinf(a) * rr; }
    for (int i = 0; i < 10; ++i) { const int j = (i + 1) % 10; fill_tri(dev, cx, cy, xy[2 * i], xy[2 * i + 1], xy[2 * j], xy[2 * j + 1], col); }   // a fan from the centre (concave)
}
// the name plates' fonts (Windows' own faces, no install) : the config's choice (plFont) and the dev command's trial list
const PlateFont g_plateFonts[] = {
        { "Bahnschrift", 400 }, { "Bahnschrift SemiLight", 400 }, { "Bahnschrift", 600 }, { "Bahnschrift Condensed", 400 },
        { "Segoe UI", 400 }, { "Segoe UI Semibold", 600 }, { "Segoe UI Light", 300 }, { "Segoe UI Variable Display", 400 },
        { "Segoe UI Variable Display Semibold", 600 }, { "Leelawadee UI", 400 }, { "Nirmala UI", 400 }, { "Gadugi", 400 },
        { "Ebrima", 400 }, { "Yu Gothic UI", 400 }, { "Yu Gothic UI Semibold", 600 }, { "Malgun Gothic", 400 },
        { "Microsoft YaHei UI", 400 }, { "Microsoft JhengHei UI", 400 }, { "Calibri", 400 }, { "Candara", 400 },
        { "Corbel", 400 }, { "Trebuchet MS", 400 }, { "Franklin Gothic Medium", 400 }, { "Century Gothic", 400 },
        { "Tahoma", 400 }, { "Verdana", 400 }, { "Arial", 400 }, { "Lucida Sans Unicode", 400 }, { "Sitka Small", 400 },
        { "Georgia", 400 }, { "Palatino Linotype", 400 }, { "Constantia", 400 }, { "Cambria", 400 },
        // AioHUD's OWN (assets\fonts, SIL OFL) : on every PC -- appended, the saved indices stay
        { "Roboto", 400 }, { "Open Sans", 400 }, { "Inter", 400 }, { "Noto Sans", 400 }, { "Lato", 400 }, { "Montserrat", 400 },
        { "Source Sans 3", 400 }, { "Fira Sans", 400 }, { "Nunito", 400 }, { "Exo 2", 400 }, { "Merriweather", 400 }, { "Cinzel", 400 } };
int plate_font_count() { return (int)(sizeof(g_plateFonts) / sizeof(g_plateFonts[0])); }
// which faces THIS machine has (Gab 2026-11-27 : "la plupart des polices ne marchent pas" -- a face Windows lacks falls back
// silently to its default : the choice seemed to do nothing). Asked once (GDI), logged ; the selector skips the missing.
static int CALLBACK pf_found(const LOGFONTA*, const TEXTMETRICA*, DWORD, LPARAM lp) { *(bool*)lp = true; return 0; }
static bool plate_font_ok(int i) {
    static signed char have[64]; static bool done = false;   // rule10-ok: asked once ; a failed GetDC keeps every face (the list as before)
    if (!done) { done = true; HDC dc = GetDC(0); int n = 0; char miss[512]; int mo = 0; miss[0] = 0;   // rule10-ok: a failed GetDC marks every face present (the list as before), never none
        for (int q = 0; q < plate_font_count() && q < 64; ++q) { LOGFONTA lf; memset(&lf, 0, sizeof(lf)); lf.lfCharSet = DEFAULT_CHARSET; lstrcpynA(lf.lfFaceName, g_plateFonts[q].face, LF_FACESIZE);
            bool f2 = font_bundled(g_plateFonts[q].face); if (!f2 && dc) EnumFontFamiliesExA(dc, &lf, pf_found, (LPARAM)&f2, 0); have[q] = (!dc || f2) ? 1 : 0; if (have[q]) ++n;
            else if (mo < 480) mo += _snprintf(miss + mo, sizeof(miss) - mo, " '%s'", g_plateFonts[q].face); }
        if (dc) ReleaseDC(0, dc);
        windower::debug::log("PLATES fonts : %d of %d installed ; missing :%s", n, plate_font_count(), miss[0] ? miss : " none"); }
    return i >= 0 && i < plate_font_count() && i < 64 && have[i];
}
int plate_font_step(int cur, int d) {
    const int n = plate_font_count(); int i = cur;
    for (int k = 0; k < n; ++k) { i = ((i + (d < 0 ? -1 : 1)) % n + n) % n; if (plate_font_ok(i)) return i; }
    return cur;
}
const char* plate_font_label(int i) { static char b[64]; if (i < 0 || i >= plate_font_count()) i = 0; _snprintf(b, sizeof(b), "%s%s", g_plateFonts[i].face, g_plateFonts[i].w >= 600 && !strstr(g_plateFonts[i].face, "Semibold") ? " Bold" : ""); b[63] = 0; return b; }
static void plates_paint(const Frame& f, const NativePlates& P, bool depth) {
    if (!f.font || f.screenW <= 0.0f || f.screenH <= 0.0f) return;
    const u32 dev = f.dev; const float S = f.screenH / 1000.0f;
    // dev tuning (tune.txt) : pl.face (ui_font_face index, 0 = the default), pl.weight, pl.tz / pl.tzk (text size base / x distance),
    // pl.ic (icon size x text), pl.ow (outline px), pl.star (the ML stars' size), pl.stary (their height above the name)
    const int face = (int)TUNE("pl.face", 14.0f), weight = (int)TUNE("pl.weight", 400.0f);   // Bahnschrift 600 (the user, 2026-11-26)
    // dev : //aio platefont cycles a trial list of faces (Windows' own : no install needed), each in its usual weights
    const int NPF = plate_font_count(); const PlateFont* PF = g_plateFonts;
    unsigned pfMs = 0; int pfSel = native_plates_font_sel(pfMs); if (pfSel >= 0) pfSel %= NPF;
    const bool pfShow = pfSel >= 0; if (pfSel < 0) { pfSel = ui_config().plFont; if (pfSel < 0 || pfSel >= NPF) pfSel = 0; }   // the config's font (the dev command wins while used)
    if (!plate_font_ok(pfSel)) { const int alt = plate_font_step(pfSel, 1); if (plate_font_ok(alt)) pfSel = alt; }   // a face this machine lacks : the next one it has
    const int stl = ui_config().plStyle;   // Game UI -> the names' style : 1 bold, 2 italic, 4 CAPS
    int wIdx = (stl >> 8) & 7; if (!wIdx && (stl & 1)) wIdx = 4;   // the weight : the font's own, or ultra-thin .. bold
    static const int WGT[5] = { 0, 200, 300, 600, 700 };
    const int wt = wIdx > 0 && wIdx < 5 ? WGT[wIdx] : PF[pfSel].w;
    Font* fo = (f.fonts && pfSel >= 0) ? f.fonts->get(PF[pfSel].face, wt, (stl & 2) != 0)
             : (f.fonts && (face > 0 || weight > 0)) ? f.fonts->get(face > 0 ? ui_font_face(face) : 0, weight > 0 ? weight : 600) : f.font; if (!fo) fo = f.font;
    fo->ensure(dev);
    // A NEW font (the config's Font / Weight / Italic just changed) has no glyphs baked yet : measure() gives 0 and the
    // name, centred on a zero width, jumped to the side for a few frames (2026-11-27). Until it can measure, the plates
    // keep the last font that could -- one smooth switch instead of a jump.
    static Font* s_goodFont = nullptr;
    if (pfShow && (int)(GetTickCount() - pfMs) < 4000) {   // the face's name, a moment, top centre
        char lb[96]; _snprintf(lb, sizeof(lb), "%d / %d   %s  %d", pfSel + 1, NPF, PF[pfSel].face, PF[pfSel].w); lb[95] = 0;
        const float tzl = snap(22.0f * S), w = fo->measure(lb, tzl);
        rrect(dev, snap(f.screenW * 0.5f - w * 0.5f - 14.0f * S), snap(70.0f * S), snap(w + 28.0f * S), snap(tzl * 1.6f), 6.0f * S, 0xC0101418u, 0xC0101418u);
        fo->begin(dev); fo->draw_cc(dev, snap(f.screenW * 0.5f), snap(70.0f * S + tzl * 0.8f), lb, tzl, 0xFFFFFFFFu, 0xA0000000u, 1.0f * S); cs(dev);
    }
    const UiConfig& PC = ui_config();
    const float kTz = TUNE("pl.tz", 24.0f) * PC.plSize, kTmin = TUNE("pl.tmin", 9.0f) * PC.plSize, kIc = TUNE("pl.ic", 1.45f) * PC.plIcon, kOw = TUNE("pl.ow", 1.0f);   // text px at full size (x the client's distance factor), its floor
    // the Master Level stars as the client lays them : a big one centred above the name, two small ones well apart, a bit lower
    const float kSb = TUNE("pl.starbig", 0.95f) * PC.plStar, kSs = TUNE("pl.starsmall", 0.55f) * PC.plStar, kSx = TUNE("pl.starx", 1.0f) * PC.plStar * PC.plStarX, kSdy = TUNE("pl.stardy", 0.17f), kSy = TUNE("pl.stary", 1.0f) * PC.plStarY;
    const u32 ico = status_icons(dev);
    unsigned long long have = 0; const u32 pli = plate_icons(dev, have);
    auto pcell = [&](unsigned char g, float cx, float cy, float z, u32 col) -> bool {   // a glyph's HD icon, when it was redrawn
        const int c = (int)g - 0x8E; if (!pli || c < 0 || c >= 64 || !((have >> c) & 1)) return false;
        const float u0 = (float)(c % 8) * 0.125f, v0 = (float)(c / 8) * 0.125f;
        dTexQuadState(dev, pli, true, true); tquad(dev, snap(cx - z * 0.5f), snap(cy - z * 0.5f), z, z, u0, u0 + 0.125f, v0, v0 + 0.125f, col, col); dSetTex(dev, 0, 0); cs(dev);
        return true; };
    auto mul = [](const float* v, const float* M, float* o) { for (int c = 0; c < 4; ++c) o[c] = v[0] * M[c] + v[1] * M[4 + c] + v[2] * M[8 + c] + v[3] * M[12 + c]; };
    for (int i = 0; i < P.n; ++i) {
        const NativePlate& Q = P.p[i];
        float w[4] = { Q.pos[0], Q.pos[1], Q.pos[2], 1.0f }, a[4], c[4];
        mul(w, P.view, a); mul(a, P.proj, c);
        if (c[3] <= 0.01f) continue;
        float x = (c[0] / c[3] * 0.5f + 0.5f) * f.screenW, y = (0.5f - c[1] / c[3] * 0.5f) * f.screenH;
        if (P.both) y += (12.0f + 14.0f * (Q.size > 1.0f ? 1.0f : Q.size)) * S;   // comparison : ours just under the client's
        const float zDepth = c[2] / c[3];                               // its projected depth : the scene hides it as the client's
        if (x < -200.0f || x > f.screenW + 200.0f || y < -100.0f || y > f.screenH + 100.0f) continue;
        if (depth) dDepthBegin(dev, zDepth, 1.0f / c[3]);              // in the names pass : a wall / pillar in front hides it, pixel by pixel
        const float sz = Q.size > 1.0f ? 1.0f : (Q.size < 0.05f ? 0.05f : Q.size);
        const float A = 1.0f;                                           // full opacity at any distance (the user 2026-11-26 : no dimming far away)
        float tz = snap(kTz * S * sz); if (tz < kTmin * S) tz = snap(kTmin * S);
        if (PC.plStyle & 0x1000) tz = snap(kTmin * TUNE("pl.fixk", 1.2f) * S);   // FIXED : every name as thin as a far one (the user 2026-11-26)   // PROPORTIONAL to the client's distance factor, as its own text (2026-11-26)
        // the text : the leading glyph codes (>= 0x80) are the icons, then a space, then the name
        unsigned char icons[6]; int ni = 0; int k = 0;
        while (Q.text[k] >= 0x80 && ni < 6) icons[ni++] = Q.text[k++];
        while (Q.text[k] == ' ') ++k;
        char name[40]; int o = 0; for (; Q.text[k] && o < 39; ++k) if (Q.text[k] >= 0x20 && Q.text[k] < 0x7F) name[o++] = (char)((stl & 4) && Q.text[k] >= 'a' && Q.text[k] <= 'z' ? Q.text[k] - 32 : Q.text[k]); name[o] = 0;
        if (!name[0] && !ni) { if (depth) dDepthEnd(dev); continue; }
        // the client's colour : 0x80 = full on each channel (its palette, "menu    ncol") -> doubled
        auto full = [](u32 c, float al) { unsigned r = ((c >> 16) & 0xFF) * 2, g = ((c >> 8) & 0xFF) * 2, b = (c & 0xFF) * 2; if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
                                          return ((u32)(al * 255.0f) << 24) | (r << 16) | (g << 8) | b; };
        const u32 col = full(Q.colour, A), sh = with_alpha((u32)TUNE("pl.sha", 150.0f) << 24, A);   // a soft shadow, not a hard black stroke (readable, not loud)
        Font* fn = fo;
        float nw = name[0] ? fn->measure(name, tz) : 0.0f;
        if (name[0]) {
            if (nw > 0.0f) s_goodFont = fo;
            else {   // not baked at this size yet : draw it INVISIBLY once (glyphs bake on draw), meanwhile show the last good font
                fo->begin(dev); fo->draw_lc(dev, x, snap(y), name, tz, 0x00000000u, 0x00000000u, 0.0f); cs(dev);
                if (s_goodFont && s_goodFont != fo) { fn = s_goodFont; nw = fn->measure(name, tz); }
            }
        }
        const float is = snap(tz * kIc), gap = snap(3.0f * S);
        // the NAME centred over the character (the icons do not count : user 2026-11-26) ; the icons to its LEFT, their right
        // edge ONE capital W (pl.icgap, in W) before the name, the nearest first
        const float nameX = snap(x - nw * 0.5f), wGap = fn->measure("W", tz) * TUNE("pl.icgap", 1.0f) * ui_config().plGap;
        float lx = snap(nameX - wGap - (float)ni * is - (float)(ni > 0 ? ni - 1 : 0) * gap);
        // the pearl's tint : entity+0x1D4 is 0x00BBGGRR (Inertia, blue in the game, reads 86 5F 45 : checked against the
        // client's own pearl 2026-11-26) -> swapped to our 0xRRGGBB
        const u32 lsRgb = ((Q.tint & 0xFF) << 16) | (Q.tint & 0xFF00) | ((Q.tint >> 16) & 0xFF);
        for (int j = 0; j < ni; ++j) {                                   // the icons
            const float cx = lx + is * 0.5f, cy = y;
            const unsigned char g = icons[j];
            if (g != 0x92 && pcell(g, cx, cy, is, with_alpha(0xFFFFFFFFu, A))) {}   // its HD icon (the linkshell pearl : tinted, below)
            else if (g == 0x92 && pearl_hd_tex(dev, lsRgb)) {                // the pearl, HD, recoloured in the linkshell's colour (its sheen kept)
                dTexQuadState(dev, pearl_hd_tex(dev, lsRgb), true, true); tquad(dev, snap(cx - is * 0.5f), snap(cy - is * 0.5f), is, is, 0.0f, 1.0f, 0.0f, 1.0f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A)); dSetTex(dev, 0, 0); cs(dev);
            }
            else if (g == 0x90 && ico) {                                  // Away : the status icons' "three dots"
                dTexQuadState(dev, ico, true, true); tquad(dev, snap(cx - is * 0.5f), snap(cy - is * 0.5f), is, is, 0.0f, 0.25f, 0.25f, 0.5f, with_alpha(0xFFFFFFFFu, A), with_alpha(0xFFFFFFFFu, A)); dSetTex(dev, 0, 0); cs(dev);
            } else if (g == 0x92) {                                       // the linkshell pearl, in the linkshell's colour
                const u32 t = lsRgb; const float r = is * 0.38f;
                disc(dev, cx, cy, r + 1.4f * S, with_alpha(0xC0101010u, A)); disc(dev, cx, cy, r, with_alpha(0xFF000000u | t, A));
                disc(dev, cx - r * 0.35f, cy - r * 0.35f, r * 0.35f, with_alpha(0xB0FFFFFFu, A));
            } else if (g == 0x9C) {                                       // Bazaar : a gold coin
                const float r = is * 0.38f; disc(dev, cx, cy, r + 1.4f * S, with_alpha(0xC0302000u, A)); disc(dev, cx, cy, r, with_alpha(0xFFE8C04Au, A));
                ring_sector(dev, cx, cy, r * 0.55f, r * 0.72f, 0.0f, 6.2831853f, with_alpha(0xFFB08A20u, A));
            } else {                                                      // another icon (not drawn yet) : a small mark
                disc(dev, cx, cy, is * 0.22f, with_alpha(0xC0C8D6EAu, A));
            }
            lx += is + gap;
        }
        if (name[0]) { fn->begin(dev); fn->draw_lc(dev, nameX, snap(y), name, tz, col, sh, kOw * S); cs(dev); }
        if (Q.line2[0] == 0xD2) {                                        // Master Level : three gold stars above the name
            const float sy = snap(y - tz * kSy), big = tz * kSb, sm = tz * kSs, dx = tz * kSx, dy = tz * kSdy;
            const u32 wc = with_alpha(0xFFFFFFFFu, A);
            if (pcell(0xAD, x - dx, sy + dy, sm, wc)) { pcell(0xAD, x + dx, sy + dy, sm, wc); pcell(0xAD, x, sy, big, wc); }   // the HD gold star : small, small, then the big one over
            else { star5(dev, x - dx, sy + dy, sm * 0.42f, with_alpha(0xFFE8C04Au, A)); star5(dev, x + dx, sy + dy, sm * 0.42f, with_alpha(0xFFE8C04Au, A)); star5(dev, x, sy, big * 0.42f, with_alpha(0xFFFFD86Au, A)); }
        }
        if (depth) dDepthEnd(dev);
    }
}
// ---- the two callers : INSIDE the client's names pass (the model calls plates_pass, right after the scene, its depth
// still there : depth-tested, as the client's), else in the overlay (no depth : a fallback when the pass hook is out) ----
namespace { Frame g_plFrame; bool g_plFrameOk = false; unsigned g_plAllowMs = 0; }
static void plates_pass(unsigned dev, const NativePlates& P) {
    if (!g_plFrameOk || (int)(GetTickCount() - g_plAllowMs) > 250) return;   // the overlay said "plates allowed" this frame (HUD shown, no map)
    Frame f = g_plFrame; f.dev = dev;
    const u32 tok = dCreateSB(dev, D3DSBT_ALL);                         // the client's frame goes on after us : its state, back exactly
    plates_paint(f, P, true);
    dSetTex(dev, 0, 0);
    if (tok) { dApplySB(dev, tok); dDelSB(dev, tok); } else { shape_pre(dev); dStateForget(); }
    native_plates_drawn();
}
// the config's PREVIEW (Game UI -> Names over the characters) : sample plates in the stage, through the same painter --
// an identity camera, so a plate's position IS its spot in the stage (NDC). Near and far ones, the icons and the stars.
void plates_sample(const Frame& f, float sx, float sy, float sw, float sh) {
    static NativePlates P; memset(&P, 0, sizeof(P));
    for (int i = 0; i < 16; ++i) { P.view[i] = (i % 5 == 0) ? 1.0f : 0.0f; P.proj[i] = P.view[i]; }
    P.ok = P.wanted = P.camOk = true;
    struct S { float x, y, size; unsigned col, tint; unsigned char lead; bool ml; const char* name; };
    // FICTIONAL player names, 15 letters -- the longest the game accepts (never a real character : 2026-11-27)
    static const S SM[] = {
        { 0.50f, 0.30f, 1.00f, 0xC0808080u, 0x00865F45u, 0x92, true,  "Aldwynvaleskari" },    // you : the linkshell pearl (blue), the Master Level stars
        { 0.22f, 0.55f, 0.70f, 0xC0618080u, 0x0038FB38u, 0x92, false, "Morwenaelyssira" },    // a party member (cyan), a green linkshell
        { 0.78f, 0.55f, 0.70f, 0xC0808080u, 0, 0x9C, false, "Kestrelvanthorn" },              // a bazaar
        { 0.35f, 0.80f, 0.45f, 0xC0618061u, 0, 0, false, "Synergy Furnace" },        // an NPC, farther
        { 0.70f, 0.82f, 0.40f, 0xC0808061u, 0, 0, false, "Vampire Leech" },          // a monster, farther
    };
    P.n = (int)(sizeof(SM) / sizeof(SM[0]));
    for (int i = 0; i < P.n; ++i) {
        NativePlate& Q = P.p[i]; const S& s = SM[i];
        Q.pos[0] = ((sx + sw * s.x) / f.screenW) * 2.0f - 1.0f; Q.pos[1] = 1.0f - ((sy + sh * s.y) / f.screenH) * 2.0f; Q.pos[2] = 0.5f; Q.pos[3] = 1.0f;
        Q.size = s.size; Q.colour = s.col; Q.tint = s.tint;
        int k = 0; if (s.lead) { Q.text[k++] = s.lead; Q.text[k++] = ' '; }
        for (const char* c = s.name; *c && k < 60; ++c) Q.text[k++] = (unsigned char)*c; Q.text[k] = 0;
        if (s.ml) Q.line2[0] = 0xD2;
    }
    plates_paint(f, P, false);
}
void plates_draw(const Frame& f) {
    static bool reg = false; if (!reg) { reg = true; native_plates_set_drawer(&plates_pass); }
    g_plFrame = f; g_plFrame.mouse = 0; g_plFrameOk = true; g_plAllowMs = GetTickCount();
    const NativePlates& P = native_plates();
    if (!P.wanted || native_plates_in_pass()) return;                  // drawn in the names pass (or not ours)
    plates_paint(f, P, false);
    native_plates_drawn();
}

// the map's cartouche (the zone, its floor, your square) : drawn in the screens' pass, with the other boxes -- before the
// widgets the frame / text state is not set up yet (2026-11-26 : an empty broken box)
void map_screen_hud(const Frame& f) {
    const float A = g_mapA; if (A <= 0.0f || !f.font || g_mapLast.kind != 0) return;
    const NativeMap& last = g_mapLast; const UiConfig& C = ui_config(); const u32 dev = f.dev; Font* fo = f.font;
    const Metrics k = metrics(f); const float S = k.S; const u32 sh = with_alpha(0xE0000000u, A);
    const float sx = f.screenW / (float)last.uiW, sy = f.screenH / (float)last.uiH;
    // the cartouche, top left : the zone, its floor, your square
    {
        const char* zn = zone_name(last.zone); char fl[24] = ""; if (last.sub > 0) sprintf(fl, gtr("Floor %d", "Niveau %d"), last.sub + 1);
        const float tz = k.tz * 1.15f, pad = snap(7.0f * S) + k.bi;
        float w = fo->measure(zn && *zn ? zn : "?", tz); const float w2 = fo->measure(last.grid, k.tz) + (fl[0] ? fo->measure(fl, k.tz) + 14.0f * S : 0.0f); if (w2 > w) w = w2;
        const float bw = snap(w + 2.0f * pad), bh = snap(pad * 2.0f + k.capH * 1.9f);
        const float bx = snap(16.0f * sx), by = snap(48.0f * sy);   // the top left, under the top bar (Region Info's band)
        g_frameJoin = 0;                                   // its own box : no menu's join mask
        draw_themed_box(dev, f.skin, bx, by, bw, bh, C.muBox, A, S);
        fo->begin(dev);                                    // the text state (the box left its own)
        fo->draw_lc(dev, bx + pad, snap(by + pad + k.capH * 0.5f), zn && *zn ? zn : "?", tz, with_alpha(0xFFE8D9B0u, A), sh, k.ow);
        float lx = bx + pad; const float ly = snap(by + pad + k.capH * 1.45f);
        if (last.grid[0]) { fo->draw_lc(dev, lx, ly, last.grid, k.tz, with_alpha(0xFFFFDA8Au, A), sh, k.ow); lx += fo->measure(last.grid, k.tz) + 14.0f * S; }
        if (fl[0]) fo->draw_lc(dev, lx, ly, fl, k.tz, with_alpha(0xFF93A6BEu, A), sh, k.ow);
    }
}


// //aio uiaudit : last frame's boxes and every pair of DIFFERENT drawers overlapping by a third of the smaller one
void ui_audit_dump() {
    windower::debug::log("UIAUDIT %d box(es)", g_audPN);
    for (int i = 0; i < g_audPN; ++i) windower::debug::log("UIAUDIT box line %d at %d,%d %dx%d", g_audP[i].line, (int)g_audP[i].x, (int)g_audP[i].y, (int)g_audP[i].w, (int)g_audP[i].h);
    int bad = 0;
    for (int i = 0; i < g_audPN; ++i) for (int j = i + 1; j < g_audPN; ++j) {
        const AuditBox &a = g_audP[i], &b = g_audP[j];
        if (a.line == b.line) continue;
        const float ox = fminf(a.x + a.w, b.x + b.w) - fmaxf(a.x, b.x), oy = fminf(a.y + a.h, b.y + b.h) - fmaxf(a.y, b.y);
        if (ox <= 6.0f || oy <= 6.0f) continue;                       // glued borders touch : not an overlap
        const float area = ox * oy, smallA = fminf(a.w * a.h, b.w * b.h);
        if (area >= smallA * 0.33f) { ++bad; windower::debug::log("UIAUDIT OVERLAP line %d and line %d : %d pct of the smaller", a.line, b.line, (int)(100.0f * area / smallA)); }
    }
    windower::debug::log("UIAUDIT images %d", g_audImgP);
    windower::debug::log("UIAUDIT done : %d overlap(s)", bad);
}

// //aio lbldump : every label image drawn this session, written as <data>\lbldump\<sheet>_<id>.raw (u16 w, u16 h, BGRA)
void ui_label_dump() {
    char dir[MAX_PATH]; plugin_path(dir, sizeof(dir), "data\\lbldump"); CreateDirectoryA(dir, nullptr);
    int n = 0;
    for (int q = 0; q < g_lblSeenN; ++q) {
        const int sheet = g_lblSeen[q] >> 16, id = g_lblSeen[q] & 0xFFFF;
        const MenuLabel* M = menu_label(sheet == 1 ? "menu    windowps" : "menu    keytops3", (unsigned short)id);
        if (!M || M->w <= 0 || M->h <= 0) continue;
        char p[MAX_PATH]; _snprintf(p, sizeof(p), "%s\\%d_%d.raw", dir, sheet, id); p[MAX_PATH - 1] = 0;
        FILE* fp = fopen(p, "wb"); if (!fp) continue;
        const unsigned short w = (unsigned short)M->w, h = (unsigned short)M->h;
        fwrite(&w, 2, 1, fp); fwrite(&h, 2, 1, fp); fwrite(M->px, 4, (size_t)w * h, fp); fclose(fp); ++n;
    }
    windower::debug::log("LBLDUMP %d image(s) written to %s", n, dir);
}
} // namespace aio
