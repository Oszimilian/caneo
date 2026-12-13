# 2. Trace and sending messages

[Getting started](../README.md) > CAN > Trace and send

Everything here happens in **CAN > Live**, after **Start** in the menu bar.

![Live view: trace (left), graphs / flows (right), Send (bottom left)](../../images/live.png)

## Trace

* One **tab per channel**. A tab turns **red** while the channel has bus errors (see
  [Drivers and bus errors](09-drivers-and-bus-errors.md)).
* One row per CAN ID: ID, message name (from the DBC), DLC, **Δ (ms)** = time since the previous frame of that
  ID, and the decoded signals with units. Without a DBC you see the raw bytes.
* **Search** filters by ID, message, signal or unit (e.g. `0x200`, `Motor`, `rpm`).
* The small **graph button** in front of each signal plots it: the Graphs window shows all graphs as tiles,
  click one (then choose the axis Y1 / Y2 / Y3) or the big **+** for a new graph. Once a signal is in a graph a
  second, blue **>** button appears: it opens that graph big (several graphs: you pick one), see [Plots](03-plots.md).
* **Right-click a signal**: the same graph menu, and *Add guard...* puts a Lua watch on the signal (it becomes a
  flow, see [Flows](04-flows.md)).
* Frames you send yourself also appear in the trace (like `candump` with own messages).

The windows can be docked anywhere: drag a window by its title bar onto another window.
**View > Reset layout** brings the default layout back.

## Sending

The **Send** window has one tab per channel. Each tab is a list: the first row is **Raw frame**, below it the
messages of the channel's DBC (none without a DBC). Clicking a row replaces the list with that editor; the
**home button** at the top right (or Esc) brings the list back.

**Raw frame** (any channel, no DBC needed): enter the ID in hex, tick **29-bit** for an extended ID (IDs above
`0x7FF` are always 29-bit), choose **CAN 2.0** (up to 8 bytes), **CAN FD** or **CAN FD + BRS** (up to 64
bytes; FD lengths between 8 and 64 are padded with `00` to the next valid length) and type the data bytes in hex
(`01 02 0A FF`). **Send** sends the frame once; the last frames sent are listed below and a click loads one back
into the editor. CAN FD needs a channel in FD mode (Baudrate block **FD**).

**DBC messages:**

1. Click a message: its signals replace the list.
2. Set the physical values (drag or type; the limits come from the DBC).
3. **Send once** sends the frame now.
4. **Periodic as flow** creates a flow with a *CAN Out* block that sends the message every *N* ms with
   these values. Start, stop and change it in the **Flows** tab. In the flow editor you can connect
   generators, sliders or Lua scripts to the signals instead of fixed values.

CAN FD: messages longer than 8 bytes are sent as FD frames with bit rate switch, if the channel is set
up as FD.

Next: [Plots](03-plots.md)
