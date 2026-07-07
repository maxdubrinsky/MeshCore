# MeshCore — local working notes

Clone for adding **Ethernet network management** to a RAK4631 MeshCore node, plus documenting the
**PoE stability** fix. Full brief: **[HANDOFF.md](HANDOFF.md)**.

## TL;DR
- **Feature:** W5100S Ethernet companion transport — env `RAK_4631_companion_radio_eth`, serves the
  companion protocol at `10.0.0.50:5000`. Code: `src/helpers/nrf52/SerialEthernetInterface.{h,cpp}`.
- **`WB_IO2` assert** (`RAK4631Board.cpp`, `WISBLOCK_3V3_S_ON`) powers the W5100S. Prerequisite,
  NOT a PoE fix.
- **PoE stability is HARDWARE, not firmware:** a ~28 Ohm >=2 W bleeder across the RAK19018/Ag9905MT
  5 V output (J3 pin 1 -> pin 2). Firmware can't clear the 802.3at MPS floor (voltage-ratio
  physics). Validated on a UniFi USW-24-PoE. See HANDOFF.md.

## Build
`pio run -e RAK_4631_companion_radio_eth` (or `-e RAK_4631_repeater`). Flash via UF2 or `-t upload`.
Board at `/dev/cu.usbmodem101`.

## Repo
origin = `maxdubrinsky/MeshCore` (fork), upstream = `meshcore-dev/MeshCore`.
`.claude/settings.json` sets `worktree.bgIsolation: none` (local working config; do not commit).
