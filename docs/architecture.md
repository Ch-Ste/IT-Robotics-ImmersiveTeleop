# Architecture

## Data flow

1. The phone page loads from the laptop (`GET /`). It asks for the IMU permission and runs a 5-step calibration (look forward, left, right, up, down; 3 s each). The forward step gives the zero reference.
2. On every `deviceorientation` event the page converts the Euler angles into pan / tilt / roll with a rotation matrix (`getVRHeading`), subtracts the zero reference, clamps to +-150 deg, converts to servo units and sends `GET /set_pose?a=&b=&c=&t=`. Requests are throttled to one every 50 ms.
3. `routes.cpp` parses the request, clamps the targets (15 deg margin by default), stores them in `PoseState` (atomics) and pushes a sample to the CSV logger.
4. The motor thread runs every 20 ms: read the 3 present positions, apply the optional PID, clamp, send one `GroupSyncWrite` packet with the 3 goal positions (so the axes start together), push a sample to the plot buffer.
5. Two camera threads publish frames into a `FrameSlot`. Each `/video_*` client waits for the next JPEG and sends it as a `multipart/x-mixed-replace` part. The JPEG is encoded once per frame, and only if somebody is watching.

## Threads

| Thread | Role |
|---|---|
| main | waits for Ctrl+C, or runs the plot window with `--plot` |
| http accept | `select()` loop, one short-lived thread per request |
| motor | 50 Hz loop, the only one that touches the serial port |
| camera x2 | `cv::VideoCapture::read`, publish frames |
| depth | optional, SGBM on 320x240 grey images |
| logger | writes the CSV so the HTTP threads never wait for the disk |

Shared state: `PoseState` (atomics), `FrameSlot` (mutex + condition variable).

## Why plain HTTP and not WebSocket

We wanted a prototype we could debug with a browser address bar, with no library on the phone side. The cost is a new TCP connection per pose update (`TCP_NODELAY` is on). WebSocket would remove the connection setup and is the first thing to try to lower the latency (see the report).

## Hardware

| Part | Model |
|---|---|
| Servos | 3x Dynamixel AX-12A, protocol 1.0, 1 Mbps, position resolution 0.29 deg (300 deg / 1024) |
| Interface | ROBOTIS U2D2 (USB to TTL), 12 V through SMPS2Dynamixel |
| Frame | ROBOTIS FP04-FXX |
| Cameras | 2x Genius WideCam F100 V2, 1920x1080, 120 deg, 9.8 cm apart, with microphones |
| Laptop | ASUS ROG Zephyrus Duo 15 SE, Ryzen 9 5900HX, Windows 11 |
| Phone | Huawei Pura 70 Ultra (Bosch BMI270 IMU) in a Homido V1 headset |
