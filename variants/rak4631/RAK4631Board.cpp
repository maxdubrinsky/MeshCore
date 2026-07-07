#include <Arduino.h>
#include <Wire.h>

#include "RAK4631Board.h"

#ifdef NRF52_POWER_MANAGEMENT
// Static configuration for power management
// Values set in variant.h defines
const PowerMgtConfig power_config = {
  .lpcomp_ain_channel = PWRMGT_LPCOMP_AIN,
  .lpcomp_refsel = PWRMGT_LPCOMP_REFSEL,
  .voltage_bootlock = PWRMGT_VOLTAGE_BOOTLOCK
};

void RAK4631Board::initiateShutdown(uint8_t reason) {
  // Disable LoRa module power before shutdown
  digitalWrite(SX126X_POWER_EN, LOW);

  if (reason == SHUTDOWN_REASON_LOW_VOLTAGE ||
      reason == SHUTDOWN_REASON_BOOT_PROTECT) {
    configureVoltageWake(power_config.lpcomp_ain_channel, power_config.lpcomp_refsel);
  }

  enterSystemOff(reason);
}
#endif // NRF52_POWER_MANAGEMENT

void RAK4631Board::begin() {
  NRF52BoardDCDC::begin();
  pinMode(PIN_VBAT_READ, INPUT);
#ifdef PIN_USER_BTN
  pinMode(PIN_USER_BTN, INPUT_PULLUP);
#endif

#ifdef PIN_USER_BTN_ANA
  pinMode(PIN_USER_BTN_ANA, INPUT_PULLUP);
#endif

#if defined(PIN_BOARD_SDA) && defined(PIN_BOARD_SCL)
  Wire.setPins(PIN_BOARD_SDA, PIN_BOARD_SCL);
#endif

  Wire.begin();

  pinMode(SX126X_POWER_EN, OUTPUT);
#ifdef NRF52_POWER_MANAGEMENT
  // Boot voltage protection check (may not return if voltage too low)
  // We need to call this after we configure SX126X_POWER_EN as output but before we pull high
  checkBootVoltage(&power_config);
#endif
  digitalWrite(SX126X_POWER_EN, HIGH);
  delay(10);   // give sx1262 some time to power up

#if defined(WISBLOCK_3V3_S_ON)
  // Power the WisBlock 3V3_S rail (WB_IO2 / P0.34) that feeds the RAK13800 (W5100S Ethernet)
  // module -- required for the Ethernet companion transport. Gated behind WISBLOCK_3V3_S_ON so
  // battery / non-Ethernet builds skip the continuous rail draw.
  //
  // NOTE: this does NOT fix PoE. A strict 802.3at PSE's Maintain-Power-Signature (minimum-load)
  // floor cannot be cleared in firmware: the node is a ~0.4 W constant-power load behind the
  // RAK19018/Ag9905MT step-down, so no amount of MCU/PHY draw lifts the ~52 V line current past
  // the MPS knee (voltage-ratio physics). PoE stability is a HARDWARE fix -- a bleeder resistor
  // (~28 Ohm, >=2 W) across the Ag9905MT 5 V output, validated on a UniFi USW-24-PoE. See HANDOFF.md.
  pinMode(WB_IO2, OUTPUT);
  digitalWrite(WB_IO2, HIGH);
  delay(10);
#endif
}