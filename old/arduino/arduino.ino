/*
  IoT Vehicle Parking System - Arduino Nano
  Features:
    - 5 IR sensors (slot detection)
    - 5 Green + 5 Red LEDs for slots
    - 2 Servo motors for entry/exit gates
    - Hardware Serial JSON comm with NodeMCU
*/

#include <Servo.h>
#include <ArduinoJson.h>

// ================== Pin Config ==================
const int irPins[5] = { 2, 3, 4, 5, 6 };         // IR sensors
const int redLED[5] = { 9, 10, 11, 12, 13 };     // Red LEDs
const int greenLED[5] = { A0, A1, A2, A3, A4 };  // Green LEDs

const int servoEntryPin = 8;
const int servoExitPin = 7;

Servo servoEntry;
Servo servoExit;

int exitGateIRD;

// ================== Slot Status ==================
int slotStatus[5] = { 0, 0, 0, 0, 0 };      // 0 = empty, 1 = filled
int prevSlotStatus[5] = { 0, 0, 0, 0, 0 };  // previous state to detect changes

// ================== Timing ==================
unsigned long lastUpdate = 0;
const unsigned long minUpdateInterval = 50;  // minimum gap between updates (ms) ----------------------------500

//=================== Gate IT ====================

const int entryGateIR = A5;  // IR sensor under entry gate
const int exitGateIR = A6;   // IR sensor under exit gate (if needed)


// ================== Functions ==================

// Read IR sensors & detect changes
bool readSlots() {
  bool changed = false;
  for (int i = 0; i < 5; i++) {
    int sensorValue = !digitalRead(irPins[i]);
    int currentState = (sensorValue == LOW) ? 0 : 1;  // LOW = vehicle present
    if (currentState != slotStatus[i]) {
      slotStatus[i] = currentState;
      changed = true;
    }
  }
  return changed;
}

// Update LEDs based on slot status
void updateLEDs() {
  for (int i = 0; i < 5; i++) {
    if (slotStatus[i] == 0) {
      digitalWrite(greenLED[i], HIGH);
      digitalWrite(redLED[i], LOW);
    } else {
      digitalWrite(greenLED[i], LOW);
      digitalWrite(redLED[i], HIGH);
    }
  }
}

// Send slot status JSON to NodeMCU
void sendSlotStatus() {
  StaticJsonDocument<128> doc;
  doc["type"] = "status_update";
  JsonArray arr = doc.createNestedArray("slot");
  for (int i = 0; i < 5; i++) {
    arr.add(slotStatus[i]);
  }

  String out;
  serializeJson(doc, out);
  Serial.println(out);
}

// Handle commands from NodeMCU
void handleCommand(String& msg) {
  StaticJsonDocument<128> doc;
  if (deserializeJson(doc, msg)) {
    return;  // invalid JSON
  }

  const char* type = doc["type"];
  if (strcmp(type, "open_gate") == 0) {
    const char* which = doc["which"];
    /*
    if (strcmp(which, "entry") == 0) {
      openGate(servoEntry);
    } else if (strcmp(which, "exit") == 0) {
      openGate(servoExit);
    }
*/
    if (strcmp(which, "entry") == 0) {
      openGate(servoEntry, entryGateIR);
    } else if (strcmp(which, "exit") == 0) {
      //openGate(servoExit, exitGateIR);
      openGate(servoExit, exitGateIRD);
    }
  }
}
/*
// Open gate (servo control)
void openGate(Servo& gateServo) {
  gateServo.write(90);  // Open
  delay(3000);          // Keep open 3s
  gateServo.write(0);   // Close
}
*/
// ================================================= Gate Servo =========================================
/**/
void openGate(Servo& gateServo, int irPin) {

  gateServo.write(90);  // Open gate
  Serial.println("Gate opened");

  int prevIR = !digitalRead(irPin);  // previous IR state
  bool vehiclePassed = false;
  unsigned long startTime = millis();
  const unsigned long maxWait = 10000;  // max 10s gate open as fallback

  while (!vehiclePassed && (millis() - startTime < maxWait)) {
    int currIR = !digitalRead(irPin);  // 0 = empty, 1 = vehicle present

    // Detect 0 → 1 → 0 sequence
    if (prevIR == 0 && currIR == 1) {
      // Vehicle arrived on sensor
      Serial.println("Vehicle detected on sensor");
    }
    if (prevIR == 1 && currIR == 0) {
      // Vehicle has passed
      vehiclePassed = true;
      Serial.println("Vehicle passed, closing gate");
    }
    prevIR = currIR;
    delay(10);  // small debounce delay
  }
  if (vehiclePassed) {
    delay(1000);  // wait 1 second before closing
    Serial.println("Closing gate after delay...");
  }
  gateServo.write(0);  // Close gate
  Serial.println("Gate closed");
}

// ================== Setup ==================
void setup() {
  Serial.begin(115200);

  // Init IR sensor pins
  for (int i = 0; i < 5; i++) {
    pinMode(irPins[i], INPUT);
    pinMode(greenLED[i], OUTPUT);
    pinMode(redLED[i], OUTPUT);
  }

  // Init Servos
  servoEntry.attach(servoEntryPin);
  servoExit.attach(servoExitPin);

  // gates closed
  servoEntry.write(0);
  servoExit.write(0);

  // Gate IR
  pinMode(entryGateIR, INPUT);
  pinMode(exitGateIR, INPUT);

  Serial.println("Nano ready");
}

// ================== Loop ==================
void loop() {
  int exitGateIRA = analogRead(exitGateIR);
  int exitGateIRD = (exitGateIRA > 512) ? HIGH : LOW;

  bool changed = readSlots();  // returns true if any slot changed
  updateLEDs();

  // Send update only if change detected & enough time has passed
  if (changed && millis() - lastUpdate > minUpdateInterval) {
    lastUpdate = millis();
    sendSlotStatus();
  }

  // Check for commands from NodeMCU
  if (Serial.available()) {
    String msg = Serial.readStringUntil('\n');
    handleCommand(msg);
  }
}
