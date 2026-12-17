// Where the player's files go. A window's run given no --save keeps its save,
// settings, screenshots and log in SDL's folder for the user's settings
// (%APPDATA%\eba-recomp\EBA\, ...\OE2\, ...\OE1\), so the game can live in a
// folder it cannot write to; with a file portable.txt beside the executable,
// in userdata\<game>\ beside it instead. A run given --save (the play folders'
// launchers, tests) keeps the paths it was given; a headless run is left as
// it was asked. The release build also leaves out the memory dumps a run
// writes as it stops (for tests) and titles the window with the game and the
// version.
#include "eba.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace eba {
namespace {

namespace fs = std::filesystem;

std::string g_data;                     // the run's folder, once known
bool g_unlock_active, g_unlock_setting; // Unlock All: this run's, and the setting for the next

std::string data_dir_for(const char* id) {
    if (portable()) return (fs::path(exe_dir()) / "userdata" / id).string() + (char)fs::path::preferred_separator;
    char* d = SDL_GetPrefPath("eba-recomp", id);
    std::string s = d ? d : "";
    SDL_free(d);
    return s;
}

// a save file smaller than the chip (made before the chip's size was known, 2026-11-08): padded
// with erased bytes to the chip's size, so the game finds its data where it left it and the rest blank
void pad_save(const std::string& path, uint32_t size) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return;
    auto have = fs::file_size(path, ec);
    if (ec || have >= size) return;
    if (FILE* f = std::fopen(path.c_str(), "ab")) {
        std::vector<char> pad(size - (size_t)have, (char)0xFF);
        std::fwrite(pad.data(), 1, pad.size(), f);
        std::fclose(f);
        nds_note("eba: the save %s was %llu bytes, padded to the chip's %u", path.c_str(), (unsigned long long)have, size);
    }
}

// the settings file's unlock_all, read here: the save is chosen before the settings load
bool read_unlock_setting(const std::string& dir) {
    std::ifstream f(dir + "settings.ini");
    std::string line;
    while (std::getline(f, line))
        if (line.rfind("unlock_all=", 0) == 0) return std::atoi(line.c_str() + 11) != 0;
    return false;
}

void config(NdsConfig& c) {
    Game g = game_of(c.rom);
    c.save_size = g.save_size;                      // a save made from nothing: the cartridge's chip
    if (kRelease) c.title = std::string(g.title) + "  (eba-recomp " EBA_VERSION ")";
    // Unlock All: a window's own run only (not Customs' runs, which have saves of their own)
    bool own = c.window && !c.port.count("custom") && !c.port.count("campaign-save") &&
               !c.port.count("customs-first-boot") && !c.port.count("customs-make-start-save");
    g_unlock_setting = own && read_unlock_setting(data_dir_for(g.id));
    g_unlock_active = own && (g_unlock_setting || c.port.count("unlock-all"));
    if (g_unlock_active) {
        c.title += "  [Unlock All]";
        if (!c.save.empty()) {                      // given (a play folder's launcher): its _unlocked beside it
            fs::path p(c.save);
            std::string campaign = c.save;
            c.save = (p.parent_path() / (p.stem().string() + "_unlocked.sav")).string();
            unlock_save_prepare(c.save, campaign, g);
        }
    }
    if (!c.save.empty()) pad_save(c.save, g.save_size);
    if (!c.window) return;
    if (kRelease) c.dump = false;
    if (!c.save.empty()) return;
    g_data = data_dir_for(g.id);
    std::error_code ec;
    fs::create_directories(g_data, ec);
    c.save = g_data + g.id + (g_unlock_active ? "_unlocked.sav" : ".sav");
    if (g_unlock_active) unlock_save_prepare(c.save, g_data + g.id + ".sav", g);
    pad_save(c.save, g.save_size);
    if (c.out == NdsConfig().out) c.out = g_data;   // not asked: screenshots and the run's files there too
    nds_note("eba: the save and settings in %s%s", g_data.c_str(), portable() ? " (portable)" : "");
}

struct Register {
    Register() { nds_set_config_hook(config); }
} registered;

}  // namespace

std::string exe_dir() {
    const char* b = SDL_GetBasePath();
    return b ? b : "";
}

bool portable() {
    std::error_code ec;
    return fs::exists(fs::path(exe_dir()) / "portable.txt", ec);
}

bool unlock_all_active() { return g_unlock_active; }
bool& unlock_all_setting() { return g_unlock_setting; }

std::string data_dir() { return g_data.empty() ? data_dir_for(game().id) : g_data; }

std::string shared_dir(const char* id) {
    std::string d = data_dir_for(id);
    std::error_code ec;
    fs::create_directories(d, ec);                  // (SDL makes %APPDATA%'s; a portable copy's is made here)
    return d;
}

}  // namespace eba
