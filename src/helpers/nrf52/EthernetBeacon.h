#pragma once

#include <Arduino.h>
#include <RAK13800_W5100S.h>

// UDP broadcast beacon for LAN auto-discovery of a repeater_eth node. Periodically sends one JSONL
// line to the subnet broadcast address; a listener (the Home Assistant integration) reads the
// node's IP from the datagram source, so the payload only carries name/pubkey/role/port.
//
// Holds one W5100S socket for its lifetime. The chip has 4 sockets; the CLI server uses 1 for
// LISTEN plus up to 1 for an active client, leaving room. Bring this up AFTER the Ethernet chip is
// initialized (i.e. after EthernetCLIServer::begin()).

#ifndef ETH_BEACON_INTERVAL_MS
  #define ETH_BEACON_INTERVAL_MS  15000UL
#endif

class EthernetBeacon {
  EthernetUDP   _udp;
  uint16_t      _port = 0;
  unsigned long _next_ms = 0;
  bool          _ready = false;

public:
  void begin(uint16_t port) {
    _port = port;
    _ready = (_udp.begin(port) == 1);
    _next_ms = millis();   // emit one promptly after boot
  }

  // True at most once per interval (rearms on each true). Build+send the payload only when true,
  // so the hot loop does no per-iteration string work.
  bool due() {
    if (!_ready) return false;
    unsigned long now = millis();
    if ((long)(now - _next_ms) < 0) return false;
    _next_ms = now + ETH_BEACON_INTERVAL_MS;
    return true;
  }

  // Broadcast one line to the subnet (trailing newline optional).
  void send(const char* line) {
    if (!_ready) return;
    _udp.beginPacket(IPAddress(255, 255, 255, 255), _port);
    _udp.write((const uint8_t*)line, strlen(line));
    _udp.endPacket();
  }
};
