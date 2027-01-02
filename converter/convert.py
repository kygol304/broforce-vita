#!/usr/bin/env python3
"""Converts your own copy of Broforce (Linux version, from Steam) into the files the PS Vita port needs.

    convert.py [folder of the game] [--output folder] [--jobs n] [--keep]

Without a folder, the game is looked for in the Steam libraries of this computer. The game is only read, never modified.
Result: output/ux0/data/broforce, to copy to ux0:data/ on the console."""
import argparse, concurrent.futures as cf, glob, gzip, hashlib, os, platform, re, shutil, struct, subprocess, sys, threading, time, urllib.request, zipfile, zlib
import xml.etree.ElementTree as ET
HERE = os.path.dirname(os.path.abspath(__file__)); BIN = os.path.join(HERE, "bin"); STEPS = os.path.join(HERE, "steps")
WIN = os.name == "nt"; MAC = sys.platform == "darwin"; ARM = platform.machine().lower() in ("arm64", "aarch64")
TAG = "win-x64" if WIN else "osx-" + ("arm64" if ARM else "x64") if MAC else "linux-x64"; LIB = ".dll" if WIN else ".dylib" if MAC else ".so"; UNITY = b"2017.4.7f1"
URL = "https://download.unity3d.com/download_unity/de9eb5ca33c5/MacEditorTargetInstaller/UnitySetup-Android-Support-for-Editor-2017.4.7f1.pkg"
URL_SIZE = 269846556
LIBUNITY = "820ddf067ef52a293ee12fc0350c76c3"            # md5 of the engine the loader was written for: its hooks are at fixed addresses
PATCHES = "rewired-android,streaming-assets-all,data-path,broforce-compatibility,vita-oil,vita-effects,vita-unaligned"
HELP_LINUX = """
The converter needs the LINUX version of Broforce. If Steam installed the version for Windows or Mac:
  1. Press Windows+R (or use a browser) and open  steam://open/console
  2. In the Steam console, type:  download_depot 274190 274193
  3. When it is done, Steam shows the folder. Run the converter with it:  convert "that folder" """
class Stop(Exception): pass
def say(*a): print(*a, flush=True)
def md5(f):
    h = hashlib.md5()
    with open(f, "rb") as x:
        while b := x.read(1 << 20): h.update(b)
    return h.hexdigest()

# --- the game -------------------------------------------------------------------------------------------------------------
def libraries():
    h = os.path.expanduser("~"); r = [h + "/.local/share/Steam", h + "/.steam/steam", h + "/.var/app/com.valvesoftware.Steam/.local/share/Steam", h + "/snap/steam/common/.local/share/Steam"]
    if MAC:
        s = h + "/Library/Application Support/Steam"; r = [s, s + "/Steam.AppBundle/Steam/Contents/MacOS"]      # the second one: where download_depot writes
    if WIN:
        r = [os.path.join(os.environ.get(v, "C:\\Program Files (x86)"), "Steam") for v in ("ProgramFiles(x86)", "ProgramFiles")]
        try:
            import winreg
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam") as k: r.insert(0, winreg.QueryValueEx(k, "SteamPath")[0])
        except OSError: pass
    for d in list(r):
        try: r += [p.replace("\\\\", "\\") for p in re.findall(r'"path"\s+"([^"]+)"', open(os.path.join(d, "steamapps", "libraryfolders.vdf"), encoding="utf-8").read())]
        except OSError: pass
    return r
def data_of(d):
    for x in (d, os.path.join(d, "Broforce_Data"), os.path.join(d, "Broforce_beta_Data")):
        if os.path.isfile(os.path.join(x, "globalgamemanagers")): return os.path.abspath(x)
def find_game(given):
    if given:
        g = data_of(given)
        if not g: raise Stop("No Broforce_Data folder in: " + given)
        return check_game(g)
    seen = []
    for l in libraries():
        for d in (os.path.join(l, "steamapps", "common", "Broforce"), os.path.join(l, "steamapps", "content", "app_274190", "depot_274193")):
            g = data_of(d)
            if g and g not in seen: seen.append(g)
    if not seen: raise Stop('Broforce was not found. Give its folder:  convert "folder of the game"' + HELP_LINUX)
    good = [g for g in seen if is_linux(g)]
    return check_game((good or seen)[0])
def is_linux(g): return os.path.isfile(os.path.join(os.path.dirname(g), "Broforce.x86_64")) or os.path.isfile(os.path.join(g, "StreamingAssets", "StandaloneLinux"))
def check_game(g):
    if not is_linux(g): raise Stop("This is not the Linux version: " + g + HELP_LINUX)
    with open(os.path.join(g, "globalgamemanagers"), "rb") as f:
        if UNITY not in f.read(4096): raise Stop("This version of Broforce was not made with Unity 2017.4.7f1: it cannot be converted.")
    return g

# --- Unity's Android player, from Unity's own server ----------------------------------------------------------------------
def download(dst):
    if os.path.isfile(dst) and os.path.getsize(dst) == URL_SIZE: return
    part = dst + ".part"
    for attempt in range(4):
        have = os.path.getsize(part) if os.path.exists(part) else 0
        if have >= URL_SIZE: break
        try:
            q = urllib.request.Request(URL, headers={"User-Agent": "broforce-vita-converter", "Range": "bytes=%d-" % have})
            with urllib.request.urlopen(q, timeout=60) as r, open(part, "ab" if r.status == 206 else "wb") as f:
                n = f.tell(); last = 0
                while b := r.read(1 << 18):
                    f.write(b); n += len(b)
                    if time.time() - last > 1: last = time.time(); print("\r      %3d %% of %d MB " % (n * 100 // URL_SIZE, URL_SIZE // 1000000), end="", flush=True)
            print()
        except OSError as e: say("\n      interrupted (%s), trying again" % e); time.sleep(3)
    if not os.path.exists(part) or os.path.getsize(part) != URL_SIZE: raise Stop("The download from Unity's server did not finish. Check the connection and start again: it goes on where it stopped.")
    os.replace(part, dst)
def extract(pkg, out):
    """An installer for macOS: a xar archive whose Payload is a gzip of a cpio archive. Only what the port needs is written."""
    with open(pkg, "rb") as f:
        magic, head, _, clen, _, _ = struct.unpack(">4sHHQQI", f.read(28))
        if magic != b"xar!": raise Stop("Unexpected file from Unity's server: " + pkg)
        f.seek(head); toc = ET.fromstring(zlib.decompress(f.read(clen)))
        d = next(x.find("data") for x in toc.iter("file") if x.findtext("name") == "Payload")
        f.seek(head + clen + int(d.findtext("offset")))
        with gzip.GzipFile(fileobj=f) as z:
            def read(n):
                b = z.read(n)
                if len(b) != n: raise Stop("The file from Unity is damaged. Delete it and start again: " + pkg)
                return b
            n = 0
            while True:
                h = read(76)
                if h[:6] != b"070707": raise Stop("The file from Unity is damaged. Delete it and start again: " + pkg)
                name = read(int(h[59:65], 8))[:-1].decode("utf-8", "replace"); size = int(h[65:76], 8)
                if name == "TRAILER!!!": break
                k = name.removeprefix("./"); want = None
                if size and k.startswith("Variations/mono/Managed/") and k.endswith(".dll"): want = "Managed/" + k.rsplit("/", 1)[1]
                elif k == "Variations/mono/Release/Libs/armeabi-v7a/libunity.so": want = "libunity.so"
                elif k == "Variations/mono/Release/MonoLibs/armeabi-v7a/libmono.so": want = "libmono.so"
                elif k == "Data/unity default resources": want = "unity default resources"
                if want:
                    p = os.path.join(out, want); os.makedirs(os.path.dirname(p), exist_ok=True); n += 1
                    with open(p, "wb") as o: o.write(read(size))
                else:
                    while size: b = read(min(size, 1 << 20)); size -= len(b)
    if n < 20 or md5(os.path.join(out, "libunity.so")) != LIBUNITY: raise Stop("Unity's files are not the expected ones.")

# --- the conversion -------------------------------------------------------------------------------------------------------
class Work:
    def __init__(s, game, work, jobs):
        s.game, s.dir, s.jobs = game, work, jobs; s.data = os.path.join(work, "data"); s.logs = os.path.join(work, "logs"); s.lock = threading.Lock()
        s.env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1", PYTHONUTF8="1", BRO_MATERIALS=os.path.join(work, "materials.json"), DOTNET_BUNDLE_EXTRACT_BASE_DIR=os.path.join(work, "net"),
                     BRO_DXT=os.path.join(BIN, "dxt-" + TAG + LIB), BRO_ADPCM=os.path.join(BIN, "adpcm-" + TAG + LIB))
        os.makedirs(s.logs, exist_ok=True)
    def run(s, log, *cmd):
        p = os.path.join(s.logs, os.path.basename(log) + ".txt")
        with s.lock, open(p, "ab") as f: f.write(("> " + " ".join(cmd) + "\n").encode("utf-8", "replace"))
        with open(p, "ab") as f: r = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, env=s.env)
        if r.returncode: raise Stop("A step failed: %s\nIts messages are in: %s" % (os.path.basename(cmd[1] if cmd[0] == sys.executable else cmd[0]), p))
    def step(s, log, name, *a): s.run(log, sys.executable, os.path.join(STEPS, name), *a)
    def all(s, what, items, fn):
        done = 0
        with cf.ThreadPoolExecutor(s.jobs) as ex:
            todo = {ex.submit(fn, i): i for i in items}
            try:
                for t in cf.as_completed(todo): t.result(); done += 1; say("      %2d/%d  %s" % (done, len(items), os.path.basename(todo[t])))
            except BaseException:
                for t in todo: t.cancel()
                raise
def convert(w):
    g, d = w.game, w.data; sa = os.path.join(d, "StreamingAssets")
    names = [os.path.relpath(f, g) for p in ("StreamingAssets/*.assetbundle", "*.assets", "level?", "globalgamemanagers", "Resources/unity_builtin_extra") for f in glob.glob(os.path.join(glob.escape(g), p))]
    names.sort(key=lambda n: -os.path.getsize(os.path.join(g, n)))
    say("[2/6] Reading the materials"); w.step("materials", "materials.py", w.env["BRO_MATERIALS"], g)
    say("[3/6] Converting textures, shaders and sounds")
    def one(n):
        a, b = os.path.join(g, n), os.path.join(d, n); os.makedirs(os.path.dirname(b), exist_ok=True)
        w.step(n, "convert_data.py", a, b); w.step(n, "convert_sounds.py", a, b, b)
    w.all("files", names, one)
    say("[4/6] Fonts and descriptions")
    car = os.path.join(w.dir, "characters.txt"); B = lambda n: os.path.join(sa, n + ".assetbundle")
    w.step("characters", "characters.py", car, *[os.path.join(d, x) for x in ("resources.assets", "sharedassets0.assets")], *map(B, ("scenesshared", "sharedassets", "scenesmenus", "cutscenes")))
    for n in ("sharedassets0.assets", "StreamingAssets/scenesshared.assetbundle"): w.step("fonts", "shrink_font.py", os.path.join(g, n), os.path.join(d, n), car)
    def light(f):
        w.step("types-" + os.path.basename(f), "strip_types.py", f, f + ".new")
        if os.path.exists(f + ".new"): os.replace(f + ".new", f)
    w.all("bundles", sorted(glob.glob(os.path.join(glob.escape(sa), "*.assetbundle")), key=os.path.getsize, reverse=True), light)
    say("[5/6] Patching the code of the game")
    tool = os.path.join(BIN, "asmpatch-" + TAG + (".exe" if WIN else ""))
    if not WIN: os.chmod(tool, 0o755)
    w.run("patches", tool, "--only=" + PATCHES, os.path.join(g, "Managed"), os.path.join(w.dir, "managed"))
def assemble(w, unity, out):
    g, d = w.game, w.data; D = "assets/bin/Data/"; ent = {}
    files = lambda p: [f for f in glob.glob(p) if os.path.isfile(f)]; E = glob.escape
    for f in files(os.path.join(E(d), "*")):
        if not f.endswith(".resS"): ent[D + os.path.basename(f)] = f
    ent[D + "Resources/unity_builtin_extra"] = os.path.join(d, "Resources", "unity_builtin_extra")
    ent[D + "unity default resources"] = os.path.join(unity, "unity default resources"); ent[D + "boot.config"] = os.path.join(g, "boot.config")
    for f in files(os.path.join(E(g), "*.resource")): ent.setdefault(D + os.path.basename(f), f)
    player = {os.path.basename(f): f for f in files(os.path.join(E(unity), "Managed", "*.dll"))}
    dll = {os.path.basename(f): f for f in files(os.path.join(E(g), "Managed", "*.dll"))}; dll.update(player); dll.update({os.path.basename(f): f for f in files(os.path.join(E(w.dir), "managed", "*.dll"))})
    for m in ("UnityEngine.ClusterInputModule.dll", "UnityEngine.ClusterRendererModule.dll"):
        if m not in player: dll.pop(m, None)
    for n, f in dll.items(): ent[D + "Managed/" + n] = f
    def put(src, rel): p = os.path.join(out, *rel.split("/")); os.makedirs(os.path.dirname(p), exist_ok=True); shutil.copyfile(src, p)
    def tree(root):
        for r, _, fs in os.walk(root):
            for f in fs:
                if f == ".DS_Store" or f.startswith("._"): continue      # left by macOS in the folders one opens
                p = os.path.join(r, f); yield p, os.path.relpath(p, root).replace(os.sep, "/")
    for p, rel in tree(os.path.join(g, "Mono", "etc")):
        if "Browsers/" in rel: continue      # for web servers only, and some consoles refuse to copy Compat.browser
        ent[D + "Managed/etc/" + rel] = p; put(p, D + "Managed/etc/" + rel)      # Mono opens them outside the archive
    for p, rel in tree(os.path.join(g, "StreamingAssets")):
        c = os.path.join(d, "StreamingAssets", *rel.split("/")); put(c if os.path.exists(c) else p, "Game_Data/StreamingAssets/" + rel)
        if rel.endswith(".assetbundle") and not os.path.exists(c): raise Stop("Not converted: " + rel)
    with zipfile.ZipFile(os.path.join(out, "base.apk"), "w", zipfile.ZIP_STORED) as z:
        for n in sorted(ent):
            i = zipfile.ZipInfo(n, (2018, 1, 1, 0, 0, 0)); i.create_system = 3      # the same archive on every system
            with open(ent[n], "rb") as f: z.writestr(i, f.read())
    for f in ("libunity.so", "libmono.so"): put(os.path.join(unity, f), f)
    put(os.path.join(BIN, "libmono-o3.so"), "libmono-o3.so")
    with zipfile.ZipFile(os.path.join(out, "base.apk")) as z:
        if z.testzip(): raise Stop("The result could not be read again: is the disk full?")

def main():
    a = argparse.ArgumentParser(description="Converts your own copy of Broforce for the PS Vita port.")
    a.add_argument("game", nargs="?", help="folder of the game (default: looked for in Steam)"); a.add_argument("--output", default=os.path.join(HERE, "..", "output"), help="where to write the result")
    a.add_argument("--jobs", type=int, default=0, help="files converted at the same time"); a.add_argument("--keep", action="store_true", help="keep the working files")
    a = a.parse_args(); t = time.time()
    if not (MAC and ARM) and platform.machine().lower() not in ("x86_64", "amd64") or sys.platform not in ("linux", "win32", "darwin"): raise Stop("The converter runs on Macs and on 64-bit PCs with Linux or Windows.")
    out = os.path.abspath(a.output); dst = os.path.join(out, "ux0", "data", "broforce"); cache = os.path.join(HERE, "cache"); os.makedirs(cache, exist_ok=True)
    if os.path.exists(dst): raise Stop("There is already a result here: %s\nMove or delete it, or choose another folder with --output." % dst)
    game = find_game(a.game); say("Game: " + game)
    os.makedirs(out, exist_ok=True)
    if shutil.disk_usage(out).free < 2 << 30 or shutil.disk_usage(cache).free < 2 << 30: raise Stop("At least 2 GB of free disk space are needed.")
    say("[1/6] Unity's Android player (270 MB, from Unity's server, only the first time)")
    unity = os.path.join(cache, "unity-2017.4.7f1")
    if not os.path.isdir(unity):
        pkg = os.path.join(cache, "unity-android-2017.4.7f1.pkg"); download(pkg); tmp = unity + ".tmp"; shutil.rmtree(tmp, ignore_errors=True); extract(pkg, tmp); os.replace(tmp, unity); os.remove(pkg)
    work = os.path.join(cache, "work"); shutil.rmtree(work, ignore_errors=True)
    w = Work(game, work, a.jobs or max(1, min(6, (os.cpu_count() or 2) // 2))); convert(w)
    say("[6/6] Putting the files together"); tmp = dst + ".tmp"; shutil.rmtree(tmp, ignore_errors=True); os.makedirs(tmp); assemble(w, unity, tmp); os.replace(tmp, dst)
    if not a.keep: shutil.rmtree(work, ignore_errors=True)
    n = [os.path.join(r, f) for r, _, fs in os.walk(dst) for f in fs]
    say("\nDone in %d min %02d s: %d files, %d MB." % (*divmod(int(time.time() - t), 60), len(n), sum(map(os.path.getsize, n)) // 1000000))
    say("Copy this folder to ux0:data/ on the console:\n  " + dst + "\nThen install broforce.vpk with VitaShell. These files come from your copy of the game: do not share them.")
if __name__ == "__main__":
    try: main()
    except Stop as e: say("\n" + str(e)); sys.exit(1)
    except KeyboardInterrupt: say("\nStopped."); sys.exit(1)
