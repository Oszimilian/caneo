# 3. Plots

[Getting started](../README.md) > CAN > Plots

Live plots live in the **Graphs** window of **CAN > Live**. Its start page shows all graphs as tiles, four per
row, each listing its signals (with their line colour) above a small live preview of the current time window
(every Y axis scaled to its own data; "paused" when the graph is frozen); the last tile is a big **+** for a new graph. **Click a tile** to show that graph
big with all controls; the **home button** at the top right goes back to the tiles. A graph can show any number of
signals on up to three Y axes.

![Graphs window with the demo graph "Driving"](../../images/live.png)

## Creating a graph

* **From the trace:** press the small graph button in front of a signal. The Graphs window shows the tiles with
  a blue bar: click a tile and choose the axis **Y1 / Y2 / Y3**, or click the big **+** to make a new tile graph
  with the signal. **Cancel** or Esc ends it.
* A signal that is already plotted gets a second, blue **>** button in the trace: it opens its graph big (if the
  signal is in several graphs, you choose one).
* Right-click a signal in the trace: the same choice as a menu (graph > axis, **+ New Graph**).
* The big **+** tile alone adds an empty graph. Right-click a tile (or the name in the big view):
  **Rename...**, **Clear data**, **Delete graph**.
* Right-click a signal in the legend: **Clear data** or **Remove**.

## Controls

| Control | What it does |
|---|---|
| **Live / Paused** | Follow the newest data, or freeze the view. Dragging the plot pauses it. |
| Right-drag | Zoom rectangle, as in Debug: a narrow rectangle zooms Y only, a flat one X only. Pauses the graph. |
| **Ctrl+Z** / Backspace | Undo the last zoom rectangle (over the plot). |
| Middle click | Plot menu of ImPlot. |
| **Space** | Zoom out to everything recorded so far (stays paused; Ctrl+Z goes back). |
| **SVG** | Saves the graph as shown (visible time range and Y axes) as an SVG picture, e.g. for a report, and shows it in the **SVG Viewer**. |

**SVG Viewer:** a floating window that shows exported pictures (and other simple SVG files): **File > Open SVG...**,
the list of the pictures shown in this session, mouse wheel = zoom, drag = pan, **Fit** / Space / double-click = whole
picture. It reloads the file when it changes.
| Window (e.g. `20 s`) | Visible time span; the mouse wheel over the plot changes it too. |
| **Auto Y** | Scale the Y axes to the visible data. Zooming the Y axis switches it off. |
| **Fit** | Show everything recorded so far. |
| **Default** (or double-click) | Back to the live view with the default window. |
| **Clear** | Forget the recorded data. |
| Hover | Shows the values of all signals at the cursor time. |

The graphs are part of the config (`graphs:`) and come back after a restart:

```yaml
graphs:
  - name: Driving
    window_s: 20
    auto_y: true
    signals:
      - {interface: demo0, msg: VehicleDynamics, signal: VehicleSpeed}
      - {interface: demo0, msg: Steering, signal: SteeringAngle, y_axis: 1}   # 0 = Y1, 1 = Y2, 2 = Y3
```

## Plotting computed values

Anything a [flow](04-flows.md) computes can be plotted: give the flow a **Scope** block and press
**Plot...** on it. Scopes are also written to the log.

## Plotting recorded data

For logs use **Debug** mode, see [Logging and debugging](05-logging-and-debug.md). It has stacked plots,
cursors, XY plots and an FFT.

Next: [Flows](04-flows.md)
