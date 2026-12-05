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

CAN FD comes from the Baudrate block. XCP works on SocketCAN, PCAN, Vector and gRPC channels. Changes to
the XCP fields need no restart.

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

## Testing without an ECU

* `scripts/xcp_sim.py` is an XCP slave on a Linux `vcan` (DAQ, time stamps, `--fd`), see the script header.
* `caneo_xcp_test` (built with caneo) lists ELF / A2L contents: `caneo_xcp_test --a2l file.a2l --elf file.elf`.
* The test ELF `tests/data/xcp_target.elf` (from `tests/data/xcp_target.c`) has examples of all supported
  types.

The XCP settings (ELF, A2L, measured variables, plots) are saved in the config under `xcp:`.

Next: [DBC editor](07-dbc-editor.md)
