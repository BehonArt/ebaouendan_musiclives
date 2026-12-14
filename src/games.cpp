// The three games' facts: what button mode, the timing offset, the options
// bar and Customs read and write of each (eba.h's Game). The code is the same
// for all three, linked into each one's ndsrun; the cartridge's game code
// (its header, +0xC) says which facts apply.
//
// EBA (USA, AOSE): found 2026-10-22, see eba_buttons.cpp and eba_customs.cpp.
// Ouendan 2 (AO2J), found 2026-10-22 from RAM dumps of a song and the menus;
// its engine is EBA's, the notes the same objects with the same fields:
//   0x020A7CA0        the song's clock (read by overlay 5's note code)
//   class 0x02092250  the notes' manager (+0x70 the notes, +0x74 their count);
//                     notes' vtables 0x020C04B8 tap, 0x020C02E8 slider,
//                     0x020C05CC spinner (overlay 5)
//   0x020BB2B4        the judge (overlay 5; method 10 of the tap and the slider
//                     calls it, as EBA's): --hook 020BB2B4
//   **0x020D70F4      the scene's vtable
//   scenes            title 020ADA5C, main menu 020ADC98, difficulty 020ADD50,
//                     map 020ADEC4, opening comic 020B0820, song 020B0888,
//                     ending comic 020B07BC, results 020B0668, fail 020B0978
//   the song's stream channels 6 and 7 (PCM16 looped), as EBA's
//   *0x020A7A88       the session: +0x10C the score, +0 the difficulty (0 気軽に .. 3 華麗に), +8 the
//                     stage's index in the table at 0x02092020 (OS01, OS02, OS04,
//                     OS06, OS08, OS10, OSB02, OS11, OS03, OS07, OS14, OS12, OS13,
//                     OS05, OS15A, OS15B, OSB03, OSB01, OS09)
#include "eba.h"
#include <cstring>
#include <fstream>

namespace eba {
namespace {

Game make_eba() {
    Game g;
    g.id = "EBA";
    g.title = "Elite Beat Agents";
    g.clock = 0x020CD390;
    g.manager = 0x020B4110; g.tap = 0x020B4648; g.slider = 0x020B478C; g.spinner = 0x020B48D4;
    g.heap = 0x020CD000;
    g.judge = 0x020681D8;
    g.scene_root = 0x020CD1FC; g.scene_depth = 3;
    g.scenes = {0x020B3D78, 0x020B7288, 0x020B736C, 0x020B7528, 0x020B64F0, 0x020B65A0, 0x020B6448, 0x020B62C0, 0x020B66C8};
    g.session = 0x020CD248; g.score = 0xF8; g.combo = 0xE0;   // the Combo at +0xCC: count +0x14, score +0x2C
    g.song_channels = 0xC0;
    g.skip_x = 238; g.skip_y = 183;
    // the title, Single Player, the difficulty and OK, The Anthem's card, OK
    g.route = {{950, 128, 150, g.scenes.title}, {1300, 128, 66, g.scenes.menu},
               {2400, 128, 0, g.scenes.difficulty}, {2450, 236, 178, g.scenes.difficulty},
               {3650, 126, 103, g.scenes.map}, {4300, 236, 178, g.scenes.map}};
    g.difficulty_rows = {153, 119, 78, 45};
    g.card_from = 3662; g.card_to = 3662; g.hand_over = 4310;
    g.again = {126, 103, 640, 650, 236, 178};   // the map centres on the stage last played
    g.autoplay = 0x234; g.replaying = 0x138; g.replay = 0xA0;
    g.approach = 0x020B4704; g.hit_radius = 0x020B22E0;
    g.gauge_on = 0x020B40C8;
    g.life_bar = {0x0ec7e029992bd7fbull, 0xa0a30d9776046f10ull, 0x13b4c2330acd0315ull, 0xf59404e8a94ac33eull};
    g.skins_dir = "skins";
    g.difficulties = {"Breezin'", "Cruisin'", "Sweatin'", "Hard Rock"};
    g.stages = {"SS01", "SS02", "SS06", "SS04", "SS05", "SS09", "SS10", "SS03", "SS08", "SS11", "SS13", "SS12",
                "SSB03", "SS07", "SS15A", "SS15B", "SSB02", "SSB01", "SS14"};   // the table at 0x020B3EE4
    g.save_size = 262144;               // 256 KiB flash
    g.save_block = 0xA8E;
    g.customs_dir = "customs";
    // an empty save: the title, then Kahn's briefing (the tutorial) until the main menu
    g.first_boot = {950, 245, 183, 1350, 7000};
    // its progress (the decomp: UnkStruct_020548e8, *0x020CD244): a record 0x1C a difficulty, 5 a stage
    // (the 5th Training's): +0 the best rank (0 S .. 4 D; INT_MAX not cleared), +4 the best score, +0x1A
    // the stage's state (0 locked, 1 new, 3 cleared). The tiers 0x020B1F28 (func_02054ab0), the
    // overall rank's scores 0x020B1F9C (func_02054d3c, of every record's best summed)
    g.progress.event = "eba";
    g.progress.ptr = 0x020CD244;
    g.progress.stage_stride = 0x8C; g.progress.record = 0x1C; g.progress.records = 5;
    g.progress.state = 0x1A;
    g.progress.story = 16; g.progress.finale = 15;     // SS15B, Jumpin' Jack Flash
    g.progress.tiers = {0, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 5, 5, 6, 7};
    g.progress.ranks = {400000, 1500000, 3000000, 6000000, 10000000, 15000000, 20000000, 25000000, 35000000,
                        50000000, 80000000};
    return g;
}

Game make_oe2() {
    Game g;
    g.id = "OE2";
    g.title = "Moero! Nekketsu Rhythm Damashii Osu! Tatakae! Ouendan 2";
    g.clock = 0x020A7CA0;
    g.manager = 0x02092250; g.tap = 0x020C04B8; g.slider = 0x020C02E8; g.spinner = 0x020C05CC;
    g.heap = 0x020D9000;
    g.judge = 0x020BB2B4;
    g.scene_root = 0x020D70F4; g.scene_depth = 2;
    g.scenes = {0x020ADA5C, 0x020ADC98, 0x020ADD50, 0x020ADEC4, 0x020B0820, 0x020B0888, 0x020B07BC, 0x020B0668,
                0x020B0978};
    g.session = 0x020A7A88; g.score = 0x10C; g.combo = 0xF4;
    // each stage's team: the stage setter 0x02058320 writes session+4 from the word table at
    // 0x02091FCC (by the stage index; 1, the blue Ouendan, on OS02 OS03 OS05 OS06 OS09 OS12 OS14
    // OSB02 OSB03). Customs set the index after the map's man set his own team: set it again.
    g.team = 4; g.team_table = 0x02091FCC;
    g.song_channels = 0xC0;
    g.skip_x = 238; g.skip_y = 183;
    // the title, ひとりで応援 (alone), OK on the difficulty, the first stage's HELP! character on
    // the map (the start save is the game's own first boot: one stage, no book), its card's OK
    g.route = {{1850, 128, 150, g.scenes.title}, {2650, 65, 55, g.scenes.menu},
               {3350, 238, 183, g.scenes.difficulty}, {4350, 130, 72, g.scenes.map},
               {4750, 238, 183, g.scenes.map}};
    g.route_tap = 9;                    // the card's OK misses a 3-frame tap
    g.card_from = 4364; g.card_to = 4745; g.hand_over = 4760;  // the card open: its stage ours until OK
    g.again = {160, 88, 440, 450, 238, 183};    // the stage last played: its character, in the middle
    g.autoplay = 0x27C; g.replaying = 0x15C; g.replay = 0xA0;   // from its judge (EBA's +0x234, +0x138)
    // matched to EBA's code: the approach in 0x020BB294 (EBA's 0x020681B8), the hit test's
    // radius in the judge; the gauge's switch in 0x020BAAD0 (EBA's 0x02067AD8), its table 0x02091FBC
    g.approach = 0x02092644; g.hit_radius = 0x0209003C;
    g.gauge_on = 0x02092200;
    g.life_bar = {0x73f4aaee0adfe356ull, 0x60b16bb1e7e60f12ull, 0x13b4c2330acd0315ull, 0xf59404e8a94ac33eull};
    g.difficulties = {"Kigaru (easy)", "Kakan (normal)", "Gekiretsu (hard)", "Karei (insane)"};
    g.stages = {"OS01", "OS02", "OS04", "OS06", "OS08", "OS10", "OSB02", "OS11", "OS03", "OS07", "OS14", "OS12",
                "OS13", "OS05", "OS15A", "OS15B", "OSB03", "OSB01", "OS09"};   // the table at 0x02092020
    g.save_size = 262144;               // 256 KiB flash
    g.save_block = 0xD06;
    g.customs_dir = "customs_oe2";
    g.first_boot = {1850, 238, 183, 2250, 7000};   // the title, the briefing's スキップ until the menu
    g.skins_dir = "skins";              // the HD approach-circle packs: the ring shapes are the same in all three games
    g.menu_button_x = 0.0f;             // the strip's right holds 応援スタイルを選ぶべし
    // its progress (matched to EBA's, 2026-11-22): *0x020A7A84 (beside the session's pointer), a record
    // 0x28 a difficulty, 4 a stage: +0 the three best scores (-1: none), +0x1D the stage's state (0
    // locked, 2 open, 3 cleared), +0x1F the three scores' ranks (0 S .. 4 D, 0xFF none). The tiers
    // 0x0208FB4C, the overall rank's scores 0x0208FBC0 (twelve)
    g.progress.event = "oe2";
    g.progress.ptr = 0x020A7A84;
    g.progress.stage_stride = 0xA0; g.progress.record = 0x28; g.progress.records = 4;
    g.progress.three = true; g.progress.state = 0x1D;
    g.progress.story = 16; g.progress.finale = 15;     // OS15B, Sekai wa Sore o Ai to Yobundaze
    g.progress.tiers = {0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 3, 4, 5, 5, 6, 7};
    g.progress.ranks = {400000, 1500000, 3000000, 6000000, 10000000, 15000000, 20000000, 25000000, 35000000,
                        50000000, 70000000, 100000000};
    return g;
}

Game make_oe1() {
    Game g;
    g.id = "OE1";
    g.title = "Osu! Tatakae! Ouendan";
    g.clock = 0x0208EDC0;
    g.manager = 0x02088888; g.tap = 0x020888C0; g.slider = 0x02088958; g.spinner = 0x02088B98;
    g.heap = 0x02090000;
    g.notes = 0x6C; g.shift = 4; g.number = 9;
    g.judge = 0x0202EE30;
    g.scene_root = 0x0208ED68; g.scene_depth = 2;
    g.scenes = {0x020886E0, 0x02089D4C, 0x020887D8, 0x02088C34, 0x02089624, 0x02088A2C, 0x020896D0, 0x02088AAC,
                0x02088B08};
    g.session = 0x0208F58C; g.stage = 4; g.score = 0xD4; g.combo = 0xBC;
    g.song_channels = 0xC0;
    g.skip_x = 238; g.skip_y = 183;
    // the title, ひとりで応援 (alone), OK on the difficulty, the first stage's man on the map, OK
    g.route = {{700, 128, 150, g.scenes.title}, {1350, 150, 48, g.scenes.menu},
               {2050, 236, 183, g.scenes.difficulty}, {3050, 160, 76, g.scenes.map},
               {3450, 236, 183, g.scenes.map}};
    g.route_tap = 9;
    g.card_from = 3300; g.card_to = 3300; g.hand_over = 3470;
    g.again = {160, 76, 390, 400, 236, 183};    // the map comes back as first seen: the same man
    g.autoplay = 0x1F8;                 // (no replays in the first game)
    g.approach = 0x020891B0; g.hit_radius = 0x02086184;
    // the gauge's switch in 0x0202F340 (EBA's 0x02067AD8) and the miss's 0x0202F184, its table 0x0208952C
    g.gauge_on = 0x02088A7C;
    g.life_bar = {0x9a8db07c59582e78ull, 0x8bce0dcc20ec79c8ull, 0x13b4c2330acd0315ull, 0xf59404e8a94ac33eull};
    g.difficulties = {"Kigaru (easy)", "Kakan (normal)", "Gekiretsu (hard)", "Karei (insane)"};
    g.stages = {"s01", "s02", "s03", "s04", "s05", "s06", "s07", "s08", "s09", "s10", "s11", "s12", "s13",
                "s14", "s15"};                // its name is "%c%02d" of the index + 1
    g.save_size = 8192;                 // 8 KiB EEPROM
    g.save_block = 0x27A;
    g.customs_dir = "customs_oe1";
    g.first_boot = {700, 238, 183, 1100, 7000};
    g.skins_dir = "skins";
    g.intro_skip = false;               // its song intro has no SKIP: fast-forwarded instead (eba_buttons.cpp)
    // its progress (matched to EBA's, 2026-11-22): at 0x0208EF70 (the pointer to it at 0x02090160), a
    // record 8 bytes a difficulty, 5 a stage: +0 the best rank (0 S; INT_MAX not cleared), +4 the best
    // score; no state kept. The tiers 0x02089774, the overall rank's scores 0x020862F8
    g.progress.event = "oe1";
    g.progress.ptr = 0x02090160;
    g.progress.stage_stride = 0x28; g.progress.record = 8; g.progress.records = 5;
    g.progress.story = 15; g.progress.finale = 14;     // s15, Ready Steady Go
    g.progress.tiers = {0, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 5, 5, 6};
    g.progress.ranks = {400000, 1200000, 2500000, 5000000, 8000000, 12000000, 17000000, 25000000, 35000000,
                        45000000, 60000000};
    return g;
}

std::string game_code(const std::string& rom) {
    std::ifstream f(rom, std::ios::binary);
    char c[4] = {};
    f.seekg(0xC);
    f.read(c, 4);
    return std::string(c, 4);
}

}  // namespace

Game game_of(const std::string& rom) {
    std::string code = game_code(rom);
    Game r = code == "AO2J" ? make_oe2() : code == "AOSJ" ? make_oe1() : make_eba();
    r.code = code;
    return r;
}

const Game& game() {
    static const Game g = game_of(g_cfg.rom);
    return g;
}

const std::vector<uint32_t>& all_judges() {
    static const std::vector<uint32_t> j = {make_eba().judge, make_oe2().judge, make_oe1().judge};
    return j;
}

int difficulty_index(char d) { return d == 'e' ? 0 : d == 'n' ? 1 : d == 'x' ? 3 : 2; }

}  // namespace eba
