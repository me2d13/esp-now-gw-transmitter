#include "espnow_handler.h"
#include "config.h"
#include "crypto.h"
#include "logger.h"
#include <ArduinoJson.h>
#include "led_handler.h"
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Preferences.h>
#include "health.h"
#include "mac_address.h"

// Define LED_BUILTIN for ESP32 (not defined by default)
#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif

#define ESPNOW_CHANNEL 1      // the relay listens on channel 1
#define RADIO_QUEUE_LENGTH 8
#define NVS_NAMESPACE "espnow_gw"
#define NVS_MAC_KEY "custom_mac"

// NVS storage
static Preferences preferences;

// The radio callbacks run in the Wi-Fi task, which must not be held up. They only store the
// event here, handleEspNow() does the work in the main loop.
struct RadioEvent {
  enum Kind : uint8_t { RECEIVED, SENT_OK, SENT_FAILED } kind;
  uint8_t mac[6];
  uint8_t length;
  uint8_t data[ESP_NOW_MAX_DATA_LEN];
};
static QueueHandle_t radioQueue = nullptr;
static volatile uint32_t droppedRadioEvents = 0;

void setupEspNowQueue() {
  radioQueue = xQueueCreate(RADIO_QUEUE_LENGTH, sizeof(RadioEvent));
}

// Helper function to add a peer if ESP-NOW does not know it yet
static bool addPeerIfNeeded(const uint8_t* peerAddress) {
  if (esp_now_is_peer_exist(peerAddress)) return true;

  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, peerAddress, 6);
  peerInfo.channel = 0;  // Use current channel
  peerInfo.ifidx = WIFI_IF_STA;
  peerInfo.encrypt = false;

  esp_err_t result = esp_now_add_peer(&peerInfo);
  if (result != ESP_OK) {
    logPrintf("[TRANS] ERROR: Failed to add peer: %s\n", esp_err_to_name(result));
    return false;
  }
  logPrintln("[TRANS] New peer added");
  return true;
}

bool setupEspNow() {
  bool initSuccess = true;
  unsigned long initStartTime = millis();
  
  // Ensure WiFi is in STA mode (may have been set by loadCustomMacAddress)
  if (WiFi.getMode() != WIFI_STA) {
    logPrintln("[TRANS] Setting WiFi mode to STA...");
    WiFi.mode(WIFI_STA);
    delay(100);
  }

  WiFi.setSleep(false); // keep the receiver on, otherwise replies can be missed
  esp_err_t channelResult = esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (channelResult != ESP_OK) {
    logPrintf("[TRANS] ERROR: Failed to set radio channel: %s\n", esp_err_to_name(channelResult));
  }

  // Init ESP-NOW with retry logic (ESP32 API)
  logPrintln("[TRANS] Initializing ESP-NOW...");
  esp_err_t espNowInitResult = esp_now_init();
  
  if (espNowInitResult != ESP_OK) {
    logPrint("[TRANS] ERROR: ESP-NOW initialization failed with code: ");
    logPrintln(espNowInitResult);
    logPrint("[TRANS] Will wait ");
    logPrint(INIT_RETRY_TIMEOUT_MS / 1000);
    logPrintln(" seconds and then reboot...");
    initSuccess = false;
  }
  
  if (initSuccess) {
    // Register callbacks (ESP32 API)
    if (esp_now_register_send_cb(onEspNowDataSent) != ESP_OK) {
      logPrintln("[TRANS] ERROR: Failed to register send callback");
      initSuccess = false;
    }
  }
  
  if (initSuccess) {
    if (esp_now_register_recv_cb(onEspNowDataReceived) != ESP_OK) {
      logPrintln("[TRANS] ERROR: Failed to register receive callback");
      initSuccess = false;
    }
  }
  
  if (!initSuccess) {
    // Blink LED rapidly to indicate error
    pinMode(LED_BUILTIN, OUTPUT);
    while (millis() - initStartTime < INIT_RETRY_TIMEOUT_MS) {
      healthFeedWatchdog();
      digitalWrite(LED_BUILTIN, LOW);
      delay(100);
      digitalWrite(LED_BUILTIN, HIGH);
      delay(100);
    }
    
    logPrintln("[TRANS] Rebooting now...");
    Serial.flush();
    delay(100);
    ESP.restart();
  }
  
  logPrintln("[TRANS] ESP-NOW transmitter started successfully!");
  logPrint("[TRANS] MAC Address: ");
  logPrintln(WiFi.macAddress());
  
  return true;
}

void sendEspNowMessage(const char* macAddress, JsonObject messageObj) {
  uint8_t peerAddress[6];
  if (!parseMacAddress(macAddress, peerAddress)) {
    logPrintln("[TRANS] ERROR: Invalid 'to' field - must be 12 hex characters");
    return;
  }
  
  // Add peer if needed
  if (!addPeerIfNeeded(peerAddress)) {
    return;
  }
  
  // Convert message object to string
  String dataStr;
  serializeJson(messageObj, dataStr);
  
  if (dataStr.length() == 0) {
    logPrintln("[TRANS] ERROR: Empty message");
    return;
  }
  
  // Prepare data for sending
  uint8_t dataBytes[250];
  int length = messageToByteArray(dataStr.c_str(), dataBytes, ENABLE_ENCRYPTION);
  
  if (length <= 0) return; // already logged

  // Sent once and never repeated: a duplicate push would reverse the gate
  esp_err_t sendResult = esp_now_send(peerAddress, dataBytes, length);
  if (sendResult != ESP_OK) {
    logPrintf("[TRANS] ERROR: esp_now_send failed: %s\n", esp_err_to_name(sendResult));
    return;
  }
  triggerLedFlash();
  logPrintf("[TRANS] Sending %d bytes to %s\n", length, macAddress);
}

uint8_t getEspNowPeerCount() {
  esp_now_peer_num_t count = {};
  return esp_now_get_peer_num(&count) == ESP_OK ? count.total_num : 0;
}

static void queueRadioEvent(const RadioEvent& event) {
  if (radioQueue == nullptr || xQueueSend(radioQueue, &event, 0) != pdTRUE) {
    droppedRadioEvents++;
  }
}

// Callback when data is sent (ESP32 signature). Runs in the Wi-Fi task.
void onEspNowDataSent(const uint8_t *mac_addr, esp_now_send_status_t status) {
  RadioEvent event = {};
  event.kind = status == ESP_NOW_SEND_SUCCESS ? RadioEvent::SENT_OK : RadioEvent::SENT_FAILED;
  memcpy(event.mac, mac_addr, 6);
  queueRadioEvent(event);
}

// Callback when data is received (ESP32 Arduino 2.x signature). Runs in the Wi-Fi task.
void onEspNowDataReceived(const uint8_t *mac, const uint8_t *data, int len) {
  if (len <= 0 || len > ESP_NOW_MAX_DATA_LEN) return;
  RadioEvent event = {};
  event.kind = RadioEvent::RECEIVED;
  memcpy(event.mac, mac, 6);
  event.length = (uint8_t)len;
  memcpy(event.data, data, len);
  queueRadioEvent(event);
}

static void handleReceivedMessage(RadioEvent& event, const char* macStr) {
  triggerLedFlash();
  logPrintf("[PEER:%s] From esp-now received %d bytes\n", macStr, event.length);

  char text[ESP_NOW_MAX_DATA_LEN + 1];
  if (ENABLE_ENCRYPTION) {
    if (!aes_decrypt(event.data, event.length, text)) {
      logPrintf("[PEER:%s] WARNING: Ignored, too short for an encrypted message\n", macStr);
      return;
    }
  } else {
    memcpy(text, event.data, event.length);
    text[event.length] = '\0';
  }

  // Any ESP-NOW device in range can send here. Without the right key the result is garbage,
  // which must not reach the serial link.
  JsonDocument content;
  if (deserializeJson(content, text)) {
    logPrintf("[PEER:%s] WARNING: Ignored, not a valid message (wrong key?)\n", macStr);
    return;
  }

  // Construct data message to gateway
  JsonDocument outDoc;
  outDoc["type"] = "data";
  outDoc["mac"] = macStr;
  outDoc["message"] = content;
  sendGatewayMessage(outDoc);
}

void handleEspNow() {
  if (radioQueue == nullptr) return;

  static uint32_t reportedDrops = 0;
  if (droppedRadioEvents != reportedDrops) {
    reportedDrops = droppedRadioEvents;
    logPrintf("[TRANS] WARNING: radio queue full, %u events lost since boot\n", (unsigned)reportedDrops);
  }

  RadioEvent event;
  while (xQueueReceive(radioQueue, &event, 0) == pdTRUE) {
    char macStr[13];
    snprintf(macStr, sizeof(macStr), "%02X%02X%02X%02X%02X%02X", event.mac[0], event.mac[1], event.mac[2],
             event.mac[3], event.mac[4], event.mac[5]);
    switch (event.kind) {
      case RadioEvent::RECEIVED:
        handleReceivedMessage(event, macStr);
        break;
      case RadioEvent::SENT_OK:
        logPrintf("[PEER:%s] Last espnow send status: Delivery success\n", macStr);
        break;
      case RadioEvent::SENT_FAILED:
        logPrintf("[PEER:%s] ERROR: Last espnow send status: Delivery fail\n", macStr);
        break;
    }
  }
}

// Set a custom MAC address and save to NVS
bool setCustomMacAddress(const uint8_t* macAddress) {
  // Open NVS in write mode
  if (!preferences.begin(NVS_NAMESPACE, false)) {
    logPrintln("[TRANS] ERROR: Failed to open NVS for writing");
    return false;
  }
  
  // Store MAC address as bytes
  size_t written = preferences.putBytes(NVS_MAC_KEY, macAddress, 6);
  preferences.end();
  
  if (written != 6) {
    logPrintln("[TRANS] ERROR: Failed to write MAC to NVS");
    return false;
  }
  
  logPrintln("[TRANS] Custom MAC address saved to NVS");
  return true;
}

// Load custom MAC address from NVS and apply it
void loadCustomMacAddress() {
  // Open NVS in read-only mode
  if (!preferences.begin(NVS_NAMESPACE, true)) {
    // NVS not initialized yet, skip silently
    return;
  }
  
  // Check if MAC address exists
  if (!preferences.isKey(NVS_MAC_KEY)) {
    logPrintln("[TRANS] No custom MAC address configured, using default");
    preferences.end();
    return;
  }
  
  // Read MAC address
  uint8_t customMac[6];
  size_t len = preferences.getBytes(NVS_MAC_KEY, customMac, 6);
  preferences.end();
  
  if (len != 6) {
    logPrintln("[TRANS] ERROR: Invalid MAC address in NVS");
    return;
  }
  
  // Initialize WiFi in STA mode (required before setting MAC)
  WiFi.mode(WIFI_STA);
  
  // Apply the custom MAC address
  esp_err_t result = esp_wifi_set_mac(WIFI_IF_STA, customMac);
  if (result == ESP_OK) {
    logPrint("[TRANS] Custom MAC address loaded: ");
    for (int i = 0; i < 6; i++) {
      if (customMac[i] < 16) logPrint("0");
      logPrint(customMac[i], HEX);
    }
    logPrintln();
  } else {
    logPrint("[TRANS] ERROR: Failed to set custom MAC, code: ");
    logPrintln(result);
  }
}
