#include "EthernetCLIServer.h"
#include <SPI.h>
#include <string.h>

// RAK13800 (W5100S) wiring on the RAK4631 WisBlock IO slot (overridable via build flags).
#ifndef ETH_POWER_PIN
  #define ETH_POWER_PIN  WB_IO2     // 3V3_S rail enable (P0.34)
#endif
#ifndef ETH_RESET_PIN
  #define ETH_RESET_PIN  WB_IO3     // W5100S reset (P0.21)
#endif
#ifndef ETH_CS_PIN
  #define ETH_CS_PIN     WB_SPI_CS  // W5100S chip select (P0.26, == SS)
#endif
#ifndef ETH_INIT_ATTEMPTS
  #define ETH_INIT_ATTEMPTS 6       // re-pulse reset + retry chip detection this many times
#endif

// The W5100S needs its OWN SPI peripheral: the LoRa radio (CustomSX1262::std_init) calls
// SPI.setPins(P_LORA_*) on the GLOBAL `SPI`, repointing it to the LoRa pins (42-45). The RAK13800
// is on the separate WisBlock IO-slot pins (SCK 3 / MISO 29 / MOSI 30), so bind a dedicated
// instance to NRF_SPIM2 (SPIM3 drives the global/radio SPI; SPIM2 is free at SPI_INTERFACES_COUNT==1).
static SPIClass ethSPI(NRF_SPIM2, WB_SPI_MISO, WB_SPI_CLK, WB_SPI_MOSI);

static void eth_reset_pulse() {
  pinMode(ETH_RESET_PIN, OUTPUT);
  digitalWrite(ETH_RESET_PIN, LOW);
  delay(120);
  digitalWrite(ETH_RESET_PIN, HIGH);
  delay(350);   // settle; the W5100S also self-waits ~560ms inside W5100.init()
}

void EthernetCLIServer::begin(int port, EthCLIHandler handler, const char* password) {
  _handler  = handler;
  _password = (password && *password) ? password : NULL;
  ETH_DEBUG_PRINTLN("CLI bring-up start (login=%d)", (int)(_password != NULL));

  // Power the 3V3_S rail feeding the W5100S (RAK4631Board::begin() also does this under
  // WISBLOCK_3V3_S_ON; re-assert so the transport is self-contained).
  pinMode(ETH_POWER_PIN, OUTPUT);
  digitalWrite(ETH_POWER_PIN, HIGH);
  delay(200);

  // Dedicated W5100S SPI (IO-slot pins on NRF_SPIM2) -- NOT the global `SPI` (repointed to LoRa).
  ethSPI.begin();
  Ethernet.init(ethSPI, ETH_CS_PIN);

  // The W5100S has no EEPROM MAC. Derive a stable, locally-administered unicast MAC from the
  // nRF52 factory device ID so it's unique per board and constant across reboots.
  uint32_t id0 = NRF_FICR->DEVICEID[0];
  uint32_t id1 = NRF_FICR->DEVICEID[1];
  _mac[0] = 0x02;                     // bit1=1 (locally administered), bit0=0 (unicast)
  _mac[1] = (uint8_t)(id1 >> 8);
  _mac[2] = (uint8_t)(id1);
  _mac[3] = (uint8_t)(id0 >> 16);
  _mac[4] = (uint8_t)(id0 >> 8);
  _mac[5] = (uint8_t)(id0);
  ETH_DEBUG_PRINTLN("MAC %02X:%02X:%02X:%02X:%02X:%02X",
                    _mac[0], _mac[1], _mac[2], _mac[3], _mac[4], _mac[5]);

  // Chip bring-up with reset-and-retry (W5100S is intermittently not detected on the first warm
  // reboot; re-pulsing reset + re-begin lets a failed attempt try again from a clean chip state).
  bool detected = false;
  for (int attempt = 1; attempt <= ETH_INIT_ATTEMPTS && !detected; attempt++) {
    eth_reset_pulse();
#if defined(ETH_IP1)
    IPAddress ip(ETH_IP1, ETH_IP2, ETH_IP3, ETH_IP4);
  #if defined(ETH_GW1) && defined(ETH_SN1) && defined(ETH_DNS1)
    IPAddress gw(ETH_GW1, ETH_GW2, ETH_GW3, ETH_GW4);
    IPAddress sn(ETH_SN1, ETH_SN2, ETH_SN3, ETH_SN4);
    IPAddress dns(ETH_DNS1, ETH_DNS2, ETH_DNS3, ETH_DNS4);
    Ethernet.begin(_mac, ip, dns, gw, sn);
  #else
    Ethernet.begin(_mac, ip);
  #endif
    detected = (Ethernet.hardwareStatus() != EthernetNoHardware);
    ETH_DEBUG_PRINTLN("init attempt %d hw=%d link=%d ip=%d.%d.%d.%d", attempt,
                      (int)Ethernet.hardwareStatus(), (int)Ethernet.linkStatus(),
                      ip[0], ip[1], ip[2], ip[3]);
#else
  #error "EthernetCLIServer needs a static IP: define ETH_IP1..4 (the DHCP path is not wired here)."
#endif
    if (!detected) delay(300);
  }
  if (!detected) {
    ETH_DEBUG_PRINTLN("W5100S NOT detected after retries (check WB_IO2 power / SPI / WB_IO3 reset)");
  }

  _server = new EthernetServer(port);
  _server->begin();
  ETH_DEBUG_PRINTLN("CLI server on :%d", port);
}

void EthernetCLIServer::onConnect() {
  _connected = true;
  _authed = (_password == NULL);
  resetLine();
  ETH_DEBUG_PRINTLN("CLI client connected (auth_required=%d)", (int)(_password != NULL));
  if (_password != NULL) {
    _client.print("MeshCore repeater CLI\r\nPassword: ");
  } else {
    _client.print("MeshCore repeater CLI ready\r\n");
  }
}

void EthernetCLIServer::onDisconnect() {
  _connected = false;
  _authed = false;
  resetLine();
  _client.stop();   // free the W5100S socket (only 4 exist; no GC)
  ETH_DEBUG_PRINTLN("CLI client disconnected");
}

void EthernetCLIServer::onLine() {
  if (!_authed) {
    if (_password != NULL && strcmp(_line, _password) == 0) {
      _authed = true;
      _client.print("OK\r\n");
      ETH_DEBUG_PRINTLN("CLI auth ok");
    } else {
      _client.print("Denied\r\n");
      ETH_DEBUG_PRINTLN("CLI auth failed");
      _client.stop();   // one shot; reconnect to retry
    }
    return;
  }
  if (_line[0] == 0) return;      // ignore blank lines
  if (_handler == NULL) return;
  char reply[ETH_CLI_REPLY_MAX];
  reply[0] = 0;
  _handler(_line, reply, sizeof(reply));
  if (reply[0]) {
    _client.print(reply);
    _client.print("\r\n");
  }
}

void EthernetCLIServer::loop() {
  if (_server == NULL) return;

  // W5100S self-heal heartbeat: the chip occasionally does not latch the SHAR/SIPR writes issued
  // by begin() right after reset (present but source-IP reads 0.0.0.0). Re-assert once settled.
  unsigned long now = millis();
  if (now - _last_hb >= 3000) {
    _last_hb = now;
    int hw = (int)Ethernet.hardwareStatus();
    IPAddress ip = Ethernet.localIP();
#if ETH_DEBUG_LOGGING
    uint8_t hwmac[6];
    Ethernet.MACAddress(hwmac);
    ETH_DEBUG_PRINTLN("hb conn=%d hw=%d link=%d ip=%d.%d.%d.%d mac=%02X:%02X:%02X:%02X:%02X:%02X",
                      (int)_connected, hw, (int)Ethernet.linkStatus(),
                      ip[0], ip[1], ip[2], ip[3],
                      hwmac[0], hwmac[1], hwmac[2], hwmac[3], hwmac[4], hwmac[5]);
#endif
#if defined(ETH_IP1)
    if (hw != EthernetNoHardware && ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0) {
      Ethernet.setMACAddress(_mac);
      Ethernet.setLocalIP(IPAddress(ETH_IP1, ETH_IP2, ETH_IP3, ETH_IP4));
  #if defined(ETH_GW1)
      Ethernet.setGatewayIP(IPAddress(ETH_GW1, ETH_GW2, ETH_GW3, ETH_GW4));
  #endif
  #if defined(ETH_SN1)
      Ethernet.setSubnetMask(IPAddress(ETH_SN1, ETH_SN2, ETH_SN3, ETH_SN4));
  #endif
      IPAddress ip2 = Ethernet.localIP();
      ETH_DEBUG_PRINTLN("re-assert -> ip=%d.%d.%d.%d", ip2[0], ip2[1], ip2[2], ip2[3]);
    }
#endif
  }

  // accept() returns a newly-connected client exactly once. Single active connection: a new
  // client replaces the old one.
  EthernetClient fresh = _server->accept();
  if (fresh) {
    if (_connected) _client.stop();
    _client = fresh;
    onConnect();
  }

  if (_client.connected()) {
    _connected = true;
    while (_client.connected() && _client.available() > 0) {
      int ci = _client.read();
      if (ci < 0) break;
      char c = (char)ci;
      if (c == '\r') continue;          // tolerate telnet CRLF
      if (c == '\n') {
        _line[_line_len] = 0;
        onLine();
        resetLine();
        if (!_client.connected()) break; // onLine() may have dropped the client (auth fail)
      } else if (_line_len < ETH_CLI_LINE_MAX - 1) {
        _line[_line_len++] = c;
        _line[_line_len] = 0;
      } else {
        // line too long: dispatch what we have, then keep going
        _line[ETH_CLI_LINE_MAX - 1] = 0;
        onLine();
        resetLine();
        if (!_client.connected()) break;
      }
    }
  } else if (_connected) {
    onDisconnect();
  }
}
