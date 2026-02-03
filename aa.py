from flask import Flask, Response
import cv2

app = Flask(__name__)

# --- CONFIGURATION ---
# Try 0 and 1, or 0 and 2 depending on your USB ports
# If one fails to open, check the terminal for errors.
cam_left = cv2.VideoCapture(0)
cam_right = cv2.VideoCapture(2)  # Often USB cams skip an index (0, 2, 4...)

def generate_frames(camera, name):
    if not camera.isOpened():
        print(f"Error: Could not open {name} camera.")
        return

    while True:
        success, frame = camera.read()
        if not success:
            break
        
        # Optional: Resize for faster streaming over Wi-Fi
        # frame = cv2.resize(frame, (640, 480))

        ret, buffer = cv2.imencode('.jpg', frame)
        frame_bytes = buffer.tobytes()
        
        yield (b'--frame\r\n'
               b'Content-Type: image/jpeg\r\n\r\n' + frame_bytes + b'\r\n')

@app.route('/video_left')
def video_left():
    return Response(generate_frames(cam_left, "Left"), mimetype='multipart/x-mixed-replace; boundary=frame')

@app.route('/video_right')
def video_right():
    return Response(generate_frames(cam_right, "Right"), mimetype='multipart/x-mixed-replace; boundary=frame')

@app.route('/')
def index():
    return """
    <h1>Dual Camera Server Running</h1>
    <p>Left Stream: <a href='/video_left'>/video_left</a></p>
    <p>Right Stream: <a href='/video_right'>/video_right</a></p>
    """

if __name__ == '__main__':
    # '0.0.0.0' allows external access from your phone
    app.run(host='0.0.0.0', port=5000, debug=False, threaded=True)