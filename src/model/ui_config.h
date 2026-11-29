// ui_config.h -- live, user-editable HUD settings (edited by the //aio config page, read by the
// widgets + Hud each frame). A process-wide singleton, like party(). Persisted by ui_config.cpp to
// data\config.txt and the named profiles in data\profiles\ (a profile is reloaded when its file changes on disk).
#pragma once

namespace aio {

// One movable HUD block. x/y = top-left in SCREEN FRACTION (0..1) when posSet ; else the block uses
// its default placement (party = layout anchor ; alliances = stacked above the party).
struct BoxLayout {
    bool  posSet = false;
    float x = 0.0f, y = 0.0f;
    float scale = 1.0f;        // size multiplier (font + geometry)
};

// ---- user-drawn ZONES (simplified model). A zone is a named RECTANGLE you draw by drag-and-drop in edit
// mode's "Rules: ON" screen (rubber-band), then move / resize / rename. Permissions (allow[ZPERM_*]) say which
// HUD box may sit on it -- a box is pushed OUT of any zone that forbids its type (all-false = fully forbidden).
// The party-SIZING reference lines (partyRef / allyRefY below) are a SEPARATE system, kept as-is. ----
enum { ZPERM_PARTY = 0, ZPERM_ALLIANCE, ZPERM_HUB, ZPERM_TARGET, ZPERM_COUNT };
struct GuideGroup {
    float x = 0.40f, y = 0.42f, w = 0.20f, h = 0.16f;   // top-left + size, screen fractions
    char  name[20] = { 0 };
    bool  allow[ZPERM_COUNT] = { false, false, false, false };
    int   role = 0;   // 0 = normal zone ; 1..6 = PARTY box for that member count (TOP sizes it) ; 7 = ALLIANCE 1, 8 = ALLIANCE 2
};
static const int GUIDE_GROUPS_MAX = 48;

// ---- per-element typography (global : applies to every box) ----
enum { TE_NAME = 0, TE_HP, TE_MP, TE_TP, TE_CAST, TE_BADGE, TE_DIST, TE_UI, TE_COST, TE_COUNT };
enum { TGT_NAME = 0, TGT_HP, TGT_TIMER, TGT_SPD, TGT_TH, TGT_RANGE, TGT_TE_COUNT };   // Target box text elements (name / HP% / debuff timer / speed% / TH level / distance labels+number)
enum { PLR_NAME = 0, PLR_LVL, PLR_GIL, PLR_SPEED, PLR_HP, PLR_MP, PLR_TP, PLR_CAST, PLR_TE_COUNT };   // Player Hub text elements (name / job-level / gil / speed / HP-MP-TP bar values / cast-spell name ; the emblem is an icon, sized separately)
enum { MM_TIME = 0, MM_DAY, MM_MOON, MM_REAL, MM_TE_COUNT };   // Minimap clock text elements (Vana'diel time / elemental day / moon %+New-Full / real-GMT)
enum { SC_TITLE = 0, SC_TIMER, SC_STEP, SC_PROP, SC_LIST, SC_TE_COUNT };   // Skillchains text elements (Title / Timer / Step / Property / WS list)
enum { TP_IDX = 0, TP_NAME, TP_TIMER, TP_LOOT, TP_TE_COUNT };   // Treasure Pool text elements (Index / Name / Timer / Lotter)
enum { HL_DIST = 0, HL_NAME, HL_PCT, HL_TARGET, HL_TE_COUNT };  // Hate List text elements (Distance / Name / HP% / Target)
enum { PW_LABEL = 0, PW_VALUE, PW_RATE, PW_TE_COUNT };          // PointWatch text elements (Label / Value / Rate)
enum { GRIM_CHARGE = 0, GRIM_TIMER, GRIM_TE_COUNT };           // Grimoire text elements (Charge count / Recast timer)
enum { BST_NAME = 0, BST_VALUE, BST_CHARGE, BST_MOVE, BST_TE_COUNT };   // BST box text elements (pet name / HP-TP-distance / Ready charges / moves)
enum { GEO_NAME = 0, GEO_VALUE, GEO_JA, GEO_TE_COUNT };   // GEO box text elements (bubble / aura / Entrust names ; HP-MP-times-distance ; job abilities)
enum { SMN_NAME = 0, SMN_VALUE, SMN_JA, SMN_PACT, SMN_TE_COUNT };   // SMN content text elements (avatar name ; HP-TP-MP-distance ; job abilities and recasts ; the pacts)
// Zone Tracker text elements. Header/Body are shared by every variant ; the four after them are the Limbus
// rows, split out so each can be sized/coloured on its own (the gauge caption, the currencies, the run line
// and the coffer-dot labels). The per-variant elements that follow are APPENDED (never reordered) : the saved
// "ztText<idx>=" lines are keyed by index, so an old config keeps pointing at the same element.
enum { ZT_HEADER = 0, ZT_BODY, ZT_LB_GAUGE, ZT_LB_CUR, ZT_LB_RUN, ZT_LB_CHIP,
       ZT_DY_TIMER, ZT_DY_KI,                              // Dynamis : run-timer caption / granule key-item names
       ZT_AB_TIMER, ZT_AB_LIGHT, ZT_AB_VAL,                // Abyssea : visitant timer / light labels / light values
       ZT_OM_OBJ, ZT_OM_COUNT, ZT_OM_ROW,                  // Omen    : floor objective / omen+bonus line / objective rows
       ZT_NY_FLOOR, ZT_NY_TIME, ZT_NY_OBJ, ZT_NY_RESTR, ZT_NY_STATS,   // Nyzul : floor / timer / objective / restriction / completed+rate+tokens
       ZT_SH_SEG, ZT_SH_FAM, ZT_SH_RES, ZT_SH_JOKE,        // Sheol   : segments / mob family / resistance values / Cruel Joke
       ZT_SO_GAL, ZT_SO_BOSS, ZT_SO_LINE,                  // Sortie  : gallimaufry / boss letters / coffer + item rows
       ZT_TE_COUNT };
enum { EP_TITLE = 0, EP_POP, EP_FROM, EP_COLL, EP_TE_COUNT };  // EmpyPop text elements (NM title / pop name / "from <mob>" / collectable)
enum { TM_HEADER = 0, TM_NAME, TM_TIMER, TM_TE_COUNT };        // Timers text elements (column titles / buff+recast name / MM:SS)
enum { DB_HEADER = 0, DB_NAME, DB_TIMER, DB_TE_COUNT };        // Debuffs module text elements (mob-name header / debuff name / timer)
enum { TMDISP_ICON = 0, TMDISP_NAME, TMDISP_BOTH };           // Timers column display : Icon / Name / Icon+Name
enum { TMSRC_MINE = 0, TMSRC_PLAYERS, TMSRC_TRUSTS, TMSRC_ALL };   // Timers Duration buff-source filter : mine / +players / +trusts / all
struct TextStyle {
    int   face    = 0;     // 0 = default (layout / global face) ; else index into the ui_font list
    float size    = 1.0f;  // multiplier on the element's base size
    float outline = 1.0f;  // multiplier on the element's outline width
    bool  bold    = false, italic = false, upper = false, colorOn = false;
    unsigned color = 0xFFFFFFFFu;   // tint used when colorOn (else the element keeps its own semantic colour)
};
const char* ui_text_elem_label(int e);   // "Name" / "HP" / ... / "Interface"

// The persisted "box appearance" bundle every non-Party module uses (Target/Player already inline the same fields).
// Defaults = follow the Party theme, solid. See ui/box_style.{h,cpp} for the shared draw + config-row helpers.
struct BoxStyle {
    int      on        = 1;      // draw the box chrome at all (0 = the content floats bare : no bg, no border)
    int      border    = 1;      // draw the FRAME edges + corners (0 = background only -> a borderless panel). Needs on.
    float    alpha     = 1.0f;   // chrome opacity (1 = solid ; user "Transparency" slider = 1 - alpha) -- used when alphaOwn
    int      alphaOwn  = 0;      // 0 = the PARTY box's opacity (skinBoxAlpha), the default (user 2026-11-17) ; 1 = `alpha`
                                 // (set by moving this box's Transparency slider)
    int      themeCopy = 1;      // 1 = follow the Party box theme (skinTheme/skinLum/skinHue) ; 0 = this box's own
    int      theme     = 0;      // own theme index (window_theme_index) when themeCopy = 0
    float    lum       = 0.0f;   // own luminosity  (-1 darker .. +1 lighter)
    unsigned hue       = 0;      // own custom hue  (0 = the theme's preset colour)
};
inline BoxStyle box_style_off() { BoxStyle b; b.on = 0; return b; }   // a box that starts WITHOUT chrome (the content floats)

struct UiConfig {
    // ---- Party / Alliance ----
    TextStyle text[2][TE_COUNT];   // per-element typography, per config group : [0]=Party, [1]=Alliance (Interface font = [0][TE_UI])
    int   partyShow = 1;       // master on/off : draw the main PARTY box (0 = hide the whole party module)
    int   skinTheme = 0;       // window-skin theme index (the Hud applies it -> all boxes)
    float skinLum   = 0.0f;    // box-theme luminosity : -1 = darker .. 0 = neutral .. +1 = lighter (procedural themes)
    float skinBoxAlpha = 1.0f; // PARTY/ALLIANCE box chrome OPACITY (1 = solid .. 0 = fully see-through) ; content stays opaque
    unsigned skinHue = 0;      // custom box-theme HUE (0 = use the theme's preset ; else this opaque colour tints the family)
    // ---- Alliance boxes : optionally their OWN theme (else follow the Party skinTheme). Same encoding as skinTheme. ----
    int   allyShow = 1;        // master on/off : draw the two ALLIANCE boxes (0 = hide alliance ; party can still show)
    int   allyThemeCopy = 1;   // 1 = alliance boxes follow the Party box theme ; 0 = their own theme below
    int   allyTheme    = 0;    // alliance box-theme index (family x hue, like skinTheme)
    float allyLum      = 0.0f; // alliance box-theme luminosity (procedural themes)
    float allyBoxAlpha = 1.0f; // alliance box chrome opacity (1 = solid .. 0 = see-through)
    unsigned allyHue   = 0;    // alliance custom box-theme hue (0 = theme preset)
    int   fontFace  = 0;       // 0 = layout default ; >0 = override every party/alliance text face
    float buffScale = 0.92f;   // buff-icon size as a FRACTION of the member row height (0.40 .. 1.00, capped at the row)
    int   buffMax   = 20;      // max buff icons shown per member (config choice) ; > 16 wraps to TWO rows of 16
    int   buffRows  = 2;       // buff strip : 1 or 2 rows ; 1 = one bigger (full-line-tall) row
    int   buffSide  = 0;       // the party buff strip's side : 0 Auto (where there is room), 1 Left, 2 Right (2026-11-27)
    // ---- buff strip ORDER : the display groups (buff_groups.h, BuffGroup) listed in the order they are drawn.
    // Position 0 is drawn FIRST = nearest the member's row = RIGHTMOST, because the strip fills right-to-left.
    // That also makes the Max Buffs cut deliberate : it drops the tail, i.e. whatever the user parked last.
    // Kept as a plain id list (not a rank per group) so reordering is a swap and the file stays readable.
    // BUFF_ORDER_N must equal BG_COUNT -- static_assert'd in party.cpp, where both headers are visible ; the
    // constant is duplicated here only to keep this header free of includes (it has none, deliberately).
    static const int BUFF_ORDER_N = 17;
    // The DEFAULT is not 0..N-1 : the last four groups were split out of Enhancing long after the enum was
    // written, and an enum value is a saved-file format (see BuffGroup), so they had to be APPENDED there
    // while reading beside their parent HERE. Enhancing, then its four children, then Abilities.
    unsigned char buffOrder[BUFF_ORDER_N] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 13, 14, 15, 16, 9, 10, 11, 12 };
    // Where a group came FROM, for the one job repair has that a permutation fix cannot do : a config saved
    // before a split lists neither child, and appending them at the end would park Enspells and Bar-spells
    // out past Other -- the far end of the strip -- for everyone who had ever opened the editor. A child is
    // inserted directly after its parent instead, which is where it would have been had it always existed.
    // 0xFF = no parent (append). Indexed by group id.
    static const unsigned char* buff_group_parent() {
        static const unsigned char P[BUFF_ORDER_N] = {
            0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
            8, 8, 8, 8   // Enspells, Bar-spells, Spikes, Stat boosts <- Enhancing
        };
        return P;
    }
    int buff_group_rank(int g) const {   // where this group sits in the strip ; unknown -> last
        for (int i = 0; i < BUFF_ORDER_N; ++i) if (buffOrder[i] == g) return i;
        return BUFF_ORDER_N - 1; }
    // Per-group VISIBILITY, one bit per BuffGroup (1 = hidden). A hidden group is dropped before the strip is
    // even measured, so it costs no width and no slot against Max Buffs -- hiding Debuffs really does buy you
    // room for the rest, which is the point. Its POSITION is kept : unhide and it returns to its own slot.
    unsigned buffGroupOff = 0;
    bool buff_group_hidden(int g) const { return (g >= 0 && g < BUFF_ORDER_N) && ((buffGroupOff >> g) & 1u) != 0; }
    void buff_group_toggle(int g) { if (g >= 0 && g < BUFF_ORDER_N) buffGroupOff ^= (1u << g); }
    // ---- order INSIDE a group. Only the PREFIX the user has actually arranged is stored : a list of status
    // ids, in display order, per group. Empty (the default) = use the built-in priority list in buff_groups.h.
    // Why a prefix and not a rank per status : a move is always a swap of two ADJACENT visible rows, and the
    // rows after the arranged ones are ordered by the game, not by us. To push a row up past one of those you
    // have to state where everything above it goes -- so the prefix materialises up to the row you touched,
    // and no further. Arranging the top three of Watch stores three ids, not 337.
    // The cap is what the UI lets you arrange, and it is deliberate : the groups where order is meaningful
    // (Stealth 3, Watch 5, Protection 6, Songs 23) fit whole, while Abilities (134) and Other (~250) do not
    // pretend to be hand-orderable to the end.
    // 224 covers the largest group there is except Other -- Abilities, at 200 named statuses once the families
    // the generator never sees (maneuvers, stratagems, finishing moves, the avatars' Favor...) are folded in.
    // Sized from the DATA, counted, and asserted in tests/t_buffgroups.cpp : the assert is what caught this very
    // number going from 142 to 200 the moment those families were classified, instead of the list silently
    // truncating in game.
    // Other stays out on purpose : it is the unclassified bin, and arranging it by hand is not a thing anyone does.
    static const int BUFF_PIN_MAX = 224;
    unsigned short buffPin[BUFF_ORDER_N][BUFF_PIN_MAX] = {};
    unsigned char  buffPinN[BUFF_ORDER_N] = {};
    // ---- hiding ONE buff, as opposed to a whole group. One bit per status id (640 of them, 80 bytes) : a set
    // is the honest shape here, because what is hidden has nothing to do with where it sits in the order, and
    // tying the two would mean losing an arrangement every time something is hidden.
    unsigned char buffStatusOff[80] = { 0 };
    bool buff_status_hidden(unsigned st) const { return st < 640u && (buffStatusOff[st >> 3] & (1u << (st & 7))) != 0; }
    void buff_status_toggle(unsigned st) { if (st < 640u) buffStatusOff[st >> 3] ^= (unsigned char)(1u << (st & 7)); }
    int buff_pin_rank(int g, unsigned status) const {   // position in this group's arranged prefix, or -1
        if (g < 0 || g >= BUFF_ORDER_N) return -1;
        for (int i = 0; i < buffPinN[g]; ++i) if (buffPin[g][i] == status) return i;
        return -1; }
    int   uiStyle   = 0;       // config-menu colour STYLE / family (Neon / Matte / Medieval / Heroic / Pastel ...)
    int   uiColor   = 0;       // colour index WITHIN the chosen style
    unsigned uiAccent = 0;     // custom config-menu accent (0 = use uiStyle/uiColor preset ; else derive the accent family from this opaque colour)
    int   hidePeekMode = 0;    // the HUD-hide key (End) : 0 = HOLD (hidden only while held) ; 1 = TOGGLE (press to hide, press again to show)
    float cursorScale = 1.0f;  // selection-cursor (hand) size multiplier (0.50 .. 2.00)
    int   cursorStyle = 0;     // the cursor's look : 0 = the hand, 1.. = assets/pointers.raw rows (cursor_style_name, party_gauges.cpp)
    // ---- Target module (its OWN box theme, independent of the party skinTheme) ----
    int   tgtShow    = 1;      // master on/off : draw the Target module at all (0 = never show the target box)
    int   tgtBox     = 1;      // 1 = draw the box chrome ; 0 = NO box (name/%/bar/buffs/timer float with a heavy outline)
    int   tgtBorder  = 1;      // the frame's EDGES + corners (0 = background only, like every other box's Border)
    float tgtBoxAlpha = 1.0f;  // box chrome OPACITY (1 = solid .. 0.1 = near-transparent) ; the content stays opaque
    // 2026-11-17 : the Alliance / Target / Player boxes follow the PARTY box's opacity (skinBoxAlpha) unless their own
    // slider was moved -- the same rule as BoxStyle::alphaOwn. Saved together as "alphaOwn=ally,tgt,plr".
    int   allyAlphaOwn = 0, tgtAlphaOwn = 0, plrAlphaOwn = 0;
    int   tgtThemeCopy = 0;    // 1 = the Target box FOLLOWS the party box theme (skinTheme/skinLum) ; 0 = its own below
    int   tgtTheme   = 0;      // Target box-theme index (family x hue, same encoding as skinTheme)
    float tgtLum     = 0.0f;   // Target box-theme luminosity (-1 darker .. +1 lighter ; procedural themes)
    unsigned tgtHue  = 0;      // Target custom box-theme HUE (0 = preset ; else opaque custom colour)
    float tgtScale   = 1.0f;   // Target box size multiplier (0.50 .. 2.00), on top of the layout scale
    int   tgtNameHostile = 1;  // colour the target NAME by hostility : red = claimed by another, orange = engaged/in combat
    int   tgtSpeed   = 1;      // show the target's movement SPEED % (green = slower, red = faster) in a detail row
    int   tgtSpeedIcon = 0;    // Speed display : 0 = text ("Spd +12%") / 1 = buff-atlas icon (cell 32) + value
    int   tgtTH      = 1;      // show the Treasure Hunter level applied to the target
    int   tgtThIcon  = 0;      // TH display : 0 = text ("TH9") / 1 = coffer icon + value
    int   tgtRange   = 1;      // show the DISTANCE gauge (range zones : Melee/WS/Magic/... on a mob, Trade/AoE/Cast on an ally)
    float tgtRangeH  = 1.0f;   // DISTANCE gauge height multiplier (like tgtBarH for the HP bar)
    int   tgtRangeMin = 0;     // Distance display : 0 = full gauge (zones + cursor) ; 1 = MINIMAL (just the number,
                               // coloured by the RANGE ZONE it falls in -- same band colours as the gauge : Melee/WS/Magic/Ranged/Enmity on a mob, Trade/AoE/Cast on an ally)
    int   tgtCast    = 1;      // show the target's ACTION bar (its live spell cast : name + filling bar) under the HP bar
    int   tgtCastDemo = 0;     // show a DEMO cast bar during normal play (placeholder for positioning ; live cast wins)
    int   tgtSub     = 1;      // show the SUB-TARGET (<st>) compact bar (name + mini HP) at the bottom while a sub-target cursor is up
    int   tgtSubPos  = 0;      // SUB-TARGET box placement relative to the main box : 0 Above-Right 1 Above-Left 2 Below-Right 3 Below-Left 4 Right 5 Left
    int   tgtDebuffs = 1;      // show the debuff icons row on the target box (0 = off)
    int   tgtBuffMax = 20;     // max debuff icons shown (1..20 ; the atlas layout wraps 10 per row/column)
    int   tgtBuffPos = 0;      // debuff row placement : 0 = inside (box grows) / 1 = below / 2 = above / 3 = left / 4 = right (1-4 = OUTSIDE the box)
    int   tgtTimers  = 1;      // show the countdown timer under each debuff icon (0 = icons only)
    TextStyle tgtText[TGT_TE_COUNT];   // per-element typography : [TGT_NAME] name, [TGT_HP] HP% number, [TGT_TIMER] debuff timer
    float tgtBarH    = 1.0f;   // HP bar HEIGHT multiplier
    float tgtBarW    = 1.0f;   // HP bar WIDTH as a fraction of the inner width (0.50 .. 1.00), centred
    float tgtIconSz  = 1.0f;   // debuff icon size multiplier
    float tgtDetailIconSz = 1.6f;   // Speed/TH detail-row ICON size multiplier (icon display mode only)
    bool  tgtPosSet  = false;  // Target box has a user-placed position (edit mode) ; else the layout.json default
    float tgtX = 0.0f, tgtY = 0.0f;   // top-left as a FRACTION of the screen when tgtPosSet
    int   tgtCenterH = 0, tgtCenterV = 0;   // LOCK the box centred on the screen H / V axis (widget re-centres each frame ; a drag releases it)
    // ---- Player Hub module (single box, like Target) : Phase 1 = identity + vitals + buffs ----
    int   plrShow    = 1;      // master on/off : draw the Player Hub at all (0 = never show the player box)
    int   plrBox     = 1;      // 1 = draw the box chrome ; 0 = no box
    int   plrBorder  = 1;      // the frame's EDGES + corners (0 = background only)
    float plrBoxAlpha = 1.0f;  // box chrome OPACITY (content stays opaque)
    int   plrThemeCopy = 1;    // 1 = the Player box FOLLOWS the party box theme (skinTheme/skinLum) ; 0 = its own below
    int   plrTheme   = 0;      // Player box-theme index (family x hue, same encoding as skinTheme)
    float plrLum     = 0.0f;   // Player box-theme luminosity (-1 darker .. +1 lighter ; procedural themes)
    unsigned plrHue  = 0;      // Player custom box-theme HUE (0 = preset ; else opaque custom colour)
    bool  plrPosSet  = false;  // Player Hub has a user-placed position (edit mode) ; else the layout.json default
    float plrX = 0.0f, plrY = 0.0f;   // top-left as a FRACTION of the screen when plrPosSet
    int   plrCenterH = 0, plrCenterV = 0;   // LOCK the box centred on the screen H / V axis (drag-to-centre snaps it)
    float plrScale   = 1.0f;   // Player Hub size multiplier (0.50 .. 2.00), on top of the layout scale
    int   plrEmblem  = 1;      // show the job emblem (independent on/off)
    int   plrName    = 1;      // show the player name (independent on/off)
    int   plrLvl     = 1;      // show the main/sub job & levels line (independent on/off)
    int   plrHp      = 1, plrMp = 1, plrTp = 1;   // show each vitals fiole
    int   plrGil     = 1;      // show the gil band (coin icon + amount)
    int   plrSpeed   = 1;      // show the movement-speed band (Speed icon + %)
    int   plrCast    = 1;      // show the player's ACTION bar (own Magic cast / job ability / WS : name + filling bar)
    int   plrCastDemo = 0;     // show a DEMO cast bar during normal play (placeholder for positioning ; live cast wins)
    int   plrEquip   = 1;      // show the equipment viewer (4x4 grid of the 16 equipped items)
    float plrEqCell  = 1.0f;   // equipment cell size multiplier (0.50 .. 2.00)
    int   plrEqThemeBorder = 1;// 1 = cell borders follow the box theme (proc hue / FFXI skin) ; 0 = custom colour below
    unsigned plrEqColor = 0xFF6699BBu;   // custom cell-border colour (used when plrEqThemeBorder == 0)
    int   plrEqCellBgCustom = 0;         // 1 = custom cell BACKGROUND colour (plrEqCellBg) ; 0 = the default dark
    unsigned plrEqCellBg = 0xE0121620u;  // custom equipment cell background (occupied top ; empty + bottom are derived shades)
    int   plrEqPlace = 0;      // equipment grid placement : 0 = in-box centre, 1 = in-box left, 2 = in-box right, 3 = docked LEFT (outside), 4 = docked RIGHT (outside)
    int   plrEquipDetach = 0;  // 0 = equipment lives INSIDE the Player Hub ; 1 = STANDALONE module (own position + size below, dragged in //aio edit)
    bool  plrEquipPosSet = false;  // standalone equipment has a user-placed position (edit mode) ; else a default spot
    float plrEquipX = 0.0f, plrEquipY = 0.0f;   // standalone grid top-left as a FRACTION of the screen when plrEquipPosSet
    float plrEquipScale = 1.0f;   // standalone equipment size multiplier (0.50 .. 2.00), independent of the Hub scale
    int   plrEqGilPlace = 0;   // STANDALONE gil position relative to the grid : 0 below, 1 above, 2 left, 3 right (docked always draws it below)
    BoxStyle plrEqBox;         // DETACHED equipment : shared box chrome (bg frame + border) behind the standalone grid.
                               // Defaults (on + border) = old configs keep the bare look until turned on ; DOCKED shares the Hub box, so this only applies when plrEquipDetach.

    // --- Minimap (phase 1) ---
    int   mmShow = 1;          // show the minimap
    int   mmClock = 1;         // Vana'diel clock header (time / elemental day / moon / real time) above the map
    int   mmClkTime = 1;       // clock : show the Vana'diel time
    int   mmClkDay  = 1;       // clock : show the elemental day (-> next)
    int   mmClkMoon = 1;       // clock : show the moon phase
    int   mmClkReal = 1;       // clock : show the real / GMT time row
    int   mmClockPos = 0;      // clock header placement vs the map : 0 Top, 1 Bottom, 2 Left, 3 Right
    float mmMapSize = 1.0f;    // map diameter multiplier, INDEPENDENT of the box/header scale (0.5 .. 1.6)
    float mmBezelW  = 1.0f;    // ROUND : brass/copper bezel ring WIDTH multiplier (0.5 .. 2.0)
    float mmCardSz  = 1.0f;    // ROUND : N/S/E/W cardinal-letter SIZE multiplier (0.5 .. 2.0)
    int   mmBezel   = 1;       // ROUND : 1 = draw the brass bezel + cardinals ; 0 = none (just the round map lens)
    float mmSqBorder = 1.0f;   // SQUARE : frame/border THICKNESS multiplier (0.5 .. 2.0)

    // --- Arcade "ULTRA COMBO" weaponskill popup ---
    int   wsShow    = 1;       // show the centre-screen popup on YOUR weaponskill
    float wsScale   = 1.0f;    // overall size multiplier (0.5 .. 2.5)
    float wsX       = 0.5f;    // horizontal centre (fraction of the screen)
    float wsY       = 0.36f;   // vertical centre (fraction of the screen)
    int   wsFont    = 0;       // font face index (ui_font_face ; the popup always renders heavy/bold)
    int   wsFx      = 1;       // impact effects (flash + shockwave ring + pulsing glow)
    unsigned wsNameCol = 0xFFFFA518u;   // WS-name colour
    unsigned wsDmgCol1 = 0xFFFFF024u;   // damage colour A (the flash cycles A<->B)
    unsigned wsDmgCol2 = 0xFFFF5A0Au;   // damage colour B
    // ---- GROW DIRECTION of each movable module box : which point of the box its stored X pins ----
    // 0 = the LEFT edge (the box grows RIGHTward), 1 = the CENTRE (both sides), 2 = the RIGHT edge (grows LEFTward).
    // The stored X of that box (scX, tpX, ... -- tmX AND tmRX for the Timers) IS that point, so changing a direction
    // must move the stored X with it (ui/box_grow.h, box_grow_set) or the box would jump. The defaults are the anchor
    // each box was hard-coded to before this setting existed : an update moves nothing. Asked for 2026-09-29 --
    // no automatic rule suits everyone (grow toward the middle covers the character, grow away from it slides a
    // left-hand Timers list at every new spell), so the player picks.
    enum GrowBox { GB_TP, GB_SC, GB_HL, GB_GRIM, GB_ZT, GB_PW, GB_EP, GB_TM, GB_DB, GB_AW, GB_BST, GB_GEO, GB_COUNT };   // APPEND only : grow= is positional
    static const int GB_PET = GB_BST;   // the Pet box grows as the BST box did (its slot of grow=) ; GB_GEO is left unused
    int   boxGrow[GB_COUNT] = { 1, 1, 1, 1, 1, 2, 2, 0, 0, 0, 1, 1 };
    // ---- Skillchains module : a box on your target's active skillchain (step / property / burst window) ----
    int   scShow  = 1;         // show the skillchains box
    float scScale = 1.0f;      // size multiplier (0.5 .. 2.0)
    float scX     = 0.78f;     // horizontal CENTRE (screen fraction) -> box grows symmetrically ; scY = its TOP
    float scY     = 0.06f;
    int   scTitle = 1;         // show the "Skillchains" title line
    int   scTimer = 1;         // show the Wait/Go!/Burst timer line
    int   scStep  = 1;         // show the "Step: N > <move>" line
    int   scProps = 1;         // show the "[property] (elements)" line
    int   scList  = 1;         // show the continuation WS list
    int   scTP    = 1;         // show the TP indicator line at the bottom (green >= 1000, dim otherwise)
    float scListGap = 1.0f;    // vertical spacing multiplier between each WS in the continuation list (0.6 .. 3.0)
    int   scNearby = 1;        // display scope : 1 = beyond your cursor target <t>, ALSO show your battle-target <bt>
    int   scReadyDelay = 40;   // tenths of a second a PET's move (BST Ready...) waits before its window opens (the box's
                               // "Go!"). Measured with //aio sclog, 2026-10-29 : a WS LANDING 3.64 / 3.86 / 4.09 / 4.14 /
                               // 4.19 s after Fluid Spread missed, 4.44 to 5.28 s (8 tries) chained -- the game's
                               // threshold is between 4.2 and 4.44 s ; a WS lands ~0.45 s after it is launched, so a
                               // 4.0 s "Go!" lands it past the threshold (every try at 4.0 chained). //aio scdelay sets it
                               //   (engaged, reticle off) then the newest LIVE chain on a nearby mob (party members'
                               //   SCs) ; 0 = STRICT, only your current cursor target <t>'s chain (nothing while you
                               //   target nothing / an ally, even if engaged)
    TextStyle scText[SC_TE_COUNT];   // per-element typography : [SC_TITLE] [SC_TIMER] [SC_STEP] [SC_PROP] [SC_LIST]
    // the CIRCLE style (the default, ui/sc_circle.h) : the resonance sphere + the moves that continue the chain beside it.
    // scScale is the sphere's size ; Title / Timer / Property / WS list text elements = its title, centre, the list's
    // skillchain names and move names ; scProps = the burst-element icons round it ; scStep is the Classic box's only.
    int   scStyle     = 0;      // 0 = Circle ; 1 = Classic (the text box)
    float scListScale = 1.0f;   // the list's size, apart from the sphere's : 0.5 .. 2.0
    int   scListPos   = 0;      // where the list sits : 0 under the sphere, 1 above, 2 left, 3 right
    float scListOff   = 0.0f;   // extra distance from the sphere to the list (design px, scaled with the sphere) : -200 .. 80 (< 0 : pulled in, over the sphere)
    int   scAnim      = 1;      // the animations at all (0 = a still sphere, the cheapest)
    int   scDistort   = 1;      // the scene bent behind it (one 512x512 screen copy a frame while a chain shows)
    float scParticles = 1.0f;   // particle density : 0 none .. 1 full
    float scReach     = 0.65f;  // how far the effects spread round the sphere : 0.3 .. 1.0
    int   scPreview   = 11;     // TRANSIENT (never saved) : the config / Help preview's sample -- -1 a lone move, else the SCP_* (11 = Fusion)
    int   scArcade = 1;         // the Circle : YOUR weaponskill bursts out of the sphere, arcade style (name + damage) -- the Arcade WS module stays on its own
    int   scMbFx = 1;           // the Circle : YOUR magic burst, in the colour of the element that burst (move + damage)
    // the Circle's HIT popup (your WS arcade / your magic burst) : its own settings, the Arcade WS module keeps its own
    int   scHitFx = 1;          // impact effects (flash, shockwaves, light spokes, the burst beam)
    float scHitScale = 1.0f;    // its text size (0.5 .. 2)
    float scHitNameY = 0.0f;    // the name / "MAGIC BURST" line : > 0 higher, < 0 lower (-80 .. 80, sphere units)
    float scHitDmgY = 0.0f;     // the damage line, the same way
    int   scMbLabel = 1;        // the "MAGIC BURST" line
    int   scMbName = 1;         // the burst's move name (under the damage)
    int   scHitPos = 0;         // where : 0 auto (the side the list leaves free), 1 above, 2 under, 3 left, 4 right
    float scHitX = 0.0f;        // the whole popup moved : > 0 right (-200 .. 200, sphere units)
    float scHitY = 0.0f;        // ... > 0 higher
    int   scHitStyle = 0;       // the text's look : 0 Versus, 1 Comic, 2 Impact, 3 Critical (fighting-game styles)
    int   scHitFont = 0;        // font face index (ui_font_face ; drawn heavy)
    unsigned scHitNameCol = 0xFFFFA518u;   // the WS name
    unsigned scHitDmgCol1 = 0xFFFFF024u;   // the WS damage flashes A <-> B (a burst's damage : its element's colour)
    unsigned scHitDmgCol2 = 0xFFFF5A0Au;
    int   scListCols = 0;       // the list's columns (Cards / Tree / Grouped) : 0 auto, 1 .. 4
    int   scListElem = 1;       // the element icons IN THE LIST (every style) : 0 off, to save room
    float scListIcon = 1.0f;     // the list's element icons (0.5 .. 2), every list style
    float scCardScale = 1.0f;    // the Cards style : card size / padding (0.6 .. 1.6) ; its text follows the Text section
    int   scWsScope = 0;        // which moves the continuation list scans : 0 your weapon (the WS usable now), 1 every weapon your main job wields
    int   scListStyle = 0;      // the list's shape : 0 rows (move | skillchain), 1 tree, 2 cards, 3 grouped by skillchain
    float scTitleOff  = 0.0f;   // the title moved up (> 0) or down (< 0, over the sphere if wanted) : -120 .. 80 design px
    BoxStyle scListBox = box_style_off();   // the list's frame (default : none -- a faint wash under it)
    // ---- Game UI : the CLIENT's own windows (model/native_ui.h). Everything off = the client untouched. ----
    int   nuHide   = 0;        // NativeUiBits mask : party, alliance, chat, help bar, MP-cost case parked off-screen
    int   nuMenuDx = 0;        // the client's MENUS (main menu, sub-menus, lists, panels) moved by this many screen px
    int   nuMenuDy = 0;
    // ---- Chat module : AioHUD's own log boxes (ui/hud_chat.cpp, model/chat_log.h). [0] = CHAT (talk, NPC, system),
    //      [1] = BATTLE (the combat log). Placed via //aio edit (X = left edge, Y = top), resized by the corner grip.
    int   chShow[2]  = { 0, 0 };           // off by default : most players keep the client's own log
    float chScale[2] = { 1.0f, 1.0f };     // overall size (text, tabs, padding) -- the wheel in //aio edit
    float chX[2]     = { 0.012f, 0.40f };  // LEFT edge (screen fraction)
    float chY[2]     = { 0.66f, 0.66f };   // TOP (screen fraction)
    int   chW[2]     = { 560, 460 };       // width in px at 1000-px-high screen, size 100 %
    int   chLines[2] = { 10, 10 };         // (legacy) text lines : only seeds chH the first time
    int   chH[2]     = { 0, 0 };           // HEIGHT in px at 1000-px-high screen, size 100 % (0 = not set yet : derived
                                           // once from chLines). The font no longer sizes the box : it decides how many lines fit.
    int   chStamp[2] = { 1, 1 };           // the time in front of each message (both boxes) : 0 off, 1 hh:mm, 2 hh:mm:ss
    int   chTab[2]   = { 0, 0 };           // the selected tab (kept across sessions)
    int   chBehave[2] = { 0, 0 };          // bits : 1 = fades when idle, 2 = collapses when idle (3 = both, each on its own delay)
    int   chIdle[2]   = { 8, 8 };          // seconds without a new line before it COLLAPSES
    int   chFadeIdle[2] = { 15, 15 };      // seconds without a new line before it FADES
    int   chFadeTo[2] = { 0, 0 };          // opacity kept when faded (percent, 0 = gone until something happens)
    int   chFoldLines[2] = { 5, 5 };       // lines kept when collapsed (the box shrinks to its header + these)
    int   chMaxLines[2]  = { 10, 10 };     // lines shown normally = the box's HEIGHT (0 = the fixed height chH instead)
    float chHeadScale[2] = { 1.0f, 1.0f }; // the header's size (band, icons, tab names, counts) : 0.6 .. 1.6
    int   chTabStyle[2]  = { 0, 0 };       // tabs : 0 = auto (icon + name when it fits), 1 = icon + name, 2 = icon, 3 = name
    int   chDensity[2] = { 0, 0 };         // 0 = compact, 1 = normal, 2 = airy : padding, header height, line spacing
    int   chFit[2]   = { 0, 0 };           // 0 = FIXED size (chMaxLines rows, always : old lines fade out instead) ; 1 = the box
                                           // grows / shrinks with its content
    int   chGrow[2]  = { -1, -1 };         // which edge stays put : 0 = the BOTTOM (grows upward), 1 = the TOP (grows downward).
                                           // chY IS that edge. -1 = a config from before : chY was the top, converted once.
    float chEdge[2][2] = { { 0, 0 }, { 0, 0 } };   // transient : the box's last top / bottom (screen fractions) -- the
                                                   // config flips chY between them when the grow side changes
    TextStyle chText[2];                   // typography per box
    BoxStyle  chBox[2];                    // chrome per box (frame / transparency / theme)
    BoxStyle  muBox;                       // Game UI : ONE theme for every native menu AioHUD redraws (action menu first)
    int       muLabel = 0;                 // their rows : 0 = text only, 1 = icon + text
    int       cardIcon = 1;                // the item cards : the item's icon left of its name, as the game's card (1) or none (0)
    // THE ITEM CARDS, four independent choices (a tester 2026-11-29 : "disposition / one pager - 2 pages - vanille / columns 1-2
    // / stat difference") + the icon and the header
    int       cardOrder  = 0;              // the stats : 0 = AioHUD's (by family, base stats first), 1 = the game's text, in its order
    int       cardPages  = 0;              // 0 = one page, 1 = two (the stats, then the augments / effects), 2 = the game's own pages
    int       cardCols   = 2;              // 1 or 2 columns (2 only where no name would be cut)
    int       cardHeader = 0;              // 0 = the balanced header (icon well, outlined Rare / Ex), 1 = the classic one
    int       cardDelta = 1;               // the item cards : beside each stat, what the candidate gains / loses against the worn piece
    int       eqStyle = 1;                 // the Equipment screen : 1 = the SHEET (one panel, the body), 0 = Classic (the client's layout)
    int       muFont  = 0;                 // their FONT (2026-11-28 : "pas d'option pour la police des menus") : ui_font_face index, 0 = the interface's
    int       muLang  = 0;                 // their language : 0 = the game's (the client's), 1 = English, 2 = French
    float     muScale = 1.0f;              // their size (every dimension, text included) : 0.6 .. 1.6
    int       muGrow  = 0;                 // a submenu taller than its menu grows : 0 = upward (bottoms level), 1 = downward
    int       muMainPos = 0;               // the MAIN menu (NU_MAIN) : 0 = where the game puts it (top right), 1 = top left
    int       plShow = 0;                  // the NAME PLATES over the characters drawn by AioHUD (0 = the game's)
    int       plFont = 0;                  // their font : an index into the UI's plate-font list (plate_font_count / _label)
    float     plSize = 1.0f, plIcon = 1.0f, plStar = 1.0f;   // their text / icons (pearl...) / Master Level stars : x 0.6 .. 1.6
    int       plStyle = 0;                 // the name : 2 italic, 4 CAPS ; bits 8.. the WEIGHT (0 the font's own, 1 ultra-thin, 2 thin,
                                           // 3 semi-bold, 4 bold) ; bit 1 (an older bold) = 4 ;
                                           // 0x1000 FIXED size : every name at the thin far-name size (no distance scaling)
    float     plGap = 1.0f, plStarY = 1.0f, plStarX = 1.0f;  // where : the icons' gap before the name (in capital W, 0 .. 3), the stars' height
                                                             // above it and their spread (x 0.5 .. 2)
    // transient (not saved) : each box's rect as screen fractions + its pending wheel, for the mouse callback
    // (clicks on a chat box never reach the game ; the wheel scrolls its history). Written every frame it draws.
    float chHit[2][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
    unsigned chAtColor = 0xFF9FE8CFu;      // the auto-translated words in the chat (bold, between green / red brackets)
    // the TALK channels' colours (2026-11-28, Gab : "pas le controle sur les couleurs ... nom x, message y") : the name AND
    // its message in ONE colour ; chColGame = 1 -> the colour the GAME gives the mode (its own Font Colors), else ours below,
    // one per channel in chat_log.h order (say, shout, yell, tell, party, LS1, LS2, unity, emote, assist)
    int      chColGame = 0;
    unsigned chChanCol[10] = { 0xFFE9EEF5u, 0xFFFFB46Eu, 0xFFFF8F6Bu, 0xFFF2A0DAu, 0xFF7FD3FFu,
                               0xFF98E38Au, 0xFFC8EE88u, 0xFFFFD66Eu, 0xFFC6B6F2u, 0xFFA9DCFFu };
    int   chDock = 2;                   // the GAME's input line : 0 = its own place, 1 = docked under the chat box,
                                           // 2 = INSIDE the chat box (the client's line hidden, its text drawn by AioHUD)
    int   chInputOk = -1;                  // transient : reading the client's input text works (1) / failed (0) / not tried (-1)
    float chDockRect[6] = { 0, 0, 0, 0, 0, 0 };   // transient : chat box x, y, w, h + backbuffer w, h (px) -- 0 = not drawn
    int   chWheel[2]  = { 0, 0 };
    // ---- Treasure Pool module : the lottery pool (coffer icon + idx / name / timer / lotter columns) ----
    int   tpShow  = 1;         // show the treasure-pool box
    float tpScale = 1.0f;      // size multiplier (0.5 .. 2.0)
    float tpX     = 0.72f;     // horizontal CENTRE (screen fraction) ; tpY = its TOP
    float tpY     = 0.30f;
    int   tpCount = 10;        // max items shown (1..10)
    int   tpIcon  = 1;         // show the coffer icon
    TextStyle tpText[TP_TE_COUNT];   // per-element typography : [TP_IDX] [TP_NAME] [TP_TIMER] [TP_LOOT]

    int   hlShow  = 1;         // show the hate-list box (mobs aggro'd on you / your party)
    float hlScale = 1.0f;      // size multiplier (0.5 .. 2.0)
    float hlX     = 0.22f;     // horizontal CENTRE (screen fraction) ; hlY = its TOP
    float hlY     = 0.32f;
    int   hlCount = 8;         // max mobs shown (1..20)
    int   hlDist  = 1;         // show the Distance column (left)
    int   hlTgt   = 1;         // show the Target column (who each mob is on, right)
    TextStyle hlText[HL_TE_COUNT];   // per-element typography : [HL_DIST] [HL_NAME] [HL_PCT] [HL_TARGET]

    // ---- Absorb-TP box (ui/hud_absorb.cpp) : who in the party cast Absorb-TP, what it drained, when ----
    int   awShow   = 1;        // show the Absorb-TP box (it only appears once someone has cast one)
    float awScale  = 1.0f;     // size multiplier (0.5 .. 2.0)
    float awX      = 0.30f;    // stored X : the point UiConfig::boxGrow[GB_AW] pins (left edge by default) ; awY = its TOP
    float awY      = 0.55f;
    int   awScreen = 90;       // ALERT after : seconds without a new Absorb-TP before that caster's row turns RED (10..600).
                               // Asked 2026-09-29 : a row that just vanished hid exactly the thing to notice -- someone
                               // who drained TP once and stopped. 90 by default : the spell's own recast is 60 s.
    int   awMemory = 900;      // seconds of casts the [count] remembers (60..3600) -- and how long a row stays at all
    int   awColors = 1;        // colour the TP by amount (white / green / yellow / orange / red ; blue = drained nothing)
    int   awCount  = 1;        // show how many Absorb-TP that caster landed in the memory window
    int   awTimer  = 1;        // show the time since their last one
    int   awStyle  = 0;        // 0 the DIAL (the last cast in the middle, the casters round it in rotation order), 1 the table (classic)
    int   awSide   = 0;        // the dial's casters : 0 both sides, 1 all left, 2 all right
    int   awFx     = 1;        // the dial : the absorb animation (matter drawn in, the shockwave closing)
    int   awDistort = 1;       // ... and the scene bent into the dial (DX8 render-target copy)
    int   awJobs   = 1;        // the animated list : each caster's job badge (0 none, 1 the job, 2 the initials)
    float awBadge  = 1.0f;     // ... its size (0.7 .. 1.6)
    int   awLayout = 0;        // ... the beacon (the last cast / the warning) : 0 on top, 1 at the bottom, 2 none
    float awText   = 1.0f;     // ... its text size (0.7 .. 1.6)
    float awOrb    = 1.0f;     // ... the beacon's orb size (0.6 .. 1.8)

    int   pwShow  = 1;         // show the PointWatch box (XP / CP / ML + Merits)
    float pwScale = 1.0f;      // size multiplier (0.5 .. 2.0)
    float pwX     = 0.015f;    // horizontal CENTRE (screen fraction) ; pwY = its TOP
    float pwY     = 0.04f;
    int   pwMode  = 0;         // progression stage : 0 = Auto (by level/ML), 1 = XP, 2 = CP, 3 = ML
    int   pwLayout = 0;        // content layout : 0 = vertical (rows stacked) ; 1 = horizontal (side by side)
    int   pwDisplay = 0;       // what to show per stat : 0 = both (text + bar) ; 1 = text only ; 2 = bar only
    int   pwRate  = 1;         // show the per-hour rate (X/h)
    TextStyle pwText[PW_TE_COUNT];   // per-element typography : [PW_LABEL] [PW_VALUE] [PW_RATE]

    int   grimShow  = 1;       // show the Scholar grimoire (only appears for a SCH main/sub)
    float grimScale = 1.0f;    // size multiplier (0.5 .. 2.0)
    float grimX     = 0.28f;   // horizontal CENTRE (screen fraction) ; grimY = its TOP
    float grimY     = 0.58f;
    int   grimArt   = 2;       // EDIT-preview art : 0 Light, 1 Dark, 2 Addendum White, 3 Addendum Black
    TextStyle grimText[GRIM_TE_COUNT];   // per-element typography : [GRIM_CHARGE] [GRIM_TIMER]

    // ---- Pet module : ONE box for the pet jobs, its content the main job's (BST, GEO ; SMN and PUP later), one place,
    //      one size, one frame (hud_pet.cpp ; docs/design/pet-module-spec.md). A file from before it (no pet= line)
    //      takes the BST box's place, size and frame (load_config_from) ----
    int   petShow    = 1;      // show the box (on a pet job only)
    float petScale   = 1.0f;   // size multiplier (0.5 .. 2.0)
    float petX       = 0.72f;  // horizontal CENTRE (screen fraction) ; petY = its TOP
    float petY       = 0.55f;
    int   petTab     = 0;      // the job tab of //aio config -> Pet (0 BST, 1 GEO, 2 SMN) : what the preview, and //aio edit on
                               // another job, show

    // ---- BST content of the Pet box : the pet, the Ready charges and moves (pet_bst.cpp ;
    //      docs/design/bst-module-spec.md) ----
    int   bstShow    = 1;      // show the box on a BST main
    float bstScale   = 1.0f;   // the BST box's own size, place and frame before the Pet module : read from an old file
    float bstX       = 0.72f;  // for the Pet box to take them (pet= absent), written back unchanged, used for nothing else
    float bstY       = 0.55f;
    int   bstOnlyPet = 1;      // only while a pet is out
    int   bstImage = 1, bstName = 1, bstHp = 1, bstTp = 1, bstDist = 1, bstCharges = 1, bstMoves = 1;   // each element on / off
    int   bstIcons = 1;        // a move's kind as the weapon / element icon (else a colour tick)
    int   bstDemo  = 0;        // EDIT / config preview : which jug pet the sample shows (bst_pets_gen.h index)
    int   bstArtMode = 0;      // with bstImage on : 0 the pet's art, 1 its correlation as text, 2 both (text under the art)
    float bstArtSz = 1.0f;     // the pet's art, x 0.5 .. 2 of its size (the player's ask, 2026-10-29)
    float bstPawSz = 1.0f;     // the Ready paws (and the ring dial), x 0.5 .. 2
    float bstEcoSz = 1.0f;     // the correlation's family icons, x 0.5 .. 2
    int   bstChargeStyle = 0;  // the Ready charges : 0 paws (the ring when the paw icon is missing), 1 the ring, 2 bars
    int   bstJa = 1;           // the BST job abilities' grid (Reward, Call Beast, Spur...) at the bottom of the box
    int   bstSc = 1;           // each Ready move's skillchain opening (Compression...) on its row
    int   bstLayout = 0;       // 0 side by side (the Ready dial beside the pet) ; 1 the pet on top of the box, no box round
                               // it ; 2 the pet on top of its numbered moves only (maquettes B / C, 2026-10-29)
    TextStyle bstText[BST_TE_COUNT];   // per-element typography : [BST_NAME] [BST_VALUE] [BST_CHARGE] [BST_MOVE]

    // ---- GEO content of the Pet box : the luopan's bubble, the Indi- aura, Entrust, MP and the job abilities
    //      (pet_geo.cpp ; docs/design/geo-module-spec.md) ----
    int   geoShow    = 1;      // show the box on a GEO main
    float geoScale   = 1.0f;   // the GEO box's own size and place before the Pet module : never used in game, so not
    float geoX       = 0.72f;  // taken by the Pet box ; read and written back unchanged, used for nothing
    float geoY       = 0.30f;
    int   geoOnlyLuopan = 0;   // only while a luopan is out (off : the aura, MP and abilities are worth seeing without one)
    int   geoBubble = 1, geoHp = 1, geoDist = 1, geoAura = 1, geoEntrust = 1, geoMp = 1, geoJa = 1;   // each element on / off
    float geoIconSz = 1.0f;    // the effect icons (and the luopan, the compass, the JA icons), x 0.5 .. 2
    int   geoCompass = 1;      // the Cardinal Chant compass round the luopan (pet-module-spec.md §3.1 bis)
    int   geoJaIcons = 1;      // the abilities' style before geoJaStyle (1 icons, 0 names) : read from an older file
    int   geoJaStyle = 0;      // the job abilities : 0 a row of icons that fill as their recast runs, 1 a grid of icon +
                               // name + recast, 2 a grid of name + recast
    int   geoLayout  = 0;      // 0 the compass on top of the box, with no box round it ; 1 the compass beside its text ;
                               // 2 the compass (or the bubble) alone, no box
    int   geoCardText = 1;     // the Cardinal Chant bonus as text (MAB +12 ...) under the compass
    int   geoTime     = 0;     // the luopan's time left estimated from its HP slope : off by default (it never settles
                               // while its HP keep going back up, the player 2026-10-29)
    TextStyle geoText[GEO_TE_COUNT];   // per-element typography : [GEO_NAME] [GEO_VALUE] [GEO_JA]

    // ---- SMN content of the Pet box : the avatar or spirit out, the Blood Pact recasts, the SMN job abilities, MP and
    //      the avatar's pacts (hud_smn.cpp ; docs/design/smn-module-spec.md) ----
    int   smnShow    = 1;      // show the box on a SMN main
    int   smnOnlyPet = 0;      // only while an avatar or a spirit is out (off : the recasts and MP are worth seeing without one)
    int   smnPortrait = 1, smnName = 1, smnHp = 1, smnTp = 1, smnDist = 1;   // the pet : its picture, name, HP ring, TP arc, distance
    int   smnBp = 1, smnJa = 1, smnMp = 1, smnPacts = 1;                     // Rage / Ward, the job abilities, MP, the pacts
    float smnIconSz = 1.0f;    // the portrait and the ability icons, x 0.5 .. 2
    int   smnLayout  = 0;      // 0 the portrait on top of the box, with no box round it ; 1 the portrait beside its text, in the box
    int   smnDemo    = 0;      // EDIT / config preview : which avatar or spirit the sample shows (smn_avatars_gen.h index)
    TextStyle smnText[SMN_TE_COUNT];   // per-element typography : [SMN_NAME] [SMN_VALUE] [SMN_JA] [SMN_PACT]

    int   ztShow    = 1;       // show the Zone Tracker (only appears in a Dynamis / Abyssea zone)
    float ztScale   = 1.0f;    // size multiplier (0.5 .. 2.0)
    float ztX       = 0.145f;  // horizontal CENTRE (screen fraction) ; ztY = its TOP
    float ztY       = 0.33f;
    int   ztVariant = 1;       // EDIT-preview zone : 0 Dynamis, 1 Abyssea, 2 Omen, 3 Nyzul, 4 Sheol, 5 Limbus, 6 Sortie
    int   ztHeader  = 1;       // show the box TITLE row (Dynamis / Abyssea / Omen / Nyzul Isle / Sheol X)
    // Every variant's rows are individually hideable and its bars/icons individually sizeable. Every toggle
    // defaults to 1 and every size factor to 1.00, so an old config (missing keys) renders exactly as before.
    int   ztDyTimer   = 1;     // Dynamis : show the run-timer bar
    int   ztDyKi      = 1;     // Dynamis : show the 5 granule key-item rows
    float ztDyBarW    = 1.00f; // Dynamis : run-timer bar width, fraction of the content width (0.40 .. 1.00)
    float ztDyBarH    = 1.00f; // Dynamis : run-timer bar height multiplier (0.50 .. 2.50)
    float ztDyDot     = 1.00f; // Dynamis : key-item dot size multiplier (0.50 .. 2.50)
    int   ztAbTimer   = 1;     // Abyssea : show the visitant-timer bar
    int   ztAbLights  = 1;     // Abyssea : show the seven light columns
    float ztAbBarW    = 1.00f; // Abyssea : visitant bar width, fraction of the content width (0.40 .. 1.00)
    float ztAbBarH    = 1.00f; // Abyssea : visitant bar height multiplier (0.50 .. 2.50)
    float ztAbLightW  = 1.00f; // Abyssea : light-column bar WIDTH multiplier (0.50 .. 3.00)
    float ztAbLightH  = 1.00f; // Abyssea : light-column bar HEIGHT multiplier (0.50 .. 2.50)
    int   ztOmObj     = 1;     // Omen : show the floor objective line
    int   ztOmCount   = 1;     // Omen : show the "Omens: N   Bonus M:SS" line
    int   ztOmRows    = 1;     // Omen : show the numbered objective rows
    int   ztNyFloor   = 1;     // Nyzul : show the Floor line
    int   ztNyTime    = 1;     // Nyzul : show the floor Time line
    int   ztNyObj     = 1;     // Nyzul : show the Objective line
    int   ztNyRestr   = 1;     // Nyzul : show the Restriction line (only drawn when the floor has one)
    int   ztNyComp    = 1;     // Nyzul : show the Completed (floors cleared) line
    int   ztNyRate    = 1;     // Nyzul : show the Reward Rate line
    int   ztNyTok     = 1;     // Nyzul : show the Tokens estimate line
    int   ztShFam     = 1;     // Sheol : show the target's family name above the resistance block
    float ztShIcon    = 1.00f; // Sheol : weapon damage-type ICON size multiplier (0.50 .. 2.50)
    float ztShDot     = 1.00f; // Sheol : element colour-puck size multiplier (0.50 .. 2.50)
    int   ztSheolSeg  = 1;     // Sheol : show the segment counter
    int   ztSheolRes  = 1;     // Sheol : show the target's resistances (weapons / elements)
    int   ztSheolJoke = 1;     // Sheol : show the Cruel Joke vulnerability line
    int   ztLbName    = 1;     // Limbus : show the "<Area>  .  Lv <N>" identity row
    float ztLbBarW    = 1.00f; // Limbus : gauge width, as a fraction of the box content width (0.40 .. 1.00)
    float ztLbBarH    = 1.00f; // Limbus : gauge height multiplier (0.50 .. 2.50)
    int   ztLbFloor   = 1;     // Limbus : show "<Quad> #<floor>" ON the progress gauge (else the gauge shows % only)
    int   ztLbCur     = 1;     // Limbus : show the Temenos / Apollyon unit totals
    int   ztLbRun     = 1;     // Limbus : show "Run +N  .  N runs left"
    int   ztLbChips   = 1;     // Limbus : show the four quadrant coffer dots + their labels
    int   ztSoGal     = 1;     // Sortie : show the gallimaufry earned this run (+ the banked total)
    int   ztSoBoss    = 1;     // Sortie : show the eight boss letters (A-D upstairs, E-H basement : down / shard in hand / not yet)
    int   ztSoCof     = 1;     // Sortie : show the coffers opened (upstairs / basement) and the mid NMs
    int   ztSoNav     = 1;     // Sortie : the wing's NM (distance / direction / down) and, in the basement, its bitzer
    int   ztSoTrack   = 0;     // Sortie : AUTO Widescan track of the wing's NM, SENT by the aioupdate addon (it reads this
                               // off the ztsortie= line). OFF by default : it is the one thing in AioHud that asks the
                               // server for something -- one track per wing entered, the cadence measured in the recordings.
    int   ztSoLoot    = 1;     // Sortie : show the items obtained this run
    TextStyle ztText[ZT_TE_COUNT];   // per-element typography : [ZT_HEADER] [ZT_BODY] then the Limbus rows
    // ---- EmpyPop module : the pop items / key items needed to spawn an Abyssea empyrean NM ----
    int   epShow  = 0;         // show the EmpyPop box. OFF by default : a niche tracker only useful while
                               // farming ONE specific NM -- unlike ztShow, nothing auto-hides it per zone.
    float epScale = 1.0f;      // size multiplier (0.5 .. 2.0)
    float epX     = 0.80f;     // horizontal RIGHT edge (screen fraction) ; the box grows LEFTward from it as content
                               // widens, so the top-right corner stays put. epY = its TOP (grows down).
    float epY     = 0.25f;
    int   epColl  = 1;         // show the collectable counter row (23 of the 28 NMs have one)
    // tracked NM : the nms_gen.h KEY ("arch dynamis lord" -- spaces are real), NOT an index. NMS[] is sorted by
    // key, so an index would silently re-point at a different NM the day the generated table gains an entry.
    // WRITTEN AS AN ELEMENT LIST, and it has to be. MEASURED 2026-09-12 on this toolchain (MSVC, /std:c++17) :
    // `char s[32] = "briareus";` as a default member initialiser is applied to a LOCAL object and DROPPED on an
    // object of STATIC storage duration -- `static const UiConfig d{}` came out with s = "" while every other
    // default was right. reset_ui_config() built its reference exactly that way, so "Reset all settings" has
    // been clearing the tracked NM instead of restoring it. The element list survives both (probe kept in the
    // session notes: struct A = "..." -> static empty ; struct B = {'b','r',...} -> static correct).
    char  epTrack[32] = { 'b','r','i','a','r','e','u','s', 0 };
    TextStyle epText[EP_TE_COUNT];   // per-element typography : [EP_TITLE] [EP_POP] [EP_FROM] [EP_COLL]
    // ---- Timers module : self buff timers (exact durations from 0x063 type-9 ; same buff-icon atlas as Player/Party) ----
    int   tmShow  = 1;         // show the buff-timers box
    float tmScale = 1.0f;      // size multiplier (0.5 .. 2.0)
    float tmX     = 0.86f;     // horizontal LEFT edge (screen fraction) ; tmY = its TOP
    float tmY     = 0.30f;
    int   tmMax   = 16;        // max timers shown
    int   tmTitle = 1;         // show the column titles (Duration / Recast)
    // ---- ROW ORDER, one setting per column, because the two columns do not have the same axes. ----
    // DURATION rows carry a PERSON (Row::order bands them: you, then buffs you cast on allies grouped by ally,
    // then buffs a player put on you grouped by that player, then trusts). RECAST rows are all yours, so a
    // person mode there would be inert -- its second mode is alphabetical instead, which is a real choice.
    // 0 is the behaviour that shipped, in both, so an existing config sees nothing change.
    int   tmSortDur = 0;       // Duration : 0 = person then soonest ; 1 = soonest first, everyone mixed (trusts still last)
    int   tmSortRec = 0;       // Recast   : 0 = soonest first ; 1 = by name (A->Z)
    BoxStyle tmBox;            // box appearance (frame / transparency / theme) -- shared bundle
    int   tmMerged = 1;        // 1 = Duration + Recast fused in ONE box (side by side) ; 0 = two independent boxes
    float tmRX    = 0.86f;     // Recast box position when SEPARATE (tmX/tmY = the Duration / fused box)
    float tmRY    = 0.44f;
    int   tmDurMode = TMDISP_ICON;   // Duration column display : icon / name / both
    int   tmRecMode = TMDISP_NAME;   // Recast   column display : name (default — the addon icon set isn't the real menu
                                     //            icons, so text reads cleaner) / icon / both
    float tmIconScale = 1.0f;        // Duration buff-icon size multiplier (0.5 .. 2.0 ; also grows the row height)
    float tmRowGap    = 1.0f;        // vertical row-spacing multiplier between each timer line (0.6 .. 3.0)
    int   tmOthers  = 1;             // Duration : 1 = show ALL buff-timer entries (incl. dual-box / others') ; 0 = only the
                                     //            LOCAL player's own buffs (cross-checked vs the memory buff list)
                                     //            LEGACY : superseded by tmBuffSrc (kept for old-config migration on load)
    int   tmBuffSrc = 3;             // Duration buff-SOURCE filter (your own always shown) : 0 = mine only,
                                     //   1 = mine + other players, 2 = mine + trusts, 3 = all. Trust vs player by name DB.
    int   tmSpAlert = 1;             // 1 = SP-ability buffs (both SP1/SP2, all jobs) blink HARD in their last minute
                                     //   (Soul Voice -> Nitro window, etc.) ; 0 = off
    int   tmMine    = 1;             // Duration : show BUFFS YOU cast on OTHER players (person name + ESTIMATED timer,
                                     //            base duration from tb_buff_gen -- no server timer exists for allies)
    int   tmMarks = 0;               // 1 = draw the small //aio out number left of each monitored row. OFF by default
                                     // (2026-09-29) : it read as clutter beside the spells, and //aio out takes a name
                                     // ("Aeryn Haste"), "alerts" or "list" (which prints the numbers in the chat) anyway.
    int   tmFocusWarn = 60;          // FOCUS alerts : a "Hidden + focus" buff surfaces (red) when its remaining time drops
                                     //   below this many SECONDS (also fires immediately when it drops / is dispelled). 10..300.
    int   tmFocusHold = 60;          // FOCUS alerts : once a "Hidden + focus" buff is LOST, the red "OUT" row holds this many
                                     //   SECONDS then clears if not re-cast (a "Follow + focus" alert instead stays permanently). 5..300.
    TextStyle tmText[TM_TE_COUNT];   // Timers typography : [TM_HEADER] column titles  [TM_BODY] names + MM:SS
    // ---- DEBUFFS module : the target's debuffs DETACHED from the Target box into a Timers-style list (mob-name
    //      header + rows of icon / name / timer). Fed by party().target_debuffs (same data + colours + ??? logic
    //      as the in-box icons ; nothing new in the model). dbShow is the "independent" toggle : when ON, the
    //      Target box drops its debuff icons and this module draws them instead. ----
    int   dbShow  = 0;         // 0 = debuffs stay IN the Target box (tgtDebuffs) ; 1 = detached into this module
    float dbScale = 1.0f;      // size multiplier (0.5 .. 2.0)
    float dbX     = 0.80f;     // horizontal LEFT edge (screen fraction) ; dbY = its TOP
    float dbY     = 0.42f;
    int   dbMax   = 20;        // max debuff rows shown (1 .. 32)
    int   dbHeader = 1;        // show the mob-name header row
    int   dbDisp  = TMDISP_BOTH;     // row display : icon / name / icon+name (reuses the Timers TMDISP_ enum)
    float dbIconScale = 1.0f;        // debuff-icon size multiplier (0.5 .. 2.0 ; also grows the row height)
    float dbRowGap    = 1.0f;        // vertical row-spacing multiplier (0.6 .. 3.0)
    BoxStyle dbBox;                  // box appearance (frame / transparency / theme) -- shared bundle
    TextStyle dbText[DB_TE_COUNT];   // Debuffs typography : [DB_HEADER] mob name  [DB_NAME] debuff name  [DB_TIMER] timer
    // ---- Timers "track per job" : DISABLED entries (BLACKLIST ; empty = track everything, the default). Per
    //      job id 1..23, a list of keys. A key is a buff STATUS id (< TM_KEY_RECAST) OR TM_KEY_RECAST+recast_id
    //      (a cooldown). One checklist entry toggled OFF stores BOTH its keys. hud_timers hides a buff/recast
    //      whose key is present for the current main job. See job_track_gen.h for the per-job entry lists. ----
    static const unsigned TM_KEY_RECAST = 2000;   // recast keys start here ; buff-status keys are below it
    static const unsigned TM_KEY_ALLY   = 0x4000; // ALLIES-scope buff key = TM_KEY_ALLY | status (self-scope buff = raw status ; recasts are self only)
    static const unsigned TM_KEY_FOCUS  = 0x8000; // FOCUS key = TM_KEY_FOCUS | status : a critical buff (Haste/Refresh/Phalanx/Flurry...) -> keep a RED "missing" row on an ally who loses it until you re-cast
    static const int TM_TRACK_MAX = 512;          // max disabled keys per job (~ entries x2 ; full spellbooks are large)
    // the whole key scheme relies on the buff-status band (runtime-gated < 1024) staying BELOW the recast band, so a
    // status key can never collide with a TM_KEY_RECAST+recast key. If a buff status id >= 2000 is ever added this breaks.
    static_assert(1024 <= TM_KEY_RECAST, "buff status band must stay below the recast band (else tmBuffOff key collision)");
    // RETIRED 2026-09-12 : the PER-JOB track list -- tmTrackOff[24][512], tmTrackOffN[24], tmPreset, and the
    // accessors tm_track_off / tm_track_set. The Timers filter became JOB-AGNOSTIC (tmBuffOff, just below: one
    // state per buff family, shared by every job, and the Job-Ability rows go through it too), and this table
    // was left behind. MEASURED before removing it: tm_track_off had NO reader anywhere in the program, and
    // tm_track_set had exactly ONE caller -- the RDM seeding preset. So that preset was writing 40 hidden/focus
    // flags into a table nobody read: it has done nothing since the filter changed, which is why deleting it
    // changes nothing anyone can see. What it did cost was real: 24 KB of this struct, written into every
    // profile file, compared field by field on every "modified" check, and cleared on every load.
    // `tmTrkOff<job>=` and `tmPreset=` are SWALLOWED on load (ui_config.cpp) so existing profiles still load;
    // they simply stop being written. If a default filter is ever wanted again it belongs in tmBuffOff -- but
    // note that one is global, so a default chosen for one job reaches every job.
    // ---- Timers BUFF-FAMILY filter : JOB-AGNOSTIC (one state per buff STATUS, shared across every job, per profile).
    //      This is the family-organised filter (see BUFF_FAM in job_track_gen.h) : a buff is HIDDEN if its status key
    //      is present, FOCUSED if TM_KEY_FOCUS|status is. Job Abilities go through THIS filter too (tm_config.cpp
    //      writes every row, JA rows included, via tm_buff_set) -- the per-job list it used to name is retired ; this covers the
    //      cross-job buffs a support can put on ANYONE (Protect/Shell/Haste/Bar/Songs/Rolls/Geo...). Keyed by status
    //      only (no ALLY / RECAST band -> a raw status < 1024, or TM_KEY_FOCUS|status). ----
    unsigned short tmBuffOff[TM_TRACK_MAX];
    unsigned short tmBuffOffN = 0;
    bool tm_buff_off(unsigned key) const {
        if (!key) return false;
        for (int i = 0; i < tmBuffOffN; ++i) if (tmBuffOff[i] == key) return true;
        return false;
    }
    void tm_buff_set(unsigned key, bool off) {
        if (!key) return;
        int idx = -1; for (int i = 0; i < tmBuffOffN; ++i) if (tmBuffOff[i] == key) { idx = i; break; }
        if (off) { if (idx < 0 && tmBuffOffN < TM_TRACK_MAX) tmBuffOff[tmBuffOffN++] = (unsigned short)key; }
        else if (idx >= 0) tmBuffOff[idx] = tmBuffOff[--tmBuffOffN];
    }
    // ---- Favourite colours : a personal palette the user builds inside the colour picker. GLOBAL (one list, every
    //      picker) and STICKY : saved with the active config, NOT wiped by loading a profile that omits it. ----
    static const int FAV_COLOR_MAX = 15;
    unsigned favColors[FAV_COLOR_MAX] = { 0 };
    int      favColorN = 0;
    bool fav_color_add(unsigned col) {                       // add (deduped by RGB) ; when full, FIFO-drop the oldest. true if changed.
        col |= 0xFF000000u;
        for (int i = 0; i < favColorN; ++i) if ((favColors[i] & 0x00FFFFFFu) == (col & 0x00FFFFFFu)) return false;
        if (favColorN < FAV_COLOR_MAX) { favColors[favColorN++] = col; return true; }
        for (int i = 1; i < FAV_COLOR_MAX; ++i) favColors[i - 1] = favColors[i];
        favColors[FAV_COLOR_MAX - 1] = col; return true;
    }
    void fav_color_remove(int idx) {
        if (idx < 0 || idx >= favColorN) return;
        for (int i = idx + 1; i < favColorN; ++i) favColors[i - 1] = favColors[i];
        --favColorN;
    }
    // Per-module box appearance (shared bundle ; Target/Player inline their own). Default = follow Party theme.
    BoxStyle petBox;                    // the Pet box (BST / GEO content) ; bstBox / geoBox below : read and written back only
    BoxStyle scBox, tpBox, hlBox, pwBox, ztBox, mmBox, epBox, awBox, bstBox, geoBox;   // geoBox = the GEO box   // bstBox = the BST box   // awBox = the Absorb-TP box   // mmBox = the Minimap CLOCK box (day / moon header), not the map
    TextStyle mmText[MM_TE_COUNT];   // clock per-element typography : [MM_TIME] time, [MM_DAY] day, [MM_MOON] moon, [MM_REAL] real/GMT
    bool  mmPosSet = false;    // user-placed position (edit mode) ; else the layout default
    float mmX = 0.0f, mmY = 0.0f;   // top-left as a screen fraction when mmPosSet
    float mmAW = 0.0f, mmAH = 0.0f; // the box SIZE (px) when it was placed : the smart anchor re-lays it around the edge it hangs from (0 = placed before it existed)
    float mmScale = 1.0f;      // minimap size multiplier (0.50 .. 2.00 ; wheel resize in edit mode)
    float mmZoom  = 2.0f;      // minimap zoom (player-centred ; 1.0 = whole map fits, higher = zoomed in)
    int   mmShape = 0;         // 0 = square, 1 = round (circular clip)
    int   mmFrame = 1;         // frame : 0 = none, 1 = follow the party/alliance box theme, 2 = custom colour
    unsigned mmFrameColor = 0xFF6699BBu;   // custom frame colour (mmFrame == 2)
    float mmBgAlpha = 0.0f;    // backdrop opacity behind the map (0 = fully transparent, the game shows through)
    float mmMarkerScale = 1.0f;// entity/player marker size multiplier (0.5 .. 2.0)
    int   mmPC = 1, mmNPC = 1, mmMob = 1;  // per-type entity marker visibility
    int   mmTgtLine = 1;               // draw a line from you to your current target on the map (FFXIDB "target-line")
    unsigned mmTgtLineCol = 0xFFFF6A6Au;   // target-line colour
    int   mmRing = 0;                  // show a range ring (pull / aggro distance) centred on you
    float mmRingR = 20.0f;             // range-ring radius in game distance (yalms ; 3 .. 50)
    unsigned mmRingCol = 0xFF66E0FFu;  // range-ring colour
    // the native compass's pieces (it is anchored to the log window : the chat park takes it off screen)
    int   mmScan = 1;                  // the Wide Scan TRACKED target : a pulsing mark (on the lens rim when off-map) + its line
    unsigned mmScanCol = 0xFF5AB4FFu;  // its colour
    int   mmGrid = 1;                  // the map grid square you stand in, "(F-10)", under the map
    // LAYOUT : 0 Classic (the stacked clock header, mmClockPos) ; 1 Compact (the "Sentinel" look) -- the clock and the
    // map info become two thin one-line BANDS, each placed above or below the map, the box no wider than the map
    int   mmLayout = 0;
    int   mmClkBand = 0;               // Compact : the clock band 0 above the map, 1 below
    int   mmInfoBand = 2;              // Compact : the info band (map square | zoom | distances) 0 off, 1 above, 2 below
    int   mmInfoDist = 1;              // info band : the distance to your target and to the Wide Scan track
    int   mmMarkStyle = 1;             // entity markers : 0 Classic (dots + arrows), 1 Icons (the gold-framed atlas, a silhouette per kind)
    int   mmDayDial = 1;               // the Dial's day subdial : 0 the enamel globe (coloured quarters), 1 the icons' carousel
    // the Dial's MODULES around the compass (Day dial = Disc ; the user 2026-11-25) : the hour and the grid square share the
    // top and the bottom (0 : the hour on top, the square below ; 1 : the reverse) ; the moon and the day's element each
    // take one of the four corners or a side, never the same one -- slot 0 NW, 1 W, 2 SW, 3 SE, 4 E, 5 NE ; the square adds
    // 7 / 8 : the left / right side's LOWER place (1 / 4 are then the upper ones) ; the round folds them onto its sides
    int   mmPodHP = 0;
    int   mmPodDay = 3;
    int   mmPodMoon = 2;
    int   mmPodSky = 5;                // the DAY / NIGHT module : its slot (the same six), 6 = off
    int   mmPodWx = 4;                 // the WEATHER module (two wheels), independent of the day / night : its slot, 6 = off
    int   mmSkyShow = 1;               // the day / night module on / off (its place kept while off)
    int   mmWxShow = 1;                // the weather module on / off (its place kept while off)
    int   mmGem = 0;                   // the Dial's gem (a zone without a map) : 0 ruby, 1 sapphire, 2 emerald, 3 topaz, 4 amethyst, 5 diamond
    // transient (not saved) : minimap rect as screen fractions + pending wheel, so the mouse callback can
    // zoom the map when the cursor is over it (outside edit mode). Written by the Minimap widget each frame.
    float mmHitX = 0.0f, mmHitY = 0.0f, mmHitW = 0.0f, mmHitH = 0.0f;
    float mmBoxX = 0.0f, mmBoxY = 0.0f, mmBoxW = 0.0f, mmBoxH = 0.0f;   // transient : the whole minimap box, screen px (the dev option sweep crops on it)
    float mmPpy = 0.0f;        // transient : screen pixels per yalm this frame (the markers' level of detail runs on it)
    int   mmWheel = 0;
    bool  mmVisible = false;
    bool  mmPreview = false;   // transient : the config live-preview is driving the minimap's position this frame
    int   plrBuffs   = 1;      // show the buff tray
    int   plrBuffMax = 24;     // max buff icons shown (1..32)
    float plrBarH    = 1.0f;   // fiole HEIGHT multiplier
    float plrBarW    = 1.0f;   // fiole WIDTH as a fraction of the inner width (0.50 .. 1.00)
    float plrBarGap  = 1.0f;   // spacing between the HP/MP/TP fioles (multiplier ; 0 = touching)
    float plrIconSz  = 1.0f;   // buff icon size multiplier
    float plrEmblemSz = 1.0f;  // job emblem size multiplier (icon ; the name/level text is sized via plrText[])
    TextStyle plrText[PLR_TE_COUNT];   // per-element typography : [PLR_NAME] name, [PLR_LVL] job/level line (Font/Size/Outline/Style/Colour)
    // ---- PER-BOX settings : index 0 = party, 1 = alliance 1, 2 = alliance 2 (independent) ----
    float barHeight[3] = { 1.0f, 1.0f, 1.0f };   // HP/MP/TP gauge HEIGHT scale, per box
    float barWidth[3]  = { 1.0f, 1.0f, 1.0f };   // HP/MP/TP gauge WIDTH scale, per box
    float badgeScale[3] = { 1.0f, 1.0f, 1.0f };  // job-badge box SIZE scale, per box (0.50 .. 2.00)
    int   gaugeStyle[3] = { 0, 0, 0 };           // gauge look, per box (0 Vial, 1 Bars, 2 Segments, 3 Minimal, 4 Sphere, 5 Ring, 6 Crystal, 7 Text)
    int   jobBadge[3]  = { 2, 2, 2 };            // job badge, per box (0 = off, 1 = main only, 2 = main + sub)
    bool  cast[3]      = { true, true, true };   // show the casting-spell line, per box
    bool  dist[3]   = { true, true, true };   // show the distance number, per box (0 = party, 1 = ally 1, 2 = ally 2)
    // Distance-zone colours (opaque ; the draw fades them). CLOSE = < ~10' (in range of everything),
    // NORMAL = 10'..20.8' (standard cast range), FAR = >= 20.8' (out of cast range -> also dims the row).
    unsigned distColClose  = 0xFF8FC6FF;   // blue   : comfortably in range
    unsigned distColNormal = 0xFFE7C95A;   // yellow : marginal (still casts)
    unsigned distColFar    = 0xFFE76C6C;   // red    : out of cast range
    BoxLayout box[3];          // 0 = party (+cost), 1 = alliance 1, 2 = alliance 2 (independent)
    bool  border[3] = { true, true, true };   // per-box window-skin border/chrome on/off (0=party, 1=alliance1, 2=alliance2)
    bool  borderCost = true;   // the floating Cost MP / Next box border/chrome on/off (independent of the party box)
    bool  animHP = true;       // HP gauges : critical-low blink animation on/off
    bool  animTP = true;       // TP gauges : WS-ready (>= 1000) pulse animation on/off
    bool  editLayout = false;  // layout edit mode : boxes draggable / resizable on the live game
    int   wheel = 0;           // pending wheel steps (mouse slot -> consumed by the hovered box in edit mode)
    // reference LINE per native-party size : the party box grows UP to this Y (fraction of screen height)
    // so the game's native party window is covered. The native top differs by member count, so there is
    // ONE line per count : [i] = (i+1) players. -1 = unset (no grow for that count).
    float partyRef[6] = { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f };
    float partyBottomY = -1.0f;   // line 0 : the BOTTOM of the native party window -- a VISUAL reference only
                                  // (documents where the native party ends). -1 = unset.
    float partyRefX[2] = { -1.0f, -1.0f };   // two VERTICAL reference markers : the LEFT [0] and RIGHT [1] edges of
                                             // the native party window (fraction of screen WIDTH). -1 = unset.
    // four FIXED horizontal markers for the native ALLIANCE windows (their size does NOT vary with member
    // count) : [0] = alliance 1 TOP, [1] = alliance 1 BOTTOM, [2] = alliance 2 TOP, [3] = alliance 2 BOTTOM.
    float allyRefY[4] = { -1.0f, -1.0f, -1.0f, -1.0f };
    // ---- user-drawn zones ----
    GuideGroup guideGroup[GUIDE_GROUPS_MAX];
    int        guideGroupCount = 0;
    float      zonePanelX = -1.0f, zonePanelY = -1.0f;   // draggable Zones panel top-left (fraction ; -1 = default top-right)
    // ---- Global ----
    int   lang = 0;            // config UI language : 0 = English, 1 = French (toggle in the config header)
    int   cfgAdv = 0;          // the config's depth : 0 SIMPLE (the essentials of each module), 1 ADVANCED (every setting) ;
                               // a preference of the config itself -- not a profile's, kept across a reset (as lang)
    // the CONFIG WINDOW's own preferences (Interface page, 2026-11-27) -- like cfgAdv : the config's, not a profile's
    // (kept across a reset and a profile load), outside persist_eq (they never mark a profile modified)
    float cfgScale = 1.0f;     // the config's size : 0.8 .. 1.4 (every kit part and its text)
    int   cfgBg = 0;           // the ground behind the config : 0 opaque, 1 dark (the game faintly behind), 2 see-through
    int   cfgReopen = 1;       // 1 : the config reopens on the page it was closed on (across a reload too) ; 0 : on the first
    int   cfgLastTab = 0, cfgLastSec = 0;   // that page (written as the config moves)
    char  updSeen[16] = "";
    int   edLock = 0;          // Edit Layout : the LOCKED boxes, one bit per EDITBOX id (a locked box cannot be moved) -- 2026-11-27    // the newest version the Update tab has shown -> "New since your last visit" (2026-11-27)
    // The in-game safety harness (model/selftest.h). OFF by default and shipped that way: it costs a pass
    // over the registered checks every 30 s, which is nothing, but a watcher nobody armed writing files
    // into someone's plugins folder is not a default anyone asked for. `//aio selftest on` arms it, and it
    // persists -- the bugs worth catching this way are the ones that appear an hour into a session.
    int   selfTest = 0;
    // Which status-icon sheet the WHOLE HUD draws (party buffs, player, target, timers, debuffs -- they all
    // read the one atlas). Empty or "Auto" = the built-in precedence in ui/buff_atlas.cpp ; otherwise the NAME
    // of a pack from icon_pack_scan() (model/icon_dat.h). A name, not an index: XIPivot folders come and go,
    // and an index would quietly re-point at a different pack the day one is added or removed. A name that no
    // longer matches anything falls back to Auto, which always draws something.
    char  iconPack[48] = "";
};

UiConfig& ui_config();         // the singleton

// ---- P3 : guide ZONES = the rectangle each group forms from its rules (H rules -> top/bottom, V rules ->
// left/right ; a missing axis spans the whole screen). Permissions (allow[ZPERM_*]) say which box may sit on
// a zone (stored and edited ; nothing enforces them since the push-out was removed). ----
int  guide_zones(float sw, float sh, float* x, float* y, float* w, float* h, int* group, int cap);   // -> count

// modifier-key state (fed by the plugin's keyboard hook -> reliable in the render thread, unlike
// GetAsyncKeyState). Used for edit-mode axis-lock : Shift = horizontal only, Ctrl = vertical only.
void edit_set_modifiers(bool shift, bool ctrl, bool alt);
bool edit_shift();
bool edit_ctrl();
bool edit_alt();   // Alt held during an edit-mode drag = FREE placement (ignore box-vs-box + keep-out zones)

// persistence : skinTheme / fontFace / per-box position+scale are saved to disk and restored.
void load_ui_config();         // called once at startup
void save_ui_config();         // call after a change (stepper / edit-mode exit / reset)
void reset_ui_config();        // restore ALL defaults (theme/font/boxes) + save  (general Default)
void reset_boxes();            // restore only box positions + sizes + save  (edit-mode Default)

// ---- profiles : snapshot the WHOLE UiConfig under a name (files aiohud_profiles\<name>.txt, same
// key=value format as the live config). Saving more modules later just means more keys in UiConfig --
// profiles serialize all of it, no per-module work here. ----
int         profile_count();
const char* profile_name(int idx);                 // 0-based ; "" if out of range
void        profile_refresh();                     // rescan the folder (Profile tab open / after save/delete)
bool        profile_save(const char* name);        // write the CURRENT config under <name> (create or overwrite)
bool        profile_load(const char* name);        // load <name> into the live config (+ persist as current)
bool        profile_delete(const char* name);
bool        profile_exists(const char* name);
bool        profile_copy(const char* src, const char* dst);            // a new profile, a copy of <src> (false if <dst> exists)
int         profile_read_text(const char* name, char* out, int cap);  // the file's text ; -1 if unreadable / larger than cap
bool        profile_write_text(const char* name, const char* text, int len);   // a NEW profile from text (never overwrites)
bool        profile_mtime_text(const char* name, char* out, int cap);  // its last write, "dd/mm hh:mm" local
void        profile_mark_clean();                  // snapshot the current config as "saved" (call on load/save)
bool        profile_dirty();                       // true if the live config differs from that snapshot -> unsaved changes
bool        ui_config_persist_eq(const UiConfig& a, const UiConfig& b);   // do these two agree on every PERSISTED field? (the profile_dirty comparator, exposed for the offline round-trip test -- see the .cpp for why profile_dirty itself cannot serve as that oracle)
// MULTI-CLIENT : re-apply the active profile when ANOTHER client on the same Windower saves it (all clients share
// data\profiles\). Throttled to one file-attribute read per second ; refuses to reload while this client has unsaved
// changes, so it can never discard work in progress. Call once per frame.
void        profile_sync_poll();
// the LAST loaded/saved profile is remembered on disk and auto-applied at startup, so a relaunch
// comes back on the same profile (set automatically by profile_load / profile_save).
void        set_active_profile(const char* name);
const char* active_profile_name();                 // "" if none
// character-bound profiles : "Name Main/Sub" default name + auto-load on Name/Main/Sub match (else this character's last).
bool        profile_default_name(char* out, int cap);   // "Name Main/Sub" for the live character (false if not readable)
void        record_char_profile(const char* prof);      // remember that the current character (manually) loaded/saved `prof`
void        profile_autoload_tick();                    // call each frame : auto-switch profile on login / job change
// A bulk config load (startup, profile load, reset) replaces every box scale + position at once. The HUD
// must ADOPT those as the new baseline instead of treating them as a live resize (which would re-anchor
// the boxes and falsely mark the profile "modified"). Set on any such load ; consumed once by the HUD.
void        request_scale_baseline_reset();
bool        take_scale_baseline_reset();           // returns + clears the flag

// selectable font faces for the Font control (index 0 = "Default" = keep the layout font).
int         ui_font_count();
const char* ui_font_label(int idx);   // display label
const char* ui_font_face(int idx);    // GDI face name ("" for Default)
bool ui_font_bundled_file(const char* face);   // one AioHUD ships (assets\fonts)
bool ui_font_installed(int i);   // is that face on THIS machine (0, the default, always)
int  ui_font_step(int cur, int d);  // the next INSTALLED face from cur (d = +1 / -1) : every Font selector

} // namespace aio
