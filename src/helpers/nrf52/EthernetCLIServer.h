#pragma once

#include <Arduino.h>
#include <RAK13800_W5100S.h>

// Text-CLI-over-TCP management console for the RAK4631 `simple_repeater` over the RAK13800
// (WIZnet W5100S) Ethernet module. Reuses the same verified W5100S bring-up as
// SerialEthernetInterface (dedicated NRF_SPIM2 SPI, static IP, SHAR/SIPR self-heal), but instead
// of the companion binary protocol it exposes the repeater's native TEXT CLI line-by-line: read a
// command line from the socket, hand it to a caller-supplied handler, write the reply back.
//
// Talk to it with `nc <node-ip> <port>` or telnet. Single active connection. If a non-empty
// password is supplied to begin(), the client must send it as the first line before any command.
//
// NOTE: this is a plaintext LAN admin console (no TLS) -- put the node on a trusted network. It is
// the same trust model as the USB serial console, just transported over IP. Commands that print
// directly to Serial (rather than filling the reply buffer) are NOT mirrored over TCP.
//
// Power: WisBlock 3V3_S rail (WB_IO2 / P0.34). Reset: WB_IO3 (P0.21). CS: WB_SPI_CS (P0.26).

#ifndef ETH_CLI_LINE_MAX
  #define ETH_CLI_LINE_MAX  160   // inbound command line buffer (matches the mesh `command` size)
#endif

#ifndef ETH_CLI_REPLY_MAX
  // Reply buffer for the local TCP console. Larger than the 160B mesh-packet cap so the
  // local-console-only JSON commands (stats-*, neighbors.json, acl.json) can return a page
  // of data. These commands are gated to sender_timestamp==0, so the smaller mesh-admin
  // reply buffer is never used for them.
  #define ETH_CLI_REPLY_MAX  512
#endif

// Runs one CLI command line and writes a NUL-terminated reply into `reply` (up to reply_size).
typedef void (*EthCLIHandler)(const char* command, char* reply, size_t reply_size);

class EthernetCLIServer {
  EthernetServer* _server;   // constructed in begin(port)
  EthernetClient  _client;   // the single active console connection
  EthCLIHandler   _handler;
  const char*     _password; // NULL/empty => no login required
  uint8_t  _mac[6];          // MAC programmed into SHAR; kept so the heartbeat can re-assert it
  bool     _connected;
  bool     _authed;
  char     _line[ETH_CLI_LINE_MAX];
  size_t   _line_len;
  unsigned long _last_hb;

  void resetLine() { _line_len = 0; _line[0] = 0; }
  void onConnect();
  void onDisconnect();
  void onLine();

public:
  EthernetCLIServer()
    : _server(NULL), _handler(NULL), _password(NULL),
      _connected(false), _authed(false), _line_len(0), _last_hb(0) { _line[0] = 0; }

  // Bring up the W5100S (reset, SPI, static IP) and start the CLI server on `port`. `handler`
  // runs each command line. If `password` is non-NULL and non-empty, it is required on connect.
  void begin(int port, EthCLIHandler handler, const char* password = NULL);

  // Poll: W5100S self-heal heartbeat + accept/read/dispatch. Call every loop().
  void loop();

  bool isConnected() const { return _connected; }
};

#ifndef ETH_DEBUG_PRINTLN
  #if ETH_DEBUG_LOGGING && ARDUINO
    #define ETH_DEBUG_PRINT(F, ...) Serial.printf("ETH: " F, ##__VA_ARGS__)
    #define ETH_DEBUG_PRINTLN(F, ...) Serial.printf("ETH: " F "\n", ##__VA_ARGS__)
  #else
    #define ETH_DEBUG_PRINT(...) {}
    #define ETH_DEBUG_PRINTLN(...) {}
  #endif
#endif
