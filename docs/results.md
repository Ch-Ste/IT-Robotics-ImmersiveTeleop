# Results

All numbers come from the [final report](report.pdf) (sections F and G), where the methods, the test procedure and the statistics are described. Latency and angular error were measured by filming the experiment and counting video frames (60 fps), so the resolution is about 17 ms.

Test conditions: head motion below 2 Hz, amplitude +-90 deg per axis, 2.4 GHz wifi shared with other devices, 1920x1080 cameras, IMU polled at 50 Hz and pose requests sent every 50 ms. Two video codecs (H.264 and MJPEG) and three motor speeds (1.11, 16.67 and 33.3 RPM) were compared. 1.11 RPM was dropped after the first tests because of its latency.

## Motion latency (mean +- std, ms)

| | 16.67 RPM MJPEG | 16.67 RPM H.264 | 33.3 RPM MJPEG | 33.3 RPM H.264 |
|---|---|---|---|---|
| Head motion to gimbal first reaching the target | 250 +- 25.5 | 211.9 +- 30.0 | 137.8 +- 23.6 | 92.9 +- 21.2 |
| Settling after first reach | 65 +- 16.5 | 68 +- 11.1 | 199 +- 60.7 | 226 +- 46.2 |

At 33.3 RPM the gimbal gets there faster but overshoots and oscillates (large settling time and variance), so 16.67 RPM was the best compromise.

## Video

| | MJPEG | H.264 |
|---|---|---|
| Latency (ms) | 68.06 +- 2.95 | 37.72 +- 2.15 |
| Frame rate (fps) | 30.21 +- 2.53 | 28.06 +- 0.64 |

The target was 20 ms. Not reached.

## Angular accuracy

Between about 0.03 and 0.9 deg depending on speed, axis and codec, mostly close to the 0.29 deg resolution of the AX-12A. Multi-axis motion was a bit worse with MJPEG, probably because of CPU load.

## Statistics

With 2 codecs x 3 speeds the sample is small. Shapiro-Wilk (alpha = 0.05): normal for video latency (both codecs) and MJPEG frame rate, not normal for H.264 frame rate, motion latency and angular error.

## Tried and dropped

A PID on the position error and a Gaussian filter on the pose both increased the latency too much to be usable. They were not tuned much (little time left), so this is not a proof that they cannot work.

## Server log in this repo

`data/sample_session.csv` is a real log of the server (target and measured position when each command arrived). `python analysis/plot_tracking.py` plots it. This is the lag of the servo behind the command, not the accuracy of the report.

![tracking](figures/tracking_excerpt.png)

Median lag is about 1 to 3 deg per axis, the 95th percentile about 27 to 40 deg during fast head motions (see `figures/tracking_lag_stats.csv`). The first column for latency is empty in this log: the phone page of that time did not send its timestamp.
