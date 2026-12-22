# Clean zips for other players from the Release folders: ONLY our own files (the build, our README / factories /
# fireball images / server.cfg template). Never: pak00 or any pk3 / bsp, the HD weapon textures (made from Quake Live's),
# music, the player's settings.cfg / video.cfg / HUDs / configs, backups.
#   python -I Tools/MakeDistZips.py <ARENA_Release folder> <UE 5.8 folder>  ->  <ARENA_Release>\dist\ARENA.zip, ARENA_Server.zip
import os
import shutil
import sys
import zipfile

ROOT = sys.argv[1]
ENGINE = sys.argv[2]
OUT = os.path.join(ROOT, "dist")
# what may go out of each baseq3 (relative paths, lower case, "/" separators; folders end with "/")
BASE_ALLOWED = ("readme.txt", "server.cfg", "scripts/")
EMPTY_DIRS = ("baseq3/maps/", "baseq3/ui/", "baseq3/music/")
FORBIDDEN_EXT = (".pk3", ".bsp", ".md3", ".tga", ".ogg", ".wav", ".mp3", ".shader", ".pdb", ".cfg.bak")


def allowed(rel):
    r = rel.replace("\\", "/").lower()
    if not r.startswith("baseq3/"):
        return True  # the build itself: ARENA.exe, Engine, bfa2, manifests, notices, the .bat
    inner = r[len("baseq3/"):]
    if inner in ("settings.cfg", "video.cfg", "autoexec.cfg"):
        return False
    return any(inner == a or (a.endswith("/") and inner.startswith(a)) for a in BASE_ALLOWED)


def make(folder, name, inner=None, extra=()):
    # inner: the folder name inside the zip (the Linux server is ARENA_Server too, the installer looks for it)
    # extra: (file, name in the folder) added from elsewhere (Microsoft's VC++ runtime installer for the game)
    inner = inner or folder
    src = os.path.join(ROOT, folder)
    dst = os.path.join(OUT, name)
    files, skipped, bad = [], [], []
    for d, _, names in os.walk(src):
        for n in names:
            full = os.path.join(d, n)
            rel = os.path.relpath(full, src)
            if not allowed(rel):
                skipped.append(rel)
                continue
            if rel.lower().endswith(FORBIDDEN_EXT):
                bad.append(rel)
                continue
            files.append((full, rel))
    for full, rel in extra:
        if not os.path.isfile(full):
            print("!! missing:", full)
            sys.exit(2)
        files.append((full, rel))
    if bad:
        print("!! id / Quake media in the build itself, no zip made:", bad[:10])
        sys.exit(2)
    os.makedirs(OUT, exist_ok=True)
    # packed by .NET (Python's zlib crashed on this PC, 18.11.): a list "full<TAB>name" for Tools/ZipList.ps1
    listing = os.path.join(OUT, "_" + name + ".txt")
    with open(listing, "w", encoding="utf-8") as f:
        for full, rel in files:
            f.write(full + "\t" + (inner + "/" + rel).replace("\\", "/") + "\n")
        for e in EMPTY_DIRS:
            f.write("\t" + inner + "/" + e + "\n")
    if os.path.exists(dst):
        os.remove(dst)
    import subprocess
    subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                    os.path.join(os.path.dirname(os.path.abspath(__file__)), "ZipList.ps1"), listing, dst], check=True)
    os.remove(listing)
    size = os.path.getsize(dst) / 1048576
    print(f"{name}: {len(files)} files, {size:.0f} MB; left out (player's / id files): {len(skipped)}")
    for s in sorted(skipped)[:12]:
        print("   -", s)


# the game also gets Microsoft's Visual C++ 2015-2022 runtime installer (x64) next to ARENA.exe: a PC without it
# cannot start the game (user, 20.11.: only in ARENA.zip, not in the servers)
VC_REDIST = os.path.join(ENGINE, "Engine", "Extras", "Redist", "en-us", "vc_redist.x64.exe")
make("ARENA", "ARENA.zip", extra=[(VC_REDIST, "vc_redist.x64.exe")])
make("ARENA_Server", "ARENA_Server.zip")
if os.environ.get("ARENA_SKIP_LINUX") != "1" and os.path.isdir(os.path.join(ROOT, "ARENA_Server_Linux", "ARENA_Server")):
    make(os.path.join("ARENA_Server_Linux", "ARENA_Server"), "ARENA_Server_Linux.zip", inner="ARENA_Server")
