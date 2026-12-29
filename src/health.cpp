#include "health.h"
#include <Arduino.h>
#include <esp_core_dump.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <memory>
#include "config.h"
#include "logger.h"

// Overrides the Arduino default, which accepts new firmware before it has proven anything
extern "C" bool verifyRollbackLater() { return true; }

const char *healthResetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on or reset button";
    case ESP_RST_SW: return "software restart";
    case ESP_RST_PANIC: return "firmware crash";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "watchdog, loop was stuck";
    case ESP_RST_WDT: return "other watchdog";
    case ESP_RST_BROWNOUT: return "supply voltage too low";
    default: return "unknown";
  }
}

static void logSavedCrash() {
#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
  if (esp_core_dump_image_check() != ESP_OK) return;

  // Too big for the stack. Only addresses are logged, memory contents may include passwords.
  std::unique_ptr<esp_core_dump_summary_t> summary(new esp_core_dump_summary_t());
  if (esp_core_dump_get_summary(summary.get()) == ESP_OK) {
    String trace;
    char address[12];
    const uint32_t depth = std::min<uint32_t>(summary->exc_bt_info.depth, 16);
    for (uint32_t i = 0; i < depth; i++) {
      snprintf(address, sizeof(address), " 0x%08x", (unsigned)summary->exc_bt_info.bt[i]);
      trace += address;
    }
    logPrintf("[TRANS] Saved crash: task %.16s, pc 0x%08x, firmware %.16s\n", summary->exc_task,
              (unsigned)summary->exc_pc, (const char *)summary->app_elf_sha256);
    logPrintf("[TRANS] Saved crash backtrace:%s\n", trace.c_str());
  } else {
    logPrintln("[TRANS] Saved crash found, but it could not be read");
  }
  esp_core_dump_image_erase(); // report each crash once
#endif
}

void healthBegin() {
  logPrintf("[TRANS] Version %s, reset reason: %s\n", SW_VERSION, healthResetReason());
  logSavedCrash();
}

void healthStartWatchdog() {
  esp_task_wdt_init(WATCHDOG_TIMEOUT_S, true);
  enableLoopWDT();
}

void healthFeedWatchdog() { esp_task_wdt_reset(); }

void healthConfirmFirmware() {
  esp_ota_img_states_t state;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
      state == ESP_OTA_IMG_PENDING_VERIFY && esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
    logPrintln("[TRANS] New firmware confirmed");
  }
}
