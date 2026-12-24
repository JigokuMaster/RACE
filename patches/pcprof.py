#!/usr/bin/env python3
"""Summarise a race_sdl -P profile.

  arm-linux-gnueabi-nm -n race_sdl > race.nm
  python3 pcprof.py race.prof race.nm [top_n]

Prints time per function and the hottest individual addresses
(feed those to: arm-linux-gnueabi-addr2line -f -i -e race_sdl 0xADDR).
"""
import sys, bisect, collections

prof, nmfile = sys.argv[1], sys.argv[2]
top = int(sys.argv[3]) if len(sys.argv) > 3 else 35

syms = []
anchor = None
for line in open(nmfile):
    p = line.split()
    if len(p) == 3 and p[1] in "tTwW":
        syms.append((int(p[0], 16), p[2]))
        if p[2] == "video_refresh":
            anchor = int(p[0], 16)
syms.sort()
addrs = [a for a, _ in syms]

lines = open(prof).read().split("\n")
rt_anchor = int(lines[0].split()[1], 16)
off = rt_anchor - anchor            # 0 for a non-PIE exe, load bias for PIE
pcs = [int(x, 16) for x in lines[1:] if x.strip()]

fn = collections.Counter()
pc_hits = collections.Counter()
text_end = addrs[-1] + 0x100000
for pc in pcs:
    a = pc - off
    if a < addrs[0] or a > text_end:
        fn["[libc / SDL / kernel / other]"] += 1
        continue
    i = bisect.bisect_right(addrs, a) - 1
    fn[syms[i][1]] += 1
    pc_hits[a] += 1

n = len(pcs)
print("%d samples" % n)
for name, c in fn.most_common(top):
    print("%6.2f%%  %6d  %s" % (100.0 * c / n, c, name))
print("\nhottest addresses (link-time):")
for a, c in pc_hits.most_common(15):
    print("%6.2f%%  0x%x" % (100.0 * c / n, a))
