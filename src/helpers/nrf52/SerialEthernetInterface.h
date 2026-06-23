#pragma once

#include "../BaseSerialInterface.h"
#include <RAK13800_W5100S.h>

// TCP companion transport over the RAK13800 (WIZnet W5100S) Ethernet module for
// nRF52 / RAK4631 WisBlock nodes. Mirrors the ESP32 SerialWifiInterface: it serves
// the MeshCore companion protocol over a single-client TCP server using the same
// {type:uint8, length:uint16-LE} frame header the serial/WiFi transports use, so the
// MeshCore client app can connect to the node's LAN IP:port as a TCP host.
//
// The W5100S shares the global Arduino `SPI` bus with the LoRa radio (separate chip
// selects: radio NSS=42, Ethernet CS=SS=26). Power for the module comes from the
// WisBlock 3V3_S rail (WB_IO2 / P0.34); reset is on WB_IO3 (P0.21).

class SerialEthernetInterface : public BaseSerialInterface {
  bool deviceConnected;
  bool _isEnabled;
  unsigned long _last_write;
  unsigned long _last_maintain;

  EthernetServer* server;   // constructed in begin(port): EthernetServer needs the port at construction
  EthernetClient client;    // the single active companion connection
  uint8_t _mac[6];          // MAC we program into SHAR; kept so the heartbeat can re-assert it

  struct FrameHeader {
    uint8_t type;
    uint16_t length;
  };

  struct Frame {
    uint8_t len;
    uint8_t buf[MAX_FRAME_SIZE];
  };

  FrameHeader received_frame_header;

  #define ETH_FRAME_QUEUE_SIZE  4
  int recv_queue_len;
  Frame recv_queue[ETH_FRAME_QUEUE_SIZE];
  int send_queue_len;
  Frame send_queue[ETH_FRAME_QUEUE_SIZE];

  void clearBuffers() { recv_queue_len = 0; send_queue_len = 0; }

public:
  SerialEthernetInterface() {
    server = NULL;
    deviceConnected = false;
    _isEnabled = false;
    _last_write = 0;
    _last_maintain = 0;
    send_queue_len = recv_queue_len = 0;
    received_frame_header.type = 0;
    received_frame_header.length = 0;
  }

  // Brings up the W5100S (reset, SPI init, DHCP/static IP) and starts the TCP server on `port`.
  void begin(int port);

  // BaseSerialInterface methods
  void enable() override;
  void disable() override;
  bool isEnabled() const override { return _isEnabled; }

  bool isConnected() const override;
  bool isWriteBusy() const override;

  size_t writeFrame(const uint8_t src[], size_t len) override;
  size_t checkRecvFrame(uint8_t dest[]) override;

  bool hasReceivedFrameHeader();
  void resetReceivedFrameHeader();
};

#if ETH_DEBUG_LOGGING && ARDUINO
  #include <Arduino.h>
  #define ETH_DEBUG_PRINT(F, ...) Serial.printf("ETH: " F, ##__VA_ARGS__)
  #define ETH_DEBUG_PRINTLN(F, ...) Serial.printf("ETH: " F "\n", ##__VA_ARGS__)
#else
  #define ETH_DEBUG_PRINT(...) {}
  #define ETH_DEBUG_PRINTLN(...) {}
#endif
