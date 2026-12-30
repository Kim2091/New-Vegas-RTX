#!/usr/bin/env python3
"""test_report.py [case ...]: tests the problem report (docs/problem-report.md) with the built files, without the game.
report_testgame.exe plays the game: it writes logs, shows frames and ends in many ways, and report_testproxy.exe passes for
FalloutNV.exe with the real d3d9.dll. This script then reads the zip.
Works in build/report-test with a Wine prefix of its own there, which it deletes. Run it on a hidden display, since windows open."""
import getpass, os, re, shutil, struct, subprocess, sys, time, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
BUILT, WORK = ROOT + "/build/release", ROOT + "/build/report-test"
USER = getpass.getuser()
ENV = dict(os.environ, WINEPREFIX=WORK + "/prefix", WINEDEBUG="-all", WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d")
for name in ("FNV_PROXY_REPORTER", "FNV_PROXY_COMMANDS"): ENV.pop(name, None)
LOGS = {"report_testgame_trace.log", "nvse.log", "nvse-plugins/some_mod.log", "remix-dxvk.log", "bridge32.log", "bridge64.log"}
CONFIG = {"config/" + n for n in ("rtx.conf", "user.conf", "dxvk.conf", "bridge.conf", "nvtf.ini", "Fallout.ini", "FalloutPrefs.ini", "FalloutCustom.ini")}
ALWAYS = LOGS | CONFIG | {"session.txt", "loadorder.txt", "VERSION.txt"}

# How the game ends: the exit code, the sentence in session.txt, the window's heading (None: no window), the kinds of files that come on top.
CASES = {
    "quit": (0, "closed normally", None, ()),
    "cleared": (0, "closed normally", None, ()),
    "crash": (0xC0000005, "It crashed: see crash-", "New Vegas RTX crashed.", ("crash-.txt", "crash-.dmp")),
    "crash-thread": (0xC0000005, "It crashed: see crash-", "New Vegas RTX crashed.", ("crash-.txt", "crash-.dmp")),
    "crash-thrown": (0xE06D7363, "It crashed: see crash-", "New Vegas RTX crashed.", ("crash-.txt", "crash-.dmp")),
    "crash-quitting": (0xC0000005, "It crashed while it was closing", None, ("crash-.txt", "crash-.dmp")),
    "caught": (0, "closed normally, after a crash that another mod caught", None, ("crash-.txt", "crash-.dmp")),
    "failfast": (0xC0000409, "too suddenly for a crash report", "New Vegas RTX crashed.", ()),
    "hang": (1, "no longer responded", "New Vegas RTX stopped responding.", ("hang-.dmp",)),
    "pause": (0, "closed normally", None, ("hang-.dmp",)),
    "loading": (0, "closed normally", None, ()),
    "behind": (0, "closed normally", None, ()),
    "killed": (1, "ended from outside", "New Vegas RTX closed unexpectedly.", ()),
    "error": (3, "ended itself with an error", "New Vegas RTX closed unexpectedly.", ()),
}
failures = 0


def check(good, what):
    global failures
    failures += not good
    print(("  ok    " if good else "  WRONG ") + what)


def put(path, text, age=0):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f: f.write(text)
    if age: os.utime(path, (time.time() - age,) * 2)


def wine(*words, env=ENV):
    # Not through a pipe: Wine hands it on to the reporter, which would keep it open.
    with open(WORK + "/output.txt", "w+", errors="replace") as out:
        done = subprocess.run(["wine", *words], env=env, stdout=out, stderr=subprocess.DEVNULL, timeout=120)
        out.seek(0)
        return done.returncode, out.read()


def make_game(folder):
    shutil.rmtree(folder, ignore_errors=True)
    for name in ("rtx.conf", "user.conf", "dxvk.conf", ".trex/bridge.conf", "Data/NVSE/Plugins/NVTF.ini", "Documents/Fallout.ini", "Documents/FalloutPrefs.ini",
                 "Documents/FalloutCustom.ini"):
        put(f"{folder}/{name}", f"[{name}]\nsPath=C:\\Users\\{USER.upper()}\\Documents\n", 5000)
    put(folder + "/VERSION.txt", "New Vegas RTX, test 1. A test version.\nmore\n", 5000)
    put(folder + "/old_mod.log", "of another day\n", 5000)
    put(folder + "/Crash Logs/old.log", "of another day\n", 5000)
    os.makedirs(folder + "/rtx-remix/logs/archive")
    for name in ("report_testgame.exe", "NewVegasRTX-Reporter.exe"): shutil.copy(f"{BUILT}/{name}", folder)


def exception_in(dump):
    """The code of the exception stream (6) of a minidump, or None."""
    magic, _, count, at = struct.unpack_from("<4sIII", dump)
    if magic != b"MDMP": raise ValueError("not a minidump")
    streams = [struct.unpack_from("<III", dump, at + 12 * i) for i in range(count)]
    return next((struct.unpack_from("<I", dump, where + 8)[0] for kind, _, where in streams if kind == 6), None)


def run(case):
    code, sentence, heading, extra = CASES[case]
    folder = f"{WORK}/{case}"
    print(f"{case}")
    make_game(folder)
    if case == "cleared": put(folder + "/d3d9.dll", "stands for the proxy", 5000)
    ended, said = wine(folder + "/report_testgame.exe", case)
    check(ended == code & 0xFF, f"the game ended with {code:x}")
    check("made by process" in said, "the reporter was started")
    if case not in ("quit", "cleared", "caught", "pause", "loading", "behind", "hang", "killed", "error", "failfast"):
        check(os.path.exists(folder + "/other-handler.log"), "the other mod's crash handler ran too")
    if heading:
        window = wine(folder + "/report_testgame.exe", "--window")[1]
        check(heading in window and "NewVegasRTX-report_" in window, "the window came: " + " | ".join(l.strip() for l in window.splitlines()[1:] if l.strip()))
    # A window that should not be there would keep the reporter from ending.
    try:
        subprocess.run(["wineserver", "-w"], env=ENV, timeout=40)
        check(True, "the reporter ended")
    except subprocess.TimeoutExpired:
        check(False, "the reporter ended")
        subprocess.run(["wineserver", "-k"], env=ENV)
    archive = folder + "/rtx-remix/logs/archive"
    zips = os.listdir(archive)
    check(len(zips) == 1 and re.fullmatch(r"NewVegasRTX-report_\d{4}-\d\d-\d\d_\d\d-\d\d-\d\d\.zip", zips[0]) is not None, f"one zip: {zips}")
    if len(zips) != 1: return
    with zipfile.ZipFile(f"{archive}/{zips[0]}") as z:
        check(z.testzip() is None, f"it reads back without an error, {os.path.getsize(archive + '/' + zips[0])} bytes")
        files = {i.filename: z.read(i) for i in z.infolist()}
        sizes = {i.filename: (i.file_size, i.compress_size) for i in z.infolist()}
    kinds = {re.sub(r"\d{4}-\d\d-\d\d_\d\d-\d\d-\d\d(-\d)?", "", n) for n in files}
    wanted = ALWAYS | set(extra) | ({"wide.log", "long.log"} if case == "quit" else set()) | ({"other-handler.log"} if os.path.exists(folder + "/other-handler.log") else set())
    lower = lambda names: {n.lower() for n in names}
    check(lower(kinds) == lower(wanted), "it holds what it should" + (f", missing {lower(wanted) - lower(kinds)}, too much {lower(kinds) - lower(wanted)}" if lower(kinds) != lower(wanted) else ""))
    name, wide = USER.lower().encode(), USER.lower().encode("utf-16-le")
    leaks = [n for n, d in files.items() if name in d.lower() or wide in d.lower() or name in n.lower().encode()]
    check(not leaks, f"the user name is nowhere in it {leaks or ''}")
    check(files["nvse.log"].count(b"<user>") == 2 and b"C:\\Users\\<user>\\Documents and /home/<user>/games" in files["nvse.log"], "<user> stands in its place")
    session = files["session.txt"].decode()
    check(sentence in session, "session.txt says how it ended")
    check("Goodsprings (0010a1b2)" in session and "test 1" in session, "and the place and the version")
    check(b"02 Some Mod.esp" in files["loadorder.txt"] and b"report_testgame.exe | " in files["loadorder.txt"], "loadorder.txt has the plugins and the DLLs")
    left = [f for f in os.listdir(folder + "/rtx-remix/logs") if f.startswith(("crash-", "hang-"))]
    check(not left, f"its own files are gone from rtx-remix/logs {left or ''}")
    for n, d in files.items():
        if n.endswith(".dmp"):
            check(exception_in(d) == ({"crash-thrown": 0xE06D7363}.get(case, 0xC0000005) if n.startswith("crash") else None), f"{n} is a minidump of it, {len(d)} bytes")
        if n.startswith("crash") and n.endswith(".txt"):
            text = d.decode()
            frames = text.split("[Call stack]")[1].split("[Stack]")[0].count("report_testgame.exe+0x")
            if case == "crash-thrown": check(".?AVruntime_error@std@@" in text, f"{n} names what was thrown")
            else: check("writing address 00000000" in text and "Address: " in text and "report_testgame.exe+0x" in text and frames >= (3 if case == "crash" else 1),
                        f"{n} names the fault and {frames} places in the game")
            check(re.search(r"\d+ MB left, the largest free piece has \d+ MB", text) is not None, "and the addresses left")
    if case == "cleared":
        check(not os.path.exists(folder + "/rtx.conf") and not os.path.exists(folder + "/rtx-remix/logs/remix-dxvk.log"), "the mod manager took its files away")
        check(b"[rtx.conf]" in files["config/rtx.conf"] and b"a line with" in files["remix-dxvk.log"], "the settings and the renderer's log are there all the same")
        check(b"the renderer's last line" in files["bridge64.log"], "a log that stayed has the lines that came later")
        check("d3d9.dll: 20 bytes" in session, "the installed files are those the game ran with")
    if case == "quit":
        long = files["long.log"]
        check(len(long) < 33 << 20 and long.startswith(b"the first line") and b"bytes are left out here" in long and b"the last line" in long[-200:], f"of a log of 40 MB the beginning and the end are there, {len(long)} bytes")
        check("C:\\Users\\xxx" in files["wide.log"].decode("utf-16"), "a log in UTF-16 is readable and without the name")
    if case in ("crash", "hang"):
        print("  files (size, in the zip): " + ", ".join(f"{n} {a}/{b}" for n, (a, b) in sizes.items()))
        print("\n".join("    | " + l for l in session.splitlines()))
    if case == "crash": print("\n".join("    | " + l for l in next(d for n, d in files.items() if re.match(r"crash-.*txt", n)).decode().splitlines()[:32]))


def run_limit():
    print("ten zips")
    folder = WORK + "/limit"
    make_game(folder)
    archive = folder + "/rtx-remix/logs/archive/"
    ours = [f"NewVegasRTX-report_2020-01-{d:02}_10-00-00.zip" for d in range(1, 13)]
    others = ["NewVegasRTX-1.4.0_2020-01-01_10-00-00.zip", "NewVegasRTX-report_mine.zip", "holiday.zip"]
    for n in ours + others: put(archive + n, "x")
    wine(folder + "/report_testgame.exe", "quit")
    subprocess.run(["wineserver", "-w"], env=ENV, timeout=40)
    now = os.listdir(archive)
    check(sorted(n for n in now if n in ours) == ours[3:] and len([n for n in now if n not in ours and n not in others]) == 1, "the new one and the nine newest are left")
    check(all(n in now for n in others), "other files stay")


def run_switches():
    print("switches")
    folder = WORK + "/switches"
    make_game(folder)
    for given, wanted in (({}, "yes"), ({"FNV_PROXY_REPORTER": "0"}, "no"), ({"FNV_PROXY_COMMANDS": "1"}, "no"), ({"FNV_PROXY_COMMANDS": "1", "FNV_PROXY_REPORTER": "1"}, "yes")):
        check(wine(folder + "/report_testgame.exe", "--wanted", env=dict(ENV, **given))[1].strip() == wanted, f"{given or 'nothing set'}: {wanted}")


def run_redirected():
    print("Mod Organizer 2's tree")
    folder = WORK + "/redirected"
    make_game(folder)
    said = wine(folder + "/report_testgame.exe", "--redirected")[1].splitlines()
    check(said == ["D:\\MO2\\mods\\a\\one.zip", "D:\\MO2\\overwrite\\Root\\rtx-remix\\logs\\archive\\Two.zip", "", ""], f"files are found where they really are: {said}")


def run_proxy():
    """The real d3d9.dll in a program that passes for FalloutNV.exe."""
    for how, given, wanted in (("crash", {}, True), ("quit", {}, True), ("menu", {"FNV_PROXY_COMMANDS": "1", "FNV_PROXY_REPORTER": "1"}, True),
                               ("quit", {"FNV_PROXY_COMMANDS": "1"}, False), ("quit", {"FNV_PROXY_REPORTER": "0"}, False), ("another game", {}, False)):
        print(f"proxy, {how}, {given or 'nothing set'}")
        folder = WORK + "/proxy"
        make_game(folder)
        with open(BUILT + "/report_testproxy.exe", "rb") as f: program = f.read()
        # The proxy knows the game by the link time stamp in its header.
        if how == "another game": program = program.replace(struct.pack("<I", 0x4E0D50ED), struct.pack("<I", 0x4E0D50EE), 1)
        with open(folder + "/FalloutNV.exe", "wb") as f: f.write(program)
        shutil.copy(BUILT + "/d3d9.dll", folder)
        env = dict(ENV, WINEDLLOVERRIDES=ENV["WINEDLLOVERRIDES"] + ";d3d9=n,b", **given)
        ended, said = wine(folder + "/FalloutNV.exe", how, env=env)
        check("frames shown" in said and ended == (5 if how == "crash" else 0), f"the game ran and ended with code {ended}: {said.strip()}")
        if how == "crash": check("New Vegas RTX crashed." in wine(folder + "/report_testgame.exe", "--window")[1], "the window came")
        subprocess.run(["wineserver", "-w"], env=ENV, timeout=40)
        with open(folder + "/FalloutNV_trace.log", errors="replace") as f: lines = [l.strip() for l in f if l.startswith("Problem report")]
        zips = os.listdir(folder + "/rtx-remix/logs/archive")
        check((len(zips) == 1) == wanted and bool(lines) == wanted, f"{'a' if wanted else 'no'} zip, and in the log: {lines}")
        if len(zips) != 1: continue
        with zipfile.ZipFile(f"{folder}/rtx-remix/logs/archive/{zips[0]}") as z: files = {i.filename: z.read(i) for i in z.infolist()}
        session = files["session.txt"].decode()
        check(("It crashed: see" if how == "crash" else "closed normally") in session, "session.txt says how it ended")
        place = "none, no game was loaded" if how == "menu" else "Goodsprings (0010a1b2), outdoors at -18,3 in Mojave Wasteland (000da726), position -70000 2500 8400"
        check("Last place: " + place in session and "Frames: 100," in session, "the place and the frames came from the game's memory: " + place)
        check((b"00 FalloutNV.esm\n01 Some Mod.esp" in files["loadorder.txt"]) == (how != "menu"), "the plugins too")
        missing = {"FalloutNV_trace.log", "config/Fallout.ini", "config/FalloutPrefs.ini", "config/FalloutCustom.ini"} - set(files)
        check(not missing, f"the trace log and the INI files are there {' '.join(sorted(missing))}")


if __name__ == "__main__":
    os.makedirs(WORK, exist_ok=True)
    try:
        subprocess.run(["wineboot", "-i"], env=ENV, capture_output=True, timeout=120)
        others = {"limit": run_limit, "switches": run_switches, "redirected": run_redirected, "proxy": run_proxy}
        for case in sys.argv[1:] or [*CASES, *others]: others.get(case, lambda: run(case))()
    finally:
        subprocess.run(["wineserver", "-k"], env=ENV, capture_output=True)
        time.sleep(1)
        shutil.rmtree(WORK + "/prefix", ignore_errors=True)
    print(f"{failures} wrong" if failures else "all right")
    sys.exit(failures != 0)
