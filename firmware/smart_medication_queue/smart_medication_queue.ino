/*
  Smart Medication Queue
  =======================
  A multi-patient medication reminder system for an Arduino Mega. Tracks up
  to MAX_PATIENTS independent dosing schedules at the same time, each with
  its own LED indicator and reset button, and lets a caregiver acknowledge
  any patient's dose in any order — without freezing everyone else's timer.

  NOTE ON TIMESCALE
  -----------------
  Intervals here are configured in SECONDS, not hours, so the full
  multi-patient cycle can be demonstrated on a bench in a few minutes
  instead of a few days. For a real deployment, scale MIN/MAX/STEP up
  (e.g. x3600 for hours) — nothing else in the logic changes.

  HARDWARE
  --------
  - Arduino Mega (needs >5 digital I/O pins; a Mega gives headroom to grow
    MAX_PATIENTS beyond 5 without running out of pins)
  - 16x2 I2C LCD (address 0x27)
  - 5x push button (patient reset/confirm, one per patient)
  - 5x LED (per-patient "dose due" indicator)
  - 1x potentiometer (dose-interval dial when adding a patient)
  - 1x piezo buzzer (shared)
  - 1x PWM LED + 1x push button (shown while a finished patient's course
    is waiting to be cleared from the queue)

  See ../../README.md for the full pin table, wiring notes, and the
  concurrency bug this version fixes.
*/

#include <Wire.h>
#include <LiquidCrystal_I2C.h>

// ---------------- Configuration ----------------
const uint8_t MAX_PATIENTS = 5;
const uint8_t DOSES_PER_COURSE = 5;  // patient is "complete" after this many doses

const unsigned long MIN_INTERVAL_S = 20;
const unsigned long MAX_INTERVAL_S = 300;
const unsigned long INTERVAL_STEP_S = 20;

const unsigned long DEBOUNCE_MS = 200;
const unsigned long FADE_STEP_MS = 60;

// ---------------- Pins ----------------
const uint8_t buttonPins[MAX_PATIENTS] = {25, 29, 33, 37, 41};
const uint8_t ledPins[MAX_PATIENTS]    = {23, 27, 31, 35, 39};
const uint8_t potPin           = A0;
const uint8_t buzzerPin        = A2;
const uint8_t completionLedPin = 2;   // PWM LED shown while a finished patient waits to be cleared
const uint8_t clearButtonPin   = A3;  // shared "clear completed patient" button

LiquidCrystal_I2C lcd(0x27, 16, 2);

// ---------------- Patient model ----------------
struct Patient {
  bool active;
  bool alertActive;    // dose is due right now, waiting for acknowledgment
  bool completed;       // finished the full course, waiting to be cleared
  uint8_t doseNumber;
  unsigned long intervalMs;
  unsigned long nextDoseAt;    // absolute millis() timestamp
  unsigned long lastButtonMs;  // per-patient debounce
};

Patient patients[MAX_PATIENTS];

// ---------------- New-patient intake state ----------------
enum SystemState { STATE_IDLE, STATE_SETTING_INTERVAL };
SystemState state = STATE_IDLE;
int8_t settingSlot = -1;
unsigned long settingLastButtonMs = 0;

// ---------------- Completion / clear-queue state ----------------
int8_t completedSlot = -1;   // which patient is currently shown "completed, press to clear"
unsigned long fadeLastStepMs = 0;
uint8_t fadeIndex = 0;
const uint8_t fadeLevels[] = {0, 64, 128, 192, 255, 192, 128, 64, 0};
unsigned long clearLastButtonMs = 0;

// ---------------- Display cache (avoid rewriting unchanged text) ----------------
String lcdLine0 = "";
String lcdLine1 = "";

void setup() {
  Serial.begin(9600);
  lcd.begin();
  lcd.backlight();
  showSplash();

  for (uint8_t i = 0; i < MAX_PATIENTS; i++) {
    pinMode(buttonPins[i], INPUT_PULLUP);
    pinMode(ledPins[i], OUTPUT);
    digitalWrite(ledPins[i], LOW);
    patients[i] = Patient{false, false, false, 1, 0, 0, 0};
  }
  pinMode(buzzerPin, OUTPUT);
  pinMode(completionLedPin, OUTPUT);
  pinMode(clearButtonPin, INPUT_PULLUP);

  Serial.println(F("Smart Medication Queue ready."));
  Serial.println(F("Send 'n' over Serial to add a new patient."));
}

void loop() {
  handleSerialCommands();

  if (state == STATE_SETTING_INTERVAL) {
    updateIntervalSetup();
  } else {
    updateDueAlerts();
    handleAcknowledgeButtons();
    handleCompletionFlow();
  }

  updateDisplay();
}

// ---------------- New patient intake ----------------
void handleSerialCommands() {
  if (state != STATE_IDLE) return;  // don't start a new intake mid-setup
  if (Serial.available() == 0) return;

  char c = Serial.read();
  if (c != 'n' && c != 'N') return;

  int8_t slot = nextFreeSlot();
  if (slot == -1) {
    flashMessage("No space!", "", 1500);
    return;
  }
  settingSlot = slot;
  state = STATE_SETTING_INTERVAL;
}

int8_t nextFreeSlot() {
  for (uint8_t i = 0; i < MAX_PATIENTS; i++) {
    if (!patients[i].active) return i;
  }
  return -1;
}

void updateIntervalSetup() {
  int potValue = analogRead(potPin);
  unsigned long seconds = map(potValue, 0, 1023, MIN_INTERVAL_S, MAX_INTERVAL_S);
  seconds = (seconds / INTERVAL_STEP_S) * INTERVAL_STEP_S;

  lcdSet("Set interval Q" + String(settingSlot + 1), String(seconds) + " sec");

  if (digitalRead(buttonPins[settingSlot]) == LOW &&
      millis() - settingLastButtonMs > DEBOUNCE_MS) {
    settingLastButtonMs = millis();

    Patient &p = patients[settingSlot];
    p.active = true;
    p.alertActive = false;
    p.completed = false;
    p.doseNumber = 1;
    p.intervalMs = seconds * 1000UL;
    p.nextDoseAt = millis() + p.intervalMs;

    flashMessage("P" + String(settingSlot + 1) + " added",
                 String(seconds) + " sec interval", 1500);
    state = STATE_IDLE;
    settingSlot = -1;
  }
}

// ---------------- Due-dose detection (checked for every active patient, every loop) ----------------
void updateDueAlerts() {
  unsigned long now = millis();
  for (uint8_t i = 0; i < MAX_PATIENTS; i++) {
    Patient &p = patients[i];
    if (!p.active || p.completed || p.alertActive) continue;
    if ((long)(now - p.nextDoseAt) >= 0) {
      p.alertActive = true;
      digitalWrite(ledPins[i], HIGH);
      tone(buzzerPin, 1000);
    }
  }
}

// ---------------- Acknowledging a due dose — any patient, any order, non-blocking ----------------
void handleAcknowledgeButtons() {
  unsigned long now = millis();
  for (uint8_t i = 0; i < MAX_PATIENTS; i++) {
    Patient &p = patients[i];
    if (!p.active || !p.alertActive) continue;
    if (digitalRead(buttonPins[i]) == LOW && now - p.lastButtonMs > DEBOUNCE_MS) {
      p.lastButtonMs = now;
      p.alertActive = false;
      digitalWrite(ledPins[i], LOW);
      noTone(buzzerPin);  // shared buzzer — see README "Honest limitations"
      p.doseNumber++;
      if (p.doseNumber > DOSES_PER_COURSE) {
        p.completed = true;
      } else {
        p.nextDoseAt = now + p.intervalMs;
      }
    }
  }
}

// ---------------- Completion / clear flow (non-blocking fade, one shown at a time) ----------------
void handleCompletionFlow() {
  if (completedSlot == -1) {
    for (uint8_t i = 0; i < MAX_PATIENTS; i++) {
      if (patients[i].completed) { completedSlot = i; break; }
    }
  }
  if (completedSlot == -1) {
    analogWrite(completionLedPin, 0);
    return;
  }

  unsigned long now = millis();
  if (now - fadeLastStepMs >= FADE_STEP_MS) {
    fadeLastStepMs = now;
    analogWrite(completionLedPin, fadeLevels[fadeIndex]);
    if (fadeLevels[fadeIndex] > 0) tone(buzzerPin, 1000); else noTone(buzzerPin);
    fadeIndex = (fadeIndex + 1) % (sizeof(fadeLevels) / sizeof(fadeLevels[0]));
  }

  if (digitalRead(clearButtonPin) == LOW && now - clearLastButtonMs > DEBOUNCE_MS) {
    clearLastButtonMs = now;
    noTone(buzzerPin);
    analogWrite(completionLedPin, 0);
    patients[completedSlot] = Patient{false, false, false, 1, 0, 0, 0};
    flashMessage("P" + String(completedSlot + 1) + " cleared", "", 1200);
    completedSlot = -1;
  }
}

// ---------------- Display ----------------
void updateDisplay() {
  if (state == STATE_SETTING_INTERVAL) return;  // handled inline in updateIntervalSetup()

  // Priority: an unacknowledged alert > a completed patient awaiting clear > soonest upcoming dose > idle
  for (uint8_t i = 0; i < MAX_PATIENTS; i++) {
    if (patients[i].alertActive) {
      lcdSet("Dose due: P" + String(i + 1), "Dose " + String(patients[i].doseNumber));
      return;
    }
  }
  if (completedSlot != -1) {
    lcdSet("P" + String(completedSlot + 1) + " completed!", "Press clear button");
    return;
  }

  int8_t soonest = -1;
  unsigned long soonestRemaining = 0xFFFFFFFFUL;
  unsigned long now = millis();
  for (uint8_t i = 0; i < MAX_PATIENTS; i++) {
    if (!patients[i].active || patients[i].completed) continue;
    unsigned long remaining = patients[i].nextDoseAt - now;
    if (remaining < soonestRemaining) { soonestRemaining = remaining; soonest = i; }
  }

  if (soonest == -1) {
    lcdSet("No patients", "Send 'n' to add");
  } else {
    unsigned long s = soonestRemaining / 1000;
    lcdSet("P" + String(soonest + 1) + " dose " + String(patients[soonest].doseNumber),
           "Due in " + String(s / 60) + ":" + (s % 60 < 10 ? "0" : "") + String(s % 60));
  }
}

void lcdSet(String line0, String line1) {
  if (line0 != lcdLine0) {
    lcd.setCursor(0, 0);
    lcd.print("                ");
    lcd.setCursor(0, 0);
    lcd.print(line0);
    lcdLine0 = line0;
  }
  if (line1 != lcdLine1) {
    lcd.setCursor(0, 1);
    lcd.print("                ");
    lcd.setCursor(0, 1);
    lcd.print(line1);
    lcdLine1 = line1;
  }
}

// Intentional short blocking flash for one-off confirmation messages only
// (patient added / patient cleared / queue full) — never on the due-alert
// or completion path, so it can never freeze another patient's timer.
void flashMessage(String line0, String line1, unsigned long ms) {
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print(line0);
  lcd.setCursor(0, 1); lcd.print(line1);
  delay(ms);
  lcd.clear();
  lcdLine0 = "";
  lcdLine1 = "";
}

void showSplash() {
  lcd.setCursor(0, 0);
  lcd.print("Smart Medication");
  lcd.setCursor(0, 1);
  lcd.print("     System     ");
  delay(1500);
  lcd.clear();
}
