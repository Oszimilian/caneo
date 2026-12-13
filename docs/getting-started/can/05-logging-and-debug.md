# 5. Logging and debugging recorded logs

[Getting started](../README.md) > CAN > Logging and debugging

## Recording

1. Make sure the channels you want are connected to a **Log** block in Settings > Channels
   ([Channels](01-channels.md)). The block chooses **MCAP**, **BLF** or both.
2. Press **Start log...** in the menu bar. The file name is pre-filled with the log directory and a time stamp;
   Enter starts it. The red **REC** timer runs while recording.
3. **Stop log** ends it. **View log** opens the last log in the viewer of *Settings > Logging* (e.g.
   PlotJuggler; the button is then called *PlotJuggler*). Or look at it in caneo's own Debug mode (below).

`caneo --log` starts the channels and the log right away (also headless, e.g. as a service).

### MCAP or BLF

| | MCAP | BLF (Vector Binary Logging Format) |
|---|---|---|
| Content | decoded signals, flow scopes, XCP values, optional raw frames and update rate | raw CAN / CAN FD frames |
| Size | larger | very small (about 1/3 to 1/10) |
| Open with | caneo Debug, PlotJuggler, Foxglove | caneo Debug, CANalyzer / CANoe, asammdf, python-can |
| DBC | applied while recording | applied when you open it, so a newer DBC also works on old logs |

A good setup for long recordings: BLF as the complete archive plus a thinned-out MCAP for plots.

### Log options (Settings > Logging, config `logging:`)

```yaml
logging:
  format: mcap            # mcap | blf | both (follows the Log blocks of the pipeline)
  raw: true               # <iface>/<msg>/raw: original bytes (needed for --playback of an MCAP)
  update_ratio: false     # <iface>/<msg>/update_ratio: time since the previous frame
  min_interval_ms: 0      # log each CAN ID at most every N ms (0 = every frame)
  flush_s: 10             # write to disk every N s: a crash loses at most the last N s
```

`raw`, `update_ratio` and `min_interval_ms` only affect MCAP. Every MCAP message costs its payload plus 16 bytes
of index, so a busy bus (~4000 frames/s) with everything on gives about 1.2 GB/h. `raw: false` and
`update_ratio: false` bring that down to about a third, `min_interval_ms: 10` (max. 100 Hz per ID) to a few
percent.

## Debug mode: looking at a log

Switch to **CAN > Debug**. It is an offline viewer for MCAP and BLF files.

![Debug mode with a recorded demo log](../../images/debug.png)

1. **Open log...** (or *Debug > Open log...*). The log is loaded in the background.
2. The sidebar shows the channels and a **signal tree** (filter field on top). For a BLF, choose a DBC per
   channel; you can change it later and the log is decoded again.
3. **Double-click** a signal, or **drag** it into a plot.
4. **+ Plot** adds a plot below (all plots share the time axis), **- Plot** removes one, **x** in the corner
   closes a plot. More tabs with **+** next to *Plot 1*.

| Control | What it does |
|---|---|
| Mouse wheel / right-drag | Zoom (a narrow rectangle = Y only, a flat one = X only) |
| Hover | Cursor line in all plots and the values of all signals |
| **Cursors X / Cursors Y** | Two measuring cursors with the difference |
| **Auto-Y**, **Stairs** | Scale Y to the visible range, draw steps instead of lines |
| **Default**, **Undo** | Reset the view, undo the last zoom (also **Ctrl+Z** / Backspace) |
| **SVG** | Saves the plots of the tab as shown (stacked, same time range) as an SVG picture |
| **Spectrum** | FFT of the visible range |
| **Export CSV** | Writes the visible signals as a table |
| Legend right-click | Remove a signal |
| **New XY plot** | Drop two signals: the first is X, the second Y (e.g. a driven track) |

**History:** caneo remembers the last logs with their plots. *History* in the sidebar (or *Debug > History*)
reopens one with all tabs.

### Flows on a log

The sidebar has a **Flows** list (**+ New**). These flows run on the loaded log instead of the live bus:
*CAN In* reads the log signals, every **Scope** becomes a new signal `flow/<flow>/<scope>` in the tree. They
are computed again on every change, so you can develop a computation on a recording and then copy it to a live
flow. Blocks: the same as live ([Flows](04-flows.md)); *CAN Out* is ignored, *CSV Out* exports a table.

## Replay

`caneo --playback log.mcap --tui` (or a `.blf`) replays a log in the terminal UI as if it came from the bus,
with the original timing (tab **Playback**, key `p`). Without `--tui` the frames are printed.

Next: [XCP](06-xcp.md)
