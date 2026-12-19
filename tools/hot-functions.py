#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-2.0-or-later
"""Writes components/quake3/hot/functions.txt from profiles of the badge.

    tools/hot-functions.py [--least N] [--skip SECONDS] application.map
        profile.bin application.elf [profile.bin application.elf ...]

The functions of the engine, the game's code, softgl and the maths library that run from flash or PSRAM and
were met at least N times (3) in all profiles together, busiest first. The
map says which library a function is from. The rest of the C library stays
in flash: ESP-IDF calls it before the copy to PSRAM (port/q3_hot.c).
"""
import argparse
import bisect
import collections
import re
import struct
import subprocess

p = argparse.ArgumentParser()
p.add_argument("--least", type=int, default=3)
p.add_argument("--skip", type=float, default=8, help="seconds to leave out at the start (the load)")
p.add_argument("map")
p.add_argument("runs", nargs="+")
a = p.parse_args()

text = open(a.map).read()
text = text[text.index("Linker script and memory map"):]
text = re.sub(r"^( \.text\.\S+)\n\s+(?=0x)", r"\1 ", text, flags=re.M)
owner = {}
for name, address, owns in re.findall(r"^ \.text\.(\S+)\s+0x([0-9a-f]+)\s+0x[0-9a-f]+\s+(\S+)$", text, re.M):
    if int(address, 16):
        owner.setdefault(name, set()).add(owns.rsplit("/", 1)[-1])


def key(owns):
    m = re.match(r"lib(quake3|softgl|q3_\w+)\.a\(", owns)
    return m[1] if m else "maths" if owns.startswith("libc.a(libm_") else None


RECORD = 92  # tpk_profiler: pc, ra, state and core, 20 words of stack
count = collections.Counter()
size = {}
for profile, elf in zip(a.runs[::2], a.runs[1::2]):
    symbols = []
    for line in subprocess.run(["nm", "-S", elf], check=True, capture_output=True, text=True).stdout.splitlines():
        f = line.split()
        if len(f) == 4 and f[2] in "tTwW":
            symbols.append((int(f[0], 16), int(f[1], 16), f[3]))
    symbols.sort()
    starts = [s[0] for s in symbols]
    data = open(profile, "rb").read()
    for at in range(int(a.skip * 100) * RECORD, len(data) - RECORD + 1, RECORD):
        pc, _, state = struct.unpack_from("<3I", data, at)
        if state & 0xFF > 1 or not (0x40000000 <= pc < 0x44000000 or 0x48000000 <= pc < 0x4C000000):
            continue
        i = bisect.bisect_right(starts, pc) - 1
        if i >= 0 and pc < symbols[i][0] + symbols[i][1]:
            count[symbols[i][2]] += 1
            size[symbols[i][2]] = symbols[i][1]

out, total, taken = {}, 0, 0
for name, n in count.most_common():
    base = re.sub(r"(\.(isra|constprop|part|cold|lto_priv)\.?\d*)+$", "", name)
    keys = sorted({key(o) for o in owner.get(name, []) if key(o)})
    if not keys:
        continue
    if n < a.least:
        break
    for k in keys:  # a name in two modules: both
        out.setdefault((k, base), n)
    total += size[name]
    taken += n
with open("components/quake3/hot/functions.txt", "w") as f:
    f.write("# The functions that run from PSRAM, busiest first (tools/hot-functions.py; port/q3_hot.c).\n")
    for (k, base) in out:
        f.write(f"{k} {base}\n")
print(f"{len(out)} functions, {total} bytes, {100 * taken / max(1, sum(count.values())):.1f} % of the samples in app code")
