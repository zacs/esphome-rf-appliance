"""How often a periodic sensor is heard when the puck hops between two bands.

The puck stays on band A for its dwell, hops, stays on band B, hops back. A sensor on band A sends every
`period` seconds. A transmission counts as heard only if all of it falls inside a band A window. The script
reports the share heard and the longest time between two heard transmissions, over 24 hours, for 50 random
start offsets. docs/CONFIG.md quotes its output.

    python3 tools/hop_sim.py
"""

import random

HOP_S = 1.45  # deaf time per rate-changing hop: the Phase 1 soak's 30/30 s cycle took 62.9 s (docs/M5-BRINGUP.md)
TX_S = 0.5  # how long one transmission lasts, with its repeats
DRIFT = 0.005  # a sensor's period wanders by up to this share
HOURS = 24
PHASES = 50


def band_a_windows(dwell_a, dwell_b, jitter):
    """(start, end) of each stay on band A. jitter: each dwell is scaled by a random 1 +/- jitter."""
    t, out = 0.0, []
    while t < HOURS * 3600:
        a = dwell_a * random.uniform(1 - jitter, 1 + jitter)
        out.append((t, t + a))
        t += a + HOP_S + dwell_b * random.uniform(1 - jitter, 1 + jitter) + HOP_S
    return out


def run(period, dwell_a, dwell_b, jitter=0.0):
    windows = band_a_windows(dwell_a, dwell_b, jitter)
    t, i, heard, sent, last, worst = random.uniform(0, 200), 0, 0, 0, None, 0.0
    while t < HOURS * 3600:
        while i < len(windows) and windows[i][1] < t:
            i += 1
        sent += 1
        if i < len(windows) and windows[i][0] <= t and t + TX_S <= windows[i][1]:
            heard += 1
            if last is not None:
                worst = max(worst, t - last)
            last = t
        t += period * random.uniform(1 - DRIFT, 1 + DRIFT)
    return heard / sent, worst


def table(title, cases):
    print(title)
    print("period  dwell A/B  jitter  heard   longest gap: median / worst of 50")
    for period, dwell_a, dwell_b, jitter in cases:
        res = [run(period, dwell_a, dwell_b, jitter) for _ in range(PHASES)]
        gaps = sorted(r[1] for r in res)
        heard = 100 * sum(r[0] for r in res) / len(res)
        print(
            f"{period:5} s  {dwell_a:3}/{dwell_b:<3} s  {round(jitter * 100):4} %  {heard:5.1f} %"
            f"  {gaps[len(gaps) // 2] / 60:5.1f} / {gaps[-1] / 60:5.1f} min"
        )
    print()


def main():
    random.seed(1)
    periods = (16, 24, 31, 48, 50, 60, 64)
    table("Fixed 30 s dwells", [(p, 30, 30, 0.0) for p in periods])
    table("Band A dwell = period + 5 s", [(p, p + 5, 30, 0.0) for p in periods])
    table("Random dwells (30 s +/- 50 %)", [(p, 30, 30, 0.5) for p in (31, 48, 60, 64)])


if __name__ == "__main__":
    main()
