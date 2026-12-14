// Unlock All's save (eba_paths.cpp picks it): <game>_unlocked.sav, beside the
// campaign's, which it never writes.
//
// Made once from a fully unlocked save shipped beside the executable
// (unlock/<game>.dat), its scores wiped: every record it has cleared stays
// cleared (the map's tiers, the bonus songs and the difficulties read that),
// with no score, a D and no stats. Then, at each launch, the campaign's save
// is merged in: a record the campaign's beats (its score higher) is taken
// over, never the other way. So the campaign's bests carry into Unlock All,
// and nothing played on Unlock All ever reaches the campaign.
//
// The save, all three games (found 2026-12-09 on the three unlocked saves and
// the play folders' saves): a block of Game::save_block bytes, at 0 (after
// the 16-byte "--BKUPDEV HDR--") and again at the chip's end, its data the
// same in both; the progress (Game::Progress, as in RAM) at +0x10, its
// records at +0x20; a CRC-16 (0xA001, from 0) of +0x10 .. the end - 2 in the
// last two bytes. Both copies are written.
#include "eba.h"
#include <algorithm>
#include <climits>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace eba {
namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

uint16_t crc16(const uint8_t* p, size_t n) {
    uint16_t c = 0;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; ++i) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0xA001) : (uint16_t)(c >> 1);
    }
    return c;
}

int32_t get(const uint8_t* p) { int32_t v; std::memcpy(&v, p, 4); return v; }
void put(uint8_t* p, int32_t v) { std::memcpy(p, &v, 4); }

bool load(const std::string& path, uint32_t chip, Bytes& d) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    d.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    d.resize(chip, 0xFF);                           // a bigger file (an emulator's 512 KiB) cut to the chip
    return true;
}

// the block's valid copy, moved to 0 if only the chip end's is: false if neither is
bool valid(Bytes& d, uint32_t L) {
    auto ok = [&](size_t o) {
        uint16_t ck = (uint16_t)(d[o + L - 2] | d[o + L - 1] << 8);
        return crc16(&d[o + 0x10], L - 0x12) == ck;
    };
    size_t end = d.size() - L;
    if (ok(0)) return true;
    if (!ok(end)) return false;
    std::copy(d.begin() + end + 0x10, d.begin() + end + L, d.begin() + 0x10);
    return true;
}

void seal(Bytes& d, uint32_t L) {
    uint16_t ck = crc16(&d[0x10], L - 0x12);
    d[L - 2] = (uint8_t)ck;
    d[L - 1] = (uint8_t)(ck >> 8);
    size_t end = d.size() - L;
    std::copy(d.begin() + 0x10, d.begin() + L, d.begin() + end + 0x10);
}

bool write(const std::string& path, const Bytes& d) {
    std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary);
        if (!f) return false;
        f.write((const char*)d.data(), (std::streamsize)d.size());
        if (!f) return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    return !ec;
}

uint8_t* rec(Bytes& d, const Game::Progress& p, int stage, int diff) {
    return &d[0x20 + (size_t)stage * p.stage_stride + (size_t)diff * p.record];
}

// the bytes of a record that hold no score: the state's (and, in Ouendan 2, the byte after it)
bool keeps_state(const Game::Progress& p, uint32_t i) {
    return p.state >= 0 && (i == (uint32_t)p.state || i == (uint32_t)p.state + 1);
}

int wipe(Bytes& d, const Game& g) {
    const Game::Progress& p = g.progress;
    int n = 0;
    for (int st = 0; st < (int)g.stages.size(); ++st)
        for (int df = 0; df < p.records; ++df) {
            uint8_t* r = rec(d, p, st, df);
            if (p.three) {                          // three scores (-1: none), their ranks at +0x1F (0xFF: none)
                if (get(r) < 0) continue;
                put(r, 0); put(r + 4, -1); put(r + 8, -1);
                for (uint32_t i = 0xC; i < 0x1C; ++i) r[i] = 0;
                r[0x1F] = 4; r[0x20] = 0xFF; r[0x21] = 0xFF;
            } else {                                // the best rank (INT_MAX: not cleared), the best score
                if (get(r) == INT_MAX) continue;
                put(r, 4); put(r + 4, 0);
                for (uint32_t i = 8; i < p.record; ++i)
                    if (!keeps_state(p, i)) r[i] = 0;
            }
            ++n;
        }
    return n;
}

int merge(Bytes& u, const Bytes& v, const Game& g) {
    const Game::Progress& p = g.progress;
    int n = 0;
    for (int st = 0; st < (int)g.stages.size(); ++st)
        for (int df = 0; df < p.records; ++df) {
            uint8_t* a = rec(u, p, st, df);
            const uint8_t* b = rec(const_cast<Bytes&>(v), p, st, df);
            if (p.three) {                          // the campaign's best higher: its scores, stats and ranks
                if (get(b) < 0 || get(b) <= get(a)) continue;
                for (uint32_t i = 0; i < 0x1C; ++i) a[i] = b[i];
                for (uint32_t i = 0x1F; i < 0x22; ++i) a[i] = b[i];
                ++n;
            } else {                                // the better rank; the higher score with its stats
                int32_t rb = get(b), ra = get(a);
                if (rb == INT_MAX) continue;
                bool took = false;
                if (rb < ra) { put(a, rb); took = true; }
                if (ra == INT_MAX || get(b + 4) > get(a + 4)) {
                    for (uint32_t i = 4; i < p.record; ++i)
                        if (!keeps_state(p, i)) a[i] = b[i];
                    took = true;
                }
                n += took;
            }
        }
    return n;
}

}  // namespace

void unlock_save_prepare(const std::string& path, const std::string& campaign, const Game& g) {
    const uint32_t L = g.save_block, chip = g.save_size;
    if (!L || !g.progress.record) return;
    Bytes u;
    std::error_code ec;
    if (!fs::exists(path, ec)) {                    // the first time: the shipped unlocked save, its scores wiped
        fs::path seed = fs::path(exe_dir()) / "unlock" / (std::string(g.id) + ".dat");
        if (!load(seed.string(), chip, u) || !valid(u, L)) {
            nds_note("eba: Unlock All: no usable %s: the game makes its own save", seed.string().c_str());
            return;
        }
        int w = wipe(u, g);
        nds_note("eba: Unlock All: %s made from %s, %d records' scores wiped", path.c_str(), seed.string().c_str(), w);
    } else if (!load(path, chip, u) || !valid(u, L)) {
        nds_note("eba: Unlock All: %s does not read: left to the game", path.c_str());
        return;
    }
    Bytes v;
    int m = 0;
    if (load(campaign, chip, v) && valid(v, L)) m = merge(u, v, g);
    seal(u, L);
    if (!write(path, u)) { nds_note("eba: Unlock All: cannot write %s", path.c_str()); return; }
    nds_note("eba: Unlock All: %d records taken from the campaign's save %s", m, campaign.c_str());
}

}  // namespace eba
