"""Summarizes the wrapper's [Scopes] AimCheck lines from remix-comp.log: one row per weapon, mods and target lane,
with the mean and worst offset of the impacts from the lens axis and the verdict.

    python tools/test_cell/aim_report.py "<game>/rtx-remix/logs/remix-comp.log" [--layout build/test_cell/layout.json]
                                         [--shots 5] [--csv out.csv]

A lens passes on a lane when the mean of its last --shots impacts (5 by default) lies within the lane's bar of the
lens axis (0.25 mrad on the main lanes, 0.5 mrad on the off-axis and compass lanes; the bar is in each log line).
With fewer shots the row says how many are missing. The shot-ray offset is shown beside it: it is the engine's own
spread and drop, so a lens error is the difference between the two.
"""

import argparse
import csv
import json
import math
import os
import re
import sys

LINE = re.compile(
    r"aim check: (?P<weapon>\S+) mods (?P<mods>\S+) (?P<mode>\w+) target (?P<target>[0-9A-F]{8}) "
    r"(?P<dist>[\d.]+) m \| lens R (?P<lr>[-+\d.]+) U (?P<lu>[-+\d.]+) mrad \([^)]*\) \| "
    r"shot R (?P<sr>[-+\d.]+) U (?P<su>[-+\d.]+) mrad \([^)]*\) \| bar (?P<bar>[\d.]+) (?P<verdict>PASS|FAIL)")


def parse(path: str):
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = LINE.search(line)
            if m:
                d = m.groupdict()
                for k in ("dist", "lr", "lu", "sr", "su", "bar"):
                    d[k] = float(d[k])
                yield d


def load_lanes(layout_path: str) -> dict:
    """Target form ID (low 24 bits, hex) -> (name, lane) from the build's layout.json."""
    if not layout_path or not os.path.isfile(layout_path):
        return {}
    with open(layout_path) as f:
        layout = json.load(f)
    return {t["ref"]: (t["name"], t["lane"]) for t in layout["targets"]}


def summarize(shots, lanes: dict, last: int):
    groups = {}
    for s in shots:
        name, lane = lanes.get(s["target"][2:], (s["target"], ""))
        groups.setdefault((s["weapon"], s["mods"], name, lane), []).append(s)
    rows = []
    for (weapon, mods, name, lane), items in sorted(groups.items()):
        use = items[-last:]
        n = len(use)
        mr = sum(s["lr"] for s in use) / n
        mu = sum(s["lu"] for s in use) / n
        sr = sum(s["sr"] for s in use) / n
        su = sum(s["su"] for s in use) / n
        worst = max(math.hypot(s["lr"], s["lu"]) for s in use)
        bar = use[-1]["bar"]
        mean = math.hypot(mr, mu)
        if n < last:
            verdict = f"{last - n} more shot(s)"
        else:
            verdict = "PASS" if mean <= bar else "FAIL"
        rows.append({"weapon": weapon, "mods": mods, "target": name, "lane": lane, "shots": n,
                     "distance_m": round(sum(s["dist"] for s in use) / n, 1), "lens_r_mrad": round(mr, 3),
                     "lens_u_mrad": round(mu, 3), "lens_mean_mrad": round(mean, 3), "lens_worst_mrad": round(worst, 3),
                     "shot_r_mrad": round(sr, 3), "shot_u_mrad": round(su, 3), "bar_mrad": bar, "verdict": verdict})
    return rows


def print_table(rows):
    cols = ["weapon", "mods", "target", "shots", "distance_m", "lens_r_mrad", "lens_u_mrad", "lens_mean_mrad",
            "lens_worst_mrad", "shot_r_mrad", "shot_u_mrad", "bar_mrad", "verdict"]
    heads = ["weapon", "mods", "target", "n", "m", "lens R", "lens U", "mean", "worst", "shot R", "shot U", "bar",
             "verdict"]
    table = [heads] + [[str(r[c]) for c in cols] for r in rows]
    widths = [max(len(row[i]) for row in table) for i in range(len(cols))]
    for i, row in enumerate(table):
        print("  ".join(v.ljust(w) for v, w in zip(row, widths)))
        if i == 0:
            print("  ".join("-" * w for w in widths))


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("log", help="remix-comp.log")
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("--layout", default=os.path.join(here, "..", "..", "build", "test_cell", "layout.json"),
                    help="the build's layout.json, for lane and target names")
    ap.add_argument("--shots", type=int, default=5, help="the last N shots of each row are averaged (default 5)")
    ap.add_argument("--csv", help="also write the rows to this CSV file")
    args = ap.parse_args(argv)
    rows = summarize(list(parse(args.log)), load_lanes(args.layout), max(1, args.shots))
    if not rows:
        print("no aim check lines (is [Scopes] AimCheck=1, and were targets hit?)")
        return 1
    print_table(rows)
    if args.csv:
        with open(args.csv, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0]))
            w.writeheader()
            w.writerows(rows)
    return 0


if __name__ == "__main__":
    sys.exit(main())
