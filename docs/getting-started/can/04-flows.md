# 4. Flows (block diagrams)

[Getting started](../README.md) > CAN > Flows

A **flow** is a small block diagram, similar to Simulink, that runs live next to the bus. You can use it to
compute signals (e.g. distance from speed), watch limits, generate test signals and send messages.

![Flow "Distance" of the demo: speed -> km/h to m/s -> integrator -> scopes](../../images/flows.png)

## Creating a flow

1. In the **Flows** window (bottom left in Live) press **+ New** (or *Flows > New flow*). The flow opens in
   the **Flow Editor**.
2. **Right-click on the canvas** and add blocks. They are placed at the mouse position.
3. Connect output ports (right) to input ports (left). **Del** removes the selection.
4. Set **step ms** (the cycle time, e.g. `10`) and press **Apply**. **Apply** (re)starts the flow with your
   changes; until then you are editing a copy.
5. The live values are shown at the ports while the flow runs. **Run** starts and stops it.

In the **Flows** window: checkbox = run / stop, **x** = delete, right-click on the name = Open / Duplicate /
Delete. **Run all** / **Stop all** affect every flow.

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
