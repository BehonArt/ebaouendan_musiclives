// Skins: texture packs (ndskit's texpack.cpp) over the notes' pictures. A
// skin is a folder of PNGs named by the texture they replace
// (eba_skin_import.cpp makes one from an osu! skin: the circles, their
// numbers, the approach circles, the slider ball, the judgements, the spinner;
// pictures only, the game's sounds stay). The skins' folder is the game's
// skins_dir beside the executable, else beside the ROM, else here; its _hd-rings folder
// holds the approach circles redrawn smooth, the HD approach circles option
// (_hd-rings-thin, _hd-rings-thinner: the same, thinner).
//
// Options (ndsrun --port): skin=NAME; hd-rings[=off|thin|thinner].
#include "eba.h"
#include "display.h"
#include <algorithm>
#include <filesystem>

namespace eba {
namespace {

namespace fs = std::filesystem;

const char* const kHdRings[] = {"", "_hd-rings", "_hd-rings-thin", "_hd-rings-thinner"};

// beside the executable (a release's), else beside the ROM (a play folder's), else here
fs::path root() {
    if (!*game().skins_dir) return {};
    std::error_code ec;
    for (fs::path p : {fs::path(exe_dir()) / game().skins_dir, fs::path(g_cfg.rom).parent_path() / game().skins_dir})
        if (fs::exists(p, ec)) return p;
    return fs::path(exe_dir()) / game().skins_dir;  // (made by the first import)
}

}  // namespace

Skin& skin() {
    static Skin s;
    return s;
}

std::string skins_folder() {
    auto u = root().generic_u8string();
    return std::string(u.begin(), u.end());
}

std::vector<std::string> skins_list() {
    std::vector<std::string> v;
    fs::path r = root();
    std::error_code ec;
    if (!r.empty())
        for (const auto& e : fs::directory_iterator(r, ec))
            if (e.is_directory()) {
                auto u = e.path().filename().u8string();
                if (!u.empty() && u[0] != u8'_') v.push_back(std::string(u.begin(), u.end()));
            }
    std::sort(v.begin(), v.end());
    return v;
}

bool hd_rings_available(int width) {
    if (width < 1 || width > 3) return false;
    fs::path r = root();
    std::error_code ec;
    return !r.empty() && fs::is_directory(r / kHdRings[width], ec);
}

void skins_apply() {
    if (g_cfg.port.count("tex-pack")) return;       // ndsrun's own packs win for that run
    fs::path r = root();
    std::vector<std::string> packs;
    std::error_code ec;
    if (!r.empty() && !skin().name.empty()) {
        if (fs::is_directory(r / skin().name, ec)) packs.push_back((r / skin().name).string());
        else nds_note("eba skins: no skin %s in %s", skin().name.c_str(), r.string().c_str());
    }
    if (hd_rings_available(skin().hd_rings)) packs.push_back((r / kHdRings[skin().hd_rings]).string());
    static bool applied;
    if (packs.empty() && !applied) return;          // the game's own: nothing to change
    display_set_texture_packs(packs);
    applied = true;
}

void skins_options() {
    const auto& o = g_cfg.port;
    if (o.count("skin-import")) skin_import_now(o.at("skin-import"));
    if (o.count("skin")) skin().name = o.at("skin");
    if (o.count("hd-rings")) {
        const std::string& w = o.at("hd-rings");
        skin().hd_rings = w == "off" ? 0 : w == "thin" ? 2 : w == "thinner" ? 3 : 1;
    }
    skins_apply();
}

}  // namespace eba
