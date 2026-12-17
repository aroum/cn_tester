#pragma once

#include <Adafruit_TinyUSB.h>
#include <Arduino.h>

#define TESTER_PROTOCOL "1"
#ifndef TESTER_BUILD_REVISION
#define TESTER_BUILD_REVISION "unknown"
#endif

class TesterHid : public Print {
public:
  TesterHid(uint8_t usage, const char *productName) : productName(productName) {
    const uint8_t descriptor[] = {
        0x06, 0x42, 0xff, // Vendor-defined usage page 0xff42
        0x09, usage, 0xa1, 0x01,
        0x15, 0x00, 0x26, 0xff, 0x00,
        0x75, 0x08, 0x95, reportSize,
        0x09, 0x10, 0x81, 0x02, // Device to browser
        0x09, 0x11, 0x91, 0x02, // Browser to device
        0xc0};
    memcpy(reportDescriptor, descriptor, sizeof(descriptor));
  }

  void begin() {
    // The Arduino core starts USB with CDC. Re-enumerate with only Raw HID.
    TinyUSBDevice.detach();
    TinyUSBDevice.clearConfiguration();
    TinyUSBDevice.setProductDescriptor(productName);
    hid.setReportDescriptor(reportDescriptor, sizeof(reportDescriptor));
    hid.enableOutEndpoint(true);
    hid.setPollInterval(2);
    hid.setReportCallback(nullptr, receive);
    if (hid.begin()) {
      delay(20);
      TinyUSBDevice.attach();
    }
  }

  String readCommand() {
    const uint8_t tail = __atomic_load_n(&readIndex, __ATOMIC_RELAXED);
    if (tail != __atomic_load_n(&writeIndex, __ATOMIC_ACQUIRE)) {
      String command(commands[tail]);
      __atomic_store_n(&readIndex, (tail + 1) % queueSize, __ATOMIC_RELEASE);
      return command;
    }
    return String();
  }

  size_t write(uint8_t byte) override {
    if (!TinyUSBDevice.mounted()) {
      used = 0;
      return 1;
    }
    output[used++] = byte;
    if (used == reportSize || byte == '\n') {
      memset(output + used, 0, reportSize - used);
      const unsigned long start = millis();
      while (!hid.ready() && millis() - start < 20)
        delay(1);
      hid.sendReport(0, output, reportSize);
      used = 0;
    }
    return 1;
  }

private:
  static constexpr uint8_t reportSize = 64;
  static constexpr uint8_t queueSize = 4;
  Adafruit_USBD_HID hid;
  const char *productName;
  uint8_t reportDescriptor[25];
  uint8_t output[reportSize] = {};
  uint8_t used = 0;
  static char commands[queueSize][reportSize + 1];
  static uint8_t writeIndex;
  static uint8_t readIndex;

  static void receive(uint8_t id, hid_report_type_t type,
                      const uint8_t *data, uint16_t size) {
    if (id != 0 || type != HID_REPORT_TYPE_OUTPUT || size != reportSize)
      return;
    const uint8_t head = __atomic_load_n(&writeIndex, __ATOMIC_RELAXED);
    const uint8_t next = (head + 1) % queueSize;
    if (next == __atomic_load_n(&readIndex, __ATOMIC_ACQUIRE))
      return;
    memcpy(commands[head], data, size);
    commands[head][size] = '\0';
    __atomic_store_n(&writeIndex, next, __ATOMIC_RELEASE);
  }
};

char TesterHid::commands[queueSize][reportSize + 1];
uint8_t TesterHid::writeIndex = 0;
uint8_t TesterHid::readIndex = 0;
