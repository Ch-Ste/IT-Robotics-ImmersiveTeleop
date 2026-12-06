"""Stand-alone MJPEG server for the two cameras (Flask). Handy to test the cameras and the
phone page without the C++ server. The real server (robot_server) does the same thing.

    pip install flask opencv-python
    python tools/camera_stream_flask.py --left 0 --right 2
"""
import argparse

import cv2
from flask import Flask, Response

parser = argparse.ArgumentParser()
parser.add_argument("--left", type=int, default=0, help="OpenCV index of the left camera")
parser.add_argument("--right", type=int, default=2, help="OpenCV index of the right camera (USB cams often skip an index)")
parser.add_argument("--port", type=int, default=5000)
args = parser.parse_args()

app = Flask(__name__)
cam_left = cv2.VideoCapture(args.left)
cam_right = cv2.VideoCapture(args.right)


def generate_frames(camera, name):
    if not camera.isOpened():
        print(f"Error: could not open {name} camera.")
        return
    while True:
        ok, frame = camera.read()
        if not ok:
            break
        # frame = cv2.resize(frame, (640, 480))   # smaller = faster over wifi
        ok, buffer = cv2.imencode(".jpg", frame)
        if not ok:
            continue
        yield (b"--frame\r\nContent-Type: image/jpeg\r\n\r\n" + buffer.tobytes() + b"\r\n")


@app.route("/video_left")
def video_left():
    return Response(generate_frames(cam_left, "left"), mimetype="multipart/x-mixed-replace; boundary=frame")


@app.route("/video_right")
def video_right():
    return Response(generate_frames(cam_right, "right"), mimetype="multipart/x-mixed-replace; boundary=frame")


@app.route("/")
def index():
    return "<h1>Dual camera server</h1><a href='/video_left'>left</a> | <a href='/video_right'>right</a>"


if __name__ == "__main__":
    # 0.0.0.0 so the phone can reach it
    app.run(host="0.0.0.0", port=args.port, debug=False, threaded=True)
