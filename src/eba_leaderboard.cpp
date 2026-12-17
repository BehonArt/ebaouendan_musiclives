// Leaderboards for the vanilla songs (all three games): a panel at the left of the
// window during a song, outside the DS screens when there is room (osu!-style), with
// the run's live score climbing the board. Tab shows or hides it (Game > Leaderboard).
//
// Each stage and difficulty has two boards: touch (the mouse or a touch screen as the
// stylus: red) and Button mode (a gamepad or keys: blue). A song counts for Button
// mode once Button mode has played a note in it.
//
// What counts: a clear of a story or bonus stage, the game as made: no Customs (they get
// boards of their own later, by the custom's hash), no autoplay, no replay, no assist
// (approach, hit circle, No-Fail).
//
// Offline (no server set), the board holds your own best of each mode, kept in
// leaderboard_bests.ini in the data folder. With a server (leaderboard.ini's url=, or
// Game > Leaderboard settings), clears are sent to it and the board shows its top
// scores; tools/leaderboard_server/ is that server (a Cloudflare Worker and its D1
// database), its API in its README.
//
// The player: a name (yours to set) and a random token made on the first run, which
// owns that name on the server, the same for the three games (Leaderboard/identity.ini).
// Until v1.3.4 each game made a token of its own, so the server refused a name's second
// game: those tokens are kept as `old`, the one that owns the name becomes the shared one,
// and the bests that never got there are sent again. A clear waits in
// leaderboard_unsent.ini until the server has it. The identity is meant to be RecompLauncher's when the
// launcher offers one (its SDK has none yet): the server then keys scores by it, with the
// same boards (tools/leaderboard_server/README.md, "Accounts").
#include "eba.h"
#ifndef EBA_LEADERBOARD_URL
#define EBA_LEADERBOARD_URL ""
#endif
#include "display.h"
#include "imgui.h"
#include "cJSON.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif

namespace eba {
namespace {

struct Entry { std::string name; long long score = 0; int rank = 0; };
struct Board {
    std::vector<Entry> top;             // the server's, best first
    int you_rank = 0;                   // your place on it (0: not on it)
    long long you_best = 0;
    bool asked = false, loaded = false;
    std::string error;
};
struct Config {
    bool shown = true;
    std::string url, name, token;       // name, token: shared by the three games
    std::vector<std::string> old;       // tokens the games made before they shared one
    bool linked = false;                // the server has joined the old ones' accounts to this one
    bool synced = false;                // this game's bests from before were looked for on the server
} cfg;
struct Unsent { std::string key; long long score = 0; int combo = 0; };   // combo -1: a best from before, sent if the server lacks it

std::mutex g_mu;                        // boards (the network thread fills them)
std::map<std::string, Board> g_boards;
std::map<std::string, long long> g_local;   // key -> your best here
std::vector<Unsent> g_unsent;           // clears the server does not have yet, oldest first
bool g_sending;                         // a thread is sending them
std::string g_refused;                  // why the server does not take your scores ("" while it does)
bool g_loaded_cfg;
bool g_settings_open;
uint64_t g_notice_until;                // the "shown / hidden" notice

// the song being played
struct Run {
    bool song = false, counts = false, armed = false, after = false;
    int stage = -1, diff = -1;
    long long score = 0;
    int combo = 0;
    const char* why = "";               // why it does not count
} run;

std::string file(const char* n) { std::string d = data_dir(); return d.empty() ? "" : d + n; }

std::map<std::string, std::string> read_ini(const std::string& p) {
    std::map<std::string, std::string> v;
    std::ifstream f(p);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t e = line.find('=');
        if (e != std::string::npos && line[0] != '#') v[line.substr(0, e)] = line.substr(e + 1);
    }
    return v;
}

void save_cfg() {
    std::string p = file("leaderboard.ini");
    if (p.empty() || !g_cfg.window) return;
    if (FILE* f = std::fopen(p.c_str(), "w")) {
        std::fprintf(f, "# Leaderboards (eba_leaderboard.cpp). The token owns your name on the server: keep it private.\n");
        std::fprintf(f, "# (name and token: a copy of Leaderboard/identity.ini's, for older versions)\n");
        std::fprintf(f, "shown=%d\nurl=%s\nname=%s\ntoken=%s\nsynced=%d\n", cfg.shown ? 1 : 0, cfg.url == EBA_LEADERBOARD_URL ? "" : cfg.url.empty() ? "off" : cfg.url.c_str(), cfg.name.c_str(),
                     cfg.token.c_str(), cfg.synced ? 1 : 0);
        std::fclose(f);
    }
}

std::string identity_file() { return shared_dir("Leaderboard") + "identity.ini"; }

void save_identity() {                              // written beside, then put in its place: the token cannot be made again
    if (!g_cfg.window) return;
    std::string p = identity_file(), t = p + ".tmp";
    FILE* f = std::fopen(t.c_str(), "w");
    if (!f) { nds_note("eba leaderboard: cannot write %s", p.c_str()); return; }
    std::fprintf(f, "# Who you are on the leaderboards, in all three games. The token owns your name on the server: keep it private.\n");
    std::fprintf(f, "name=%s\ntoken=%s\nlinked=%d\nold=", cfg.name.c_str(), cfg.token.c_str(), cfg.linked ? 1 : 0);
    for (auto& o : cfg.old) std::fprintf(f, "%s,", o.c_str());
    std::fprintf(f, "\n");
    bool ok = !std::ferror(f);
    ok = std::fclose(f) == 0 && ok;
    std::error_code ec;
    if (ok) std::filesystem::rename(t, p, ec);
    if (!ok || ec) nds_note("eba leaderboard: cannot save %s", p.c_str());
}

void save_unsent() {                                // (with g_mu held)
    std::string p = file("leaderboard_unsent.ini");
    if (p.empty() || !g_cfg.window) return;
    std::error_code ec;
    if (g_unsent.empty()) { std::filesystem::remove(p, ec); return; }
    if (FILE* f = std::fopen(p.c_str(), "w")) {
        for (auto& u : g_unsent) std::fprintf(f, "%s %lld %d\n", u.key.c_str(), u.score, u.combo);
        std::fclose(f);
    }
}

void save_local() {
    std::string p = file("leaderboard_bests.ini");
    if (p.empty() || !g_cfg.window) return;
    if (FILE* f = std::fopen(p.c_str(), "w")) {
        for (auto& [k, v] : g_local) std::fprintf(f, "%s=%lld\n", k.c_str(), v);
        std::fclose(f);
    }
}

bool is_token(const std::string& t) {
    return t.size() >= 32 && t.size() <= 64 && t.find_first_not_of("0123456789abcdef") == std::string::npos;
}
bool made_up(const std::string& name, const std::string& token) {   // the name given with a token, not one chosen
    return name.empty() || (token.size() >= 4 && name == "Agent-" + token.substr(token.size() - 4));
}

// The shared identity; the first time, made from what the games had of their own: a name the
// player chose over one given, this game's over the others', every other token kept in `old`.
void load_identity(const std::string& my_name, const std::string& my_token) {
    auto v = read_ini(identity_file());
    cfg.name = v["name"];
    cfg.token = v["token"];
    cfg.linked = v["linked"] == "1";
    std::string t;
    for (char c : v["old"] + ",") { if (c != ',') t += c; else { if (is_token(t)) cfg.old.push_back(t); t.clear(); } }
    std::vector<std::pair<std::string, std::string>> had = {{my_name, my_token}};
    for (const char* id : {"EBA", "OE1", "OE2"})
        if (std::string(id) != game().id) { auto o = read_ini(shared_dir(id) + "leaderboard.ini"); had.push_back({o["name"], o["token"]}); }
    if (!is_token(cfg.token)) {
        for (int chosen = 1; chosen >= 0 && !is_token(cfg.token); --chosen)
            for (auto& [n, k] : had)
                if (is_token(k) && (!chosen || !made_up(n, k))) { cfg.name = n; cfg.token = k; break; }
    }
    for (auto& [n, k] : had)                        // (also a token an older version makes later)
        if (is_token(k) && k != cfg.token && std::find(cfg.old.begin(), cfg.old.end(), k) == cfg.old.end()) {
            cfg.old.push_back(k);
            cfg.linked = false;
        }
}

void send_unsent();

void load() {
    if (g_loaded_cfg) return;
    g_loaded_cfg = true;
    auto v = read_ini(file("leaderboard.ini"));
    cfg.shown = !v.count("shown") || v["shown"] != "0";
    // url= empty: the release's server; "off": offline, which stays so across restarts
    cfg.url = v["url"].empty() ? EBA_LEADERBOARD_URL : v["url"] == "off" ? "" : v["url"];
    cfg.synced = v["synced"] == "1";
    load_identity(v["name"], v["token"]);
    while (!cfg.url.empty() && cfg.url.back() == '/') cfg.url.pop_back();
    if (!is_token(cfg.token)) {                     // made once: it owns the name on the server
        std::random_device rd;
        char hex[65];
        for (int i = 0; i < 32; ++i) std::snprintf(hex + 2 * i, 3, "%02x", (unsigned)(rd() & 0xFF));
        cfg.token = hex;
    }
    if (cfg.name.empty()) {                         // never the PC's user name: boards are public
        char tag[16];
        std::snprintf(tag, sizeof tag, "Agent-%.4s", cfg.token.c_str() + cfg.token.size() - 4);
        cfg.name = tag;
    }
    save_identity();
    for (auto& [k, s] : read_ini(file("leaderboard_bests.ini"))) g_local[k] = std::atoll(s.c_str());
    {
        std::ifstream f(file("leaderboard_unsent.ini"));
        Unsent u;
        while (f >> u.key >> u.score >> u.combo) g_unsent.push_back(u);
    }
    if (!cfg.synced && !cfg.url.empty()) {          // once: the bests a refused name or a lost connection kept from the server
        for (auto& [k, s] : g_local) g_unsent.push_back({k, s, -1});
        cfg.synced = true;
        save_unsent();
    }
    save_cfg();
    send_unsent();
}

// ---- the network (WinHTTP, on threads of their own) ----------------------------------------
#ifdef _WIN32
std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}
#endif

// GET (post empty) or POST JSON; the body, status 0 when it never reached the server
std::string http(const std::string& url, const std::string& post, int& status) {
    status = 0;
    std::string body;
#ifdef _WIN32
    std::wstring w = wide(url);
    URL_COMPONENTS u{};
    u.dwStructSize = sizeof u;
    wchar_t host[256] = {}, path[2048] = {};
    u.lpszHostName = host; u.dwHostNameLength = 255;
    u.lpszUrlPath = path; u.dwUrlPathLength = 2047;
    wchar_t extra[2048] = {};
    u.lpszExtraInfo = extra; u.dwExtraInfoLength = 2047;
    if (!WinHttpCrackUrl(w.c_str(), 0, 0, &u)) return body;
    HINTERNET s = WinHttpOpen(wide("eba-recomp/" EBA_VERSION).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return body;
    WinHttpSetTimeouts(s, 4000, 4000, 6000, 8000);
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    bool p = !post.empty();
    std::wstring full = std::wstring(path) + extra;
    HINTERNET q = c ? WinHttpOpenRequest(c, p ? L"POST" : L"GET", full.c_str(), nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    if (q) {
        const wchar_t* hdr = L"Content-Type: application/json\r\n";
        if (WinHttpSendRequest(q, p ? hdr : WINHTTP_NO_ADDITIONAL_HEADERS, p ? (DWORD)-1L : 0,
                               p ? (LPVOID)post.data() : WINHTTP_NO_REQUEST_DATA, (DWORD)post.size(), (DWORD)post.size(), 0) &&
            WinHttpReceiveResponse(q, nullptr)) {
            DWORD code = 0, len = sizeof code;
            WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code,
                                &len, WINHTTP_NO_HEADER_INDEX);
            status = (int)code;
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(q, &avail) && avail && body.size() < (1u << 20)) {
                size_t at = body.size();
                body.resize(at + avail);
                DWORD got = 0;
                if (!WinHttpReadData(q, body.data() + at, avail, &got)) break;
                body.resize(at + got);
            }
        }
        WinHttpCloseHandle(q);
    }
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
#else
    (void)url; (void)post;
#endif
    return body;
}

std::string enc(const std::string& s) {
    std::string r;
    char b[4];
    for (unsigned char ch : s) {
        if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.') r += (char)ch;
        else { std::snprintf(b, sizeof b, "%%%02X", ch); r += b; }
    }
    return r;
}

const char* mode_name(bool button) { return button ? "button" : "touch"; }

std::string key(int stage, int diff, bool button) {
    const auto& st = game().stages;
    std::string stem = stage >= 0 && stage < (int)st.size() ? st[stage] : "?";
    return std::string(game().id) + "/" + stem + "/" + "enhx"[diff & 3] + "/" + mode_name(button);
}

// "EBA/SS05/n/touch" -> the query of the server's API
std::string query(const std::string& k) {
    size_t a = k.find('/'), b = k.find('/', a + 1), c = k.find('/', b + 1);
    return "game=" + enc(k.substr(0, a)) + "&chart=" + enc(k.substr(a + 1, b - a - 1)) + "&diff=" + k.substr(b + 1, c - b - 1) +
           "&mode=" + k.substr(c + 1);
}

void fetch(const std::string& k) {
    if (cfg.url.empty()) return;
    std::string url;
    {
        std::lock_guard<std::mutex> l(g_mu);
        Board& b = g_boards[k];
        if (b.asked) return;
        b.asked = true;
        url = cfg.url + "/v1/board?" + query(k) + "&limit=50&token=" + cfg.token;
    }
    std::thread([k, url] {
        int status = 0;
        std::string body = http(url, "", status);
        Board nb;
        nb.asked = true;
        if (status == 200) {
            if (cJSON* root = cJSON_Parse(body.c_str())) {
                cJSON* e;
                int i = 0;
                cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(root, "entries")) {
                    Entry x;
                    cJSON* n = cJSON_GetObjectItemCaseSensitive(e, "name");
                    cJSON* s = cJSON_GetObjectItemCaseSensitive(e, "score");
                    cJSON* r = cJSON_GetObjectItemCaseSensitive(e, "rank");
                    if (cJSON_IsString(n)) x.name = n->valuestring;
                    if (cJSON_IsNumber(s)) x.score = (long long)s->valuedouble;
                    x.rank = cJSON_IsNumber(r) ? r->valueint : ++i;
                    nb.top.push_back(x);
                }
                cJSON* you = cJSON_GetObjectItemCaseSensitive(root, "you");
                if (cJSON_IsObject(you)) {
                    cJSON* r = cJSON_GetObjectItemCaseSensitive(you, "rank");
                    cJSON* s = cJSON_GetObjectItemCaseSensitive(you, "score");
                    if (cJSON_IsNumber(r)) nb.you_rank = r->valueint;
                    if (cJSON_IsNumber(s)) nb.you_best = (long long)s->valuedouble;
                }
                nb.loaded = true;
                cJSON_Delete(root);
            } else nb.error = "the server's answer did not read";
        } else nb.error = status ? "the server said " + std::to_string(status) : "offline";
        std::lock_guard<std::mutex> l(g_mu);
        g_boards[k] = nb;
    }).detach();
}

std::string score_json(const std::string& k, const std::string& name, const std::string& token, long long score, int combo) {
    cJSON* o = cJSON_CreateObject();
    size_t a = k.find('/'), b = k.find('/', a + 1), c = k.find('/', b + 1);
    cJSON_AddStringToObject(o, "game", k.substr(0, a).c_str());
    cJSON_AddStringToObject(o, "chart", k.substr(a + 1, b - a - 1).c_str());
    cJSON_AddStringToObject(o, "diff", k.substr(b + 1, c - b - 1).c_str());
    cJSON_AddStringToObject(o, "mode", k.substr(c + 1).c_str());
    cJSON_AddStringToObject(o, "name", name.c_str());
    cJSON_AddStringToObject(o, "token", token.c_str());
    cJSON_AddStringToObject(o, "provider", "local");      // later "recomplauncher", with its identity
    cJSON_AddNumberToObject(o, "score", (double)score);
    cJSON_AddNumberToObject(o, "combo", std::max(0, combo));
    cJSON_AddStringToObject(o, "version", EBA_VERSION);
    char* s = cJSON_PrintUnformatted(o);
    std::string post = s ? s : "";
    cJSON_free(s);
    cJSON_Delete(o);
    return post;
}

// what the server holds for a token on a board (0: nothing); false when it did not answer
bool held(const Config& c, const std::string& k, const std::string& token, long long& score) {
    int status = 0;
    std::string body = http(c.url + "/v1/board?" + query(k) + "&limit=1&token=" + token, "", status);
    score = 0;
    cJSON* root = status == 200 ? cJSON_Parse(body.c_str()) : nullptr;
    if (!root) return false;
    cJSON* s = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "you"), "score");
    if (cJSON_IsNumber(s)) score = (long long)s->valuedouble;
    cJSON_Delete(root);
    return true;
}

// the old tokens' accounts joined to the shared one's (a server without /v1/link: asked again next time)
void link_old(const Config& c) {
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "token", c.token.c_str());
    cJSON* l = cJSON_AddArrayToObject(o, "old");
    for (auto& t : c.old) cJSON_AddItemToArray(l, cJSON_CreateString(t.c_str()));
    char* s = cJSON_PrintUnformatted(o);
    std::string post = s ? s : "";
    cJSON_free(s);
    cJSON_Delete(o);
    int status = 0;
    http(c.url + "/v1/link", post, status);
    nds_note("eba leaderboard: the games' accounts joined: %d", status);
    if (status != 200) return;
    std::lock_guard<std::mutex> l2(g_mu);
    cfg.linked = true;
    save_identity();
}

// one clear to the server: true when it has it, or never will (it is then done with)
bool send_one(const Config& c, const Unsent& u) {
    std::vector<std::string> tokens = c.old;
    tokens.insert(tokens.begin(), c.token);
    if (u.combo < 0)
        for (auto& t : tokens) {
            long long s = 0;
            if (!held(c, u.key, t, s)) return false;
            if (s >= u.score) return true;
        }
    for (auto& t : tokens) {
        int status = 0;
        std::string body = http(c.url + "/v1/score", score_json(u.key, c.name, t, u.score, u.combo), status);
        nds_note("eba leaderboard: %s sent: %d", u.key.c_str(), status);
        bool taken = status == 409 && body.find("name taken") != std::string::npos;
        std::lock_guard<std::mutex> l(g_mu);
        if (taken) { g_refused = "the name " + c.name + " is someone else's: pick another (Game > Leaderboard settings)"; continue; }
        if (status == 200) {
            g_refused.clear();
            if (t != cfg.token && cfg.name == c.name) {   // the token that owns the name: the shared one from now on
                cfg.old.erase(std::remove(cfg.old.begin(), cfg.old.end(), t), cfg.old.end());
                cfg.old.push_back(cfg.token);
                cfg.token = t;
                save_identity();
                save_cfg();
            }
            return true;
        }
        if (body.find("bad name") != std::string::npos) {
            g_refused = "the server takes names of 2 to 20 letters and digits (Game > Leaderboard settings)";
            return false;
        }
        return status == 400;                       // a score it will never take
    }
    return false;
}

void send_unsent() {
    std::lock_guard<std::mutex> l(g_mu);
    if (cfg.url.empty() || g_sending || (g_unsent.empty() && (cfg.linked || cfg.old.empty()))) return;
    g_sending = true;
    std::thread([] {
        bool link = true;
        for (;;) {
            Config c;
            Unsent u;
            bool any;
            {
                std::lock_guard<std::mutex> l(g_mu);
                c = cfg;
                any = !g_unsent.empty();
                if (any) u = g_unsent.front();
                if (!any && !(link && !c.linked && !c.old.empty())) { g_sending = false; return; }
            }
            if (link && !c.linked && !c.old.empty()) { link = false; link_old(c); continue; }
            bool done = send_one(c, u);
            {
                std::lock_guard<std::mutex> l(g_mu);
                if (!done) { g_sending = false; return; }   // offline or refused: kept for the next clear or start
                g_unsent.erase(g_unsent.begin());
                save_unsent();
                g_boards[u.key].asked = false;      // asked again with the new score in it
            }
            fetch(u.key);
        }
    }).detach();
}

void submit(const std::string& k, long long score, int combo) {
    if (cfg.url.empty()) return;
    {
        std::lock_guard<std::mutex> l(g_mu);
        g_unsent.push_back({k, score, combo});
        if (g_unsent.size() > 500) g_unsent.erase(g_unsent.begin());
        save_unsent();
    }
    send_unsent();
}

bool button_now() { return tap_mode_used() || (buttons().on && !run.song); }

// ---- the panel -------------------------------------------------------------------------------
struct Row { int rank; std::string name; long long score; bool live, you; };

std::vector<Row> rows(const std::string& k, std::string& note) {
    Board b;
    std::string refused;
    {
        std::lock_guard<std::mutex> l(g_mu);
        refused = g_refused;
        auto it = g_boards.find(k);
        if (it != g_boards.end()) b = it->second;
    }
    std::vector<Row> r;
    if (cfg.url.empty()) note = "offline: your own bests";
    else if (!refused.empty()) note = "your scores are not being taken:\nsee Game > Leaderboard settings";
    else if (!b.loaded) note = b.error.empty() ? "loading..." : b.error;
    for (auto& e : b.top) r.push_back({e.rank, e.name, e.score, false, e.name == cfg.name});
    auto lb = g_local.find(k);
    bool you_listed = std::any_of(r.begin(), r.end(), [](const Row& x) { return x.you; });
    if (!you_listed) {
        long long best = std::max(b.you_best, lb == g_local.end() ? 0 : lb->second);
        if (best > 0) r.push_back({b.you_rank, cfg.name + " (best)", best, false, true});
    }
    std::stable_sort(r.begin(), r.end(), [](const Row& a, const Row& c) { return a.score > c.score; });
    // the live score, in its place
    Row live{0, cfg.name, run.score, true, true};
    size_t at = 0;
    while (at < r.size() && r[at].score >= run.score) ++at;
    r.insert(r.begin() + at, live);
    for (size_t i = 0; i < r.size(); ++i) r[i].rank = (int)i + 1;
    return r;
}

void panel() {
    if (!cfg.shown || !run.song || !run.counts || run.stage < 0) return;
    bool button = tap_mode_used();
    std::string k = key(run.stage, run.diff, button);
    fetch(k);
    std::string note;
    std::vector<Row> r = rows(k, note);
    // what to show: the top 3, then a window round the live score (8 rows in all)
    std::vector<size_t> pick;
    size_t me = 0;
    for (size_t i = 0; i < r.size(); ++i) if (r[i].live) me = i;
    for (size_t i = 0; i < r.size() && i < 3; ++i) pick.push_back(i);
    size_t from = me > 2 ? me - 2 : 0;
    for (size_t i = std::max<size_t>(from, 3); i < r.size() && pick.size() < 8; ++i) pick.push_back(i);

    ImGuiViewport* vp = ImGui::GetMainViewport();
    float fs = ImGui::GetFontSize();
    float x0 = vp->WorkPos.x + vp->WorkSize.x, y0 = 0, w, h;
    for (int s = 0; s < 2; ++s) {
        float sx, sy, sw, sh;
        if (display_screen_rect(s, &sx, &sy, &sw, &sh) && sw > 0) { x0 = std::min(x0, sx); y0 = sy; }
    }
    float margin = x0 - vp->WorkPos.x;
    w = std::clamp(margin - fs * 1.2f, fs * 11, fs * 15);
    bool outside = margin >= fs * 12;               // room beside the screens: else over the screen's left edge, fainter
    float row_h = fs * 2.3f;
    h = row_h * pick.size() + fs * 2.6f;
    float px = vp->WorkPos.x + (outside ? (margin - w) * 0.5f : fs * 0.4f);
    float py = vp->WorkPos.y + std::max(fs, (vp->WorkSize.y - h) * 0.5f);
    (void)y0;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    float a = outside ? 1.0f : 0.6f;
    ImVec4 mc = button ? ImVec4(0.22f, 0.48f, 0.95f, 1) : ImVec4(0.92f, 0.22f, 0.25f, 1);   // red touch, blue button
    auto col = [&](ImVec4 c, float alpha) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * alpha * a)); };
    // the header: mode, song, difficulty
    const char* d = game().difficulties[run.diff & 3] ? game().difficulties[run.diff & 3] : "";
    std::string head = std::string(button ? "BUTTON" : "TOUCH") + "  " + song_title(run.stage) + "  " + d;
    dl->AddRectFilled(ImVec2(px, py), ImVec2(px + w, py + fs * 1.6f), col(mc, 0.9f), fs * 0.3f, ImDrawFlags_RoundCornersTop);
    dl->PushClipRect(ImVec2(px, py), ImVec2(px + w, py + fs * 1.6f), true);
    dl->AddText(ImVec2(px + fs * 0.5f, py + fs * 0.3f), col(ImVec4(1, 1, 1, 1), 1), head.c_str());
    dl->PopClipRect();
    float y = py + fs * 1.8f;
    for (size_t i : pick) {
        const Row& e = r[i];
        ImVec4 bg = e.live ? ImVec4(0.95f, 0.75f, 0.2f, 1) : ImVec4(mc.x * 0.45f, mc.y * 0.45f, mc.z * 0.45f, 1);
        float inset = e.live ? 0 : fs * 0.3f;
        dl->AddRectFilled(ImVec2(px + inset, y), ImVec2(px + w, y + row_h - fs * 0.25f), col(bg, e.live ? 0.95f : 0.8f), fs * 0.25f);
        if (e.you && !e.live) dl->AddRect(ImVec2(px + inset, y), ImVec2(px + w, y + row_h - fs * 0.25f), col(ImVec4(1, 0.85f, 0.4f, 1), 1), fs * 0.25f);
        char rank[16], score[32];
        std::snprintf(rank, sizeof rank, "#%d", e.rank);
        std::snprintf(score, sizeof score, "%lld", e.score);
        ImU32 tc = e.live ? col(ImVec4(0.1f, 0.08f, 0.05f, 1), 1) : col(ImVec4(1, 1, 1, 1), 1);
        dl->AddText(ImVec2(px + inset + fs * 0.4f, y + fs * 0.45f), tc, rank);
        dl->PushClipRect(ImVec2(px, y), ImVec2(px + w - fs * 0.3f, y + row_h), true);
        dl->AddText(ImVec2(px + inset + fs * 2.6f, y + fs * 0.1f), tc, e.name.c_str());
        dl->AddText(nullptr, fs * 1.15f, ImVec2(px + inset + fs * 2.6f, y + fs * 1.0f), tc, score);
        dl->PopClipRect();
        y += row_h;
    }
    if (!note.empty()) dl->AddText(ImVec2(px + fs * 0.4f, y + fs * 0.1f), col(ImVec4(0.8f, 0.8f, 0.85f, 1), 0.9f), note.c_str());
}

void notice() {
    if (SDL_GetTicks() > g_notice_until) return;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    float fs = ImGui::GetFontSize();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const char* t1 = "IN-GAME LEADERBOARD";
    const char* t2 = cfg.shown ? "shown" : "hidden";
    float w = fs * 12, h = fs * 3.4f;
    ImVec2 p(vp->WorkPos.x + vp->WorkSize.x - w - fs, vp->WorkPos.y + vp->WorkSize.y - h - fs * 4);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(15, 15, 22, 220), fs * 0.5f);
    dl->AddText(ImVec2(p.x + (w - ImGui::CalcTextSize(t1).x) * 0.5f, p.y + fs * 0.4f), IM_COL32(230, 230, 240, 255), t1);
    dl->AddText(nullptr, fs * 1.3f, ImVec2(p.x + (w - ImGui::CalcTextSize(t2).x * 1.3f) * 0.5f, p.y + fs * 1.4f),
                IM_COL32(255, 255, 255, 255), t2);
    dl->AddText(ImVec2(p.x + w - fs * 2.3f, p.y + h - fs * 1.2f), IM_COL32(150, 150, 160, 255), "Tab");
}

void settings_window() {
    if (!g_settings_open) return;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30, 0), ImGuiCond_Appearing);
    if (ImGui::Begin("Leaderboards", &g_settings_open, ImGuiWindowFlags_NoCollapse)) {
        static char name[32], url[256];
        if (ImGui::IsWindowAppearing()) {
            std::snprintf(name, sizeof name, "%s", cfg.name.c_str());
            std::snprintf(url, sizeof url, "%s", cfg.url.c_str());
        }
        ImGui::TextWrapped("Your clears of the story's songs, as the game was made (no Customs, autoplay, replays "
                           "or assists), on two boards each: touch (red) and Button mode (blue). Tab shows or "
                           "hides the board in a song.");
        if (ImGui::Checkbox("Show the board in songs (Tab)", &cfg.shown)) save_cfg();
        ImGui::InputText("Name", name, sizeof name);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The same in all three games: 2 to 20 letters, digits, spaces, _ . or -");
        {
            std::lock_guard<std::mutex> l(g_mu);
            if (!g_refused.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.75f, 0.3f, 1));
                ImGui::TextWrapped("Your scores are not being taken: %s. They are kept here and sent once they can be.", g_refused.c_str());
                ImGui::PopStyleColor();
            }
        }
        ImGui::InputText("Server", url, sizeof url);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Empty: offline, the board shows your own bests.");
        bool save = ImGui::Button("Save");
        if (EBA_LEADERBOARD_URL[0] && cfg.url != EBA_LEADERBOARD_URL) {
            ImGui::SameLine();
            if (ImGui::Button("Back to the online boards")) {
                std::snprintf(url, sizeof url, "%s", EBA_LEADERBOARD_URL);
                save = true;
            }
        }
        if (save) {
            {
                std::lock_guard<std::mutex> l(g_mu);
                cfg.name = name;
                cfg.url = url;
                while (!cfg.url.empty() && cfg.url.back() == '/') cfg.url.pop_back();
                save_identity();
                save_cfg();
                g_refused.clear();
                g_boards.clear();
            }
            send_unsent();
        }
    }
    ImGui::End();
}

}  // namespace

// The vanilla songs' titles (the boards' header), by the story's stage index; a stem when not known.
std::string song_title(int stage) {
    const auto& st = game().stages;
    if (stage < 0 || stage >= (int)st.size()) return "?";
    return song_title_of(game().id, st[stage], stage);
}

std::string song_title_of(const std::string& id, const std::string& stem, int stage) {
    static const std::map<std::string, const char*> kEBA = {
        {"SS01", "Walkie Talkie Man"}, {"SS02", "Makes No Difference"}, {"SS03", "September"},
        {"SS04", "I Was Born to Love You"}, {"SS05", "Rock This Town"}, {"SS06", "Sk8er Boi"},
        {"SS07", "The Anthem"}, {"SS08", "Canned Heat"}, {"SS09", "Highway Star"}, {"SS10", "YMCA"},
        {"SS11", "Material Girl"}, {"SS12", "You're the Inspiration"}, {"SS13", "La La"}, {"SS14", "Survivor"},
        {"SS15A", "Without a Fight"}, {"SS15B", "Jumpin' Jack Flash"}, {"SSB01", "ABC"}, {"SSB02", "Believe"},
        {"SSB03", "Let's Dance"}};
    static const std::map<std::string, const char*> kOE2 = {   // rom_hacking/ouendan2/STORY_MODE_SONGS_OE2.md (by ear)
        {"OS01", "Zenryoku Shounen"}, {"OS02", "Real Life Real Heart"}, {"OS03", "Kibun Joujou"}, {"OS04", "Okuru Kotoba"},
        {"OS05", "Music Hour"}, {"OS06", "Pop Star"}, {"OS07", "Bambina"}, {"OS08", "Go My Way"}, {"OS09", "Samurai Blue"},
        {"OS10", "Julia ni Heartbreak"}, {"OS11", "Shounen Heart"}, {"OS12", "Believe"}, {"OS13", "Zoku"},
        {"OS14", "Bang! Bang! Vacances!"}, {"OS15A", "Countdown"}, {"OS15B", "Sekai wa Sore o Ai to Yobundaze"},
        {"OSB01", "Glamorous Sky"}, {"OSB02", "Going Under Ground"}, {"OSB03", "Monkey Magic"}};
    static const char* kOE1[] = {"Loop & Loop", "Koi no Dance Site", "Guts Da Ze!!", "Melody", "Linda Linda",
        "Kokoro Odoru", "Atsuki Kodo no Hate", "Thrill", "Taisetsu na Mono", "Neraiuchi", "One Night Carnival",
        "Over the Distance", "Taiyo ga Moeteiru", "Shanghai Honey", "Ready Steady Go"};   // s01-s15 (STORY_MODE_SONGS_OE1.md)
    const std::map<std::string, const char*>* t = id == "EBA" ? &kEBA : id == "OE2" ? &kOE2 : nullptr;
    if (t) {
        auto it = t->find(stem);
        if (it != t->end()) return it->second;
    }
    if (id == "OE1" && stage >= 0 && stage < 15) return kOE1[stage];
    return stem;
}

bool leaderboard_key(int scancode) {
    if (scancode != SDL_SCANCODE_TAB) return false;
    for (int k : buttons().keys)
        if (k == SDL_SCANCODE_TAB) return false;    // Tab is a hit key: the menu still toggles it
    load();
    cfg.shown = !cfg.shown;
    save_cfg();
    g_notice_until = SDL_GetTicks() + 1500;
    return true;
}

bool& leaderboard_shown() { load(); return cfg.shown; }
void leaderboard_settings_open() { load(); g_settings_open = true; }
void leaderboard_saved() { save_cfg(); }

void leaderboard_frame(uint64_t) {
    if (!g_cfg.window) return;
    load();
    const Game& g = game();
    bool song = scene_is_song();
    uint32_t s = g.session ? rd(g.session) : 0;
    if (!in_main(s)) s = 0;
    if (song && !run.song) {                        // a song starts
        run = Run();
        run.song = true;
        run.counts = !custom_playing();
        run.why = run.counts ? "" : "a custom";
        run.stage = s ? (int)(rd(s + g.stage) & 0xFF) : -1;
        run.diff = s ? (int)rd(s) & 3 : 0;
        if (run.stage < 0 || run.stage >= (int)g.stages.size()) { run.counts = false; run.why = "no stage"; }
        nds_note("eba leaderboard: a song starts: stage %d, difficulty %d, %s%s%s", run.stage, run.diff,
                 run.counts ? "counts" : "does not count (", run.counts ? "" : run.why, run.counts ? "" : ")");
    }
    if (song) {
        const Assists& as = assists();
        const char* why = autoplay() ? "autoplay" : replay_playing() ? "a replay"
                        : s && g.autoplay && rd(s + g.autoplay) ? "the game's autoplay"
                        : s && g.replaying && rd(s + g.replaying) ? "the game's replay"
                        : as.no_fail ? "No-Fail" : as.approach_pct ? "the approach assist" : as.hit_extra ? "the hit circle assist"
                        : nullptr;
        if (why && run.counts) { run.counts = false; run.why = why; nds_note("eba leaderboard: this song does not count (%s)", why); }
        if (s && g.score) run.score = (int32_t)rd(s + g.score);
        if (s && g.combo) run.combo = std::max(run.combo, (int)rh(s + g.combo));
        run.armed = run.counts;
    }
    if (!song && run.song) {                        // the song is over: what comes next says cleared or not
        uint32_t sc = scene();
        if (sc && !run.after) {
            run.after = true;
            bool cleared = sc == g.scenes.ending || sc == g.scenes.results;
            if (cleared && run.armed && run.score > 0) {
                std::string k = key(run.stage, run.diff, tap_mode_used());
                long long& best = g_local[k];
                if (run.score > best) { best = run.score; save_local(); }
                submit(k, run.score, run.combo);
                nds_note("eba leaderboard: %s cleared, %lld", k.c_str(), run.score);
            }
            run.song = false;
        }
    }
}

void leaderboard_draw() {
    if (!g_cfg.window) return;
    load();
    panel();
    notice();
    settings_window();
}

}  // namespace eba
