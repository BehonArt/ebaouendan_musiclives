// The Customs screen and its button (eba_customs.cpp is the mode itself).
//
// On the game's main menu a CUSTOMS button sits over the lower screen,
// wherever the layout puts it. It opens the Customs screen: each custom's art,
// title and artist, the stage it replaces with that stage's own card as the
// game shows it, a preview of each (the custom's from its HD audio, the
// stage's own as the game plays it; the game's sound is muted while one
// plays), the best scores of each difficulty (customs/scores.ini), and Play.
// In Customs mode a loading screen covers the autopilot's way to the stage,
// and the Customs screen comes back once the song's results are left.
#include "eba.h"
#include "display.h"
#include "gl.h"
#include "imgui.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>

namespace eba {
namespace {

bool g_open;
char g_diff = 'h';
bool g_diff_set;
bool g_autoplay;                        // Play with the game's own autoplay (no score kept)

// ---- images (BMP, from the bake) -----------------------------------------------------------
struct Tex { GLuint id = 0; int w = 0, h = 0; };
std::map<std::string, Tex> g_tex;

const Tex& texture(const std::string& path) {
    auto it = g_tex.find(path);
    if (it != g_tex.end()) return it->second;
    Tex t;
    if (SDL_Surface* s = SDL_LoadBMP(path.c_str())) {
        if (SDL_Surface* rgba = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ABGR8888)) {
            glCreateTextures(GL_TEXTURE_2D, 1, &t.id);
            glTextureStorage2D(t.id, 1, GL_RGBA8, rgba->w, rgba->h);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTextureSubImage2D(t.id, 0, 0, 0, rgba->w, rgba->h, GL_RGBA, GL_UNSIGNED_BYTE, rgba->pixels);
            glTextureParameteri(t.id, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTextureParameteri(t.id, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            t.w = rgba->w;
            t.h = rgba->h;
            SDL_DestroySurface(rgba);
        }
        SDL_DestroySurface(s);
    }
    return g_tex[path] = t;
}

std::string asset(const Custom& c, const char* key) {
    auto it = c.extra.find(key);
    return it == c.extra.end() ? "" : (std::filesystem::path(c.dir) / it->second).string();
}

void image(const Custom& c, const char* key, float w) {
    const Tex& t = texture(asset(c, key));
    if (t.id) ImGui::Image(ImTextureRef((ImTextureID)(intptr_t)t.id), ImVec2(w, w * t.h / std::max(t.w, 1)));
    else {                                              // none baked (an imported custom): its title on a card
        ImVec2 p = ImGui::GetCursorScreenPos(), q(p.x + w, p.y + w * 0.75f);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        unsigned hue = 0;
        for (char ch : c.tag) hue = hue * 31 + (unsigned char)ch;
        float h = (hue % 360) / 360.0f, r, g, b;
        ImGui::ColorConvertHSVtoRGB(h, 0.55f, 0.55f, r, g, b);
        dl->AddRectFilled(p, q, ImGui::GetColorU32(ImVec4(r, g, b, 1)), 4);
        std::string label = std::string(key) == "stage_card" ? "Stage " + c.stage : c.title;
        ImVec2 ts = ImGui::CalcTextSize(label.c_str(), nullptr, false, w - 8);
        dl->AddText(nullptr, 0, ImVec2(p.x + (w - ts.x) * 0.5f, p.y + (w * 0.75f - ts.y) * 0.5f), IM_COL32_WHITE,
                    label.c_str(), nullptr, w - 8);
        ImGui::Dummy(ImVec2(w, w * 0.75f));
    }
}

// ---- previews ------------------------------------------------------------------------------
SDL_AudioStream* g_preview;
std::string g_preview_path;
Uint8* g_preview_buf;
Uint64 g_preview_t0;                    // when it started (the fade in)
double g_preview_len;                   // seconds queued (the fade out)

void preview_stop() {
    if (g_preview) SDL_DestroyAudioStream(g_preview);
    if (g_preview_buf) SDL_free(g_preview_buf);
    g_preview = nullptr;
    g_preview_buf = nullptr;
    g_preview_path.clear();
    sound_set_muted(0);
}

// A preview: the whole file, or (start >= 0) `seconds` of it from `start` (a custom's
// full song when it has no preview of its own), faded in and out.
void preview_play(const std::string& path, double start = -1, double seconds = 0) {
    bool same = path == g_preview_path;
    preview_stop();
    if (same || path.empty()) return;                   // pressed again: stopped
    SDL_AudioSpec spec;
    Uint32 len = 0;
    if (!SDL_LoadWAV(path.c_str(), &spec, &g_preview_buf, &len)) return;
    g_preview = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!g_preview) return;
    SDL_SetAudioStreamGain(g_preview, 0);                // faded in by preview_playing
    Uint32 frame = (Uint32)SDL_AUDIO_FRAMESIZE(spec), from = 0, n = len;
    double rate = (double)spec.freq * frame;
    if (start >= 0 && frame) {
        double total = len / rate;
        if (start + seconds > total) start = std::max(0.0, total - seconds);
        from = std::min(len, (Uint32)(start * spec.freq) * frame);
        n = std::min(len - from, (Uint32)(seconds * spec.freq) * frame);
    }
    g_preview_len = rate > 0 ? n / rate : 0;
    g_preview_t0 = SDL_GetTicks();
    SDL_PutAudioStreamData(g_preview, g_preview_buf + from, (int)n);
    SDL_FlushAudioStream(g_preview);
    SDL_ResumeAudioStreamDevice(g_preview);
    g_preview_path = path;
    sound_set_muted(0xFFFF);                            // the game's own sound, quiet meanwhile
}

bool preview_playing(const std::string& path) {
    if (!g_preview || path != g_preview_path) return false;
    if (SDL_GetAudioStreamQueued(g_preview) == 0) { preview_stop(); return false; }
    double t = (SDL_GetTicks() - g_preview_t0) / 1000.0;   // 0.6 s in, 1.5 s out
    double k = std::min({1.0, t / 0.6, std::max(0.0, (g_preview_len - t) / 1.5)});
    SDL_SetAudioStreamGain(g_preview, audio_volume() * (float)k);
    return true;
}

// A custom's preview: its own (the bake's), else 25 s of its full song from 35% in
bool custom_preview(const Custom& c, std::string& path, double& start, double& seconds) {
    path = asset(c, "preview_custom");
    start = -1;
    seconds = 0;
    if (!path.empty() && std::filesystem::exists(path)) return true;
    path = asset(c, "hd");
    if (path.empty() || !std::filesystem::exists(path)) { path.clear(); return false; }
    auto it = c.extra.find("preview_at");           // custom.ini's preview_at= (seconds), if set
    start = it != c.extra.end() ? std::atof(it->second.c_str()) : -2;
    seconds = 25;
    static std::map<std::string, double> known;     // (the song's length, measured once)
    if (start == -2 && known.count(path)) start = known[path];
    if (start == -2) {                              // 35% in: past the intro, usually a chorus
        SDL_AudioSpec spec;
        Uint8* buf = nullptr;
        Uint32 len = 0;
        start = 45;
        if (SDL_LoadWAV(path.c_str(), &spec, &buf, &len) && SDL_AUDIO_FRAMESIZE(spec) != 0) {
            start = 0.35 * len / ((double)spec.freq * SDL_AUDIO_FRAMESIZE(spec));
            SDL_free(buf);
        }
        known[path] = start;
    }
    return true;
}

// ---- import (the system's file and folder pickers answer on their own thread) -------------
std::mutex g_pick_mu;
std::string g_picked;                                   // a path picked, not yet imported
std::string g_import_msg;

void picked(void*, const char* const* list, int) {
    if (!list || !list[0]) return;                      // cancelled, or an error
    std::lock_guard<std::mutex> l(g_pick_mu);
    g_picked = list[0];
}

void import_buttons() {
    static const SDL_DialogFileFilter kRom[] = {{"Custom ROM", "nds"}};
    if (ImGui::Button("Import custom ROM...")) SDL_ShowOpenFileDialog(picked, nullptr, display_window(), kRom, 1, nullptr, false);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A custom ROM of this game (.nds): the files it changes are taken from it,\n"
                          "its stage from the story charts it changes.");
    ImGui::SameLine();
    if (ImGui::Button("Import custom folder...")) SDL_ShowOpenFolderDialog(picked, nullptr, display_window(), nullptr, false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A custom's folder someone shared (custom.ini and files\\ in it).");
    std::string path;
    {
        std::lock_guard<std::mutex> l(g_pick_mu);
        path.swap(g_picked);
    }
    if (!path.empty()) g_import_msg = customs_import(path);
    ImGui::SameLine();
    if (ImGui::Button("Open the customs folder")) {
        std::error_code ec;
        std::filesystem::create_directories(customs_folder(), ec);
        SDL_OpenURL(("file:///" + std::filesystem::absolute(customs_folder()).string()).c_str());
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s\nEach custom is a folder in it (custom.ini and files\\): drop one in, or import above.",
                          customs_folder().c_str());
    if (customs_preparing())
        ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1),
                           "Preparing Customs for the first time: the game's first boot runs in the background (a few seconds); "
                           "the song starts when it is done.");
    else if (!customs_prepare_error().empty())
        ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "Customs could not start: %s", customs_prepare_error().c_str());
    if (!g_import_msg.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.4f, 1.0f), "%s", g_import_msg.c_str());
        ImGui::PopTextWrapPos();
    }
}

// ---- the screen ----------------------------------------------------------------------------
const char kDiffs[4] = {'e', 'n', 'h', 'x'};

// a difficulty's name without its gloss ("Kakan (normal)": Kakan)
std::string short_name(char d) {
    std::string n = customs_difficulty_name(d);
    size_t p = n.find(" (");
    return p == std::string::npos ? n : n.substr(0, p);
}

void scores_line(const Custom& c) {
    float col = 0;                                      // the scores line up after the longest name
    for (char d : kDiffs) col = std::max(col, ImGui::CalcTextSize(short_name(d).c_str()).x);
    col += ImGui::GetFontSize();
    for (char d : kDiffs) {
        if (!c.has(d)) continue;                        // only what it charts
        CustomScore s = custom_best(c.tag, d);
        ImGui::TextDisabled("%s", short_name(d).c_str());
        ImGui::SameLine(col);
        if (!s.score) { ImGui::TextDisabled("-"); continue; }
        ImGui::Text("%u%s", s.score, s.cleared ? "  cleared" : "");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("300 x%d   100 x%d   50 x%d   miss x%d", s.grades[0], s.grades[1], s.grades[2], s.grades[3]);
    }
}

void customs_window() {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(vp->WorkSize.x * 0.96f, ImGui::GetFontSize() * 62),
                                    std::min(vp->WorkSize.y * 0.94f, ImGui::GetFontSize() * 48)), ImGuiCond_Always);
    bool open = true;
    const Custom* now = custom_playing();
    if (!ImGui::Begin("Customs", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        ImGui::End();
        return;
    }
    if (!g_diff_set) { g_diff = now ? custom_difficulty() : 'h'; g_autoplay = autoplay() != 0; g_diff_set = true; }
    ImGui::TextWrapped("Songs charted over the story's stages. Each plays as its own mode, with its own save and "
                       "scores: your campaign is never touched.");
    ImGui::Text("Difficulty:");
    for (char d : kDiffs) {                             // on the same line while they fit
        float w = ImGui::CalcTextSize(customs_difficulty_name(d)).x + ImGui::GetFrameHeight() * 2;
        if (ImGui::GetItemRectMax().x + w < ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x) ImGui::SameLine();
        if (ImGui::RadioButton(customs_difficulty_name(d), g_diff == d)) g_diff = d;
    }
    ImGui::Checkbox("Autoplay", &g_autoplay);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The game plays every note itself, each a 300 (its own autoplay).\n"
                          "To watch or listen to a custom: no score is kept.");
    if (now) {
        ImGui::SameLine();
        if (ImGui::Button("Back to campaign")) { preview_stop(); customs_back_to_campaign(); }
    }
    import_buttons();
    ImGui::Separator();
    float fs = ImGui::GetFontSize();
    float art_w = std::clamp(ImGui::GetContentRegionAvail().x * 0.3f, fs * 7, fs * 12);
    ImGui::BeginChild("list");
    if (ImGui::BeginTable("customs", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX)) {
        ImGui::TableSetupColumn("art", ImGuiTableColumnFlags_WidthFixed, art_w);
        ImGui::TableSetupColumn("info", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("stage", ImGuiTableColumnFlags_WidthFixed, art_w);
        for (const Custom& c : customs()) {
            ImGui::PushID(c.tag.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();                   // the custom: its art and HD preview
            image(c, "art", art_w);
            std::string pc = asset(c, "preview_custom");
            if (!pc.empty() && ImGui::Button(preview_playing(pc) ? "Stop##c" : "Preview (HD)", ImVec2(art_w, 0))) preview_play(pc);
            ImGui::TableNextColumn();                   // its title, scores, Play
            ImGui::PushTextWrapPos(0);
            ImGui::Text("%s", c.title.c_str());
            ImGui::TextDisabled("%s", c.artist.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            scores_line(c);
            ImGui::Spacing();
            bool here = now && now->tag == c.tag;
            char play = c.pick(g_diff);                 // the difficulty chosen above, if it charts it
            std::string label = here ? "Play again" : "Play";
            if (!c.complete()) label += " " + short_name(play) + "##play";
            ImGui::BeginDisabled(customs_preparing());
            if (ImGui::Button(label.c_str(), ImVec2(std::min(fs * (c.complete() ? 8 : 13), ImGui::GetContentRegionAvail().x), 0))) {
                preview_stop();
                customs_launch(c, play, g_autoplay);
            }
            ImGui::EndDisabled();
            if (!c.complete()) {
                std::string only;
                for (char d : c.difficulties) only += (only.empty() ? "" : ", ") + short_name(d);
                ImGui::TextDisabled("Only %s charted", only.c_str());
            }
            ImGui::TableNextColumn();                   // the stage it replaces: its card and its own preview
            ImGui::PushTextWrapPos(0);
            if (c.replaces == c.stage) ImGui::TextDisabled("Replaces %s", c.stage.c_str());
            else ImGui::TextDisabled("Replaces %s (%s)", c.replaces.c_str(), c.stage.c_str());
            ImGui::PopTextWrapPos();
            image(c, "stage_card", art_w);
            std::string po = asset(c, "preview_original");
            if (!po.empty() && ImGui::Button(preview_playing(po) ? "Stop##o" : "Original preview", ImVec2(art_w, 0))) preview_play(po);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (customs().empty())
        ImGui::TextDisabled("No customs yet. Import one above (a custom ROM or a custom's folder someone shared),\n"
                            "or put its folder in %s.", customs_folder().c_str());
    ImGui::EndChild();
    ImGui::End();
    if (!open) { g_open = false; preview_stop(); }
}

// ---- the Customs screen, in the game's own look ------------------------------------------
// Full window, drawn with the game's sprites read from the cartridge (eba_romgfx.cpp): its
// hit circles in their combo colours for the list and the difficulties, an approach ring
// closing on the selection and on PLAY, the judgement marks and the combo digits for the
// bests, the spinner turning behind. Each custom's art and its stage's card (the game's own
// top screen) are the bake's. Keys: Up/Down a song, Left/Right a difficulty, Enter plays,
// Esc closes. "List view" brings back the plain list (customs_window).
bool g_list_view;
int g_sel;

struct Look { GameTex marker[5], ring, judge, digits, spinner; };
const Look& look() {
    static Look l;
    static bool done;
    if (!done) {
        done = true;
        const char* sw[5] = {"marker_b", "marker_g", "marker_r", "marker_y", "marker_gs"};
        for (int i = 0; i < 5; ++i) l.marker[i] = game_texture("marker", sw[i], 3, 128, 256);
        l.ring = game_texture("wave_ring", "wave_ring01", 3, 64, 64);
        l.judge = game_texture("hyouka", "hyouka", 3, 256, 64);
        l.digits = game_texture("combo_num", "combo_num", 3, 256, 32);
        l.spinner = game_texture("roll_base", "roll_base", 3, 128, 128);
    }
    return l;
}
const ImVec4 kSwap[5] = {{0.25f, 0.5f, 1, 1}, {0.3f, 0.85f, 0.35f, 1}, {0.95f, 0.3f, 0.3f, 1}, {1, 0.78f, 0.2f, 1}, {0.6f, 0.6f, 0.62f, 1}};
int diff_swap(char d) { return d == 'e' ? 1 : d == 'n' ? 0 : d == 'h' ? 3 : 2; }
ImTextureRef ref(const GameTex& t) { return ImTextureRef((ImTextureID)(intptr_t)t.id); }
ImU32 rgba(ImVec4 c, float a = 1) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * a)); }

// a hit circle: the marker's cell n (0-15 numbered, 16 blank), in a combo colour
void hit_circle(ImDrawList* dl, ImVec2 c, float r, int swap, int n, float a = 1) {
    const GameTex& t = look().marker[swap];
    if (!t.id) {
        dl->AddCircleFilled(c, r, rgba(kSwap[swap], a), 32);
        dl->AddCircle(c, r, IM_COL32(255, 255, 255, (int)(230 * a)), 32, r * 0.12f);
        if (n > 0 && n < 16) { char s[4]; std::snprintf(s, sizeof s, "%d", n); dl->AddText(nullptr, r, ImVec2(c.x - r * 0.28f * std::strlen(s), c.y - r * 0.5f), IM_COL32(255, 255, 255, (int)(255 * a)), s); }
        return;
    }
    float u = (n % 4) * 32 / 128.0f, v = (n / 4) * 32 / 256.0f;
    dl->AddImage(ref(t), ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ImVec2(u, v), ImVec2(u + 0.25f, v + 0.125f),
                 IM_COL32(255, 255, 255, (int)(255 * a)));
}

// the approach ring, at k times the circle's radius (closing as k falls to 1)
void approach(ImDrawList* dl, ImVec2 c, float r, float k, ImVec4 tint) {
    float a = std::clamp((2.2f - k) / 1.0f, 0.0f, 1.0f);
    const GameTex& t = look().ring;
    if (t.id) dl->AddImage(ref(t), ImVec2(c.x - r * k, c.y - r * k), ImVec2(c.x + r * k, c.y + r * k), ImVec2(0, 0), ImVec2(1, 1), rgba(tint, a));
    else dl->AddCircle(c, r * k, rgba(tint, a), 48, r * 0.1f);
}

// a number in the game's combo digits (digit d at x = 23 (d + 1), 23 wide, of 256 x 32)
float digits(ImDrawList* dl, ImVec2 p, float h, unsigned v, ImU32 tint = IM_COL32_WHITE) {
    char s[16];
    std::snprintf(s, sizeof s, "%u", v);
    const GameTex& t = look().digits;
    float w = h * 23 / 32.0f * 0.82f;               // (the digits sit close)
    if (!t.id) { dl->AddText(nullptr, h, p, tint, s); return ImGui::CalcTextSize(s).x * h / ImGui::GetFontSize(); }
    float x = p.x;
    for (char* q = s; *q; ++q) {
        int d = *q - '0';
        float u0 = 23.0f * (d + 1) / 256.0f, u1 = u0 + 23 / 256.0f;
        dl->AddImage(ref(t), ImVec2(x, p.y), ImVec2(x + h * 23 / 32.0f, p.y + h), ImVec2(u0, 0), ImVec2(u1, 1), tint);
        x += w;
    }
    return x - p.x;
}

// text with the game's thick black outline
void outlined(ImDrawList* dl, float size, ImVec2 p, ImU32 fill, const char* s, float wrap = 0) {
    float o = std::max(1.0f, size * 0.07f);
    for (int dx = -1; dx <= 1; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
            if (dx || dy) dl->AddText(nullptr, size, ImVec2(p.x + dx * o, p.y + dy * o), IM_COL32(10, 10, 20, 255), s, nullptr, wrap);
    dl->AddText(nullptr, size, p, fill, s, nullptr, wrap);
}

void spinner_back(ImDrawList* dl, ImVec2 c, float r, float angle, float a) {
    const GameTex& t = look().spinner;
    if (!t.id) return;
    ImVec2 q[4];
    for (int i = 0; i < 4; ++i) {
        float ang = angle + 3.14159265f / 4 + i * 3.14159265f / 2;
        q[i] = ImVec2(c.x + std::cos(ang) * r * 1.41421f, c.y + std::sin(ang) * r * 1.41421f);
    }
    dl->AddImageQuad(ref(t), q[0], q[1], q[2], q[3], ImVec2(1, 1), ImVec2(0, 1), ImVec2(0, 0), ImVec2(1, 0),
                     IM_COL32(255, 255, 255, (int)(255 * a)));
}

void picture(ImDrawList* dl, const Custom& c, const char* key, ImVec2 p, float w) {
    const Tex& t = texture(asset(c, key));
    float h = w * 0.75f;
    if (t.id) {
        h = w * t.h / std::max(t.w, 1);
        dl->AddImageRounded(ImTextureRef((ImTextureID)(intptr_t)t.id), p, ImVec2(p.x + w, p.y + h), ImVec2(0, 0), ImVec2(1, 1),
                            IM_COL32_WHITE, w * 0.03f);
    } else {
        unsigned hue = 0;
        for (char ch : c.tag) hue = hue * 31 + (unsigned char)ch;
        float r, g, b;
        ImGui::ColorConvertHSVtoRGB((hue % 360) / 360.0f, 0.55f, 0.55f, r, g, b);
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(ImVec4(r, g, b, 1)), w * 0.03f);
        std::string label = std::string(key) == "stage_card" ? "Stage " + c.stage : c.title;
        dl->AddText(nullptr, 0, ImVec2(p.x + w * 0.06f, p.y + h * 0.4f), IM_COL32_WHITE, label.c_str(), nullptr, w * 0.88f);
    }
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), IM_COL32(255, 255, 255, 200), w * 0.03f, 0, std::max(2.0f, w * 0.008f));
}

void customs_screen() {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::SetNextWindowBgAlpha(0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##customs_screen", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();
    const Custom* now = custom_playing();
    if (!g_diff_set) { g_diff = now ? custom_difficulty() : 'h'; g_autoplay = autoplay() != 0; g_diff_set = true; }
    const auto& list = customs();
    if (now && !list.empty())
        for (size_t i = 0; i < list.size(); ++i) if (list[i].tag == now->tag && g_sel == 0) g_sel = (int)i;
    g_sel = list.empty() ? 0 : std::clamp(g_sel, 0, (int)list.size() - 1);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float fs = ImGui::GetFontSize(), t = (float)ImGui::GetTime();
    ImVec2 P = vp->WorkPos, S = vp->WorkSize;
    // the backdrop: the game's night-blue, the spinner turning large behind
    dl->AddRectFilledMultiColor(P, ImVec2(P.x + S.x, P.y + S.y), IM_COL32(12, 18, 48, 245), IM_COL32(40, 14, 60, 245),
                                IM_COL32(70, 20, 40, 245), IM_COL32(10, 30, 70, 245));
    spinner_back(dl, ImVec2(P.x + S.x * 0.86f, P.y + S.y * 0.82f), S.y * 0.45f, t * 0.25f, 0.10f);
    for (int i = 0; i < 6; ++i) {                   // stage-light beams
        float x = P.x + S.x * (0.1f + i * 0.17f) + std::sin(t * 0.4f + i) * S.x * 0.03f;
        dl->AddTriangleFilled(ImVec2(x, P.y), ImVec2(x - S.x * 0.08f, P.y + S.y), ImVec2(x + S.x * 0.08f, P.y + S.y), IM_COL32(255, 255, 255, 6));
    }
    // the header
    float hh = fs * 3.6f;
    dl->AddRectFilled(P, ImVec2(P.x + S.x, P.y + hh), IM_COL32(0, 0, 0, 120));
    dl->AddLine(ImVec2(P.x, P.y + hh), ImVec2(P.x + S.x, P.y + hh), IM_COL32(255, 200, 40, 200), 3);
    outlined(dl, fs * 2.4f, ImVec2(P.x + fs * 1.2f, P.y + fs * 0.5f), IM_COL32(255, 210, 40, 255), "CUSTOMS");
    dl->AddText(ImVec2(P.x + fs * 12.5f, P.y + fs * 1.4f), IM_COL32(220, 220, 235, 255),
                "Songs charted over the story's stages: their own mode, save and scores.");
    ImGui::SetCursorScreenPos(ImVec2(P.x + S.x - fs * 16, P.y + fs * 1.0f));
    ImGui::Checkbox("List view", &g_list_view);
    ImGui::SameLine();
    if (now && ImGui::Button("Back to campaign")) { preview_stop(); customs_back_to_campaign(); }
    if (now) ImGui::SameLine();
    if (ImGui::Button("  X  ")) { g_open = false; preview_stop(); }

    float top = P.y + hh + fs, bottom = P.y + S.y - fs * 4.2f;
    // ---- the song list (left)
    float lw = std::clamp(S.x * 0.38f, fs * 18, fs * 30);
    ImGui::SetCursorScreenPos(ImVec2(P.x + fs, top));
    ImGui::BeginChild("##songs", ImVec2(lw, bottom - top), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ImDrawList* ld = ImGui::GetWindowDrawList();
    float ch = fs * 4.4f;
    for (size_t i = 0; i < list.size(); ++i) {
        const Custom& c = list[i];
        ImGui::PushID((int)i);
        ImVec2 p = ImGui::GetCursorScreenPos();
        bool sel = (int)i == g_sel;
        if (ImGui::InvisibleButton("##card", ImVec2(lw - fs * 1.5f, ch - fs * 0.4f))) { g_sel = (int)i; }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) { preview_stop(); customs_launch(c, c.pick(g_diff), g_autoplay); }
        bool hov = ImGui::IsItemHovered();
        if (sel && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY();
        int sw = (int)i % 4;
        float shift = sel ? fs * 1.0f : hov ? fs * 0.4f : 0;
        ImVec2 a(p.x + shift, p.y), b(p.x + lw - fs * 1.5f, p.y + ch - fs * 0.4f);
        ImVec4 base = kSwap[sw];
        float dim = sel ? 0.75f : 0.38f;
        ld->AddRectFilledMultiColor(a, b, rgba(ImVec4(base.x * dim, base.y * dim, base.z * dim, 1), 0.95f),
                                    rgba(ImVec4(0.05f, 0.05f, 0.1f, 1), 0.85f), rgba(ImVec4(0.05f, 0.05f, 0.1f, 1), 0.85f),
                                    rgba(ImVec4(base.x * dim, base.y * dim, base.z * dim, 1), 0.95f));
        ld->AddRect(a, b, sel ? IM_COL32(255, 220, 60, 255) : IM_COL32(255, 255, 255, hov ? 160 : 60), fs * 0.3f, 0, sel ? 3.0f : 1.5f);
        float r = (ch - fs * 0.4f) * 0.36f;
        ImVec2 cc(a.x + r + fs * 0.6f, (a.y + b.y) * 0.5f);
        hit_circle(ld, cc, r, sw, (int)(i % 15) + 1);
        if (sel || hov) approach(ld, cc, r, 1.0f + std::fmod(t * 1.2f, 1.0f) * 1.2f, ImVec4(1, 1, 1, 1));
        float tx = cc.x + r + fs * 0.8f;
        ld->PushClipRect(a, b, true);
        outlined(ld, fs * 1.25f, ImVec2(tx, a.y + fs * 0.55f), IM_COL32(255, 255, 255, 255), c.title.c_str());
        ld->AddText(ImVec2(tx, a.y + fs * 2.1f), IM_COL32(210, 210, 225, 255), c.artist.c_str());
        CustomScore s = custom_best(c.tag, c.pick(g_diff));
        if (s.score) digits(ld, ImVec2(b.x - fs * 6.5f, a.y + fs * 2.2f), fs * 1.1f, s.score);
        ld->PopClipRect();
        ImGui::PopID();
    }
    if (list.empty()) {
        ImGui::Dummy(ImVec2(0, fs * 2));
        ImGui::PushTextWrapPos(lw - fs);
        ImGui::TextColored(ImVec4(1, 0.85f, 0.4f, 1), "No customs yet.");
        ImGui::TextWrapped("Import one below (a custom ROM, or a custom's folder someone shared), or make one in Customs Studio.");
        ImGui::PopTextWrapPos();
    }
    ImGui::EndChild();

    // ---- the selected song (right)
    if (!list.empty()) {
        const Custom& c = list[g_sel];
        float rx = P.x + fs * 2 + lw, rw = P.x + S.x - fs * 1.5f - rx;
        float pw = std::min(rw * 0.48f, (bottom - top) * 0.55f * 4 / 3);
        picture(dl, c, "art", ImVec2(rx, top), pw);
        picture(dl, c, "stage_card", ImVec2(rx + rw - pw, top), pw);
        dl->AddText(ImVec2(rx, top + pw * 0.75f + fs * 0.3f), IM_COL32(255, 220, 60, 255), "YOUR SONG");
        std::string rep = "REPLACES  " + (c.stage_index >= 0 ? song_title(c.stage_index) : c.replaces);
        dl->AddText(ImVec2(rx + rw - pw, top + pw * 0.75f + fs * 0.3f), IM_COL32(255, 220, 60, 255), rep.c_str());
        float y = top + pw * 0.75f + fs * 1.6f;
        // previews, under each picture
        std::string pc, po = asset(c, "preview_original");
        double ps = -1, plen = 0;
        custom_preview(c, pc, ps, plen);
        static int heard = -1;                      // the song whose preview was started on selection
        static Uint64 picked_at;
        if (heard != g_sel) { heard = g_sel; picked_at = SDL_GetTicks(); }
        else if (picked_at && SDL_GetTicks() - picked_at > 350) {   // settled on it: its preview plays
            picked_at = 0;
            if (!pc.empty() && !preview_playing(pc)) preview_play(pc, ps, plen);
        }
        ImGui::SetCursorScreenPos(ImVec2(rx, y));
        if (!pc.empty() && ImGui::Button(preview_playing(pc) ? "Stop##c" : "Preview", ImVec2(pw, 0))) preview_play(pc, ps, plen);
        ImGui::SetCursorScreenPos(ImVec2(rx + rw - pw, y));
        if (!po.empty() && ImGui::Button(preview_playing(po) ? "Stop##o" : "Original preview", ImVec2(pw, 0))) preview_play(po);
        y += fs * 2.2f;
        outlined(dl, fs * 2.0f, ImVec2(rx, y), IM_COL32(255, 255, 255, 255), c.title.c_str(), rw);
        y += fs * 2.3f;
        dl->AddText(nullptr, fs * 1.2f, ImVec2(rx, y), IM_COL32(210, 210, 230, 255), c.artist.c_str());
        y += fs * 2.2f;
        // the difficulties: a hit circle each, in its colour; the bests in the game's digits
        float r = fs * 1.6f, step = std::min(rw / 4, fs * 9);
        if (!c.has(g_diff)) g_diff = c.pick(g_diff);
        for (int k = 0; k < 4; ++k) {
            char d = kDiffs[k];
            ImVec2 cc(rx + step * k + r + fs * 0.5f, y + r);
            bool has = c.has(d), on = d == g_diff;
            ImGui::SetCursorScreenPos(ImVec2(cc.x - r, cc.y - r));
            ImGui::PushID(k);
            if (ImGui::InvisibleButton("##d", ImVec2(r * 2, r * 2)) && has) g_diff = d;
            ImGui::PopID();
            hit_circle(dl, cc, on ? r * 1.15f : r, has ? diff_swap(d) : 4, k + 1, has ? 1.0f : 0.35f);
            if (on) approach(dl, cc, r * 1.15f, 1.0f + std::fmod(t * 1.5f, 1.0f) * 1.1f, kSwap[diff_swap(d)]);
            std::string n = short_name(d);
            dl->AddText(ImVec2(cc.x + r * 1.3f, cc.y - fs * 1.1f), has ? IM_COL32(255, 255, 255, 255) : IM_COL32(140, 140, 150, 255), n.c_str());
            CustomScore s = custom_best(c.tag, d);
            if (has && s.score) digits(dl, ImVec2(cc.x + r * 1.3f, cc.y + fs * 0.1f), fs * 1.0f, s.score);
            else dl->AddText(ImVec2(cc.x + r * 1.3f, cc.y + fs * 0.1f), IM_COL32(150, 150, 160, 255), has ? "-" : "not charted");
        }
        y += r * 2 + fs * 1.2f;
        // this difficulty's best run: the judgement marks, each with its count
        CustomScore s = custom_best(c.tag, g_diff);
        const GameTex& jt = look().judge;
        float jw = fs * 2.6f;
        for (int k = 0; k < 4; ++k) {
            ImVec2 p(rx + k * (jw + fs * 3.2f), y);
            if (jt.id) dl->AddImage(ref(jt), p, ImVec2(p.x + jw, p.y + jw), ImVec2(k * 0.25f, 0), ImVec2(k * 0.25f + 0.25f, 1));
            else dl->AddText(p, IM_COL32_WHITE, k == 0 ? "300" : k == 1 ? "100" : k == 2 ? "50" : "miss");
            char x[16];
            std::snprintf(x, sizeof x, "x%d", s.grades[k]);
            outlined(dl, fs * 1.2f, ImVec2(p.x + jw + fs * 0.2f, p.y + jw * 0.3f), IM_COL32(255, 255, 255, 255), x);
        }
        if (s.cleared) outlined(dl, fs * 1.2f, ImVec2(rx + 4 * (jw + fs * 3.2f), y + jw * 0.3f), IM_COL32(120, 255, 140, 255), "CLEARED");
        y += jw + fs * 1.0f;
        // PLAY: a big hit circle, its ring closing on the beat
        float pr = std::min(fs * 3.4f, (bottom - y) * 0.42f);
        if (pr > fs * 1.2f) {
            ImVec2 pc2(rx + rw - pr * 1.6f, y + pr * 1.1f);
            ImGui::SetCursorScreenPos(ImVec2(pc2.x - pr, pc2.y - pr));
            ImGui::BeginDisabled(customs_preparing());
            bool go = ImGui::InvisibleButton("##play", ImVec2(pr * 2, pr * 2));
            bool hov = ImGui::IsItemHovered();
            ImGui::EndDisabled();
            hit_circle(dl, pc2, hov ? pr * 1.06f : pr, diff_swap(g_diff), 16);
            approach(dl, pc2, pr, 1.0f + std::fmod(t * 1.0f, 1.0f) * 1.2f, ImVec4(1, 1, 1, 1));
            const char* label = now && now->tag == c.tag ? "AGAIN" : "PLAY";
            float tw = ImGui::CalcTextSize(label).x * 1.6f;
            outlined(dl, fs * 1.6f, ImVec2(pc2.x - tw * 0.5f, pc2.y - fs * 0.8f), IM_COL32(255, 255, 255, 255), label);
            ImGui::SetCursorScreenPos(ImVec2(rx, y + pr * 0.6f));
            ImGui::Checkbox("Autoplay (no score kept)", &g_autoplay);
            if (customs_preparing())
                dl->AddText(ImVec2(rx, y + pr * 0.6f + fs * 2), IM_COL32(255, 200, 80, 255), "Preparing Customs for the first time...");
            bool enter = !ImGui::GetIO().WantTextInput && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));
            if ((go || enter) && !customs_preparing()) { preview_stop(); customs_launch(c, c.pick(g_diff), g_autoplay); }
        }
        // the keys: a song, a difficulty
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) g_sel = std::min(g_sel + 1, (int)list.size() - 1);
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) g_sel = std::max(g_sel - 1, 0);
        int di = (int)std::string("enhx").find(g_diff);
        for (int step2 : {-1, 1})
            if (ImGui::IsKeyPressed(step2 < 0 ? ImGuiKey_LeftArrow : ImGuiKey_RightArrow))
                for (int k = di + step2; k >= 0 && k < 4; k += step2)
                    if (c.has(kDiffs[k])) { g_diff = kDiffs[k]; break; }
    }
    // ---- the bottom strip: imports
    dl->AddRectFilled(ImVec2(P.x, bottom + fs * 0.4f), ImVec2(P.x + S.x, P.y + S.y), IM_COL32(0, 0, 0, 140));
    ImGui::SetCursorScreenPos(ImVec2(P.x + fs, bottom + fs * 1.0f));
    ImGui::BeginChild("##imports", ImVec2(S.x - fs * 2, P.y + S.y - bottom - fs * 1.2f), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    import_buttons();
    ImGui::EndChild();
    ImGui::End();
}

bool customs_escape() {
    if (!g_open) return false;
    g_open = false;
    preview_stop();
    return true;
}

void loading_screen() {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::SetNextWindowBgAlpha(1.0f);
    ImGui::Begin("##loading", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBringToFrontOnFocus);
    const Custom* c = custom_playing();
    float w = std::min(vp->Size.x * 0.6f, vp->Size.y * 0.6f * 4 / 3);
    ImGui::SetCursorPos(ImVec2((vp->Size.x - w) * 0.5f, vp->Size.y * 0.12f));
    image(*c, "art", w);
    char t[256];
    std::snprintf(t, sizeof t, "Loading  %s  (%s%s)...", c->title.c_str(), customs_difficulty_name(custom_difficulty()),
                  autoplay() ? ", autoplay" : "");
    ImGui::SetCursorPosX((vp->Size.x - ImGui::CalcTextSize(t).x) * 0.5f);
    ImGui::Text("%s", t);
    ImGui::End();
}

void failed_screen() {
    ImGui::OpenPopup("Customs##failed");
    if (ImGui::BeginPopupModal("Customs##failed", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("The way to the custom's stage did not go as expected.");
        ImGui::Text("(Customs mode drives the menus on a known save: see the log.)");
        if (ImGui::Button("Back to campaign")) customs_back_to_campaign();
        ImGui::EndPopup();
    }
}

void menu_button() {
    float x, y, w, h;
    if (!display_screen_rect(1, &x, &y, &w, &h)) display_screen_rect(0, &x, &y, &w, &h);
    float k = h / 192.0f;                               // the lower screen's top strip (EBA: above "Select Mission Type")
    float ax = game().menu_button_x;                    // its place across the strip (Ouendan 2: left of its banner)
    ImGui::SetNextWindowPos(ImVec2(x + 4 * k + (w - 8 * k) * ax, y), ImGuiCond_Always, ImVec2(ax, 0.0f));
    ImGui::Begin("##customs_button", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                                  ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
    ImGui::SetWindowFontScale(std::max(0.7f, k * 0.6f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.45f, 0.05f, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 0.6f, 0.15f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5 * k);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 2 * k));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * k, 0));
    if (ImGui::Button("  CUSTOMS  ")) g_open = true;    // as tall as its text
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(3);
    ImGui::End();
}

}  // namespace

void customs_ui_open() { g_open = true; }
bool customs_ui_escape() { return customs_escape(); }

// Each picture, after the options bar's menus (eba_ui.cpp).
void customs_ui_draw() {
    if (customs_autopilot()) { loading_screen(); return; }
    if (customs_autopilot_failed()) { failed_screen(); return; }
    if (customs_take_show_request()) g_open = true;
    static bool asked;                                  // --port customs-screen: open at the main menu (a test's)
    if (!asked && g_cfg.port.count("customs-screen") && scene_is_main_menu()) { asked = true; g_open = true; }
    if (!custom_playing() && !g_open && scene_is_main_menu()) menu_button();
    if (g_open) { if (g_list_view) customs_window(); else customs_screen(); }
    else if (g_preview) preview_stop();
}

}  // namespace eba
