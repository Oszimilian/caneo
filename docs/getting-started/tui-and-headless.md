# Terminal UI, headless mode and scripting

[Getting started](README.md) > TUI and headless

Besides the GUI, caneo runs in a terminal (`--tui`) or without any UI (`--headless`), e.g. over SSH, on a
Raspberry Pi or as a systemd service. Both use the same config file as the GUI.

## Modes

| Command | What it does |
|---|---|
| `caneo --tui` | Terminal UI: trace, send, actions, guards, graphs, logging |
| `caneo --headless` | Prints decoded frames |
| `caneo --headless --log` | Logs all channels (service mode, see `caneo.service`) |
| `caneo --headless --grpc_server` | Shares the channels over gRPC ([Remote channels](can/08-remote.md)) |
| `caneo --grpc_client=host:port --tui` | Uses all channels of a remote caneo |
| `caneo vcan0:file.dbc can1` | Channels on the command line (name + optional DBC) instead of a config |
| `caneo --playback log.mcap --tui` | Replays an MCAP or BLF log |
| `caneo --model script.lua ...` | Runs `run()` of a Lua script on every frame, outputs in the tab **Model** |
| `--config file.yaml`, `--log`, `--debug`, `--grpc_port N` | Config file, log at start, raw frames, server port |

TUI and headless set up the channels (bit rate, `vcan`) at start; the GUI only does that on **Start**.

## TUI keys

Everything can also be done with the mouse: click tabs, rows and `[buttons]`, scroll with the wheel. The tab
labels show their key, e.g. `Trace [t]`.

| Key | Function |
|---|---|
| `t` / `s` / `a` / `g` / `v` / `m` / `p` | Trace / Send / Actions / Guards / Graphs / Model / Playback tab |
| `←` `→` `↑` `↓` `Enter` | Navigate; `→` opens details (signals of an action, Lua output, guard log) |
| `Enter` in Trace | Into the signals of the selected frame; `Enter` on a signal toggles it in the current graph |
| `Space` | Pause / resume an action, enable / disable a guard, pause / resume the graph |
| `+` | Guards: add the guard's outputs to the current graph. Graphs: zoom in (`-` zooms out) |
| Graphs: `n` / `y` / `c` / `Del` | New graph / auto-Y / clear / remove the selected signal |
| `l` | Start a log (asks for the file) / stop it |
| `o` | Open the current or last log in `log_viewer` (or a detected PlotJuggler) |
| `f` | Search in the trace |
| `q` / `Esc` | Quit |

**Send tab:** choose a message, `→` into its signals, `→` edits a value. Below the signals:
`[ Single Action ]` sends once, `[ Periodic Action ]` asks for a period in ms.

## Actions and guards (TUI / headless)

In the TUI and headless mode, periodic sending and signal monitoring are done with **actions** and **guards**
from the config. (The GUI turns them into [flows](can/04-flows.md) when it loads the config.)

```yaml
interfaces:
  can0:
    dbc: vehicle.dbc
    baudrate: 500000
    actions:
      - {type: periodic, msg: SS_STATE, period_ms: 10, signals: {SS_RUN: 1}, paused: true}
      - {type: sin, msg: SS_TARGET, signal: SS_TARGET_LWS, amplitude: 2000, offset: 6000, sin_period_ms: 2000, period_ms: 1}
      - {type: lua, script: scripts/steering_sweep.lua, period_ms: 10}
guards:
  - {name: lws_check, interface: can0, msg: SS_TARGET, signal: SS_TARGET_LWS, script: scripts/lws_guard.lua, enabled: true}
```

**Lua action:** `tick(t)` is called every `period_ms`:

```lua
function tick(t)
    send("SS_TARGET", { SS_TARGET_LWS = 6000 + 2000 * math.sin(2 * math.pi * t / 4) })
end
```

| Function | Description |
|---|---|
| `send(msg, {SIG = value, ...} [, iface])` | Encode via DBC and send; signals not listed keep their last value |
| `send_raw(id, {b0, b1, ...} [, iface])` | Send raw bytes |
| `get_signal(iface, msg, signal)` | Last received value (0 if none) |
| `print(...)` | Write to the action's log |
| `init()` | Optional, called once after loading |

**Guard:** `check(value, t)` is called for every received frame of the message; the return value (number,
bool or table `{name = value}`) becomes the guard's outputs, shown in the Guards tab, plottable and logged as
`guard/<guard>/<output>`:

```lua
local limit = 7500
function check(value, t)
    return { too_high = value > limit, margin = limit - value }
end
```

A runtime error pauses the action / disables the guard and shows the message. See `scripts/`.

## Virtual CAN on Linux

```bash
sudo modprobe vcan
sudo ip link add dev vcan0 type vcan && sudo ip link set up vcan0
caneo --tui vcan0:my.dbc
cansend vcan0 123#DEADBEEF      # can-utils; cangen vcan0 sends random frames
```

Or let caneo do it: `virtual: true` in the config, or a *Virtual SocketCAN* block in the GUI.
