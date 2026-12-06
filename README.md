# Immersive Teleoperation

A VR head-tracked camera gimbal. You put a phone in a VR headset, turn your head, and a 3-axis gimbal with two cameras copies the motion in real time. The video (and the audio of the camera microphones) comes back to the headset over wifi.

Made at ECAM LaSalle for the IT & Robotic Labs course (EENG4, Robotics & Automation pathway), by a team of four. Six work sessions of four hours, SCRUM.

<!-- TODO: add a demo gif / video link here (docs/media/demo.gif) -->

## What it does

- **Phone**: runs a web page. It reads the IMU (`DeviceOrientationEvent`), calibrates a zero reference, and sends the head pose to the laptop. It also shows the two camera streams side by side in the headset.
- **Laptop**: runs `robot_server` (C++). It receives the pose over HTTP, drives the servos at 50 Hz, captures the two cameras and streams them as MJPEG, and logs commanded vs measured position to a CSV.
- **Gimbal**: three Dynamixel AX-12A in series (yaw, pitch, roll) on a ROBOTIS FP04 frame, with a pair of WideCam F100 V2 cameras 9.8 cm apart.

```
 phone in VR headset                       laptop (robot_server)                      gimbal
┌─────────────────────┐   GET /set_pose   ┌──────────────────────────┐  U2D2 / TTL   ┌────────────────┐
│ IMU -> calibration  │ ────────────────► │ HTTP server (raw sockets)│  1 Mbps       │ 3x AX-12A      │
│ pose -> servo units │                   │  └─ pose targets (atomic)│ ────────────► │ + 2 USB cameras│
│                     │   MJPEG streams   │ motor thread, 50 Hz      │ SyncWrite     └───────┬────────┘
│ split screen view   │ ◄──────────────── │ camera threads           │ ◄─────────────────────┘ USB
└─────────────────────┘                   │ CSV logger               │
                                          └──────────────────────────┘
```

More details in [docs/architecture.md](docs/architecture.md).

## Results

Full description, methods and statistics are in the [final report](docs/report.pdf) and summarized in [docs/results.md](docs/results.md). Short version:

| What | Result |
|---|---|
| Motor speed that worked best | 16.67 RPM (1.11 RPM was too slow to follow, 33.3 RPM oscillated) |
| Head motion to gimbal first reaching the target | 92.9 ms (33.3 RPM, H.264) to 250 ms (16.67 RPM, MJPEG) |
| Video latency | 68.1 ms (MJPEG), 37.7 ms (H.264) |
| Video frame rate | about 30 fps (MJPEG 30.2, H.264 28.1) |
| Angular error | 0.03 to about 0.9 deg, most of it around the 0.29 deg servo resolution |

![results](docs/figures/report_results.png)

We did **not** reach our target of 20 ms motion-to-photon latency. The report explains where we think the delay comes from (2.4 GHz wifi, CPU load, motor inertia on the yaw and roll axes) and what to try next.

## Repository layout

```
src/        robot_server (C++17): http server, routes, motor thread, cameras, logger
web/        pages served by the robot server (phone page, stereo alignment, 3D viewer, audio)
tools/      find_cameras, standalone Flask camera server, Windows microphone test
tests/      unit tests (pid, http parsing, config, http server on localhost)
analysis/   python scripts that make the figures
data/       one real session log
docs/       architecture, results, report
```

## Build

You need CMake 3.14+, a C++17 compiler (we used MinGW-w64 g++ on Windows 11), OpenCV, and the Dynamixel SDK. The SDK is not copied in this repo:

```bash
git clone https://github.com/ROBOTIS-GIT/DynamixelSDK.git external/DynamixelSDK
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure    # unit tests, no hardware needed
```

Use `-DBUILD_SERVER=OFF` to build only the tests on a machine without OpenCV or the SDK.

## Run

1. Plug the U2D2, power the motors (12 V), plug the cameras.
2. Find the camera indexes: `./build/find_cameras` (ESC goes to the next one).
3. Start the server from the `build` folder (the `web` folder is copied next to it):

```bash
./robot_server --serial COM8 --cam-left 1 --cam-right 0 --speed 150      # Windows
./robot_server --serial /dev/ttyUSB0 --speed 150                         # Linux
./robot_server --serial /dev/cu.usbserial-XXXX --speed 150               # macOS
```

`--speed 150` is 16.67 RPM. Without it the speed stored in the servos is used. No hardware yet? `./robot_server --no-motors --no-cameras` runs the web part only. `--help` lists everything.

4. Put the phone on the same wifi, open `http://<laptop-ip>:2609/`, press **Start VR Mode**, and follow the 5 calibration steps (3 s each).
5. Other pages: `/3d` (3D view of the gimbal, optional depth view), `/align` (stereo alignment helper), `/audio` (microphone mixer).

Motor IDs must match what you set in Dynamixel Wizard 2.0: 1 at the base, 2, then 3 at the cameras.

## HTTP interface

| Endpoint | What |
|---|---|
| `GET /set_pose?a=&b=&c=[&t=]` | target of motor 1/2/3 in servo units (0-1023). `t` is the client `Date.now()` |
| `GET /get_angles` | measured angles in degrees, JSON |
| `GET /video_left`, `/video_right` | MJPEG streams |
| `GET /video_depth` | experimental, needs `--depth` |

There is no authentication. Run it on a network you trust. Commands are clamped 15 deg away from the end stops (`--margin-deg`).

## Known limitations

- No closed loop beyond the servo's own position controller. We tried a PID and a Gaussian filter, both added too much latency, so `--pid` is off by default and experimental.
- Gimbal lock when looking straight up. Not solved.
- The motor mapping in the phone page is `1023/360` units per degree but the AX-12A covers 300 deg over 1023 units, so the gimbal moves a bit less (about 17%) than the head. We kept the behaviour we tested. Fix it in `web/index.html` (`DEG_TO_POS`) if you want 1:1.
- The depth stream is StereoSGBM on frames that are not calibrated or rectified. Qualitative only.
- `client_to_server_ms` in the log is one-way and needs synchronized clocks. It is not the motion-to-photon latency (that one was measured by counting video frames).
- The H.264 configuration of the report is not part of this repository. This code streams MJPEG.
- The audio page here is a dual-microphone mixer (80 Hz high-pass, 9 kHz low-pass, direction estimate). The notch filter and HRTF processing described in the report are not in this version.

## Roadmap

- Predictive compensation of the IMU (feed-forward, Kalman filter) to hide the latency
- Test H.265 and a wired link
- IMU on the gimbal to measure the real angular error
- Stereo calibration and rectification (`cv::stereoCalibrate`) before the depth map

## Team

Jérôme Bédier, Antoine Berchet, Bill Elsie Cyubahiro, Charles Stelandre. Charles was the SCRUM master.

Jérôme managed the webserver and laptop interfaces. Also managed optimizations of video treatment on the webserver.
Charles took care of designing the system (conceptually and physically) and tuned parameters, optimized the data flow and managed the measurements.
Antoine handled the stereovision system and motor command transfer from the laptop interface to the U2D2.
Bill took care of the motor interface with the laptop. Also configured and managed the Dynamixel SDK software and motor tuning using the SDK.

The Dynamixel SDK (Apache-2.0) is by ROBOTIS and is not included. Code in this repository is under the [MIT license](LICENSE).
