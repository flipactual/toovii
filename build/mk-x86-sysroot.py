#!/usr/bin/env python3
"""Build an amd64 sysroot for running Jieli's x86-64 Linux tools under qemu-user
on an ARM64 Ubuntu host, without adding amd64 to dpkg (multiarch would force the
host's own glibc to match the archive's amd64 glibc).

Resolves the Depends closure of ROOTS from the Ubuntu amd64 Packages index,
downloads the .debs and unpacks them with dpkg-deb -x.
Usage: mk-x86-sysroot.py <suite, e.g. resolute> <sysroot dir> [debs cache dir]
Then: export QEMU_LD_PREFIX=<sysroot dir>
"""
import lzma, os, re, subprocess, sys, urllib.request

ROOTS = ["libc6", "libstdc++6", "libgcc-s1", "libegl1"]  # clang needs the first 3; fw_add/ufw_maker/packres need libEGL
MIRROR = "http://archive.ubuntu.com/ubuntu"
suite, root = sys.argv[1], os.path.abspath(sys.argv[2])
cache = os.path.abspath(sys.argv[3] if len(sys.argv) > 3 else root + ".debs")
os.makedirs(cache, exist_ok=True)

pkgs = {}
for s in (suite, suite + "-updates", suite + "-security"):
    for comp in ("main", "universe"):
        url = f"{MIRROR}/dists/{s}/{comp}/binary-amd64/Packages.xz"
        try:
            text = lzma.decompress(urllib.request.urlopen(url, timeout=60).read()).decode()
        except Exception as e:
            print("skip", url, e); continue
        for block in text.split("\n\n"):
            f = dict(re.findall(r"^([\w-]+): (.*)$", block, re.M))
            if "Package" in f:
                pkgs[f["Package"]] = f  # later suites (updates/security) win
                for p in f.get("Provides", "").split(","):
                    p = p.strip().split(" ")[0]
                    if p: pkgs.setdefault(p, f)

seen, todo = set(), list(ROOTS)
while todo:
    name = todo.pop()
    f = pkgs.get(name)
    if not f or f["Package"] in seen: continue
    seen.add(f["Package"])
    for alt in (f.get("Pre-Depends", "") + "," + f.get("Depends", "")).split(","):
        first = alt.split("|")[0].strip().split(" ")[0].split(":")[0]
        if first: todo.append(first)

for name in sorted(seen):
    f = pkgs[name]
    deb = os.path.join(cache, os.path.basename(f["Filename"]))
    if not os.path.exists(deb):
        urllib.request.urlretrieve(f"{MIRROR}/{f['Filename']}", deb)
    subprocess.run(["dpkg-deb", "-x", deb, root], check=True)
for d in ("lib", "lib64"):  # usrmerge symlinks normally shipped by base-files
    if not os.path.lexists(os.path.join(root, d)):
        os.symlink("usr/" + d, os.path.join(root, d))
print(f"{len(seen)} packages unpacked into {root}")
