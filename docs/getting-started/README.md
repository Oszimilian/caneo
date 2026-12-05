# Getting started with caneo

caneo is a CAN bus tool for Linux and Windows. It shows live traffic, decodes it with DBC files, plots
signals, sends messages, logs to MCAP / BLF, runs block diagrams ("flows"), talks XCP to ECUs and works
with UDP / protobuf on Ethernet. This guide takes you from the first start to the everyday workflows.

![caneo live view: trace and graphs](../images/live.png)

## 1. Get caneo

| System | How |
|---|---|
| Windows 10 / 11 | Download `caneo.exe` from the [GitHub releases](https://github.com/Oszimilian/caneo/releases). It is a single file, nothing has to be installed. |
| Linux | Build it, see [Building caneo](../building.md) (Docker build: `./docker-build.sh`). |
| Raspberry Pi 5 | Ready-made image with caneo as a gRPC server, see `plat/rpi5/README.md`. |

**CAN adapters**

| Adapter | Linux | Windows |
|---|---|---|
| PEAK PCAN (USB, PCIe, M.2, ...) | SocketCAN (`peak_usb`, in the kernel) | [PEAK device driver setup](https://www.peak-system.com/support/software-information/software/device-driver-setup/) with PCAN-Basic |
| Vector (VN16xx, ...) | Vector's Linux driver | [Vector driver package](https://www.vector.com/int/en/products/products-a-z/libraries-drivers/xl-driver-library/) (XL Driver Library) |
| Any other SocketCAN adapter, `vcan` | SocketCAN | - |
| A caneo on another machine | gRPC | gRPC |

On Windows caneo tells you when a driver is missing and links to the download, see
[Drivers and bus errors](can/09-drivers-and-bus-errors.md).

## 2. Try it without hardware

The demo server pretends to be a caneo on another machine with two CAN channels (`demo0`, `demo1`):

```bash
pip install grpcio grpcio-tools
python scripts/demo_server.py                 # add --bus-errors to see bus errors on demo1
caneo --config docs/demo/demo.yaml            # in a second terminal, from the repository root
```

Press **Start** in the menu bar: the trace fills up and the graphs "Driving" and "Powertrain" start
moving. The demo config also has a flow ("Distance") that integrates the vehicle speed.

## 3. The window at a glance

![Menu bar](../images/menubar.png)

* **Top row:** File / View / Flows menus, **?** (this help), the domain switch **CAN | ETH** in the middle,
  and on the right **Start / Stop** (opens / closes all channels), **Reset HW**, logging (**Start log...**,
  **View log**) and the connection state of remote channels.
* **Second row:** the modes of the domain.
  * CAN: **Live** (trace, graphs, send, flows) - **Debug** (offline log viewer) - **DBC** (DBC editor) -
    **XCP** (measure / calibrate an ECU) - **Settings** (appearance, config file, logging, channels)
  * ETH: **Live** - **PROTO** (.proto editor) - **Settings** (UDP / protobuf pipeline)

Everything you set up is stored in **one YAML file** (`caneo.yaml` by default, or the file given with
`--config`). *File > Save config* writes it; with `gui.autosave_s` it is saved automatically.
Without a config file caneo starts with "Select configuration" (recent files, Browse, Blank config).

## 4. Guides

### CAN

1. [Basic configuration: channels, bit rate, DBC](can/01-channels.md)
2. [Trace and sending messages](can/02-trace-and-send.md)
3. [Plots](can/03-plots.md)
4. [Flows (block diagrams)](can/04-flows.md)
5. [Logging and debugging recorded logs](can/05-logging-and-debug.md)
6. [XCP: measure and calibrate an ECU](can/06-xcp.md)
7. [Creating and editing DBC files](can/07-dbc-editor.md)
8. [Remote channels: caneo as a gRPC server (Raspberry Pi)](can/08-remote.md)
9. [Drivers and bus errors](can/09-drivers-and-bus-errors.md)

### Ethernet (UDP / protobuf)

* [ETH mode: receive, plot and send protobuf messages over UDP](eth/README.md)

### Without the GUI

* [Terminal UI, headless mode, Lua actions and guards](tui-and-headless.md)

## 5. Command line

| Command | What it does |
|---|---|
| `caneo` | GUI with `caneo.yaml` of the current directory |
| `caneo --config my.yaml` | GUI with another config |
| `caneo --tui` | Terminal UI (trace, send, actions, graphs) |
| `caneo --headless --log` | No UI, logs all channels (e.g. as a service) |
| `caneo --headless --grpc_server` | Shares the channels of this machine over gRPC (port 50051) |
| `caneo --headless pcan_usb1:file.dbc` | Quick look at one channel (name + optional DBC), printed to the terminal |
| `caneo --playback log.mcap` | Replays a recorded MCAP log |
| `caneo --helpshort` | All options |

More in [TUI and headless](tui-and-headless.md).
