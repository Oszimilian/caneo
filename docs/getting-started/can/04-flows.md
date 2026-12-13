# 4. Flows (block diagrams)

[Getting started](../README.md) > CAN > Flows

A **flow** is a small block diagram, similar to Simulink, that runs live next to the bus. You can use it to
compute signals (e.g. distance from speed), watch limits, generate test signals and send messages.

![Flow "Distance" of the demo: speed -> km/h to m/s -> integrator -> scopes](../../images/flows.png)

## Creating a flow

1. Open the **Flows** tab (right in Live, next to **Graphs**) and click the big **+** (or *Flows > New flow*).
   The editor of the new flow replaces the tiles.
2. **Right-click on the canvas** and add blocks. They are placed at the mouse position.
3. Connect output ports (right) to input ports (left). **Del** removes the selection.
4. Set **step ms** (the cycle time, e.g. `10`) and press **Apply**. **Apply** (re)starts the flow with your
   changes; until then you are editing a copy.
5. The live values are shown at the ports while the flow runs. **Run** starts and stops it.

The **Flows** tab shows all flows as tiles (up to four per row, depending on the window width): name, state
(running / stopped / error) and a small picture of the diagram (blocks in their colours with their links,
blue while the flow runs); the **play / stop button** at the top right of a tile runs or
stops the flow. The last tile is a big **+** for a new flow. **Click a tile**
to edit that flow: the editor replaces the tiles in the same tab; the **home button** at the top right of the
editor brings the tiles back (so does **Delete**). Right-click a tile: **Open**, **Run / Stop**, **Duplicate**, **Delete**. **Run all** / **Stop all**
affect every flow. A new flow that is not applied yet keeps its own tile until you apply it.

## Blocks

| Block | Purpose |
|---|---|
| **CAN In** | Received signals: choose channel, message and **Signals (n)...**; one output per signal |
| **CAN Out** | Sends a message every `period_ms` (0 = once on start). One input per signal; unconnected signals use the fixed values in the block. **Send now** sends at once |
| **Scope** | Records its input as series `flow/<flow>/<scope>`: **Plot...** puts it into a graph; also logged |
| **Const**, **Slider**, **Button** | Constant, a value you change live (no Apply needed), 1 for one step when clicked |
| **Generator** | sin, pulse, ramp, sawtooth, triangle, noise, const |
| **Gain**, **Add**, **Multiply**, **Diff**, **Sin**, **Cos** | Arithmetic |
| **1/s** | Integrator (start value = `offset`) |
| **Compare**, **Switch**, **RS Flip-Flop** | Logic: compare two values, choose a or b, latch a condition |
| **MovAvg**, **FFT** | Moving average, spectrum |
| **Lua** | Your own code, see below |
| **Lua: Position** | Ready-made: vx, vy, yaw rate -> X, Y, heading |

Blocks run in the order of their connections. A loop reads the value of the previous step.
Both of the following work as in the [channel editor](01-channels.md): a blue preview while dragging, done when
you release the mouse.
**Insert into a connection:** drag an unconnected block onto a connection (it turns blue, "release to insert
here") and release: the block is wired in between.
**Docking (snap):** drag a block so that one of its ports comes close to a matching port of another block
(output to a free input, "release to connect"): release and the link is made, the block lines up next to the other.
**Copy / paste:** select blocks, **Ctrl+C**, then **Ctrl+V** pastes them at the mouse with the links between
them (names get a number, e.g. `scope 2`). The clipboard stays when you open another flow.

## Lua blocks

A Lua block calls `step(...)` every cycle with its inputs (named in the block) and the time `t`:

```lua
-- inputs: speed, limit   outputs: too_fast, margin
function step(speed, limit, t)
    return { too_fast = speed > limit, margin = limit - speed }   -- booleans become 1 / 0
end
```

* Return a number (one output) or a table by output name or position.
* `send(msg, {SIG = value, ...})` / `send_raw(id, {bytes})` send CAN frames, `print(...)` writes to the
  block's log, `init()` is called once.
* A runtime error stops the block and shows the message.

## Example: a guard

*Trace > right-click a signal > Add guard...* creates a flow **CAN In -> Lua -> Scope** that checks the
signal on every step. Change the Lua `step` to your limit and plot the output, or connect it to a
**CAN Out** block to react on the bus.

## Offline flows

In **Debug** mode flows run on a recorded log instead of the live bus, see
[Logging and debugging](05-logging-and-debug.md#flows-on-a-log).

Next: [Logging and debugging](05-logging-and-debug.md)
