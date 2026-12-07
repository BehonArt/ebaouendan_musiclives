// The game's own pictures, read from the player's cartridge for the port's screens
// (the Customs screen): the gameplay textures in data/3d (hit circles, approach rings,
// judgements, digits, the spinner), each LZ10-compressed raw GX texels with a palette
// file beside them (rom_hacking/tools/skin_tex.py has the formats). Nothing of the
// games ships: they are decoded from the ROM the run plays, once, into GL textures.
#include "eba.h"
#include "gl.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace eba {
namespace {

std::vector<uint8_t> g_rom;
std::map<std::string, uint16_t> g_files;    // path -> file id
bool g_read;

uint32_t u32(size_t o) { return o + 4 <= g_rom.size() ? g_rom[o] | g_rom[o + 1] << 8 | g_rom[o + 2] << 16 | (uint32_t)g_rom[o + 3] << 24 : 0; }
uint16_t u16(size_t o) { return o + 2 <= g_rom.size() ? (uint16_t)(g_rom[o] | g_rom[o + 1] << 8) : 0; }

void walk(uint32_t fnt, uint16_t dir, const std::string& path, int depth) {
    if (depth > 16) return;
    size_t e = fnt + 8u * (dir & 0xFFF);
    size_t p = fnt + u32(e);
    uint16_t fid = u16(e + 4);
    while (p < g_rom.size()) {
        uint8_t b = g_rom[p++];
        if (!b) break;
        std::string n(reinterpret_cast<const char*>(&g_rom[p]), std::min<size_t>(b & 0x7F, g_rom.size() - p));
        p += b & 0x7F;
        if (b & 0x80) { walk(fnt, u16(p), path + n + "/", depth + 1); p += 2; }
        else g_files[path + n] = fid++;
    }
}

void read_rom() {
    if (g_read) return;
    g_read = true;
    std::ifstream f(g_cfg.rom, std::ios::binary);
    g_rom.assign(std::istreambuf_iterator<char>(f), {});
    if (g_rom.size() < 0x200) return;
    walk(u32(0x40), 0xF000, "", 0);
}

std::vector<uint8_t> lz10(const std::vector<uint8_t>& d) {
    if (d.size() < 4 || d[0] != 0x10) return d;     // stored as is
    size_t n = d[1] | d[2] << 8 | d[3] << 16, i = 4;
    std::vector<uint8_t> out;
    out.reserve(n);
    while (out.size() < n && i < d.size()) {
        uint8_t flags = d[i++];
        for (int b = 0; b < 8 && out.size() < n && i < d.size(); ++b) {
            if (flags & (0x80 >> b)) {
                if (i + 1 >= d.size()) return out;
                int x = d[i] << 8 | d[i + 1];
                i += 2;
                size_t len = (x >> 12) + 3, back = (x & 0xFFF) + 1;
                if (back > out.size()) return out;
                for (size_t k = 0; k < len && out.size() < n; ++k) out.push_back(out[out.size() - back]);
            } else out.push_back(d[i++]);
        }
    }
    return out;
}

}  // namespace

std::vector<uint8_t> rom_file(const std::string& path) {
    read_rom();
    auto it = g_files.find(path);
    if (it == g_files.end()) return {};
    size_t fat = u32(0x48) + 8u * it->second;
    uint32_t a = u32(fat), b = u32(fat + 4);
    if (b <= a || b > g_rom.size()) return {};
    return lz10(std::vector<uint8_t>(g_rom.begin() + a, g_rom.begin() + b));
}

// a data/3d texture (name: "marker"), with one of its palettes ("marker_b"): fmt 3 (16
// colours) or 2 (4 colours), w x h; colour 0 clear. {0} when the cartridge has none.
GameTex game_texture(const std::string& name, const std::string& pal, int fmt, int w, int h) {
    static std::map<std::string, GameTex> cache;
    std::string k = name + "@" + pal;
    auto c = cache.find(k);
    if (c != cache.end()) return c->second;
    GameTex t;
    std::vector<uint8_t> tex = rom_file("data/3d/" + name + ".ntft_");
    std::vector<uint8_t> p = rom_file("data/3d/" + pal + ".ntfp_");
    int bpp = fmt == 2 ? 2 : 4;
    if (tex.size() >= (size_t)w * h * bpp / 8 && p.size() >= 4) {
        std::vector<uint32_t> px((size_t)w * h);
        int per = 8 / bpp, mask = (1 << bpp) - 1;
        for (size_t i = 0; i < px.size(); ++i) {
            int v = tex[i / per] >> ((i % per) * bpp) & mask;
            if (!v || (size_t)v * 2 + 1 >= p.size()) { px[i] = 0; continue; }
            uint16_t c5 = (uint16_t)(p[v * 2] | p[v * 2 + 1] << 8);
            uint32_t r = (c5 & 31) * 255 / 31, g = (c5 >> 5 & 31) * 255 / 31, b = (c5 >> 10 & 31) * 255 / 31;
            px[i] = r | g << 8 | b << 16 | 0xFFu << 24;
        }
        glCreateTextures(GL_TEXTURE_2D, 1, &t.id);
        glTextureStorage2D(t.id, 1, GL_RGBA8, w, h);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTextureSubImage2D(t.id, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        glTextureParameteri(t.id, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTextureParameteri(t.id, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        t.w = w;
        t.h = h;
        nds_note("eba romgfx: %s (%s) %dx%d from the cartridge", name.c_str(), pal.c_str(), w, h);
    } else nds_note("eba romgfx: no %s / %s on this cartridge", name.c_str(), pal.c_str());
    return cache[k] = t;
}

}  // namespace eba
