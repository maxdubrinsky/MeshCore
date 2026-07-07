# RAK4631 PoE mast node — Ethernet management + PoE stability

Adds LAN network-management to a RAK4631 (nRF52840) WisBlock node running MeshCore
**companion_radio** firmware on a RAK13800 (W5100S Ethernet) + RAK19018 (Silvertel Ag9905MT) PoE
stack, and documents the PoE fix (which is **hardware**, not firmware).

## What this branch delivers

1. **W5100S Ethernet companion transport** (the feature) —
   `src/helpers/nrf52/SerialEthernetInterface.{h,cpp}`, env **`RAK_4631_companion_radio_eth`**.
   Serves the MeshCore companion protocol over TCP at a static **10.0.0.50:5000**. Verified on
   PoE-only hardware (ping 0% loss + APP_START -> SELF_INFO over TCP).

2. **`WB_IO2` / 3V3_S rail assert** (`RAK4631Board.cpp`, gated `WISBLOCK_3V3_S_ON`) — powers the
   W5100S. Prerequisite for #1. **NOT a PoE fix** (see below).

## PoE stability is a HARDWARE fix — not firmware

The node red-blink / whine-cycles on strict 802.3at PSEs (UniFi USW-24-PoE, original USW-Flex) and
runs on lenient ones (USW Flex 2.5G). Root cause: **Maintain-Power-Signature (MPS) minimum-load**.

**Firmware cannot clear it.** The node is a ~0.4 W constant-power load behind the Ag9905MT step-
down; line_current = node_power / (eff x ~52 V), so a light node pulls only ~10 mA on the line —
right on the strict-PSE MPS knee — regardless of what the MCU/PHY do. We tried and REMOVED forcing
the W5100S to 10BASE-T, LDO mode, and early transport init: all knife-edge, none reliable. It is
voltage-ratio physics, not init timing.

**The fix: a bleeder resistor across the Ag9905MT 5 V output -> GND.**
- **~28 Ohm, >=2 W** (any ~27–33 Ohm power resistor). Draws ~180 mA / ~0.9 W on the 5 V rail ->
  adds **~17 mA to the ~52 V PoE line**, a constant floor present in EVERY power state (incl.
  bootloader). Stand it off the PCB, away from the LiPo (runs ~0.9 W hot).
- Solder across **RAK19018 J3: pin 1 (+5 V) -> pin 2 (GND)** — the spare 5 V-out header; leave the
  J5/J6 stack headers alone. Meter ~5.0 V there first.
- **Validated on the USW-24-PoE:** 0.85 W (whine / hiccup) -> **1.75 W stable, no whine, node up**
  with the bleeder in; pulling it brings the whine back.
- Alternatives: a lenient PSE (Flex 2.5G), or a 48 V passive injector (Ag9905 Vin 36–57 V, no MPS
  logic). NOT ~47 Ohm (~12 mA line — sits on the knee).

## Ethernet transport — maintainer gotchas (all handled in code)
- **Dedicated SPI**: the W5100S binds its own `SPIClass(NRF_SPIM2, ...)` on the WisBlock IO-slot
  pins — the radio repoints the *global* SPI to the LoRa pins, so sharing it gives hw=0.
- **Static IP via per-octet `-D ETH_IP1..4`** — a quoted `"10,0,0,50"` reaches IPAddress as a
  string and parses to 0.0.0.0.
- **SHAR/SIPR self-heal**: the W5100S sometimes fails to latch MAC/IP right after reset (comes up
  hw=1/link=1 but MAC=00:.., ip=0.0.0.0). The heartbeat re-writes them whenever localIP()==0.0.0.0.
- `Ethernet.init(spi, cs)` is the only defined overload; `Ethernet.maintain()` intentionally OFF
  (server lacks DHCP option 58 -> renew-every-call zeroes the source IP).

## Build / flash
`pio run -e RAK_4631_companion_radio_eth` (PlatformIO). Flash via UF2 (double-tap reset, drag the
`.uf2`) or `-t upload`. Board enumerates at `/dev/cu.usbmodem101`.

## Upstreaming
origin = `maxdubrinsky/MeshCore` (fork), upstream = `meshcore-dev/MeshCore`. The Ethernet
transport + `WB_IO2` assert are upstreamable and help any PoE RAK13800 user. The bleeder is a
deployment note, not code.

## Variant: full repeater with Ethernet CLI (`RAK_4631_repeater_eth`)

For a node that should be a *true* mesh **repeater** (advertises `ADV_TYPE_REPEATER`, hop caps,
loop detection, admin CLI) while still being **managed over IP**, use the `RAK_4631_repeater_eth`
env. It builds `examples/simple_repeater` plus `src/helpers/nrf52/EthernetCLIServer.{h,cpp}`, which
exposes the repeater's native **text CLI over a TCP socket** (the same `set`/`get`/`advert`/...
commands as the USB console), reusing the verified W5100S bring-up (dedicated SPI, static IP,
SHAR/SIPR self-heal).

- **Manage it:** `nc 10.0.0.50 5000` (or telnet). It prompts for the admin password (default
  `password` from `-D ADMIN_PASSWORD`; change it with the `password <new>` CLI command), then run
  any repeater CLI command. Disable the login with `-D ETH_CLI_NO_LOGIN` on a trusted LAN.
- **Why a CLI console, not the app:** the MeshCore phone/desktop app speaks the *companion binary*
  protocol; repeaters speak text CLI. This exposes that CLI over IP -- full repeater management,
  just not the app GUI.
- **Trade-off vs `companion_radio_eth`:** the repeater build has no companion protocol, so the app
  can't attach to it as a radio. Pick per node role: `companion_radio_eth` = personal radio managed
  by the app over IP; `repeater_eth` = backbone repeater managed by CLI over IP.
- **Caveat:** commands that print directly to `Serial` (some diagnostics) are not mirrored over TCP;
  the standard `set`/`get`/`advert`/`reboot`/`password`/`ver` reply-buffer commands are.
- **Security:** plaintext LAN console (no TLS), same trust model as the USB serial console -- keep
  the node on a trusted network.
