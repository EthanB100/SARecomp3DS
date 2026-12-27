#!/usr/bin/env python3
"""The sound chip's load second by second, from a host runner's SA_SOUNDLOG=file.

usage: python -I tools/reports/soundload.py sound.txt [LEVEL:ACT] [--fixed MS] [--channel MS] [--top N]

A line of the file is a field: field level act state event | channels a sample: playing, of them unheard, of them lazy |
key-ons, samples. This gives the loudest seconds of gameplay (state F), and what the console's sound thread would need for
them: --fixed ms a second and --channel ms for each heard channel (defaults: the sample-by-sample mixer, audio_runs=0,
fitted to the "aud:" lines of a New 3DS). Above 1000 ms a second the sound breaks up."""
import argparse


def main():
    a = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    a.add_argument("file")
    a.add_argument("place", nargs="?")
    a.add_argument("--fixed", type=float, default=245.0)
    a.add_argument("--channel", type=float, default=30.5)
    a.add_argument("--top", type=int, default=12)
    o = a.parse_args()
    with open(o.file) as f:
        rows = [r.split() for r in f]
    rows = [r for r in rows if len(r) == 10 and r[3] == "F" and (not o.place or "%s:%s" % (r[1], r[2]) == o.place)]
    sec = []
    for i in range(0, len(rows) - 59, 60):
        w = rows[i:i + 60]
        heard = [float(r[5]) - float(r[6]) for r in w]
        n = sum(heard) / 60
        sec.append((n, max(heard), int(w[0][0]), sum(int(r[8]) for r in w), o.fixed + o.channel * n))
    if not sec:
        raise SystemExit("soundload: no gameplay there")
    print("%d seconds, heard channels: %.1f in the mean, %.1f in the loudest second, %.1f in the loudest field; %d seconds "
          "above 1000 ms" % (len(sec), sum(s[0] for s in sec) / len(sec), max(s[0] for s in sec), max(s[1] for s in sec),
                             sum(s[4] > 1000 for s in sec)))
    for n, peak, field, keys, cost in sorted(sec, reverse=True)[:o.top]:
        print("  from field %6d: %4.1f heard (up to %.1f), %3d key-ons, %5.0f ms of the sound thread" % (field, n, peak, keys, cost))


if __name__ == "__main__":
    main()
