// t_chat.cpp -- the Chat module's model : the client's control bytes decoded into printable text + colour codes,
// the channel of each Windower mode, and the text-thread ring -> history path (model/chat_log.h).
#include "check.h"
#include "model/chat_log.h"
#include <cstring>

using namespace aio;

namespace {
char          T[8][CHAT_TEXT];
unsigned short C[8][CHAT_TEXT];
int           L[8];
int dec(const char* s) { memset(T, 0, sizeof(T)); memset(C, 0, sizeof(C)); memset(L, 0, sizeof(L)); return chat_decode(s, T, C, L, 8); }
}  // namespace

void test_chat() {
    SECTION("chat : plain text passes through, one line, no colour codes");
    CHECK_EQ(dec("PlayerName1 : Hello there."), 1);
    CHECK_STR(T[0], "PlayerName1 : Hello there.");
    CHECK_EQ(L[0], 26); CHECK_EQ(C[0][0], 0);

    SECTION("chat : 0x1E n colours the following chars ; 0x1E 0x01 goes back to the line's colour");
    CHECK_EQ(dec("You obtain \x1E\x02Riftcinder\x1E\x01."), 1);
    CHECK_STR(T[0], "You obtain Riftcinder.");
    CHECK_EQ(C[0][0], 0); CHECK_EQ(C[0][11], 0x102); CHECK_EQ(C[0][20], 0x102); CHECK_EQ(C[0][21], 0);

    SECTION("chat : 0x1F n = the colour of chat mode n, kept as the code (the box asks the client's tables)");
    CHECK_EQ(dec("\x1F\x0D" "abc"), 1);
    CHECK_STR(T[0], "abc"); CHECK_EQ(C[0][0], 0x20D);

    SECTION("chat : 7F markers take the client's own lengths (FUN_05469997) -- 7F '4' = 3 bytes, 7F '8' = 4, unknown = the 7F alone");
    CHECK_EQ(dec("a\x7F" "4xyb"), 1); CHECK_STR(T[0], "ayb");
    CHECK_EQ(dec("a\x7F" "8xyzb"), 1); CHECK_STR(T[0], "azb");
    CHECK_EQ(dec("a\x7F" "Zb"), 1); CHECK_STR(T[0], "aZb");

    SECTION("chat : 0x07 splits NPC dialogue into lines ; an empty piece is not kept");
    CHECK_EQ(dec("First line.\x07Second line.\x07\x07Third."), 3);
    CHECK_STR(T[0], "First line."); CHECK_STR(T[1], "Second line."); CHECK_STR(T[2], "Third.");
    CHECK_EQ(dec("\x07\x07"), 0);

    SECTION("chat : 0x7F + its code byte are dropped (Omen lines end 0x7F 0x31)");
    CHECK_EQ(dec("Objective complete!\x7F\x31"), 1);
    CHECK_STR(T[0], "Objective complete!");

    SECTION("chat : auto-translate brackets and phrases");
    CHECK_EQ(dec("\xEF\x27Thank you.\xEF\x28"), 1);
    CHECK_STR(T[0], "{Thank you.}");
    CHECK_EQ(dec("Hi \xFD\x02\x02\x01\x0A\xFD!"), 1);
    CHECK_STR(T[0], "Hi {...}!");

    SECTION("chat : Shift-JIS -- the English log's own glyphs stay ASCII, Japanese becomes its real UTF-8 character");
    CHECK_EQ(dec("PlayerName1 \x81\xA8 Apex Bat"), 1);
    CHECK_STR(T[0], "PlayerName1 -> Apex Bat");
    CHECK_EQ(dec("a\x88\x9F" "b"), 1);                              // 88 9F = U+4E9C
    CHECK_STR(T[0], "a\xE4\xBA\x9C" "b");
    CHECK_EQ(dec("\x95\x90\x8A\xED"), 1);                           // "Limbus HQ2 ..." captured 2026-11-17 : 95 90 8A ED = U+6B66 U+5668
    CHECK_STR(T[0], "\xE6\xAD\xA6\xE5\x99\xA8");
    CHECK_EQ(dec("\xB1\xB2"), 1);                                   // half-width katakana : U+FF71 U+FF72
    CHECK_STR(T[0], "\xEF\xBD\xB1\xEF\xBD\xB2");

    SECTION("chat : battlemod's lines as captured live 2026-11-15 -- the arrow (two U+FFFD) and the space in a mob name (81 3F)");
    CHECK_EQ(dec("\x1E\xFC[17:49:53]\x1E\x01 [\x1E\xF7Tetsouo\x1E\x01] \x1E\x01" "559\x1E\x01 hit \xEF\xBF\xBD\xEF\xBF\xBD \x1F\x45" "Vampire\x81\x3F" "Leech\x1E\x01"), 1);
    CHECK_STR(T[0], "[17:49:53] [Tetsouo] 559 hit -> Vampire Leech");
    CHECK_EQ(dec("a\xEF\xBF\xBD" "b"), 1);
    CHECK_STR(T[0], "ab");

    SECTION("chat : the client's accented letters (85 xx = Latin-1 - 0x21) -- 'envoye' with an acute, captured live");
    CHECK_EQ(dec("envoy\x85\xC8 un tell"), 1);
    CHECK_EQ((unsigned char)T[0][5], 0xC3); CHECK_EQ((unsigned char)T[0][6], 0xA9); CHECK_EQ(L[0], 15);   // U+00E9, UTF-8

    SECTION("chat : a 3-byte character that no longer fits ends the LINE (never half of it) ; the next line still comes");
    {   static char big[400]; memset(big, 'x', 237); memcpy(big + 237, "\x88\x9F" "y\x07" "next", 9);
        CHECK_EQ(dec(big), 2); CHECK_EQ(L[0], 237); CHECK_EQ((int)strlen(T[0]), 237); CHECK_STR(T[1], "next"); }

    SECTION("chat : a message longer than a history line is cut, never overruns");
    {   static char big[600]; memset(big, 'x', 599); big[599] = 0;
        CHECK_EQ(dec(big), 1); CHECK_EQ(L[0], CHAT_TEXT - 1); CHECK_EQ((int)strlen(T[0]), CHAT_TEXT - 1); }

    SECTION("chat : channels from Windower res/chat.lua (incoming and outgoing ids)");
    CHECK_EQ(chat_classify(9), CH_SAY);    CHECK_EQ(chat_classify(1), CH_SAY);
    CHECK_EQ(chat_classify(12), CH_TELL);  CHECK_EQ(chat_classify(4), CH_TELL);
    CHECK_EQ(chat_classify(13), CH_PARTY); CHECK_EQ(chat_classify(14), CH_LS1);
    CHECK_EQ(chat_classify(214), CH_LS2);  CHECK_EQ(chat_classify(212), CH_UNITY);
    CHECK_EQ(chat_classify(11), CH_YELL);  CHECK_EQ(chat_classify(15), CH_EMOTE);
    CHECK(chat_is_battle(chat_classify(20)));
    CHECK(!chat_is_battle(chat_classify(121)));

    SECTION("chat : the speaker, from the client's own line formats (fictional names)");
    {   ChatLine h; memset(&h, 0, sizeof(h));
        auto P = [&](int chan, const char* txt) { memset(&h, 0, sizeof(h)); h.chan = (unsigned char)chan; int k = 0; for (; txt[k]; ++k) h.text[k] = txt[k]; h.len = (unsigned char)k; chat_parse_speaker(h); };
        P(CH_PARTY, "(PlayerName1) ready");            CHECK_STR(h.chSpeaker, "PlayerName1"); CHECK_STR(h.text + h.chBodyAt, "ready");
        P(CH_LS1, "[1]<PlayerName2> run tonight ?");   CHECK_STR(h.chSpeaker, "PlayerName2"); CHECK_EQ(h.chLsIdx, 1); CHECK_STR(h.text + h.chBodyAt, "run tonight ?");
        P(CH_LS2, "[2]<PlayerName3> hi");              CHECK_EQ(h.chLsIdx, 2); CHECK_STR(h.chSpeaker, "PlayerName3");
        P(CH_TELL, "PlayerName4>> thanks");            CHECK_STR(h.chSpeaker, "PlayerName4"); CHECK_EQ(h.chTellOut, 0); CHECK_STR(h.text + h.chBodyAt, "thanks");
        P(CH_TELL, ">>PlayerName5 : on my way");       CHECK_STR(h.chSpeaker, "PlayerName5"); CHECK_EQ(h.chTellOut, 1); CHECK_STR(h.text + h.chBodyAt, "on my way");
        P(CH_UNITY, "{PlayerName6} gg");               CHECK_STR(h.chSpeaker, "PlayerName6"); CHECK_STR(h.text + h.chBodyAt, "gg");
        P(CH_NPC, "Shop Clerk : Welcome!");            CHECK_STR(h.chSpeaker, "Shop Clerk"); CHECK_STR(h.text + h.chBodyAt, "Welcome!");
        P(CH_SAY, "PlayerName7 : hello");              CHECK_STR(h.chSpeaker, "PlayerName7");
        P(CH_SYSTEM, "You obtain a Riftcinder.");      CHECK_STR(h.chSpeaker, ""); CHECK_EQ(h.chBodyAt, 0);
        P(CH_PARTY, "(no closing paren here");         CHECK_STR(h.chSpeaker, ""); CHECK_EQ(h.chBodyAt, 0);
    }

    SECTION("chat : text thread -> ring -> drain -> history, one history line per decoded line, in order");
    {   const int n0 = chat_count(); const unsigned s0 = chat_newest_seq();
        chat_seed_end(false);                          // no client backlog here : release the live lines
        chat_queue("(PlayerName) Ready.", 13);          // a real name : letters only (no digit -- see the addon case below)
        chat_queue("Line A.\x07Line B.", 150);
        chat_queue("\x07", 121);                       // nothing printable : no history line
        chat_drain();
        CHECK_EQ(chat_count(), n0 + 3);
        CHECK_EQ(chat_newest_seq(), s0 + 3);
        const ChatLine* a = chat_line(chat_count() - 3); const ChatLine* b = chat_line(chat_count() - 2); const ChatLine* c = chat_line(chat_count() - 1);
        CHECK(a && b && c);
        if (a && b && c) {
            CHECK_STR(a->text, "(PlayerName) Ready."); CHECK_EQ(a->chan, CH_PARTY); CHECK_EQ(a->cont, 0);
            CHECK_STR(b->text, "Line A."); CHECK_EQ(b->chan, CH_NPC); CHECK_EQ(b->cont, 0);
            CHECK_STR(c->text, "Line B."); CHECK_EQ(c->cont, 1);
        }
        // An addon's add_to_chat in a TALK mode is not a player talking (a tester's log 2026-11-28 : GearSwap in Say's
        // mode, PriceChecker in Assist's) : no character-name speaker -> System. Real talk keeps its channel.
        const int n1 = chat_count();
        chat_queue("[RDM/DRK] [Invisible]", 1);
        chat_queue("[Watchdog] Cast time : 3.00s, Age : 3.34s", 1);          // " : " but "[Watchdog] Cast time" is no name
        chat_queue("PriceChecker: Opening Sparkling Stone (1470).", 220);
        chat_queue("PlayerName : Hello.", 1);
        chat_queue("{PlayerName} Need help?", 220);
        chat_queue("PlayerName>> psst", 12);
        chat_drain();
        CHECK_EQ(chat_count(), n1 + 6);
        const int CH[6] = { CH_SYSTEM, CH_SYSTEM, CH_SYSTEM, CH_SAY, CH_ASSIST, CH_TELL };
        for (int i = 0; i < 6; ++i) { const ChatLine* h = chat_line(n1 + i); CHECK(h != 0); if (h) CHECK_EQ(h->chan, CH[i]); }
        { const ChatLine* h = chat_line(n1 + 3); if (h) CHECK_STR(h->chSpeaker, "PlayerName"); }
    }
}
