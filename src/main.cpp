#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoJson.h>
#include "config.h"
#include "logger.h"
#include "serial_handler.h"
#include "espnow_handler.h"
#include "wifi_web_handler.h"
#include "led_handler.h"
#include "button_handler.h"
#include "health.h"

// Timing variables
unsigned long lastHeartbeatMillis = 0;

void setup() {
  // Serial first, so that every following step is logged. It does not touch the radio.
  setupSerial();
  healthBegin();

  // Must happen before WiFi.mode() is called anywhere else
  loadCustomMacAddress();

  setupLed();
  setupEspNowQueue();

  // Start in Wi-Fi mode (switches to ESP-NOW after timeout, command or first gate command)
  setupWifiWeb();
  setupButton();
  healthStartWatchdog();
}

void loop() {
  unsigned long currentMillis = millis();

  // Handle Wi-Fi mode state machine (OTA and timeout checks)
  handleWifiWeb();

  // Radio messages and delivery results, collected by the Wi-Fi task
  handleEspNow();

  // Poll mode-toggle button
  handleButton();
  
  // Update non-blocking LED pattern generator
  updateLed();
  
  // Send heartbeat message
  if (currentMillis - lastHeartbeatMillis >= HEART_BEAT_S * 1000UL) {
    lastHeartbeatMillis = currentMillis;

    // Flash LED 1 orange (1 s) instead of logging – avoids flooding in-memory log
    triggerStripFlash(1, 220, 100, 0, 1000);

    // Gateway JSON heartbeat
    JsonDocument hb;
    hb["type"] = "heartbeat";
    hb["device"] = WHO_AM_I;
    hb["mac"] = WiFi.macAddress();
    hb["uptime"] = currentMillis / 1000;
    hb["peers"] = getEspNowPeerCount();
    hb["free_heap"] = ESP.getFreeHeap();
    sendGatewayMessage(hb);
  }
  
  // Handle incoming serial messages
  if (readSerialMessage()) {
    handleSerialMessage();
  }
  
  // Small yield to prevent watchdog issues
  yield();
}
