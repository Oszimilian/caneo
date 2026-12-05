# 3. Plots

[Getting started](../README.md) > CAN > Plots

Live plots live in the **Graphs** window of **CAN > Live**. Every graph is a tab; a graph can show any
number of signals on up to three Y axes.

![Graphs window with the demo graph "Driving"](../../images/live.png)

## Creating a graph

* **From the trace:** right-click a signal > choose a graph and the axis **Y1 / Y2 / Y3**, or
  **+ New Graph**. This is the quickest way.
* **+** next to the graph tabs adds an empty graph. Right-click a tab: **Rename...**, **Clear data**,
  **Delete graph**.
* Right-click a signal in the legend: **Clear data** or **Remove**.

## Controls

| Control | What it does |
|---|---|
| **Live / Paused** | Follow the newest data, or freeze the view. Dragging the plot pauses it. |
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
