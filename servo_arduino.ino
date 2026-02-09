#include <Servo.h>

// --- PIN CONFIGURATION ---
// Change these to match your wiring
constexpr int PAN_PIN  = 9;   // Yaw servo
constexpr int TILT_PIN = 10;  // Pitch servo

Servo panServo;
Servo tiltServo;

void setup() {
    Serial.begin(115200);
    panServo.attach(PAN_PIN);
    tiltServo.attach(TILT_PIN);

    // Start centered
    panServo.write(90);
    tiltServo.write(90);

    Serial.println("Servo controller ready");
}

void loop() {
    // Protocol: "P<pan>T<tilt>\n"  e.g. "P90T45\n"
    if (Serial.available()) {
        String cmd = Serial.readStringUntil('\n');
        cmd.trim();

        int pIdx = cmd.indexOf('P');
        int tIdx = cmd.indexOf('T');

        if (pIdx >= 0 && tIdx > pIdx) {
            int pan  = cmd.substring(pIdx + 1, tIdx).toInt();
            int tilt = cmd.substring(tIdx + 1).toInt();

            pan  = constrain(pan,  0, 180);
            tilt = constrain(tilt, 0, 180);

            panServo.write(pan);
            tiltServo.write(tilt);
        }
    }
}