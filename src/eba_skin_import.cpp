// The osu! skin import (Display > Look > Import osu! skin...): a .osk, or an
// unpacked skin's folder, made into a texture pack in the skins' folder (ndskit's
// texpack.cpp replaces the DS textures by hash). One import serves all three
// games: the pictures are named by each game's textures (eba_skin_layout.h),
// and the rings, the glow and the slider ball are the same in all three.
//
// What a skin's pictures become (osu!standard names, @2x preferred):
//   hitcircle + hitcircleoverlay + the digits + reversearrow   the circles, in four combo colours
//   approachcircle          the three rings       sliderfollowcircle      the glow ring
//   sliderb, sliderb0..9    the slider ball       hit300/100/50/0         the judgements
//   <score prefix>-x        the combo's "x" (EBA) spinner-circle, -spin   the spinner (EBA)
// Pictures only: the game's sounds stay. Nothing of the games goes into a pack.
//
// Option (ndsrun --port): skin-import=PATH (imports and selects it; a test's).
#include "eba.h"
#include "eba_skin_layout.h"
#include "display.h"
#include "imgui.h"
#include <SDL3/SDL.h>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "../third_party/stb/stb_image.h"       // for its zlib (a .osk is a zip)
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>

namespace eba {
namespace {

namespace fs = std::filesystem;
namespace lay = skinlayout;
using Bytes = std::vector<uint8_t>;

constexpr int S = 8;                            // a pack's pictures: 8x the DS texture

std::string lower(std::string s) {
    for (char& c : s) c = c == '\\' ? '/' : (char)std::tolower((unsigned char)c);
    return s;
}
std::string utf8(const fs::path& p) { auto u = p.generic_u8string(); return std::string(u.begin(), u.end()); }
fs::path path_of(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

Bytes read_file(const fs::path& p, size_t limit = 64u << 20) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) return {};
    auto n = f.tellg();
    if (n <= 0 || (size_t)n > limit) return {};
    Bytes b((size_t)n);
    f.seekg(0);
    f.read((char*)b.data(), n);
    return f ? b : Bytes();
}

// ---- a skin's files, by lower-case path within it (a zip's entries, or a folder's) --------
struct Files {
    std::map<std::string, std::function<Bytes()>> at;
    Bytes get(const std::string& name) const {
        auto i = at.find(lower(name));
        return i == at.end() ? Bytes() : i->second();
    }
};

uint32_t u16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
uint32_t u32(const uint8_t* p) { return u16(p) | u16(p + 2) << 16; }

// the zip's central directory: stored and deflated entries
bool zip_files(std::shared_ptr<Bytes> z, Files& out) {
    const Bytes& d = *z;
    if (d.size() < 22) return false;
    size_t end = 0;
    bool found = false;
    for (size_t i = d.size() - 21; i-- > 0 && i + 66000 > d.size();)
        if (u32(&d[i]) == 0x06054b50) { end = i; found = true; break; }
    if (!found) return false;
    size_t count = u16(&d[end + 10]), at = u32(&d[end + 16]);
    for (size_t e = 0; e < count; ++e) {
        if (at + 46 > d.size() || u32(&d[at]) != 0x02014b50) return false;
        uint32_t method = u16(&d[at + 10]), csize = u32(&d[at + 20]), usize = u32(&d[at + 24]);
        size_t nl = u16(&d[at + 28]), xl = u16(&d[at + 30]), cl = u16(&d[at + 32]), local = u32(&d[at + 42]);
        if (at + 46 + nl > d.size()) return false;
        std::string name((const char*)&d[at + 46], nl);
        at += 46 + nl + xl + cl;
        if (name.empty() || name.back() == '/' || usize > (64u << 20)) continue;
        out.at[lower(name)] = [z, method, csize, usize, local]() -> Bytes {
            const Bytes& d = *z;
            if (local + 30 > d.size() || u32(&d[local]) != 0x04034b50) return {};
            size_t data = local + 30 + u16(&d[local + 26]) + u16(&d[local + 28]);
            if (data + csize > d.size()) return {};
            if (method == 0) return Bytes(d.begin() + data, d.begin() + data + csize);
            if (method != 8 || !usize) return {};
            Bytes u(usize);
            int n = stbi_zlib_decode_noheader_buffer((char*)u.data(), (int)usize, (const char*)&d[data], (int)csize);
            return n == (int)usize ? u : Bytes();
        };
    }
    return true;
}

void folder_files(const fs::path& dir, Files& out) {
    std::error_code ec;
    int n = 0;
    for (fs::recursive_directory_iterator i(dir, fs::directory_options::skip_permission_denied, ec), e; !ec && i != e; i.increment(ec)) {
        if (i.depth() > 3) { i.disable_recursion_pending(); continue; }
        if (!i->is_regular_file(ec)) continue;
        if (++n > 20000) break;
        fs::path p = i->path();
        out.at[lower(utf8(p.lexically_relative(dir)))] = [p] { return read_file(p); };
    }
}

// the files re-rooted at the folder that has skin.ini (the shallowest), else at the one folder all are in
void reroot(Files& f) {
    std::string root;
    bool found = false;
    for (auto& [n, get] : f.at) {
        if (n != "skin.ini" && !(n.size() > 9 && n.compare(n.size() - 9, 9, "/skin.ini") == 0)) continue;
        std::string r = n.substr(0, n.size() - 8);
        if (!found || r.size() < root.size()) root = r, found = true;
    }
    if (!found && !f.at.empty()) {
        size_t s = f.at.begin()->first.find('/');
        if (s != std::string::npos) {
            std::string r = f.at.begin()->first.substr(0, s + 1);
            if (std::all_of(f.at.begin(), f.at.end(), [&](auto& kv) { return kv.first.compare(0, r.size(), r) == 0; })) root = r;
        }
    }
    if (root.empty()) return;
    Files g;
    for (auto& [n, get] : f.at)
        if (n.compare(0, root.size(), root) == 0) g.at[n.substr(root.size())] = get;
    f = std::move(g);
}

// ---- pictures: RGBA floats, the colour premultiplied by the alpha ------------------------
struct Img {
    int w = 0, h = 0;
    std::vector<float> p;
    Img() = default;
    Img(int w_, int h_) : w(w_), h(h_), p((size_t)w_ * h_ * 4, 0.0f) {}
    explicit operator bool() const { return w > 0; }
    float* at(int x, int y) { return &p[((size_t)y * w + x) * 4]; }
    const float* at(int x, int y) const { return &p[((size_t)y * w + x) * 4]; }
};

Img load_png(const Bytes& b) {
    if (b.empty()) return {};
    SDL_Surface* s = SDL_LoadPNG_IO(SDL_IOFromConstMem(b.data(), b.size()), true);
    SDL_Surface* c = s ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_ABGR8888) : nullptr;
    Img img;
    if (c && c->w > 0 && c->h > 0 && c->w <= 4096 && c->h <= 4096) {
        img = Img(c->w, c->h);
        for (int y = 0; y < c->h; ++y) {
            const uint8_t* r = (const uint8_t*)c->pixels + (size_t)y * c->pitch;
            for (int x = 0; x < c->w; ++x) {
                float a = r[x * 4 + 3] / 255.0f, *o = img.at(x, y);
                for (int k = 0; k < 3; ++k) o[k] = r[x * 4 + k] / 255.0f * a;
                o[3] = a;
            }
        }
    }
    SDL_DestroySurface(c);
    SDL_DestroySurface(s);
    return img;
}

bool save_png(const fs::path& path, const Img& img) {
    Bytes px((size_t)img.w * img.h * 4);
    for (size_t i = 0; i < (size_t)img.w * img.h; ++i) {
        float a = std::clamp(img.p[i * 4 + 3], 0.0f, 1.0f);
        for (int k = 0; k < 3; ++k)
            px[i * 4 + k] = (uint8_t)std::lround(a > 0 ? std::clamp(img.p[i * 4 + k] / a, 0.0f, 1.0f) * 255 : 0);
        px[i * 4 + 3] = (uint8_t)std::lround(a * 255);
    }
    SDL_Surface* s = SDL_CreateSurfaceFrom(img.w, img.h, SDL_PIXELFORMAT_ABGR8888, px.data(), img.w * 4);
    if (!s) return false;
    bool ok = SDL_SavePNG(s, utf8(path).c_str());
    SDL_DestroySurface(s);
    return ok;
}

// one direction of a Lanczos-3 resize (widened when shrinking)
Img pass(const Img& src, int n, bool across) {
    int from = across ? src.w : src.h, other = across ? src.h : src.w;
    Img out(across ? n : other, across ? other : n);
    double scale = (double)from / n, wide = std::max(1.0, scale), support = 3 * wide;
    const double pi = 3.14159265358979;
    std::vector<double> wt;
    for (int i = 0; i < n; ++i) {
        double c = (i + 0.5) * scale;
        int a = std::max(0, (int)std::floor(c - support)), b = std::min(from, (int)std::ceil(c + support));
        wt.assign(b - a, 0.0);
        double sum = 0;
        for (int j = a; j < b; ++j) {
            double t = (j + 0.5 - c) / wide, v = 0;
            if (std::fabs(t) < 1e-9) v = 1;
            else if (std::fabs(t) < 3) v = 3 * std::sin(pi * t) * std::sin(pi * t / 3) / (pi * pi * t * t);
            wt[j - a] = v, sum += v;
        }
        if (sum == 0) sum = 1;
        for (int o = 0; o < other; ++o) {
            float acc[4] = {0, 0, 0, 0};
            for (int j = a; j < b; ++j) {
                const float* s = across ? src.at(j, o) : src.at(o, j);
                float k = (float)(wt[j - a] / sum);
                for (int q = 0; q < 4; ++q) acc[q] += s[q] * k;
            }
            float* d = across ? out.at(i, o) : out.at(o, i);
            d[3] = std::clamp(acc[3], 0.0f, 1.0f);
            for (int q = 0; q < 3; ++q) d[q] = std::clamp(acc[q], 0.0f, d[3]);
        }
    }
    return out;
}
Img resize(const Img& in, int w, int h) {
    w = std::clamp(w, 1, 4096), h = std::clamp(h, 1, 4096);
    if (w == in.w && h == in.h) return in;
    return pass(pass(in, w, true), h, false);
}

// src over dst with its corner at (x, y); what falls outside is left out
void over(Img& dst, const Img& src, int x, int y) {
    for (int j = std::max(0, -y); j < src.h && y + j < dst.h; ++j)
        for (int i = std::max(0, -x); i < src.w && x + i < dst.w; ++i) {
            const float* s = src.at(i, j);
            float* d = dst.at(x + i, y + j);
            float k = 1 - s[3];
            for (int q = 0; q < 4; ++q) d[q] = s[q] + d[q] * k;
        }
}
// src scaled to size x size and centred at (cx, cy)
void centred(Img& dst, const Img& src, float cx, float cy, float size) {
    Img s = resize(src, (int)std::lround(size), (int)std::lround(size));
    over(dst, s, (int)std::lround(cx - s.w / 2.0f), (int)std::lround(cy - s.h / 2.0f));
}
// src fitted into the box (dst's pixels), its shape kept, centred
void fitted(Img& dst, const Img& src, float x0, float y0, float x1, float y1) {
    float k = std::min((x1 - x0) / src.w, (y1 - y0) / src.h);
    Img s = resize(src, (int)std::lround(src.w * k), (int)std::lround(src.h * k));
    over(dst, s, (int)std::lround((x0 + x1 - s.w) / 2), (int)std::lround((y0 + y1 - s.h) / 2));
}
Img tinted(Img img, const std::array<int, 3>& rgb) {
    for (size_t i = 0; i < img.p.size(); i += 4)
        for (int k = 0; k < 3; ++k) img.p[i + k] *= rgb[k] / 255.0f;
    return img;
}
Img trimmed(const Img& in) {
    int x0 = in.w, y0 = in.h, x1 = 0, y1 = 0;
    for (int y = 0; y < in.h; ++y)
        for (int x = 0; x < in.w; ++x)
            if (in.at(x, y)[3] > 0.004f) x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
    if (x1 <= x0) return {};
    Img out(x1 - x0, y1 - y0);
    for (int y = y0; y < y1; ++y) std::memcpy(out.at(0, y - y0), in.at(x0, y), (size_t)out.w * 4 * sizeof(float));
    return out;
}
// a picture's opaque pixels' distances from (cx, cy)
std::vector<float> radii(const Img& img, float cx, float cy) {
    std::vector<float> r;
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x)
            if (img.at(x, y)[3] > 0.5f) r.push_back(std::hypot(x + 0.5f - cx, y + 0.5f - cy));
    return r;
}
float median_ring(const Img& img) {             // a ring's mid radius, of its half width
    auto r = radii(img, img.w / 2.0f, img.h / 2.0f);
    if (r.empty()) return 1;
    std::nth_element(r.begin(), r.begin() + r.size() / 2, r.end());
    return std::max(0.1f, r[r.size() / 2] / (img.w / 2.0f));
}

// ---- the skin ------------------------------------------------------------------------------
struct OsuSkin {
    Files files;
    std::vector<std::array<int, 3>> combos;
    std::string circle_prefix = "default", score_prefix = "score";
    int overlap = -2;

    void read_ini() {
        Bytes b = files.get("skin.ini");
        std::istringstream in(std::string(b.begin(), b.end()));
        std::string line, section;
        std::map<std::string, std::array<int, 3>> cols;
        auto trim = [](std::string s) {
            size_t a = s.find_first_not_of(" \t\r\n"), z = s.find_last_not_of(" \t\r\n");
            return a == std::string::npos ? std::string() : s.substr(a, z - a + 1);
        };
        while (std::getline(in, line)) {
            if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
            if (size_t c = line.find("//"); c != std::string::npos) line.erase(c);
            line = trim(line);
            if (line.size() > 2 && line.front() == '[') { section = line; continue; }
            size_t c = line.find(':');
            if (c == std::string::npos) continue;
            std::string k = trim(line.substr(0, c)), v = trim(line.substr(c + 1));
            if (section == "[Colours]" && k.rfind("Combo", 0) == 0) {
                std::array<int, 3> col{};
                if (std::sscanf(v.c_str(), "%d , %d , %d", &col[0], &col[1], &col[2]) == 3) cols[k] = col;
            } else if (section == "[Fonts]") {
                if (k == "HitCirclePrefix" && !v.empty()) circle_prefix = v;
                else if (k == "ScorePrefix" && !v.empty()) score_prefix = v;
                else if (k == "HitCircleOverlap") overlap = std::clamp(std::atoi(v.c_str()), -512, 512);
            }
        }
        for (auto& [k, v] : cols) combos.push_back(v);
        if (combos.empty()) combos = {{255, 192, 0}, {0, 202, 0}, {18, 124, 255}, {242, 24, 57}};
    }
    // name's picture, @2x if the skin has it (scale: 2 then, else 1); animated ones by their first frame
    Img get(const std::string& name, int* scale = nullptr) const {
        if (scale) *scale = 1;
        for (const char* n : {"@2x.png", ".png", "-0@2x.png", "-0.png"}) {
            Img img = load_png(files.get(name + n));
            if (!img) continue;
            if (img.w <= 1 && img.h <= 1) return {};    // a 1x1 is a skin's "nothing here"
            if (scale && std::strstr(n, "@2x")) *scale = 2;
            return img;
        }
        return {};
    }
};

// the skin's digits of n side by side as osu! draws them (k_out: output pixels per @1x pixel)
Img number(const OsuSkin& skin, int n, float k_out) {
    std::vector<Img> d;
    for (char ch : std::to_string(n)) {
        int k = 1;
        Img img = skin.get(skin.circle_prefix + "-" + ch, &k);
        if (!img) return {};
        d.push_back(resize(img, (int)std::lround(img.w * k_out / k), (int)std::lround(img.h * k_out / k)));
    }
    int ov = (int)std::lround(skin.overlap * k_out), w = 0, h = 0;
    for (auto& i : d) w += i.w, h = std::max(h, i.h);
    w -= ov * (int)(d.size() - 1);
    Img out(std::clamp(w, 1, 2048), h);
    int x = 0;
    for (auto& i : d) over(out, i, x, (h - i.h) / 2), x += i.w - ov;
    return out;
}

std::string hex(uint64_t h) {
    char s[20];
    std::snprintf(s, sizeof s, "%016llx", (unsigned long long)h);
    return s;
}

// the pack's pictures into out: how many were made
int make_pack(const OsuSkin& skin, const fs::path& out) {
    int made = 0;
    auto save = [&](const std::string& name, const Img& img) {
        if (save_png(out / (name + ".png"), img)) ++made;
        else nds_note("eba skins: cannot write %s: %s", utf8(out / (name + ".png")).c_str(), SDL_GetError());
    };

    int kc = 1;
    Img circle = skin.get("hitcircle", &kc), overlay = skin.get("hitcircleoverlay"), arrow = skin.get("reversearrow");
    if (circle) {                               // the atlases: 4 x 8 cells of 32 texels
        auto r = radii(circle, circle.w / 2.0f, circle.w / 2.0f);
        float r_skin = r.empty() ? 1 : std::max(0.5f, *std::max_element(r.begin(), r.end()) / (circle.w / 2.0f));
        const int cell = 32 * S;
        float size = cell * 0.949f / r_skin, k_out = size / circle.w * kc;   // as big as the DS's circle
        std::map<int, Img> numbers;
        for (int n = 1; n < 16; ++n) numbers[n] = number(skin, n, k_out);
        for (const lay::Atlas& a : lay::kAtlases) {
            const std::array<int, 3>* colour = &skin.combos[0];
            long best = -1;
            for (auto& c : skin.combos) {
                long d = 0;
                for (int k = 0; k < 3; ++k) d += (long)(c[k] - a.body[k]) * (c[k] - a.body[k]);
                if (best < 0 || d < best) best = d, colour = &c;
            }
            Img face(cell, cell);
            centred(face, tinted(circle, *colour), cell / 2.0f, cell / 2.0f, size);
            if (overlay) centred(face, overlay, cell / 2.0f, cell / 2.0f, size);
            Img hd(128 * S, 256 * S);
            for (int row = 0; row < 8; ++row)
                for (int col = 0; col < 4; ++col) {
                    int x0 = col * cell, y0 = row * cell, n = row * 4 + col;
                    if (row == 7 && col < 3) {      // the reverse arrows, as big as the DS's
                        const lay::Box& b = a.arrow[col];
                        if (arrow) fitted(hd, arrow, b.x0 * S, b.y0 * S, b.x1 * S, b.y1 * S);
                        continue;
                    }
                    over(hd, face, x0, y0);
                    if (row < 4 && n > 0 && numbers[n]) {
                        const Img& num = numbers[n];
                        over(hd, num, x0 + (cell - num.w) / 2, y0 + (cell - num.h) / 2);
                    }
                }
            save(hex(a.hash), hd);
        }
    }

    if (Img ring = skin.get("approachcircle")) {
        float r_skin = median_ring(ring);
        for (const lay::Ring& a : lay::kApproach) {
            Img hd(a.w * S, a.h * S);
            centred(hd, ring, a.cx * S, a.cy * S, 2 * a.r * S / r_skin);
            save("s" + hex(a.shape), hd);
        }
    }

    Img glow = skin.get("sliderfollowcircle");
    if (glow) {                                 // made white: it takes the game's cycling colour
        float top = 0;
        for (size_t i = 0; i < glow.p.size(); i += 4)
            if (glow.p[i + 3] > 0) top = std::max(top, std::max({glow.p[i], glow.p[i + 1], glow.p[i + 2]}) / glow.p[i + 3]);
        for (size_t i = 0; i < glow.p.size(); i += 4) {
            float lum = std::max({glow.p[i], glow.p[i + 1], glow.p[i + 2]}) / std::max(top, 0.004f);
            glow.p[i] = glow.p[i + 1] = glow.p[i + 2] = std::min(lum, glow.p[i + 3]);
        }
        const lay::Ring& g = lay::kGlow;
        Img hd(g.w * S, g.h * S);
        centred(hd, glow, g.cx * S, g.cy * S, 2 * g.r * S / median_ring(glow));
        save("t" + hex(g.shape), hd);
    }

    std::vector<Img> ball;
    for (int i = 0; i < 10; ++i)
        if (Img f = skin.get("sliderb" + std::to_string(i))) ball.push_back(std::move(f));
    if (ball.empty())
        if (Img f = skin.get("sliderb")) ball.push_back(std::move(f));
    if (!ball.empty()) {
        const lay::Sheet& s = lay::kBall;
        Img hd(s.w * S, s.h * S);
        for (int f = 0; f < s.n; ++f)
            fitted(hd, ball[f * ball.size() / s.n], s.box[f].x0 * S, s.box[f].y0 * S, s.box[f].x1 * S, s.box[f].y1 * S);
        save("s" + hex(s.shape), hd);
    }

    // pictures trimmed to what shows, each into the DS's own box
    auto sheet = [&](const lay::Sheet& s, const std::vector<std::string>& names) {
        Img hd(s.w * S, s.h * S);
        bool any = false;
        for (size_t j = 0; j < names.size(); ++j) {
            Img pic = trimmed(skin.get(names[j]));
            const lay::Box& b = s.box[j];
            if (!pic || b.x1 <= b.x0) continue;
            fitted(hd, pic, b.x0 * S, b.y0 * S, b.x1 * S, b.y1 * S);
            any = true;
        }
        if (any) save("s" + hex(s.shape), hd);
    };
    for (const lay::Sheet& s : lay::kJudge) sheet(s, {"hit300", "hit100", "hit50", "hit0"});
    sheet(lay::kComboX, {skin.score_prefix + "-x"});
    sheet(lay::kSpinner, {"spinner-circle"});
    sheet(lay::kSpin, {"spinner-spin"});
    return made;
}

// a folder's name for the skin: the file's or folder's, without what the list hides or Windows refuses
std::string pack_name(const fs::path& source) {
    std::string ext = lower(utf8(source.extension()));
    std::string n = utf8(ext == ".osk" || ext == ".zip" ? source.stem() : source.filename());
    for (char& c : n)
        if ((unsigned char)c < 32 || std::strchr("<>:\"/\\|?*", c)) c = '-';
    while (!n.empty() && (n.front() == '_' || n.front() == '.' || n.front() == ' ')) n.erase(0, 1);
    while (!n.empty() && (n.back() == '.' || n.back() == ' ')) n.pop_back();
    return n.empty() ? "skin" : n;
}

// the import, whole: the pack's name ("": it failed, msg says why)
std::string import_skin(const std::string& path, std::string& msg) try {
    std::error_code ec;
    fs::path src = path_of(path);
    OsuSkin skin;
    std::string ext = lower(utf8(src.extension()));
    if (fs::is_directory(src, ec)) folder_files(src, skin.files);
    else if (ext == ".osk" || ext == ".zip") {
        auto z = std::make_shared<Bytes>(read_file(src, 512u << 20));
        if (!zip_files(z, skin.files)) { msg = "That .osk could not be read."; return ""; }
    } else {                                    // skin.ini or a picture picked: its folder
        src = src.parent_path();
        folder_files(src, skin.files);
    }
    reroot(skin.files);
    skin.read_ini();
    std::string name = pack_name(src);
    fs::path dir = path_of(skins_folder()) / path_of(name);
    if (fs::equivalent(dir, src, ec)) { msg = "That is already an imported skin."; return ""; }
    ec.clear();
    fs::create_directories(dir, ec);
    if (ec) { msg = "Cannot write to " + utf8(dir); return ""; }
    int n = make_pack(skin, dir);
    if (!n) {
        fs::remove(dir, ec);                    // only if it is empty
        msg = "No osu!standard pictures found in that skin (hitcircle, approachcircle, ...).";
        return "";
    }
    msg = "Imported " + name + " (" + std::to_string(n) + " pictures).";
    nds_note("eba skins: %s -> %s: %d pictures", path.c_str(), utf8(dir).c_str(), n);
    return name;
} catch (const std::exception& e) {
    msg = std::string("The skin could not be imported: ") + e.what();
    return "";
}

std::mutex g_mu;
std::string g_picked, g_done, g_msg;            // a path to import; the finished import's name; what to say
bool g_finished, g_busy;
uint64_t g_msg_until;

void picked(void*, const char* const* list, int) {
    if (!list || !list[0]) return;              // cancelled, or an error
    std::lock_guard<std::mutex> l(g_mu);
    g_picked = list[0];
}

void choose(const std::string& name) {
    skin().name = name;
    skins_apply();
}

}  // namespace

void skin_import_dialog() {
    static const SDL_DialogFileFilter kSkin[] = {{"osu! skin (.osk, or skin.ini in its folder)", "osk;ini;png"}};
    SDL_ShowOpenFileDialog(picked, nullptr, display_window(), kSkin, 1, nullptr, false);
}

void skin_import_now(const std::string& path) {
    std::string msg, name = import_skin(path, msg);
    nds_note("eba skins: %s", msg.c_str());
    if (!name.empty()) choose(name);
}

// each drawn frame: a picked skin imported on a thread of its own, then chosen; what happened shown
void skin_import_frame() {
    std::string path, name;
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (!g_busy && !g_picked.empty()) path.swap(g_picked), g_busy = true, g_msg = "Importing the skin...", g_msg_until = ~0ull;
        if (g_finished) name.swap(g_done), g_finished = g_busy = false, g_msg_until = SDL_GetTicks() + 6000;
    }
    if (!path.empty())
        std::thread([path] {
            std::string msg, name = import_skin(path, msg);
            std::lock_guard<std::mutex> l(g_mu);
            g_done = name, g_msg = msg, g_finished = true;
        }).detach();
    if (!name.empty()) {
        choose("");                             // the same name again: its pictures read anew
        choose(name);
        settings_save();
    }
    std::string msg;
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (!g_msg.empty() && SDL_GetTicks() < g_msg_until) msg = g_msg;
    }
    if (msg.empty()) return;
    ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y - 24), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::Begin("##skinmsg", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::TextUnformatted(msg.c_str());
    ImGui::End();
}

}  // namespace eba
