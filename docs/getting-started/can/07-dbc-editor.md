# 7. Creating and editing DBC files

[Getting started](../README.md) > CAN > DBC editor

**CAN > DBC** is a full DBC editor: nodes, messages, signals, value tables, and a network view of who sends
what to whom.

![DBC editor: message DriverInput with its bit layout and the signal Gear with its value table](../../images/dbc-editor.png)

## Opening or starting a file

* **New** starts an empty DBC, **Import...** opens one, **History** lists the recently used files.
* **Save** / **Save as...** write the DBC. Unknown lines (e.g. `BA_` attributes of other tools) are kept.
* **Tables** / **Network** switch between the two views.

## Tables view

**Left:** the message list (filter, **+** / **-**, **sort** by ID) and the node list (**+** / **-**).

**Right, for the selected message:**

1. **Message:** name, ID (hex), **Extended** (29-bit ID), size in bytes (**-** / **+**), sender node, comment.
2. **Bit layout:** one row per byte, bit 7 ... 0. Every signal has its own colour; click a signal to select it.
   **Red** cells are overlapping signals.
3. **Signals:** table with start bit, size, byte order, type, factor, offset, unit and number of values.
   **+** / **-** add / remove, **copy** duplicates, **up** / **down** reorder.
4. **Signal editor** (below the table):
   * name, size, start bit (**-** / **+** move the signal)
   * byte order **Intel (little)** / **Motorola (big)**, type signed / unsigned / float
   * factor, offset, min, max (**Auto range** computes min / max from size and scaling), unit, comment
   * multiplexing (multiplexer / multiplexed by value)
   * **Receivers:** tick the nodes that read the signal
   * **Value table:** names for raw values (e.g. 0 = P, 1 = R, 2 = N, 3 = D); **+**, **sort**, **clear**

Problems (duplicate IDs or names, overlapping or out-of-range signals) are reported in the toolbar.
Right-click a node in the node list to delete it.

## Network view

![Network view of the demo DBC: nodes and the messages between them](../../images/dbc-network.png)

* **Boxes** are nodes, **arrows** are messages from the sender to the receivers.
* Move boxes by dragging, resize them at the corner. **Fit** shows everything.
* **Drag from the border of one box onto another box** to create a new message between the two (or to add the
  receiver to an existing message).
* **Double-click a box** to see its incoming and outgoing messages, and to assign messages that have no sender
  yet.

The box positions are saved next to the DBC as `<name>.dbc.net`.

## Using the DBC

Choose the file in the **Decode (DBC)** block of a channel ([Channels](01-channels.md)). Restart the channels
(*Stop* / *Start*) after editing to decode with the new version. In **Debug** mode BLF logs can be decoded
again with the new DBC at any time.

Next: [Remote channels](08-remote.md)
