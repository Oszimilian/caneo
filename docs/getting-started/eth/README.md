# ETH guide: UDP messages with protobuf

[Getting started](../README.md) > ETH

The ETH domain (switch **CAN | ETH** in the middle of the menu bar) receives, shows, plots, logs and sends
**UDP datagrams that carry protobuf messages**, e.g. from a PC simulation, a camera / localisation system or a
controller on an embedded Linux board. The `.proto` file is read at runtime: no code generation and no
rebuild.

The modes of the ETH domain: **Live** (messages, graphs, flows), **PROTO** (.proto editor) and **Settings**
(the UDP / protobuf pipeline).

## 1. The .proto file

Any proto2 / proto3 file works (imports relative to the file). Example (`tests/data/eth_test.proto`):

```proto
syntax = "proto3";
package caneo.test;

enum Mode { MODE_UNSPECIFIED = 0; MODE_AUTO = 1; MODE_MANUAL = 2; }

message Wheel   { double speed = 1; bool slip = 2; }
message Pose    { double x = 1; double y = 2; float yaw = 3; Mode mode = 4; repeated Wheel wheels = 5; }
message Command { double x = 1; Mode mode = 2; }
```

**PROTO** mode is an editor for such files: the *Structure* tab edits messages, fields and enums in tables,
the *Text* tab is the plain file (comments are kept). Every change is compiled, errors are listed below.

## 2. The pipeline (ETH > Settings)

Right-click the canvas to add blocks, drag from an output to an input to connect them:

```
[ UDP In ] --> [ Decode (protobuf) ] --> [ Live view ]
                                    \--> [ Flows ] --> [ Encode (protobuf) ] --> [ UDP Out ]
```

| Block | Settings |
|---|---|
| **UDP In** | bind address (`0.0.0.0` = all interfaces) and port |
| **Decode (protobuf)** | the `.proto` file. The block name is the **stream name** in the views |
| **Live view** | shows the stream in ETH > Live (messages + graphs) and logs it |
| **Flows** | passes the stream to the live flows; lists them with on / off |
| **Encode (protobuf)** | the `.proto` file of the messages to send. The block name is the **output name** |
| **UDP Out** | destination host and port |

**Apply** restarts a running pipeline with the changes. The pipeline runs after **Start** in the menu bar
(together with the CAN channels) and stops with **Stop**.

A UDP datagram does not say which message type it carries. caneo tries every message type of the file and
shows the datagram under each type that parses cleanly. If several types fit, it shows up under several;
pick the one you mean.

The same as YAML:

```yaml
eth:
  pipeline:
    nodes:
      - {id: 1, type: udp_in, x: 0, y: 0, host: 0.0.0.0, port: 5005}
      - {id: 2, type: proto_decode, name: pose, x: 250, y: 0, proto: eth_test.proto}
      - {id: 3, type: live, x: 500, y: -100}
      - {id: 4, type: process, x: 500, y: 50}
      - {id: 5, type: proto_encode, name: cmd, x: 750, y: 50, proto: eth_test.proto}
      - {id: 6, type: udp_out, x: 1000, y: 50, host: 127.0.0.1, port: 6006}
    links: [[1, 0, 2, 0], [2, 0, 3, 0], [2, 0, 4, 0], [4, 0, 5, 0], [5, 0, 6, 0]]
```

(complete example: `tests/data/eth.yaml`)

## 3. ETH > Live

* **ETH Messages**: one row per stream and message type with count, size, Δ (time between messages) and the
  fields. Nested fields are named like `wheels[0].speed`, map entries `gains[kp]`; enums are numbers,
  strings are not plotted. Search box on top.
* **Right-click a field** to plot it, **double-click** puts it into the first graph.
* **ETH Graphs** work like the CAN graphs ([Plots](../can/03-plots.md)).
* While a log runs, every field is written to the MCAP as `eth/<stream>/<message>/<field>` with the receive
  time.

## 4. Processing and sending: flows

ETH uses the same flows as CAN ([Flows](../can/04-flows.md)), with two other blocks in the right-click menu:

* **UDP In**: choose `<message> [stream]` from a list of all decoded types, then the fields. One output per
  field.
* **UDP Out**: choose `<message> [output]` of an Encode block, then the fields to set. Unconnected fields keep
  the values in the block. `period_ms` sends periodically (0 = once on start), **Send now** sends at once.

Example: *UDP In (Pose.x)* -> *Gain* -> *UDP Out (Command.x)* with a *Slider* on `Command.mode` turns every
received pose into a command, live adjustable.

## Testing

Send a test datagram with Python (needs `pip install protobuf` and the generated module), or run the test
program `caneo_eth_test tests/data/eth_test.proto`, which does a UDP round trip.

Back to [Getting started](../README.md)
