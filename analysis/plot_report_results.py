"""Re-plots the numbers of the final report (docs/report.pdf) so they can be shown in the README.

The values are copied by hand from the report tables, they are NOT computed from the repo data.
Video frame counting at 60 fps gave the raw numbers in the report, so the resolution is ~17 ms.

    python analysis/plot_report_results.py
"""
import sys
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

out_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("docs/figures")
out_dir.mkdir(parents=True, exist_ok=True)

# Report, Table 1: motion latency. Mean (ms) and standard deviation (ms).
speeds = ["16.67 RPM", "33.3 RPM"]
first_reach = {"MJPEG": ([250.0, 137.84], [25.46, 23.60]), "H.264": ([211.904, 92.86], [29.99, 21.20])}
settling = {"MJPEG": ([65, 199], [16.52, 60.68]), "H.264": ([68, 226], [11.08, 46.20])}

# Report, Table 2: video latency (ms)
video = {"MJPEG": (68.06, 2.95), "H.264": (37.72, 2.15)}

fig, axs = plt.subplots(1, 3, figsize=(13, 4))

for ax, data, title in [(axs[0], first_reach, "Head motion -> gimbal first reaches target"),
                        (axs[1], settling, "Settling time after first reach")]:
    width = 0.35
    for k, (codec, (means, stds)) in enumerate(data.items()):
        xs = [i + (k - 0.5) * width for i in range(len(speeds))]
        ax.bar(xs, means, width, yerr=stds, capsize=3, label=codec)
    ax.set_xticks(range(len(speeds)))
    ax.set_xticklabels(speeds)
    ax.set_ylabel("ms")
    ax.set_title(title, fontsize=10)
    ax.legend()
    ax.grid(axis="y", alpha=0.3)

axs[2].bar(list(video), [v[0] for v in video.values()], yerr=[v[1] for v in video.values()], capsize=3,
           color=["tab:blue", "tab:orange"])
axs[2].axhline(20, color="red", ls="--", label="20 ms target")
axs[2].set_ylabel("ms")
axs[2].set_title("Video latency", fontsize=10)
axs[2].legend()
axs[2].grid(axis="y", alpha=0.3)

fig.tight_layout()
fig.savefig(out_dir / "report_results.png", dpi=150)
print("saved", out_dir / "report_results.png")
