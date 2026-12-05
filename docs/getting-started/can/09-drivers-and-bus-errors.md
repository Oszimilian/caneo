# 9. Drivers and bus errors

[Getting started](../README.md) > CAN > Drivers and bus errors

## Drivers on Windows

caneo needs no installation itself, but PEAK and Vector adapters need the manufacturer's driver. caneo loads
it at runtime, so `caneo.exe` also starts without it; only the channels of that adapter are missing.

| Adapter | Install | caneo loads |
|---|---|---|
| PEAK PCAN (USB, PCIe, M.2, ...) | [PEAK device driver setup](https://www.peak-system.com/support/software-information/software/device-driver-setup/), with the component **PCAN-Basic API** | `PCANBasic.dll` |
| Vector (VN1610, VN1630, VN1640, ...) | Vector driver setup / [XL Driver Library](https://www.vector.com/int/en/products/products-a-z/libraries-drivers/xl-driver-library/) (free for Vector hardware, no CANoe license needed; already there with CANoe) | `vxlapi64.dll` |

If a driver is missing, caneo tells you and shows what to do:

* the **PCAN (PEAK)** / **Vector (XL)** block in Settings > Channels shows the installation steps, a button
  to the download page and **Check again** (after installing, no restart needed);
* after **Start**, a dialog **CAN driver** appears if a channel of the config needs a driver that is not
  installed;
* the **?** menu has *PEAK PCAN driver...* and *Vector driver...* to check at any time.

On **Linux** no extra driver is needed for PEAK (and most other adapters): they are SocketCAN devices in the
kernel (`peak_usb`, `peak_pciefd`). Vector has no Linux driver; use a Windows PC with
`caneo --headless --grpc_server`, see [Remote channels](08-remote.md).

## Bus errors

caneo shows CAN bus errors at the bottom of the trace of the channel. The channel's tab turns red.

![Trace of demo1 while the channel is error passive](../../images/bus-errors.png)

The bar shows:

* the **state** of the CAN controller: *ERROR WARNING* (an error counter ≥ 96), *ERROR PASSIVE* (≥ 128: the
  node may no longer send active error frames), *BUS OFF* (TEC > 255: the node is off the bus), or
  *Bus errors* while the state is fine but errors were seen;
* the number of **error frames**;
* the **last error** (e.g. *stuff error*, *form error*, *CRC error*, *no ACK*, *bus off*) and when it happened;
* the error counters **TEC** / **REC** (transmit / receive), when the adapter reports them.

The bar is red while the problem lasts and for 10 s after the last error, then grey. **Clear** resets the
counters. After *bus off*, **Reset HW** in the menu bar restarts the controller.

Typical causes: wrong bit rate, missing or wrong termination (120 Ω at both ends), only one node on the bus
(nobody acknowledges: *no ACK*), loose wiring, CAN High / Low swapped.

### What each adapter reports

| Channel | Source |
|---|---|
| SocketCAN (Linux) | Error frames of the kernel (state, counters, error type). Protocol errors (stuff, form, CRC, ...) only arrive with **berr-reporting**: `sudo ip link set can0 type can bitrate 500000 berr-reporting on` |
| PCAN (Windows) | Controller state (polled every 100 ms) and the adapter's error frames |
| Vector (Windows) | Chip state with TEC / REC (every 500 ms) and error frames / error events (CAN FD: with the error type) |
| gRPC (remote) | Whatever the server's adapter reports, forwarded by the server |

Headless mode prints bus errors to stderr (rate-limited). The terminal UI does not show them yet.

Back to [Getting started](../README.md)
