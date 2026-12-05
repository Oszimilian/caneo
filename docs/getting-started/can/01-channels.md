# 1. Basic configuration: channels, bit rate, DBC

[Getting started](../README.md) > CAN > Channels

All channels are set up graphically in **Settings > Channels**. A channel is a small chain of blocks:

```
[ adapter ] --> [ Baudrate ] --> [ Decode (DBC) ] --> [ Live view ]
                                                  \-> [ Log (MCAP / BLF) ]
```

![Settings > Channels with the demo configuration](../../images/channels.png)

## Step by step

1. Open **Settings** (second menu row) and the tab **Channels**.
2. **Right-click on the empty canvas** to add a block where the mouse is. The menu has three groups:

   | Group | Blocks |
   |---|---|
   | Inputs | **Hardware SocketCAN** (Linux: USB / PCI adapters), **Virtual SocketCAN** (Linux `vcan`), **PCAN (PEAK)** and **Vector (XL)** (Windows), **gRPC SocketCAN** (channels of another caneo, see [Remote channels](08-remote.md)) |
   | Processing | **Baudrate**, **Decode (DBC)**, **XCP master** |
   | Outputs | **Live view** (trace + graphs), **Log (MCAP)**, **Log (BLF)** |

3. Adapter blocks have **one output per channel**. Tick the channels you want, e.g. `can0`, `pcan_usb1` or
   `vn1630_571234_ch1`.
4. **Connect** by dragging from an output port (right) to an input port (left). Select a block or link and
   press **Del** to remove it.
5. **Baudrate:** the bit rate in bit/s (e.g. `500000`). Tick **FD** for CAN FD and set the data bit rate
   (e.g. `2000000`). On Linux, `virtual` makes the channel a `vcan`.
6. **Decode (DBC):** choose the DBC file with the folder button. Without Decode, the trace shows raw bytes.
7. Connect **Decode -> Live view** to see the channel in the trace and graphs, and **Decode -> Log** to record it.
   A channel that is connected to nothing is ignored.
8. **File > Save config** (or *Save & Restart* in the banner). Channel changes take effect after a restart.
9. Press **Start** in the menu bar. On Linux caneo first sets the bit rate and brings the interface up. It asks
   for the password once (pkexec / sudo), and only if something has to change.

**Navigation in the canvas** (the same in every block editor of caneo): mouse wheel = zoom, right-drag or
middle-drag = pan, **Space** or **Fit** = show everything.

## The resulting config

Everything lands in the YAML file, for example:

```yaml
pipeline:
  nodes:
    - {id: 1, type: hw_socketcan, x: 20, y: 60, channels: [can0]}
    - {id: 2, type: baudrate, x: 300, y: 60, baudrate: 500000}
    - {id: 3, type: decode, x: 560, y: 60, dbc: /path/to/vehicle.dbc}
    - {id: 4, type: live, x: 860, y: 20}
    - {id: 5, type: log, x: 860, y: 160, format: mcap}
  links:
    - [1, 0, 2, 0]      # [from block, from port, to block, to port]
    - [2, 0, 3, 0]
    - [3, 0, 4, 0]
    - [3, 0, 5, 0]
```

The flat list `interfaces:` is written next to it for older caneo versions and the TUI.

## Tips

* **Testing on Linux without hardware:** a *Virtual SocketCAN* block, or *Baudrate = virtual*, creates `vcan`
  interfaces. Send frames with `cansend vcan0 123#DEADBEEF` or `cangen vcan0` (package `can-utils`).
* **Reset HW** in the menu bar restarts the CAN controllers (e.g. after *bus off*) without closing caneo.
* On Windows a PCAN / Vector block shows **installation steps** if the driver is missing, see
  [Drivers and bus errors](09-drivers-and-bus-errors.md).

Next: [Trace and sending messages](02-trace-and-send.md)
