#pragma once

// Restart diagnostics and the hardware watchdog

// Log why the chip restarted and any saved crash. Call once, early in setup().
void healthBegin();

// Restart the chip if loop() stops running for WATCHDOG_TIMEOUT_S. Call at the end of setup().
void healthStartWatchdog();

// Call during long operations that block loop() on purpose. Main loop task only.
void healthFeedWatchdog();

const char *healthResetReason();

// Accept a freshly uploaded firmware. Without this call the next restart brings the old one back.
void healthConfirmFirmware();
