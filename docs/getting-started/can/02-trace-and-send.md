# 2. Trace and sending messages

[Getting started](../README.md) > CAN > Trace and send

Everything here happens in **CAN > Live**, after **Start** in the menu bar.

![Live view: trace (left), graphs (right), Send / Flows (bottom left)](../../images/live.png)

## Trace

* One **tab per channel**. A tab turns **red** while the channel has bus errors (see
  [Drivers and bus errors](09-drivers-and-bus-errors.md)).
* One row per CAN ID: ID, message name (from the DBC), DLC, **Δ (ms)** = time since the previous frame of that
  ID, and the decoded signals with units. Without a DBC you see the raw bytes.
* **Search** filters by ID, message, signal or unit (e.g. `0x200`, `Motor`, `rpm`).
* **Right-click a signal** to plot it: pick a graph and the axis (Y1 / Y2 / Y3), or **+ New Graph**.
  *Add guard...* puts a Lua watch on the signal (it becomes a flow, see [Flows](04-flows.md)).
* Frames you send yourself also appear in the trace (like `candump` with own messages).

The windows can be docked anywhere: drag a window by its title bar onto another window.
**View > Reset layout** brings the default layout back.

## Sending

The **Send** window lists the messages of the DBC of every channel (one tab per channel):

1. Click a message: the window **Edit: <message>** opens with all signals.
2. Set the physical values (drag or type; the limits come from the DBC).
3. **Send once** sends the frame now.
4. **Periodic as flow** creates a flow with a *CAN Out* block that sends the message every *N* ms with
   these values. Start, stop and change it in the **Flows** window. In the flow editor you can connect
   generators, sliders or Lua scripts to the signals instead of fixed values.

CAN FD: messages longer than 8 bytes are sent as FD frames with bit rate switch, if the channel is set
up as FD.

Next: [Plots](03-plots.md)
