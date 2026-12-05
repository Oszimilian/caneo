# caneo

This Repo is manly build by AI!

**A CAN bus tool for Linux and Windows:** live trace with DBC decoding, plots, sending, block-diagram flows,
MCAP / BLF logging with an offline viewer, XCP measurement and calibration, a DBC editor, remote channels over
gRPC, and UDP / protobuf for Ethernet. One file to run, one YAML file for the whole setup.

![caneo live view: trace, graphs and flows](docs/images/live.png)

## Get started

| | |
|---|---|
| **[Getting started](docs/getting-started/README.md)** | First start, the window at a glance, try it without hardware |
| **[CAN guide](docs/getting-started/can/README.md)** | Channels and DBC, trace and send, plots, flows, logging and debugging, XCP, DBC editor, remote channels, drivers and bus errors |
| **[ETH guide](docs/getting-started/eth/README.md)** | Receive, plot, process and send protobuf messages over UDP |
| **[TUI and headless](docs/getting-started/tui-and-headless.md)** | Terminal UI, service mode, command line, Lua actions and guards |
| **[Building](docs/building.md)** | Linux (Docker or native) and Windows (MSVC) |
| **[Architecture](docs/architecture.md)** | Design notes for developers |

The **?** menu in caneo links to these pages.

## Try it in two minutes

No CAN hardware needed: the demo server simulates a car on two channels.

```bash
pip install grpcio grpcio-tools
python scripts/demo_server.py --bus-errors     # terminal 1
caneo --config docs/demo/demo.yaml             # terminal 2, from the repository root; then press Start
```

## Features

<table>
<tr>
<td width="50%"><img src="docs/images/flows.png" alt="Flow editor"><br><b>Flows</b>: block diagrams that run live next
to the bus: compute signals, Lua scripts, generators, sliders, send messages. <a href="docs/getting-started/can/04-flows.md">More</a></td>
<td width="50%"><img src="docs/images/debug.png" alt="Debug mode"><br><b>Debug</b>: open MCAP / BLF logs, stacked plots with
cursors, XY plots, FFT, CSV export, flows on recorded data. <a href="docs/getting-started/can/05-logging-and-debug.md">More</a></td>
</tr>
<tr>
<td><img src="docs/images/dbc-editor.png" alt="DBC editor"><br><b>DBC editor</b>: messages, bit layout, signals, value
tables, and a network view of nodes and messages. <a href="docs/getting-started/can/07-dbc-editor.md">More</a></td>
<td><img src="docs/images/xcp.png" alt="XCP"><br><b>XCP on CAN / CAN FD</b>: variables from ELF (DWARF) and A2L, polling
and DAQ, live plots, write parameters. <a href="docs/getting-started/can/06-xcp.md">More</a></td>
</tr>
<tr>
<td><img src="docs/images/channels.png" alt="Channel setup"><br><b>Channel setup</b> as a graph: adapter, bit rate
(CAN FD), DBC, live view, log. <a href="docs/getting-started/can/01-channels.md">More</a></td>
<td><img src="docs/images/bus-errors.png" alt="Bus errors"><br><b>Bus errors</b>: controller state, error frames,
TEC / REC at the bottom of the trace. <a href="docs/getting-started/can/09-drivers-and-bus-errors.md">More</a></td>
</tr>
</table>

## Supported hardware

| | Linux | Windows |
|---|---|---|
| PEAK PCAN (USB, PCIe, M.2, ...) | SocketCAN (in the kernel) | PCAN-Basic ([PEAK driver setup](https://www.peak-system.com/support/software-information/software/device-driver-setup/)) |
| Vector (VN16xx, ...) | through a Windows PC over gRPC | XL Driver Library ([Vector driver](https://www.vector.com/int/en/products/products-a-z/libraries-drivers/xl-driver-library/)) |
| Other SocketCAN adapters, `vcan` | yes | - |
| A caneo on another machine (e.g. Raspberry Pi 5, `plat/rpi5/`) | gRPC | gRPC |

On Windows caneo shows what to install when a driver is missing.

## Build

```bash
./docker-build.sh                 # Linux: build/caneo (Docker, nothing else needed)
./docker-build.sh --arch arm64    # build-arm64/caneo via QEMU
```

Windows (Visual Studio 2022, CMake, Conan 2) gives a single `caneo.exe` without runtime dependencies. All
details: [docs/building.md](docs/building.md).

## Configuration

Everything (channels, graphs, flows, XCP, ETH, GUI settings, history) lives in one YAML file: `caneo.yaml`
in the current directory or `--config file.yaml`. Set things up in the GUI and use *File > Save config*. See
[`docs/demo/demo.yaml`](docs/demo/demo.yaml) for a complete example.
