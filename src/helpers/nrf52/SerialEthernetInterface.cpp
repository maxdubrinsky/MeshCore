#include "SerialEthernetInterface.h"
#include <SPI.h>

// RAK13800 (W5100S) wiring on the RAK4631 WisBlock IO slot. These can be overridden
// per-board via build flags, but default to the standard RAK13800 assignment.
#ifndef ETH_POWER_PIN
  #define ETH_POWER_PIN  WB_IO2   // 3V3_S rail enable (P0.34)
#endif
#ifndef ETH_RESET_PIN
  #define ETH_RESET_PIN  WB_IO3   // W5100S reset (P0.21)
#endif
#ifndef ETH_CS_PIN
  #define ETH_CS_PIN     WB_SPI_CS  // W5100S chip select (P0.26, == SS)
#endif
#ifndef ETH_DHCP_TIMEOUT
  #define ETH_DHCP_TIMEOUT  8000  // ms per attempt; bounded so a missing cable doesn't hang boot (default is 60s)
#endif
#ifndef ETH_DHCP_ATTEMPTS
  #define ETH_DHCP_ATTEMPTS 3     // retry DHCP this many times (waits for link-up between attempts)
#endif
#ifndef ETH_INIT_ATTEMPTS
  #define ETH_INIT_ATTEMPTS 6     // re-pulse reset + retry chip detection this many times
#endif

// The W5100S needs its OWN SPI peripheral: the LoRa radio (CustomSX1262::std_init) calls
// SPI.setPins(P_LORA_*) on the GLOBAL `SPI` object, repointing it to the LoRa pins (42-45).
// The RAK13800 lives on the separate WisBlock IO-slot SPI pins (SCK 3 / MISO 29 / MOSI 30),
// so it must not share the global `SPI`. We bind a dedicated instance to NRF_SPIM2 (SPIM3 is
// used by the global/radio SPI; SPIM2 is free since SPI_INTERFACES_COUNT==1) on the IO-slot pins.
static SPIClass ethSPI(NRF_SPIM2, WB_SPI_MISO, WB_SPI_CLK, WB_SPI_MOSI);

// Re-pulse the W5100S hardware reset (active-low on WB_IO3) and let it settle.
static void eth_reset_pulse() {
  pinMode(ETH_RESET_PIN, OUTPUT);
  digitalWrite(ETH_RESET_PIN, LOW);
  delay(120);
  digitalWrite(ETH_RESET_PIN, HIGH);
  delay(350);   // settle; the W5100S also self-waits ~560ms inside W5100.init()
}

void SerialEthernetInterface::begin(int port) {
  ETH_DEBUG_PRINTLN("bring-up start");

  // Power the 3V3_S rail feeding the W5100S. RAK4631Board::begin() already does this when
  // WISBLOCK_3V3_S_ON is defined; re-assert here so the transport is self-contained.
  pinMode(ETH_POWER_PIN, OUTPUT);
  digitalWrite(ETH_POWER_PIN, HIGH);
  delay(200);   // let the 3V3_S rail stabilise before touching the chip

  // Bring up the dedicated W5100S SPI (IO-slot pins on NRF_SPIM2) and hand it to the driver.
  // NOT the global `SPI` — that one was repointed to the LoRa pins by the radio init.
  ETH_DEBUG_PRINTLN("init SPI (dedicated SPIM2, pins 3/29/30)");
  ethSPI.begin();
  Ethernet.init(ethSPI, ETH_CS_PIN);

  // The W5100S has no EEPROM MAC. Derive a stable, locally-administered unicast MAC
  // from the nRF52 factory device ID so it's unique per board and constant across reboots.
  uint8_t mac[6];
  uint32_t id0 = NRF_FICR->DEVICEID[0];
  uint32_t id1 = NRF_FICR->DEVICEID[1];
  mac[0] = 0x02;                      // bit1=1 (locally administered), bit0=0 (unicast)
  mac[1] = (uint8_t)(id1 >> 8);
  mac[2] = (uint8_t)(id1);
  mac[3] = (uint8_t)(id0 >> 16);
  mac[4] = (uint8_t)(id0 >> 8);
  mac[5] = (uint8_t)(id0);
  memcpy(_mac, mac, 6);   // keep for heartbeat re-assertion
  ETH_DEBUG_PRINTLN("MAC %02X:%02X:%02X:%02X:%02X:%02X",
                    mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

  // Chip bring-up with reset-and-retry. The W5100S is intermittently NOT detected on the first
  // attempt after a warm reboot (W5100.init() chip-detection reads come back empty). When that
  // happens Ethernet.begin() bails before assigning the IP, so the node never appears on the LAN.
  // W5100.init() only re-runs its detection while it has not yet succeeded, so re-pulsing reset
  // and re-calling begin() lets a failed attempt try again from a clean chip state.
  bool detected = false;
  for (int attempt = 1; attempt <= ETH_INIT_ATTEMPTS && !detected; attempt++) {
    eth_reset_pulse();

#if defined(ETH_IP1)
    // Static IP from per-octet macros (ETH_IP1..4). Per-octet avoids the string/comma macro
    // pitfall: a quoted -D ETH_STATIC_IP="10,0,0,50" reaches IPAddress as the literal string
    // "10,0,0,50", which parses as 0.0.0.0. Octets pass as plain ints, unambiguously.
    IPAddress ip(ETH_IP1, ETH_IP2, ETH_IP3, ETH_IP4);
    #if defined(ETH_GW1) && defined(ETH_SN1) && defined(ETH_DNS1)
      IPAddress gw(ETH_GW1, ETH_GW2, ETH_GW3, ETH_GW4);
      IPAddress sn(ETH_SN1, ETH_SN2, ETH_SN3, ETH_SN4);
      IPAddress dns(ETH_DNS1, ETH_DNS2, ETH_DNS3, ETH_DNS4);
      Ethernet.begin(mac, ip, dns, gw, sn);
    #else
      Ethernet.begin(mac, ip);
    #endif
    detected = (Ethernet.hardwareStatus() != EthernetNoHardware);
    ETH_DEBUG_PRINTLN("init attempt %d hw=%d link=%d static-ip=%d.%d.%d.%d", attempt,
                      (int)Ethernet.hardwareStatus(), (int)Ethernet.linkStatus(),
                      ip[0], ip[1], ip[2], ip[3]);
#else
    int dhcp_ok = Ethernet.begin(mac, ETH_DHCP_TIMEOUT);
    detected = (Ethernet.hardwareStatus() != EthernetNoHardware);
    IPAddress ip = Ethernet.localIP();
    ETH_DEBUG_PRINTLN("init attempt %d hw=%d link=%d dhcp=%d ip=%d.%d.%d.%d", attempt,
                      (int)Ethernet.hardwareStatus(), (int)Ethernet.linkStatus(), dhcp_ok,
                      ip[0], ip[1], ip[2], ip[3]);
    if (detected && dhcp_ok) break;     // got a lease, done
    if (detected && !dhcp_ok) {         // chip ok but no lease yet: wait for link then retry
      unsigned long lt = millis();
      while (Ethernet.linkStatus() != LinkON && millis() - lt < 6000) delay(200);
      detected = false;                 // force another begin() attempt to (re)try DHCP
    }
#endif
    if (!detected) delay(300);
  }

  if (!detected || Ethernet.hardwareStatus() == EthernetNoHardware) {
    ETH_DEBUG_PRINTLN("W5100S NOT detected after retries (check WB_IO2 power / SPI / WB_IO3 reset)");
  }

  // Read the MAC/IP straight back out of the chip immediately after begin(). If begin()'s
  // setMACAddress/setIPAddress actually latched, SHAR shows 02:xx and SIPR shows our static IP.
  // If this already reads 00:00.../0.0.0.0 while hw!=NoHardware, the writes never took (chip not
  // ready to latch right after reset) rather than being cleared later.
  {
    uint8_t rbmac[6];
    Ethernet.MACAddress(rbmac);
    IPAddress rbip = Ethernet.localIP();
    ETH_DEBUG_PRINTLN("post-begin chip=%d MAC=%02X:%02X:%02X:%02X:%02X:%02X IP=%d.%d.%d.%d",
                      (int)Ethernet.hardwareStatus(),
                      rbmac[0], rbmac[1], rbmac[2], rbmac[3], rbmac[4], rbmac[5],
                      rbip[0], rbip[1], rbip[2], rbip[3]);
  }

  server = new EthernetServer(port);
  server->begin();
  ETH_DEBUG_PRINTLN("server started");
}

// ---------- public methods
void SerialEthernetInterface::enable() {
  if (_isEnabled) return;

  _isEnabled = true;
  clearBuffers();
}

void SerialEthernetInterface::disable() {
  _isEnabled = false;
}

size_t SerialEthernetInterface::writeFrame(const uint8_t src[], size_t len) {
  if (len > MAX_FRAME_SIZE) {
    ETH_DEBUG_PRINTLN("writeFrame(), frame too big, len=%d", len);
    return 0;
  }

  if (deviceConnected && len > 0) {
    if (send_queue_len >= ETH_FRAME_QUEUE_SIZE) {
      ETH_DEBUG_PRINTLN("writeFrame(), send_queue is full!");
      return 0;
    }

    send_queue[send_queue_len].len = len;  // add to send queue
    memcpy(send_queue[send_queue_len].buf, src, len);
    send_queue_len++;

    return len;
  }
  return 0;
}

bool SerialEthernetInterface::isWriteBusy() const {
  return false;
}

bool SerialEthernetInterface::hasReceivedFrameHeader() {
  return received_frame_header.type != 0 && received_frame_header.length != 0;
}

void SerialEthernetInterface::resetReceivedFrameHeader() {
  received_frame_header.type = 0;
  received_frame_header.length = 0;
}

size_t SerialEthernetInterface::checkRecvFrame(uint8_t dest[]) {
  if (server == NULL) return 0;

  // DIAG heartbeat: live status every ~3s, readable over USB serial without needing a reset.
  static unsigned long _last_hb = 0;
  if (millis() - _last_hb >= 3000) {
    _last_hb = millis();
    int hw = (int)Ethernet.hardwareStatus();
    IPAddress ip = Ethernet.localIP();

#if ETH_DEBUG_LOGGING
    uint8_t hwmac[6];
    Ethernet.MACAddress(hwmac);
    ETH_DEBUG_PRINTLN("hb conn=%d hw=%d link=%d ip=%d.%d.%d.%d mac=%02X:%02X:%02X:%02X:%02X:%02X",
                      (int)deviceConnected, hw, (int)Ethernet.linkStatus(),
                      ip[0], ip[1], ip[2], ip[3],
                      hwmac[0], hwmac[1], hwmac[2], hwmac[3], hwmac[4], hwmac[5]);
#endif

#if defined(ETH_IP1)
    // Self-heal: the W5100S occasionally does not latch the SHAR/SIPR writes issued by begin()
    // right after reset (PHY/registers not yet settled), leaving the node present (hw set) but
    // unreachable (source IP reads back 0.0.0.0). When we observe that, re-assert MAC + static
    // config now that the chip is fully powered/linked. Steady-state writes are reliable, so
    // this brings the node onto the LAN within one heartbeat of any cold boot that landed badly.
    if (hw != EthernetNoHardware && ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0) {
      IPAddress sip(ETH_IP1, ETH_IP2, ETH_IP3, ETH_IP4);
      Ethernet.setMACAddress(_mac);
      Ethernet.setLocalIP(sip);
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

  // NOTE: Ethernet.maintain() (DHCP lease renewal) is intentionally NOT called here.
  // The W5100S DHCP client treats a missing option-58 (T1 renew time) as renewInSec==0,
  // which makes checkLease() fire a renew on EVERY call; each renew sets the chip source-IP
  // to 0.0.0.0 to send the request, so polling maintain() leaves the node mostly unreachable.
  // A mains/PoE node holds its leased IP in-register for as long as it's powered, so we skip
  // renewal entirely. (Gate it back on with ETH_DHCP_MAINTAIN if your DHCP server sends T1.)
#if defined(ETH_DHCP_MAINTAIN)
  if (millis() - _last_maintain >= 1000) {
    _last_maintain = millis();
    Ethernet.maintain();
  }
#endif

  // accept() returns a newly-connected client exactly once (unlike available(), which
  // returns the current client whenever it has data). Single active connection: a new
  // client replaces the old one.
  EthernetClient newClient = server->accept();
  if (newClient) {
    // disconnect existing client
    deviceConnected = false;
    client.stop();

    // switch active connection to new client
    client = newClient;

    // forget received frame header
    resetReceivedFrameHeader();
  }

  if (client.connected()) {
    if (!deviceConnected) {
      ETH_DEBUG_PRINTLN("Got connection");
      deviceConnected = true;
    }
  } else {
    if (deviceConnected) {
      deviceConnected = false;
      ETH_DEBUG_PRINTLN("Disconnected");
      // The W5100S has only 4 hardware sockets (no lwIP GC). Explicitly free the socket on
      // disconnect so it can be reused; otherwise connect/disconnect cycles exhaust them.
      client.stop();
    }
  }

  if (deviceConnected) {
    if (send_queue_len > 0) {   // first, check send queue

      _last_write = millis();
      int len = send_queue[0].len;

      uint8_t pkt[3 + MAX_FRAME_SIZE]; // use same header as serial interface so client can delimit frames
      pkt[0] = '>';
      pkt[1] = (len & 0xFF);  // LSB
      pkt[2] = (len >> 8);    // MSB
      memcpy(&pkt[3], send_queue[0].buf, send_queue[0].len);
      client.write(pkt, 3 + len);
      send_queue_len--;
      for (int i = 0; i < send_queue_len; i++) {   // delete top item from queue
        send_queue[i] = send_queue[i + 1];
      }
    } else {

      // check if we are waiting for a frame header
      if (!hasReceivedFrameHeader()) {

        // make sure we have received enough bytes for a frame header
        // 3 bytes frame header = (1 byte frame type) + (2 bytes frame length as unsigned 16-bit little endian)
        int frame_header_length = 3;
        if (client.available() >= frame_header_length) {

          // read frame header
          client.readBytes(&received_frame_header.type, 1);
          client.readBytes((uint8_t*)&received_frame_header.length, 2);

        }

      }

      // check if we have received a frame header
      if (hasReceivedFrameHeader()) {

        // make sure we have received enough bytes for the required frame length
        int available = client.available();
        int frame_type = received_frame_header.type;
        int frame_length = received_frame_header.length;
        if (frame_length > available) {
          ETH_DEBUG_PRINTLN("Waiting for %d more bytes", frame_length - available);
          return 0;
        }

        // skip frames that are larger than MAX_FRAME_SIZE
        if (frame_length > MAX_FRAME_SIZE) {
          ETH_DEBUG_PRINTLN("Skipping frame: length=%d is larger than MAX_FRAME_SIZE=%d", frame_length, MAX_FRAME_SIZE);
          while (frame_length > 0) {
            uint8_t skip[1];
            int skipped = client.read(skip, 1);
            frame_length -= skipped;
          }
          resetReceivedFrameHeader();
          return 0;
        }

        // skip frames that are not expected type
        // '<' is 0x3c which indicates a frame sent from app to radio
        if (frame_type != '<') {
          ETH_DEBUG_PRINTLN("Skipping frame: type=0x%x is unexpected", frame_type);
          while (frame_length > 0) {
            uint8_t skip[1];
            int skipped = client.read(skip, 1);
            frame_length -= skipped;
          }
          resetReceivedFrameHeader();
          return 0;
        }

        // read frame data to provided buffer
        client.readBytes(dest, frame_length);

        // ready for next frame
        resetReceivedFrameHeader();
        return frame_length;

      }

    }
  }

  return 0;
}

bool SerialEthernetInterface::isConnected() const {
  return deviceConnected;
}
