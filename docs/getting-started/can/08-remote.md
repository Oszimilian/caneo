# 8. Remote channels: caneo as a gRPC server

[Getting started](../README.md) > CAN > Remote channels

A caneo can share its CAN channels over the network. Another caneo (Linux or Windows) then uses them like
local channels: trace, graphs, sending, flows, logging and XCP all work.

Typical setups:

* A **Raspberry Pi 5** with a PCAN-M.2 card in the car or on the test bench (ready image: `plat/rpi5/`),
  your laptop connects over Ethernet / WLAN.
* A **Windows PC with a Vector interface** (there is no Vector driver for Linux), a Linux PC uses its channels.
* The **demo server** (`scripts/demo_server.py`) behaves the same way, see
  [Getting started](../README.md#2-try-it-without-hardware).

## Server

```bash
caneo --headless --grpc_server              # port 50051; --grpc_port=N for another one
```

The server opens its channels from its own config and streams every frame to the connected clients. It also
reports **bus errors** (state, error counters) of its channels to them. `--grpc_server` can be combined with
the GUI or `--tui` to watch the bus on the server too.

## Client

1. **Settings > General > Remote (gRPC)**: switch it on (on Windows it is on by default).
2. **Settings > Channels**: add the block **gRPC SocketCAN**, enter the address `host:port` and press
   **Query**. The block lists the server's channels with bit rate and state.
3. Tick the channels. An optional **prefix** renames them locally (e.g. `pi_` -> `pi_can0`), useful when local
   and remote channels have the same names.
4. Connect them to **Decode / Live / Log** as usual. Without a Baudrate block the server keeps its own bit
   timing; with one, **Start** makes the server reconfigure that interface (bit rate, FD, data bit rate,
   sample points; only if it differs). The block lists what each channel really runs (`ip -details`).
   Changing the Baudrate block of a remote channel needs **no restart**: the next **Start** sends it, and
   while the channels run, **Apply on server** (above the canvas) sends it right away. The status line shows
   what the server set. The server does not store it: after a reboot it uses its own setting again.
5. Save, **Start**. The menu bar shows the connection (green = connected); caneo reconnects by itself when
   the server restarts.

Frames you send go to the server, which puts them on the real bus. **Reset HW** resets the server's
controllers too.

The old way, `caneo --grpc_client=host:port`, still works and makes all channels of the config remote.

Next: [Drivers and bus errors](09-drivers-and-bus-errors.md)
