#include "serial_handler.h"
#include "espnow_handler.h"
#include "config.h"
#include "logger.h"
#include "wifi_web_handler.h"
#include <WiFi.h>
#include "health.h"
#include "lineReader.h"
#include "mac_address.h"

#define SERIAL_BUFFER_SIZE 500

static LineReader<SERIAL_BUFFER_SIZE> serialLine;
static uint32_t serialErrors = 0; // broken lines from the gateway, reported by the ping command

// JSON document for parsed messages
static JsonDocument doc;

void setupSerial() {
  // Initialize logger (sets up both USB Serial and UART2)
  setupLogger();
  
  // Wait a bit for serial to stabilize
  delay(100);
  
  logPrintln("[TRANS] Starting ESP-NOW Gateway Transmitter...");
  logPrint("[TRANS] Device: ");
  logPrintln(WHO_AM_I);
}

// Errors are only printed on USB. Logging them to the gateway could loop forever if the
// two data wires pick up each other's signal.
static bool parseSerialMessage(const char* line) {
  if (line[0] == '\0') return false;
  Serial.print("[TRANS] Message received from GW on serial: ");
  Serial.println(line);

  doc.clear();
  DeserializationError error = deserializeJson(doc, line);
  if (error) {
    serialErrors++;
    Serial.print(F("[TRANS] deserializeJson() failed: "));
    Serial.println(error.c_str());
    return false;
  }

  // Silently ignore echoed messages of our own outgoing transmissions
  return doc["type"].isNull();
}

bool readSerialMessage() {
  HardwareSerial& uart = getUART2();
  while (uart.available() > 0) {
    switch (serialLine.feed((char)uart.read())) {
      case LineReader<SERIAL_BUFFER_SIZE>::Result::Line:
        return parseSerialMessage(serialLine.text());
      case LineReader<SERIAL_BUFFER_SIZE>::Result::TooLong:
        serialErrors++;
        Serial.println("[TRANS] Message from GW too long, skipped");
        return false;
      case LineReader<SERIAL_BUFFER_SIZE>::Result::Pending:
        break;
    }
  }
  return false;
}

JsonDocument& getSerialDoc() {
  return doc;
}

// Handle command messages (ping, reset, set-mac, get-mac)
static void handleCommandMessage(const char* command) {
  if (strcmp(command, "ping") == 0) {
    // Local debug print
    logPrint("[TRANS] PING response from ");
    logPrint(WHO_AM_I);
    logPrint(" - MAC: ");
    logPrint(WiFi.macAddress());
    logPrint(", Uptime: ");
    logPrint(String(millis() / 1000));
    logPrint("s, Peers: ");
    logPrint(String(getEspNowPeerCount()));
    logPrint(", Free Heap: ");
    logPrint(String(ESP.getFreeHeap()));
    logPrintf(" bytes, Mode: %s, Serial errors: %u, Version: %s, Last reset: %s\n",
              getCurrentState() == STATE_WIFI ? "Wi-Fi" : "ESP-NOW", (unsigned)serialErrors, SW_VERSION, healthResetReason());

    // Gateway response
    JsonDocument resp;
    resp["type"] = "response";
    resp["command"] = "ping";
    resp["status"] = "success";
    resp["device"] = WHO_AM_I;
    resp["mac"] = WiFi.macAddress();
    resp["uptime"] = millis() / 1000;
    resp["peers"] = getEspNowPeerCount();
    resp["free_heap"] = ESP.getFreeHeap();
    sendGatewayMessage(resp);
  } 
  else if (strcmp(command, "reset") == 0) {
    logPrintln("[TRANS] RESET command received - rebooting device...");
    
    // Gateway response
    JsonDocument resp;
    resp["type"] = "response";
    resp["command"] = "reset";
    resp["status"] = "success";
    resp["message"] = "Rebooting device...";
    sendGatewayMessage(resp);

    Serial.flush();
    getUART2().flush();
    delay(100);
    ESP.restart();
  }
  else if (strcmp(command, "get-mac") == 0) {
    logPrint("[TRANS] Current MAC address: ");
    logPrintln(WiFi.macAddress());

    // Gateway response
    JsonDocument resp;
    resp["type"] = "response";
    resp["command"] = "get-mac";
    resp["status"] = "success";
    resp["mac"] = WiFi.macAddress();
    sendGatewayMessage(resp);
  }
  else if (strcmp(command, "set-mac") == 0) {
    // Check if value field exists
    if (doc["value"].isNull()) {
      logPrintln("[TRANS] ERROR: 'set-mac' command requires 'value' field");
      
      JsonDocument resp;
      resp["type"] = "response";
      resp["command"] = "set-mac";
      resp["status"] = "error";
      resp["message"] = "Missing 'value' field";
      sendGatewayMessage(resp);
      return;
    }
    
    const char* newMac = doc["value"];
    uint8_t macBytes[6];
    if (!parseMacAddress(newMac, macBytes)) {
      logPrintln("[TRANS] ERROR: MAC address must be 12 hex characters (e.g., 'AABBCCDDEEFF')");
      
      JsonDocument resp;
      resp["type"] = "response";
      resp["command"] = "set-mac";
      resp["status"] = "error";
      resp["message"] = "MAC address must be 12 hex characters (e.g., 'AABBCCDDEEFF')";
      sendGatewayMessage(resp);
      return;
    }
    
    // Set the custom MAC address
    if (setCustomMacAddress(macBytes)) {
      logPrint("[TRANS] MAC address set to: ");
      for (int i = 0; i < 6; i++) {
        if (macBytes[i] < 16) logPrint("0");
        logPrint(String(macBytes[i], HEX));
      }
      logPrintln("");
      logPrintln("[TRANS] Rebooting to apply new MAC address...");

      // Gateway response
      JsonDocument resp;
      resp["type"] = "response";
      resp["command"] = "set-mac";
      resp["status"] = "success";
      resp["mac"] = newMac;
      resp["message"] = "Rebooting to apply new MAC address";
      sendGatewayMessage(resp);

      Serial.flush();
      getUART2().flush();
      delay(100);
      ESP.restart();
    } else {
      logPrintln("[TRANS] ERROR: Failed to set MAC address");

      JsonDocument resp;
      resp["type"] = "response";
      resp["command"] = "set-mac";
      resp["status"] = "error";
      resp["message"] = "Failed to write MAC address to NVS";
      sendGatewayMessage(resp);
    }
  }
  else {
    logPrint("[TRANS] ERROR: Unknown command: ");
    logPrintln(command);

    JsonDocument resp;
    resp["type"] = "response";
    resp["command"] = "unknown";
    resp["status"] = "error";
    resp["message"] = "Unknown command: " + String(command);
    sendGatewayMessage(resp);
  }
}

void handleSerialMessage() {
  // Check if this is a command message (ping, reset, etc.)
  if (!doc["command"].isNull()) {
    const char* command = doc["command"];
    if (command != nullptr) {
      handleCommandMessage(command);
      return;
    }
  }
  
  // Validate required JSON fields for ESP-NOW messages
  if (doc["to"].isNull()) {
    logPrintln("[TRANS] ERROR: Missing 'to' field in JSON");
    return;
  }
  
  if (doc["message"].isNull()) {
    logPrintln("[TRANS] ERROR: Missing 'message' field in JSON");
    return;
  }
  
  const char* toField = doc["to"];
  if (toField == nullptr || strlen(toField) != 12) {
    logPrintln("[TRANS] ERROR: Invalid 'to' field - must be 12 hex characters");
    return;
  }
  
  // Get the message object and send via ESP-NOW
  JsonObject messageObj = doc["message"];
  if (messageObj.isNull()) {
    logPrintln("[TRANS] ERROR: 'message' field is not a valid object");
    return;
  }
  
  if (getCurrentState() == STATE_WIFI) {
    // Someone is waiting at the gate: end the start-up Wi-Fi window early. In Wi-Fi mode chosen
    // by hand (button or web page) commands stay simulated, that mode is for testing.
    const bool isGateCommand = !messageObj["push"].isNull() || !messageObj["state"].isNull();
    if (isGateCommand && !isDryRunEnabled() && !isUpdateRunning()) {
      logPrintln("[TRANS] Gate command received, leaving Wi-Fi mode early");
      transitionToEspNow();
    } else {
      String msgStr;
      serializeJson(messageObj, msgStr);
      logPrintf("[DRY RUN] Would send to %s: %s\n", toField, msgStr.c_str());
      return;
    }
  }
  
  sendEspNowMessage(toField, messageObj);
}
