#!/usr/bin/env python3
"""Analyse a bridge log (csv: laptop_time_s, seq, phone_time_ms, ax, ay, az).

Duplicate events (same phone tick delivered more than once) are removed by
phone timestamp before computing rates. Arrival gaps use only the laptop clock.
Usage: python3 evidence/analyze.py evidence/day1/wifi_run2.csv
"""
import csv, sys

def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(p / 100 * len(xs)))]

rows = [tuple(map(float, r)) for r in csv.reader(open(sys.argv[1]))]
ded = [rows[0]]
for r in rows[1:]:
    if r[2] - ded[-1][2] > 3:          # >3 ms of phone time = a new sensor tick
        ded.append(r)
dur = ded[-1][0] - ded[0][0]
phone_iv = [b[2] - a[2] for a, b in zip(ded, ded[1:])]
arrive = [1000 * (b[0] - a[0]) for a, b in zip(ded, ded[1:])]
seq_jumps = sum(1 for a, b in zip(rows, rows[1:]) if b[1] != a[1] + 1 and b[1] > a[1])
g = [(r[3] ** 2 + r[4] ** 2 + r[5] ** 2) ** 0.5 / 9.81 for r in ded]
print(f"rows {len(rows)}  unique sensor ticks {len(ded)}  duplicates {len(rows) - len(ded)}")
print(f"duration {dur:.1f} s  sensor rate {len(ded) / dur:.1f}/s  seq jumps {seq_jumps}")
print(f"phone sensor interval ms  p50 {pct(phone_iv, 50):.1f}  p95 {pct(phone_iv, 95):.1f}")
print(f"laptop arrival gap ms     p50 {pct(arrive, 50):.1f}  p95 {pct(arrive, 95):.1f}  "
      f"p99 {pct(arrive, 99):.1f}  max {max(arrive):.1f}")
print(f"gaps > 50 ms {sum(1 for x in arrive if x > 50)}   > 100 ms {sum(1 for x in arrive if x > 100)}")
print(f"peak |a| {max(g):.2f} g   ticks above 2.2 g {sum(1 for x in g if x > 2.2)}")
