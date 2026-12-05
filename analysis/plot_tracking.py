"""Target vs actual servo position from the server log (positions_log.csv).

    python analysis/plot_tracking.py data/sample_session.csv

What this is: for every /set_pose the server logs the target it received and the position the
servo had at that moment. So the difference is the *lag* of the gimbal behind the head, in servo
units (1 unit = 0.29 deg). It is NOT the angular accuracy of the report (that one was measured
on video, see docs/results.md), and not the motion-to-photon latency.
"""
import sys
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import pandas as pd

UNIT_DEG = 300 / 1023
AXES = ["alpha", "beta", "gamma"]

path = Path(sys.argv[1] if len(sys.argv) > 1 else "data/sample_session.csv")
out_dir = Path(sys.argv[2] if len(sys.argv) > 2 else "docs/figures")
out_dir.mkdir(parents=True, exist_ok=True)

df = pd.read_csv(path)
df = df.sort_values("timestamp_ms").reset_index(drop=True)
df["t_s"] = (df.timestamp_ms - df.timestamp_ms.iloc[0]) / 1000

# a new session starts whenever there is a gap of more than 2 s
df["session"] = (df.timestamp_ms.diff() > 2000).cumsum()

rows = []
for ax in AXES:
    err = (df[f"{ax}_target"] - df[f"{ax}_actual"]).abs() * UNIT_DEG
    rows.append({"axis": ax, "samples": len(err), "median_lag_deg": err.median(),
                 "p95_lag_deg": err.quantile(0.95), "max_lag_deg": err.max()})
stats = pd.DataFrame(rows).round(2)
print(stats.to_string(index=False))
stats.to_csv(out_dir / "tracking_lag_stats.csv", index=False)

# excerpt: the most "active" session, first ~15 s
best, best_score = 0, -1.0
for sid, g in df.groupby("session"):
    score = g[[f"{a}_target" for a in AXES]].std().sum() * len(g) ** 0.5
    if score > best_score:
        best, best_score = sid, score
seg = df[df.session == best]
seg = seg[seg.t_s < seg.t_s.iloc[0] + 15]
seg = seg.assign(t=seg.t_s - seg.t_s.iloc[0])

fig, axs = plt.subplots(3, 1, figsize=(9, 6), sharex=True)
for a, ax in zip(AXES, axs):
    ax.plot(seg.t, (seg[f"{a}_target"] - 512) * UNIT_DEG, label="target", lw=1.2)
    ax.plot(seg.t, (seg[f"{a}_actual"] - 512) * UNIT_DEG, label="actual", lw=1.2)
    ax.set_ylabel(f"{a} (deg)")
    ax.grid(alpha=0.3)
axs[0].legend(loc="upper right")
axs[-1].set_xlabel("time (s)")
fig.suptitle("Servo position follows the head command (server log excerpt)")
fig.tight_layout()
fig.savefig(out_dir / "tracking_excerpt.png", dpi=150)
print("saved", out_dir / "tracking_excerpt.png")
