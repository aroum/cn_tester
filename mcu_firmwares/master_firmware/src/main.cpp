// Master firmware for NRF52840 nice!nano: ALL_HIGH -> ALL_LOW -> SEQUENCE
#include <Adafruit_TinyUSB.h>
#include <Arduino.h>
#include <MiniShell.h>
#include "../../common/tester_hid.h"

TesterHid host(1, "c!n tester Master");

// --- Special pins ---
#define LED_STATUS_PIN P0_15
#define LED_PCB_PIN P0_13
#define BUTTON_PIN P1_02
#define RESET_SENDER_PIN P1_01

// Master reads external Target power on P1_07; Target controls it via P0_13
const int VCC_PIN = P1_07; // Target power monitor

// Dynamic test pins (order is important and synchronized with Target)
const int TEST_PINS[] = {VCC_PIN, // P1_07 (VCC) — externally controlled power,
                                  // checked as a regular line
                         P0_31, P0_29, P0_02, P1_15, P1_13, P1_11, P0_10, P0_09,
                         P1_06, P1_04, P0_11, P1_00, P0_24, P0_22, P0_20, P0_17,
                         P0_08, P0_06};
const int NUM_TEST_PINS = sizeof(TEST_PINS) / sizeof(TEST_PINS[0]);

// Labels for console printing (must match TEST_PINS order)
const char *TEST_LABELS[] = {"P0_13(VCC)", "P0_31", "P0_29", "P0_02", "P1_15",
                             "P1_13",      "P1_11", "P0_10", "P0_09", "P1_06",
                             "P1_04",      "P0_11", "P1_00", "P0_24", "P0_22",
                             "P0_20",      "P0_17", "P0_08", "P0_06"};

// --- Test states ---
enum TestState {
  STATE_HANDSHAKE,
  STATE_WAIT_BUTTON,
  STATE_WAIT_ALL_HIGH,
  STATE_WAIT_ALL_LOW,
  STATE_SEQUENCE,
  STATE_SUCCESS,
  STATE_FAIL
};

// --- Timing parameters ---
const unsigned long DEBOUNCE_MS = 50;

// --- State variables ---
TestState state = STATE_HANDSHAKE;
unsigned long nextPinRequestMs = 0;
unsigned long lastBlinkMs = 0;
unsigned long lastButtonEdgeMs = 0;
bool lastButtonState = HIGH; // INPUT_PULLUP
bool stableButtonState = HIGH;
int expectedIndex = 0;
bool pinWasHigh[NUM_TEST_PINS];
bool precheckAllHighOk = false;
bool precheckAllLowOk = false;
bool startRequested = false; // start command from the browser
bool startAllHighRequested = false;
bool startAllLowRequested = false;
bool startSequenceRequested = false;
bool nextPinRequested = false;
bool waitingForPinLow = false;
bool sequencePassed = true;

// One-time BEGIN log flags for stages
bool beginAllHighPrinted = false;
bool beginAllLowPrinted = false;
bool beginSequencePrinted = false;
bool beginFailPrinted = false;

void toState(TestState s) {
  state = s;
}

// Initialize serial, pins, and state machine. Prints "Master: READY".
void setup() {
  host.begin();
  pinMode(LED_STATUS_PIN, OUTPUT);
  pinMode(LED_PCB_PIN, OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  pinMode(RESET_SENDER_PIN, OUTPUT);
  digitalWrite(RESET_SENDER_PIN, HIGH);
  digitalWrite(LED_STATUS_PIN, LOW);
  digitalWrite(LED_PCB_PIN, LOW);

  // Bias disconnected test lines LOW so open contacts do not float.
  for (int i = 0; i < NUM_TEST_PINS; i++) {
    pinMode(TEST_PINS[i], INPUT_PULLDOWN);
    pinWasHigh[i] = false;
  }
  toState(STATE_HANDSHAKE);
}

// Pulse reset line low-high to reset Target (100 ms low)
void pulseReset() {
  host.println("Master: SENT RESET");
  digitalWrite(RESET_SENDER_PIN, LOW); // drive LOW
  delay(100);                          // pulse duration
  digitalWrite(RESET_SENDER_PIN, HIGH);
}

// Enter DFU mode: double reset pulse. Used by FLASH/DFU command.
void enterFlashMode() {
  host.println("Master: FLASH command received.");
  pulseReset();
  // The bootloader waits 500 ms for the second reset.
  delay(100);
  pulseReset();
}

// Main state machine loop: handles serial commands, button, and test stages.
void loop() {
  unsigned long now = millis();

  // Create a buffer for the current scan
  int currentLevels[NUM_TEST_PINS];

  // USB HID commands
  String cmd = host.readCommand();
  cmd.trim();
  if (cmd.length()) {
    if (cmd.equalsIgnoreCase("VERSION")) {
      host.println("Master: VERSION " TESTER_PROTOCOL " " TESTER_BUILD_REVISION);
    } else if (cmd.equalsIgnoreCase("SYNC")) {
      digitalWrite(LED_PCB_PIN, LOW);
      startRequested = false;
      toState(STATE_WAIT_BUTTON);
      host.println("Master: READY");
    } else if (cmd.equalsIgnoreCase("INIT")) {
      if (state == STATE_HANDSHAKE || state == STATE_WAIT_BUTTON ||
          state == STATE_FAIL || state == STATE_SUCCESS) {
        digitalWrite(LED_PCB_PIN, LOW);
        // pulseReset();
        host.println("Master: READY");
        toState(STATE_WAIT_BUTTON);
      }
    } else if (cmd.equalsIgnoreCase("START")) {
      startRequested = true;
      host.println("Master: START command received.");
    } else if (cmd.equalsIgnoreCase("START_ALL_HIGH")) {
      startAllHighRequested = true;
    } else if (cmd.equalsIgnoreCase("START_ALL_LOW")) {
      startAllLowRequested = true;
    } else if (cmd.equalsIgnoreCase("START_SEQUENCE")) {
      startSequenceRequested = true;
    } else if (cmd.equalsIgnoreCase("NEXT_PIN") && state == STATE_SEQUENCE &&
               startSequenceRequested && !waitingForPinLow) {
      nextPinRequested = true;
    } else if (cmd.equalsIgnoreCase("PIN_ADVANCE") &&
               state == STATE_SEQUENCE && waitingForPinLow) {
      waitingForPinLow = false;
      expectedIndex++;
      nextPinRequestMs = now;
      if (expectedIndex == NUM_TEST_PINS) {
        host.println(sequencePassed ? "Master: STAGE — SEQUENCE: ALL OK"
                                    : "Master: STAGE — SEQUENCE: FAILED");
        toState(STATE_SUCCESS);
      }
    } else if (cmd.equalsIgnoreCase("DFU_SELF")) {
      digitalWrite(LED_PCB_PIN, LOW);
      enterSerialDfu();
    } else if (cmd.equalsIgnoreCase("FLASH") || cmd.equalsIgnoreCase("DFU")) {
      digitalWrite(LED_PCB_PIN, LOW);
      enterFlashMode();
    }
  }

  // Button handling with debouncing
  bool btn = digitalRead(BUTTON_PIN);
  if (btn != lastButtonState) {
    lastButtonEdgeMs = now;
    lastButtonState = btn;
  }
  if (btn != stableButtonState && now - lastButtonEdgeMs >= DEBOUNCE_MS) {
    stableButtonState = btn;
    if (btn == LOW &&
        (state == STATE_WAIT_BUTTON || state == STATE_SUCCESS || state == STATE_FAIL))
      host.println("Master: BUTTON_PRESSED");
  }

  switch (state) {
  case STATE_HANDSHAKE: {
    if (now - lastBlinkMs >= 200) {
      host.println("Hello! I am Master!");
      lastBlinkMs = now;
      digitalWrite(LED_STATUS_PIN, !digitalRead(LED_STATUS_PIN));
    }
  } break;

  case STATE_WAIT_BUTTON: {
    // Blinking indicates idle; awaiting button or START command
    if (now - lastBlinkMs >= 500) {
      host.println("Master: STAGE — IDLE: OK");
      lastBlinkMs = now;
      digitalWrite(LED_STATUS_PIN, !digitalRead(LED_STATUS_PIN));
    }
    if (startRequested) {
      startRequested = false;
      digitalWrite(LED_PCB_PIN, LOW);
      host.println("Master: START");
      precheckAllHighOk = false;
      precheckAllLowOk = false;
      expectedIndex = 0;
      for (int i = 0; i < NUM_TEST_PINS; i++)
        pinWasHigh[i] = false;
      digitalWrite(LED_STATUS_PIN, LOW);
      beginAllHighPrinted = false;
      beginFailPrinted = false;

      // Reset stage requests
      startAllHighRequested = false;
      startAllLowRequested = false;
      startSequenceRequested = false;
      nextPinRequested = false;

      toState(STATE_WAIT_ALL_HIGH);
    }
  } break;

  case STATE_WAIT_ALL_HIGH: {
    // Require: all dynamic lines HIGH (including VCC as a regular line)
    if (!beginAllHighPrinted) {
      host.println("Master: STAGE — ALL_HIGH: AWAIT");
      beginAllHighPrinted = true;
    }

    if (startAllHighRequested) {
      startAllHighRequested = false;
      host.println("Master: STAGE — ALL_HIGH: BEGIN");

      bool allHigh = true;
      for (int i = 0; i < NUM_TEST_PINS; i++) {
        currentLevels[i] = digitalRead(TEST_PINS[i]);
        if (currentLevels[i] != HIGH)
          allHigh = false;
      }

      if (allHigh) {
        host.println("Master: STAGE — ALL_HIGH: OK");
        precheckAllHighOk = true;
        beginAllLowPrinted = false;
        toState(STATE_WAIT_ALL_LOW);
      } else {
        host.print("Master: STAGE — ALL_HIGH: ERROR. LOW_PINS: ");
        bool first = true;
        for (int i = 0; i < NUM_TEST_PINS; i++) {
          if (currentLevels[i] == LOW) {
            if (!first)
              host.print(", ");
            host.print(TEST_LABELS[i]);
            first = false;
          }
        }
        host.println();
        beginAllLowPrinted = false;
        toState(STATE_WAIT_ALL_LOW); // continue test regardless
      }
    }
  } break;

  case STATE_WAIT_ALL_LOW: {
    // Require: all dynamic lines LOW (including VCC as a regular line)
    if (!beginAllLowPrinted) {
      host.println("Master: STAGE — ALL_LOW: AWAIT");
      beginAllLowPrinted = true;
    }

    if (startAllLowRequested) {
      startAllLowRequested = false;
      host.println("Master: STAGE — ALL_LOW: BEGIN");

      bool allLow = true;
      for (int i = 0; i < NUM_TEST_PINS; i++) {
        currentLevels[i] = digitalRead(TEST_PINS[i]);
        if (currentLevels[i] != LOW)
          allLow = false;
      }

      if (allLow) {
        host.println("Master: STAGE — ALL_LOW: OK");
        precheckAllLowOk = true;
        beginSequencePrinted = false;
        toState(STATE_SEQUENCE);
      } else {
        host.print("Master: STAGE — ALL_LOW: ERROR. HIGH_PINS: ");
        bool first = true;
        for (int i = 0; i < NUM_TEST_PINS; i++) {
          if (currentLevels[i] == HIGH) {
            if (!first)
              host.print(", ");
            host.print(TEST_LABELS[i]);
            first = false;
          }
        }
        host.println();
        beginSequencePrinted = false;
        toState(STATE_SEQUENCE); // continue test regardless
      }
    }
  } break;

  case STATE_SEQUENCE: {
    // Ensure exactly one pin goes HIGH at a time, in strict order
    if (!beginSequencePrinted) {
      host.println("Master: STAGE — SEQUENCE: AWAIT");
      beginSequencePrinted = true;
      startSequenceRequested = false;
      nextPinRequested = false;
      nextPinRequestMs = now;
      waitingForPinLow = false;
      sequencePassed = true;
    }

    if (waitingForPinLow || !startSequenceRequested) {
      break; // Stay in AWAIT until app says start the sequence
    }

    // Inside sequence: wait for NEXT_PIN command for each pin
    if (!nextPinRequested) {
      if (static_cast<int32_t>(now - nextPinRequestMs) >= 0) {
        host.print("Master: STAGE — SEQUENCE: AWAIT_PIN — ");
        host.println(TEST_LABELS[expectedIndex]);
        nextPinRequestMs = now + 500;
      }
      break;
    }

    // Target has acknowledged setting the expected pin HIGH.
    nextPinRequested = false;
    waitingForPinLow = true;
    int highCount = 0;
    for (int i = 0; i < NUM_TEST_PINS; i++) {
      currentLevels[i] = digitalRead(TEST_PINS[i]);
      if (currentLevels[i] == HIGH)
        highCount++;
    }
    const bool passed = highCount == 1 && currentLevels[expectedIndex] == HIGH;
    sequencePassed = sequencePassed && passed;
    host.print("Master: PIN_RESULT ");
    host.print(TEST_LABELS[expectedIndex]);
    host.print(" | ");
    bool first = true;
    for (int i = 0; i < NUM_TEST_PINS; i++) {
      if (currentLevels[i] == HIGH) {
        if (!first)
          host.print(", ");
        host.print(TEST_LABELS[i]);
        first = false;
      }
    }
    host.println(first ? "none" : "");
  } break;

  case STATE_SUCCESS: {
    // Steady LED — success; wait for new button press
    if (precheckAllHighOk && precheckAllLowOk && sequencePassed) {
      digitalWrite(LED_STATUS_PIN, HIGH);
      digitalWrite(LED_PCB_PIN, HIGH);
      host.println("Master: STAGE — SUCCESS: OK");
      toState(STATE_WAIT_BUTTON);
    } else {
      toState(STATE_FAIL);
    }
  } break;

  case STATE_FAIL: {
    // Fast blinking — failure; wait for button
    if (!beginFailPrinted) {
      digitalWrite(LED_PCB_PIN, LOW);
      host.println("Master: FAIL");
      beginFailPrinted = true;
    }
    if (now - lastBlinkMs >= 150) {
      lastBlinkMs = now;
      digitalWrite(LED_STATUS_PIN, !digitalRead(LED_STATUS_PIN));
    }
    if (startRequested) {
      startRequested = false;
      digitalWrite(LED_PCB_PIN, LOW);
      host.println("Master: START");
      // pulseReset();
      expectedIndex = 0;
      for (int i = 0; i < NUM_TEST_PINS; i++)
        pinWasHigh[i] = false;
      digitalWrite(LED_STATUS_PIN, LOW);
      // Reset preparatory flags and BEGIN markers
      precheckAllHighOk = false;
      precheckAllLowOk = false;
      beginAllHighPrinted = false;
      beginAllLowPrinted = false;
      beginSequencePrinted = false;
      beginFailPrinted = false;

      startAllHighRequested = false;
      startAllLowRequested = false;
      startSequenceRequested = false;
      nextPinRequested = false;

      toState(STATE_WAIT_ALL_HIGH);
    }
  } break;
  }
}
