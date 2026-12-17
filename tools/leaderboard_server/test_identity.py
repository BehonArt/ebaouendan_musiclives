"""The three games' shared leaderboard identity, against the worker on this PC (local_server.mjs):
nothing online, nothing of the player's touched (a portable copy of the build).

    python tools/leaderboard_server/test_identity.py        (short windows open: the boards need one)
"""
import json, os, shutil, subprocess, sys, time, urllib.error, urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WORK = os.path.join(ROOT, "build", "identity_test")
EXE = {"EBA": "build/recomp/b/ndsrun.exe", "OE1": "build/oe1/recomp/b/ndsrun.exe", "OE2": "build/oe2/recomp/b/ndsrun.exe"}
A, B, C, X = ("%02x" % n * 32 for n in (0xA1, 0xB2, 0xC3, 0xD4))
PORT = 8791
URL = "http://127.0.0.1:%d" % PORT


def call(path, data=None):
    q = urllib.request.Request(URL + path, None if data is None else json.dumps(data).encode(), {"content-type": "application/json"})
    try:
        return json.loads(urllib.request.urlopen(q, timeout=5).read())
    except urllib.error.HTTPError as e:
        return {"status": e.code, **json.loads(e.read())}


def score(token, name, game, chart, n):
    return call("/v1/score", dict(game=game, chart=chart, diff="n", mode="touch", name=name, token=token, provider="local", score=n, combo=5, version="1.3.4"))


class Server:
    def __init__(self, *opt):
        self.p = subprocess.Popen(["node", os.path.join(ROOT, "tools/leaderboard_server/local_server.mjs"), str(PORT), *opt],
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.p.stdout.readline()
    def __enter__(self): return self
    def __exit__(self, *a): self.p.kill(); self.p.wait()


def ini(p):
    return dict(l.rstrip("\n").split("=", 1) for l in open(p, encoding="utf-8") if "=" in l and l[0] != "#") if os.path.exists(p) else {}


def player(case, had, bests):
    d = os.path.join(WORK, case)
    shutil.rmtree(d, ignore_errors=True)
    for g in EXE:
        u = os.path.join(d, "userdata", g); os.makedirs(u)
        if g in had:
            open(os.path.join(u, "leaderboard.ini"), "w").write("shown=1\nurl=%s\nname=%s\ntoken=%s\n" % (URL, *had[g]))
        if g in bests:
            open(os.path.join(u, "leaderboard_bests.ini"), "w").write("".join("%s=%d\n" % kv for kv in bests[g].items()))
        shutil.copy(os.path.join(ROOT, EXE[g]), os.path.join(d, g + ".exe"))
    open(os.path.join(d, "portable.txt"), "w").close()
    return d


def play(d, game):
    env = dict(os.environ, PATH="C:\\msys64\\ucrt64\\bin;" + os.environ["PATH"])
    o = os.path.join(d, "out_" + game); os.makedirs(o, exist_ok=True)
    p = subprocess.run([os.path.join(d, game + ".exe"), os.path.join(ROOT, "roms", game + ".nds"), "--window", "--mute", "--vblanks", "420",
                        "--save", os.path.join(o, "t.sav"), "--out", o, "--no-dump"], cwd=d, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       text=True, errors="replace", timeout=90)
    open(os.path.join(o, "run.log"), "w", encoding="utf-8").write(p.stdout)
    return p.stdout


def ident(d): return ini(os.path.join(d, "userdata", "Leaderboard", "identity.ini"))
def left(d, g): return os.path.exists(os.path.join(d, "userdata", g, "leaderboard_unsent.ini"))
bad = 0
def check(what, ok, more=""):
    global bad
    bad += not ok
    print("  %s %s%s" % ("pass" if ok else "FAIL", what, "" if ok else "  " + str(more)), flush=True)


SAME = {"EBA": ("Tester", A), "OE1": ("Tester", B), "OE2": ("Tester", C)}
OE1 = {"OE1/s01/n/touch": 5000, "OE1/s02/n/touch": 6000}
for opt in (["--without-link"], []):
    with Server(*opt):
        print("one name in three games, opened in Ouendan 1 first", opt)
        score(A, "Tester", "EBA", "SS01", 111)
        check("(the bug: the second game is refused)", score(B, "Tester", "OE1", "s01", 5000).get("error") == "name taken")
        d = player("same" + ("_old" if opt else ""), SAME, {"EBA": {"EBA/SS01/n/touch": 111}, "OE1": OE1})
        play(d, "OE1"); s = call("/dump")
        check("Ouendan 1's bests are on the boards", [x["score"] for x in s["scores"] if x["game"] == "OE1"] == [5000, 6000], s)
        check("one account", len(s["accounts"]) == 1, s["accounts"])
        check("nothing waiting", not left(d, "OE1"))
        n = s["clears"]; play(d, "EBA"); play(d, "OE1"); s = call("/dump")
        check("nothing sent twice", s["clears"] == n, (n, s))
        i = ident(d)
        check("no token lost", {i["token"], *i["old"].strip(",").split(",")} == {A, B, C}, i)
        check("the older file has the shared token", ini(os.path.join(d, "userdata", "OE1", "leaderboard.ini"))["token"] == i["token"])
        if opt: check("the owner's token is the shared one", i["token"] == A, i)
with Server():
    print("a different name in each game")
    score(A, "Agent-a1a1", "EBA", "SS01", 111); score(B, "Tester", "OE1", "s01", 5000); score(C, "Agent-c3c3", "OE2", "OS01", 7)
    score(C, "Agent-c3c3", "EBA", "SS01", 222)
    d = player("names", {"EBA": ("Agent-a1a1", A), "OE1": ("Tester", B), "OE2": ("Agent-c3c3", C)}, {"OE1": OE1})
    play(d, "EBA"); s = call("/dump")
    check("the chosen name wins", ident(d)["name"] == "Tester", ident(d))
    check("joined to one account, the best kept", [a["name"] for a in s["accounts"]] == ["Tester"] and {(x["game"], x["score"]) for x in s["scores"]} == {("EBA", 222), ("OE1", 5000), ("OE2", 7)}, s)
    check("every clear kept", s["clears"] == 4, s)
    play(d, "OE1"); s = call("/dump")
    check("the missing best sent", ("OE1", 6000) in {(x["game"], x["score"]) for x in s["scores"]}, s)
    print("a name someone else owns")
    call("/reset"); score(X, "Tester", "EBA", "SS02", 9)
    d = player("taken", SAME, {"OE1": OE1})
    play(d, "OE1"); s = call("/dump")
    check("theirs is untouched", len(s["scores"]) == 1 and s["scores"][0]["score"] == 9, s)
    check("yours wait", left(d, "OE1"))
    f = os.path.join(d, "userdata", "Leaderboard", "identity.ini"); t = open(f).read()
    open(f, "w", encoding="utf-8").write(t.replace("name=Tester", "name=Tester2")); play(d, "OE1"); s = call("/dump")
    check("sent under a new name", sum(x["name"] == "Tester2" for x in s["scores"]) == 2 and not left(d, "OE1"), s)
    print("a new player"); call("/reset")
    d = player("new", {}, {}); play(d, "EBA"); a = ident(d); play(d, "OE2")
    check("the same identity in the second game", len(a["token"]) == 64 and ident(d) == a, (a, ident(d)))
    check("a join needs real tokens", call("/v1/link", {"token": "zz", "old": []}).get("status") == 400)
print("offline, then online")
d = player("offline", {"OE1": ("Tester", B)}, {"OE1": OE1}); play(d, "OE1")
check("kept while offline", left(d, "OE1"))
with Server():
    play(d, "OE1"); s = call("/dump")
    check("sent once online", len(s["scores"]) == 2 and not left(d, "OE1"), s)
print("%d failed" % bad)
sys.exit(bool(bad))
