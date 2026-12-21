#!/usr/bin/env python3
"""Maps of DFox's rail tracks, from the game's own track dumps.

    DFOX_TRACK_DUMP=out/json dfox -level 1 ...      (once per level)
    python3 tools/trackmap.py out/json -o out/tracks.html

Each level is drawn from above (and from the side): the mine's segment
edges faint, the track on top, coloured by progress (green at the start,
orange on the way to the reactor, blue from the reactor to the exit).
Robots are red dots, hostages blue, the reactor / boss a white ring.
Nothing from the game data is kept in the page except these outlines.
"""
import argparse
import glob
import json
import math
import os


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def color(i, n, hold):
    if hold >= 0 and i > hold:
        t = (i - hold) / max(1, n - hold)
        return lerp((80, 160, 255), (180, 120, 255), t)
    t = i / max(1, (hold if hold >= 0 else n))
    return lerp((60, 220, 90), (255, 150, 40), t)


def view(d, axes, size, title):
    V = d["verts"]
    ax, ay = axes
    flip = -1 if ay == 2 else -1   # screen y grows downward
    xs = [v[ax] for v in V]
    ys = [v[ay] * flip for v in V]
    x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
    sc = (size - 20) / max(x1 - x0, y1 - y0, 1)
    W = int((x1 - x0) * sc) + 20
    H = int((y1 - y0) * sc) + 20

    def P(p):
        return ((p[ax] - x0) * sc + 10, (p[ay] * flip - y0) * sc + 10)

    out = [f'<svg width="{W}" height="{H}" viewBox="0 0 {W} {H}"><title>{title}</title>'
           f'<rect width="{W}" height="{H}" fill="#0b0d12"/>']
    seen = set()
    lines = []
    for a, b in d["edges"]:
        k = (min(a, b), max(a, b))
        if k in seen:
            continue
        seen.add(k)
        (xa, ya), (xb, yb) = P(V[a]), P(V[b])
        lines.append(f"M{xa:.0f} {ya:.0f}L{xb:.0f} {yb:.0f}")
    out.append(f'<path d="{"".join(lines)}" stroke="#3a4250" stroke-width="0.6" fill="none"/>')
    T = d["track"]
    hold = d["hold"] // 2 if d["hold"] >= 0 else -1
    for i in range(len(T) - 1):
        (xa, ya), (xb, yb) = P(T[i]), P(T[i + 1])
        r, g, b = color(i, len(T), hold)
        out.append(f'<line x1="{xa:.1f}" y1="{ya:.1f}" x2="{xb:.1f}" y2="{yb:.1f}" '
                   f'stroke="rgb({r},{g},{b})" stroke-width="2.2" stroke-linecap="round"/>')
    for typ, oid, x, y, z in d["objects"]:
        px, py = P((x, y, z))
        if typ == 2:
            out.append(f'<circle cx="{px:.1f}" cy="{py:.1f}" r="1.8" fill="#ff4d4d"/>')
        elif typ == 3:
            out.append(f'<circle cx="{px:.1f}" cy="{py:.1f}" r="2.6" fill="#5ab0ff"/>')
        elif typ == 9:
            out.append(f'<circle cx="{px:.1f}" cy="{py:.1f}" r="6" fill="none" stroke="#fff" stroke-width="2"/>')
    if T:
        sx, sy = P(T[0])
        out.append(f'<circle cx="{sx:.1f}" cy="{sy:.1f}" r="5" fill="#3cdc5a"/>')
        ex, ey = P(T[-1])
        out.append(f'<rect x="{ex-5:.1f}" y="{ey-5:.1f}" width="10" height="10" fill="#b478ff"/>')
    out.append("</svg>")
    return "".join(out)


def track_len(T):
    return sum(math.dist(T[i], T[i + 1]) for i in range(len(T) - 1))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dumps", help="folder of trackNN.json files")
    ap.add_argument("-o", "--out", default="tracks.html")
    a = ap.parse_args()
    files = sorted(glob.glob(os.path.join(a.dumps, "track*.json")))
    parts = ["""<!DOCTYPE html><html><head><meta charset="utf-8"><title>DFox tracks</title>
<style>body{background:#06070a;color:#d8dde6;font:14px system-ui,sans-serif;margin:24px}
h2{margin:28px 0 6px;font-size:17px}.row{display:flex;gap:16px;flex-wrap:wrap;align-items:flex-start}
.k span{display:inline-block;margin-right:14px}.muted{color:#8a93a3}</style></head><body>
<h1>DFox: the rail track through each level</h1>
<p class="k"><span style="color:#3cdc5a">&#9679; start</span><span style="color:#ff9628">&#9644; to the reactor</span>
<span style="color:#7aa0ff">&#9644; reactor to exit</span><span>&#9675; reactor / boss</span>
<span style="color:#b478ff">&#9632; exit</span><span style="color:#ff4d4d">&#9679; robot</span><span style="color:#5ab0ff">&#9679; hostage</span></p>
<p class="muted">Left: from above. Right: from the side. Flying time at the base speed (42 units/s), stopping at the reactor not counted.</p>"""]
    for f in files:
        d = json.load(open(f))
        lv = d["level"]
        name = f"Level {lv}" if lv > 0 else f"Secret level {-lv}"
        L = track_len(d["track"])
        tgt = {1: "reactor", 2: "boss"}.get(d["target"], "none")
        parts.append(f'<h2>{name}</h2><div class="muted">{L:.0f} units, about {L/42/60:.1f} min; target: {tgt}; '
                     f'{sum(1 for o in d["objects"] if o[0]==2)} robots, {sum(1 for o in d["objects"] if o[0]==3)} hostages</div>')
        parts.append('<div class="row">' + view(d, (0, 2), 520, name + " from above") +
                     view(d, (0, 1), 420, name + " from the side") + "</div>")
    parts.append("</body></html>")
    with open(a.out, "w", encoding="utf-8") as fh:
        fh.write("\n".join(parts))
    print(f"{len(files)} levels -> {a.out}")


if __name__ == "__main__":
    main()
