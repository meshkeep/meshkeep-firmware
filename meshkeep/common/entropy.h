/* Battery-sense ADC restore after the ESP32 bootloader entropy source. */
#pragma once

#if defined(ESP32)
#include <Arduino.h>

#if defined(HELTEC_LORA_V3)
#include <HeltecV3Board.h>
#endif

/* bootloader_random_disable() leaves the SAR ADC in the bootloader's test
 * configuration. Reattach the pin the board reads for battery sense; boards
 * without a battery ADC pin have nothing to restore. */
static inline void mk_restore_battery_adc() {
#if defined(PIN_VBAT_READ)
  pinMode(PIN_VBAT_READ, INPUT);
  adcAttachPin(PIN_VBAT_READ);
#endif
}
#else
static inline void mk_restore_battery_adc() {}
#endif
