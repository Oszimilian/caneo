# 6. XCP: measure and calibrate an ECU

[Getting started](../README.md) > CAN > XCP

caneo is an XCP master on CAN and CAN FD. It reads variables of an ECU (e.g. one with
[XCPlite](https://github.com/vectorgrp/XCPlite) or Simulink generated code), plots them live and writes
parameters. The variable names and types come from the **ELF** file of the ECU software (with DWARF debug
info) and/or an **A2L** file.

![XCP mode with an ELF loaded](../../images/xcp.png)

## 1. Add an XCP target

In **Settings > Channels**, add the block **XCP master** and connect it to the channel the ECU is on:

```
[ adapter ] --> [ Baudrate ] --> [ XCP master ]
```

| Field | Meaning |
|---|---|
| name | Name of the target (shown in the XCP toolbar) |
| tx_id / rx_id | CAN IDs: master -> ECU (CRO) and ECU -> master (DTO), e.g. `0x7E0` / `0x7E8` |
| addr_ext | Address extension (usually 0) |
| timeout_ms | Response timeout; after a timeout caneo sends SYNCH and retries |
| pad | Pad frames to 8 bytes (some ECUs need that) |
| BRS (CAN FD) | Bit rate switch: the data phase runs at the data bit rate (default on). Off = FD frames of up to 64 bytes entirely at the nominal bit rate |

CAN FD comes from the Baudrate block. XCP works on SocketCAN, PCAN, Vector and gRPC channels. Changes to
the XCP fields need no restart. The toolbar shows the controller state of the channel (error active / passive,
bus off, error counters, error frames - for gRPC channels those of the server, after **Start**); changes are
written to the log, and every connect logs what the controller really runs (`ip -details`: bit rates,
sample points, ISO / non-ISO FD, state).

## 2. Load the variables

Switch to **CAN > XCP**:

* **Load ELF...**: the variable tree shows all global and static variables with their types (structs,
  arrays, bit fields, enums). **Reload** after a new build.
* **Load A2L...**: measurements and characteristics with conversions (factor / offset, value tables), units
  and descriptions. If an ELF is loaded too, the addresses are taken from the ELF (a stale A2L address is
  reported).
* The filter above the tree finds variables by name (e.g. `ctrl.pid`).

## 3. Connect and measure

1. **Connect** (toolbar). caneo reads the ECU's settings (byte order, max. frame sizes, DAQ events).
2. **Right-click a variable** in the tree:
   * **Measure (poll)**: caneo reads it every *poll ms* (simple, works with every ECU).
   * **Measure every cycle (DAQ)** > event: the ECU sends the value itself in that event (e.g. its 10 ms
     task). Faster and exact in time; needs DAQ support in the ECU.
3. Drag a variable from the tree or the **Measured** list into a plot, or right-click > **Add to plot**. The plots
   work like the [live graphs](03-plots.md) (Live / Paused, window, Auto Y, Fit, + Plot).
4. With **Log** on, measured values are written into the running log as `xcp/<variable>`.

## 4. Calibrate

Right-click a variable > **Edit value...** opens a dialog: a number, a checkbox for bools, a list for enums,
hex for raw values. **Write** writes it into the ECU's RAM and reads it back. **Read value** reads the
current value once.

## 5. Firmware update

**Firmware...** in the toolbar (or XCP > Firmware update...) programs a new image through the ECU's XCP
bootloader:

```
CONNECT -> PROGRAM_START -> SET_MTA(start) -> PROGRAM_CLEAR(size) -> SET_MTA(start)
        -> PROGRAM(<= 62 bytes on CAN FD, 6 on classic CAN) ... -> PROGRAM(0) -> PROGRAM_RESET
```

1. Pick the image: `.bin` (raw), Intel HEX (`.hex`) or S-record (`.s19` / `.srec` / `.mot`). HEX and
   S-record files become one block from their lowest to their highest address (gaps = `0xFF`); the dialog
   shows the size, the address range and the CRC32.
2. **Start address** = the MTA of PROGRAM_CLEAR and PROGRAM (default 0: the bootloader counts from the start of
   its application area). **Erase size** empty = image size. The erase timeout (default 30 s) is restarted by
   every `EV_CMD_PENDING` of the ECU.
3. **Program...** -> **Program now**. The progress bar shows bytes and kB/s; **Cancel** stops after the current
   PROGRAM (the ECU then stays in the bootloader - program again). With **PROGRAM_RESET** checked the ECU
   starts the new firmware; caneo ends disconnected.

**CAN FD for flashing.** The XCP block has no FD switch of its own: it follows the **Baudrate** block of its
channel. Tick **CAN FD** there and set the data bit rate; the XCP block then shows "CAN FD + BRS" (or "no
BRS") under the channel name. A PROGRAM then carries MAX_CTO_PGM - 2 = 62 data bytes instead of 6.

The bit timing must match the ECU **exactly**: nominal and data bit rate, both sample points, ISO CAN FD.
Example TI AM263P4 (M_CAN, 80 MHz): nominal 1 Mbit/s @ 85 %, data 1 Mbit/s @ 81.25 % -> Baudrate block
1 Mbit/s, sample point 85, CAN FD, data 1 Mbit/s, data sample point 80 (the PCAN rounds to 80 %), non-ISO off.
A wrong data bit rate only shows up with BRS: frames without BRS (and classic ones) still work, frames with BRS
end in stuff / form errors, error passive and bus off on both sides. Switching **BRS** off in the XCP block is a
quick check (and a workaround when the fast data phase does not work).

**Start** applies the Baudrate block: `ip link set canX type can bitrate B sample-point S dbitrate D
dsample-point DS fd on fd-non-iso off` (down -> set -> up), only when `ip -details` shows a difference (bit rates,
FD mode, ISO / non-ISO, the sample points that are set). **gRPC channels too**: a Baudrate block behind a
gRPC SocketCAN block makes the server reconfigure its interface (ConfigureInterface; the Pi service may, it has
CAP_NET_ADMIN). Without a Baudrate block the server keeps its own setting (Pi: systemd-networkd,
`/etc/systemd/network/80-canN.network`). If the interface is brought up outside caneo, e.g. by
`caneo-can-up.sh`, configure the same there (`CAN_DBITRATE`, see the script header). A classic-only interface
makes the XCP connect fail with "is not in CAN FD mode (MTU 16)". `caneo_xcp_test --grpc host:50051 --iface can2
--tx 0x7E0 --rx 0x7E1 --fd [--no-brs] --elf x.elf` tests the connect from the command line.

**When it hangs.** The log (below the plots) shows every step: the channel and frame type, the PROGRAM_START
response (MAX_CTO_PGM, ...), the erase time, the PROGRAM frame size. A command without response is reported
with the packet (length, offset, bytes) and whether the CAN controller confirmed the transmission:
* "WAS sent on the bus and ACKed" - the frame is on the bus; the slave did not answer (look at the slave).
* "NOT sent ... wait in the TX queue" - no node ACKs the frame, or the adapter is error passive / bus off:
  `ip -details -statistics link show can0`, `candump -td -x can0,7E0:7FF,7E1:7FF` (`B` = frame with BRS).
* A failed CONNECT reports the channel's real setting ("channel: can2 on raspberrypi5: ISO CAN FD, 1 Mbit/s @
  85.0 %, data 5 Mbit/s @ 75.0 %, ... ERROR-PASSIVE (TEC 128, ...)") - compare it with the ECU.

Seed & key is not supported: an ECU that answers `ERR_ACCESS_LOCKED` must unlock PGM without it.
The image path and start address are saved under `xcp:` (`firmware`, `firmware_address`).

## Testing without an ECU

* `scripts/xcp_sim.py` is an XCP slave on a Linux `vcan` (DAQ, time stamps, `--fd`), see the script header.
  `--pgm out.bin` makes it a bootloader too: it writes what it was programmed with to `out.bin`
  (`--pgm-max-cto 64`, `--clear-s 6.2 --no-pending` and `--ignore-program` mimic other bootloaders / faults).
  `caneo_xcp_test --iface vcan0 [--fd] --flash image.bin` runs the firmware update from the command line.
* `caneo_xcp_test` (built with caneo) lists ELF / A2L contents: `caneo_xcp_test --a2l file.a2l --elf file.elf`.
* The test ELF `tests/data/xcp_target.elf` (from `tests/data/xcp_target.c`) has examples of all supported
  types.

The XCP settings (ELF, A2L, measured variables, plots) are saved in the config under `xcp:`.

Next: [DBC editor](07-dbc-editor.md)
