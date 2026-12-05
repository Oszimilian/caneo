#!/usr/bin/env python3
"""caneo demo server: a fake caneo --grpc_server with two CAN channels (demo0, demo1) carrying the messages of
docs/demo/demo.dbc. Lets you try caneo (GUI / TUI, trace, graphs, flows, logging) without any CAN hardware, on
Linux and Windows.

    pip install grpcio grpcio-tools
    python scripts/demo_server.py                # listens on 127.0.0.1:50051
    caneo --config docs/demo/demo.yaml           # then press Start in the menu bar

--bus-errors makes demo1 go error passive / bus off now and then, to see how caneo shows bus errors.
Frames sent by caneo (Send window, flows) are echoed back like on a real bus.
"""

import argparse
import math
import pathlib
import queue
import struct
import sys
import tempfile
import threading
import time
from concurrent import futures

import grpc
from grpc_tools import protoc

ROOT  = pathlib.Path(__file__).resolve().parent.parent
PROTO = ROOT / "src" / "proto" / "can_stream.proto"


def load_stubs():
    """Generates the Python modules of can_stream.proto into a temporary directory and imports them."""
    out = pathlib.Path(tempfile.mkdtemp(prefix="caneo_demo_"))
    import grpc_tools
    include = pathlib.Path(grpc_tools.__file__).parent / "_proto"
    rc = protoc.main(["protoc", f"-I{PROTO.parent}", f"-I{include}", f"--python_out={out}",
                      f"--grpc_python_out={out}", str(PROTO)])
    if rc != 0:
        sys.exit(f"protoc failed for {PROTO}")
    sys.path.insert(0, str(out))
    import can_stream_pb2
    import can_stream_pb2_grpc
    return can_stream_pb2, can_stream_pb2_grpc


pb, pb_grpc = load_stubs()

CHANNELS = ["demo0", "demo1"]


def clamp(v, lo, hi):
    return max(lo, min(hi, v))


def i16(v):
    return struct.pack("<h", int(clamp(round(v), -32768, 32767)))


def u16(v):
    return struct.pack("<H", int(clamp(round(v), 0, 65535)))


def u8(v):
    return bytes([int(clamp(round(v), 0, 255))])


class Vehicle:
    """A car driving laps: smooth, plausible signals for the demo messages."""

    def __init__(self):
        self.t0 = time.monotonic()

    def frames(self, t):
        """(period_s, channel, id, payload) of every message at time t."""
        lap   = 2 * math.pi * t / 20.0
        speed = 60 + 40 * math.sin(lap) + 5 * math.sin(3.1 * lap)              # km/h
        steer = 90 * math.sin(2 * lap) + 15 * math.sin(7 * lap)                # deg
        yaw   = speed / 3.6 * math.radians(steer / 15) / 2.7 * 57.3 * 0.2      # deg/s
        lat   = speed / 3.6 * math.radians(yaw)
        acc   = 40 / 3.6 * math.cos(lap) * 2 * math.pi / 20
        thr   = clamp(30 + 60 * math.cos(lap), 0, 100)
        brk   = clamp(-40 * math.cos(lap) - 10, 0, 100)
        rpm   = speed * 95
        torque = 120 * math.cos(lap) + 30
        soc   = 80 - (t / 60.0) % 50
        current = torque * 0.9
        return [
            (0.010, "demo0", 0x100, u16(speed / 0.01) + i16(yaw / 0.01) + i16(lat / 0.001) + i16(acc / 0.001)),
            (0.010, "demo0", 0x120, i16(steer / 0.1) + i16(steer * 2 * math.pi / 10 / 0.1) + i16(steer / 40 / 0.01) + b"\0\0"),
            (0.020, "demo0", 0x400, u8(thr / 0.5) + u8(brk / 0.5) + u8(3) + b"\0"),
            (0.020, "demo1", 0x200, u16(rpm) + i16(torque / 0.1) + u8(65 + 10 * math.sin(lap / 3) + 40)
                                    + u8(50 + 5 * math.sin(lap / 2) + 40) + u8(2) + b"\0"),
            (0.100, "demo1", 0x300, u16((380 - current * 0.05) / 0.1) + i16(current / 0.1) + u8(soc / 0.5)
                                    + u8(35 + 3 * math.sin(lap / 5) + 40) + b"\0\0"),
        ]


class Server(pb_grpc.CanStreamServicer):
    def __init__(self, bus_errors):
        self.subscribers = []   # (queue, interface filter)
        self.lock = threading.Lock()
        self.bus = {c: (1, 0, 0) for c in CHANNELS}   # state, TEC, REC
        self.next_error = 0.0
        threading.Thread(target=self.produce, args=(bus_errors,), daemon=True).start()

    def push(self, frame):
        with self.lock:
            for q, flt in self.subscribers:
                if not flt or flt == frame.interface:
                    q.put(frame)

    def bus_event(self, channel, state, tec, rec, error=""):
        self.bus[channel] = (state, tec, rec)
        self.push(pb.RawCanFrame(interface=channel, can_id=0xFFFFFFFF, bus_event=True, bus_state=state,
                                 bus_error=error, tx_errors=tec, rx_errors=rec,
                                 timestamp_us=int(time.time() * 1e6)))

    def produce(self, bus_errors):
        car  = Vehicle()
        due  = {}
        start = time.monotonic()
        while True:
            now = time.monotonic()
            t   = now - start
            for period, ch, can_id, data in car.frames(t):
                if due.get(can_id, 0) <= now:
                    due[can_id] = max(due.get(can_id, now) + period, now - period)
                    self.push(pb.RawCanFrame(interface=ch, can_id=can_id, dlc=len(data), data=data,
                                             timestamp_us=int(time.time() * 1e6)))
            if bus_errors:
                self.inject_errors(t)
            time.sleep(0.002)

    def inject_errors(self, t):
        # every 40 s on demo1: 8 s of stuff errors (error warning -> passive), 2 s bus off, then recovery
        phase = t % 40
        now = time.monotonic()
        state, tec, rec = self.bus["demo1"]
        if 20 <= phase < 28:
            if now >= self.next_error:
                self.next_error = now + 0.2   # 5 error frames per second
                tec = min(254, tec + 8)
                self.bus_event("demo1", 3 if tec >= 128 else 2 if tec >= 96 else 1, tec, rec, "stuff error")
        elif 28 <= phase < 30 and state != 4:
            self.bus_event("demo1", 4, 255, rec, "bus off")
        elif phase >= 30 and state != 1:
            self.bus_event("demo1", 1, 0, 0)

    # ── RPCs ──
    def Subscribe(self, request, context):
        q = queue.Queue(maxsize=100000)
        entry = (q, request.interface)
        context.send_initial_metadata(())
        with self.lock:
            self.subscribers.append(entry)
        try:
            for ch, (state, tec, rec) in self.bus.items():
                if state != 1 and (not request.interface or request.interface == ch):
                    q.put(pb.RawCanFrame(interface=ch, can_id=0xFFFFFFFF, bus_event=True, bus_state=state,
                                         tx_errors=tec, rx_errors=rec))
            while context.is_active():
                try:
                    yield q.get(timeout=0.5)
                except queue.Empty:
                    pass
        finally:
            with self.lock:
                self.subscribers.remove(entry)

    def Send(self, request, context):
        echo = pb.RawCanFrame()
        echo.CopyFrom(request)
        echo.dlc = len(request.data)
        echo.timestamp_us = int(time.time() * 1e6)
        self.push(echo)   # like CAN_RAW_RECV_OWN_MSGS
        return pb.SendResult(ok=True)

    def ListInterfaces(self, request, context):
        return pb.InterfaceList(host="demo server", interfaces=[
            pb.InterfaceInfo(name=c, bitrate=500000, state="up") for c in CHANNELS])

    def ResetInterfaces(self, request, context):
        for c in request.interfaces or CHANNELS:
            if c in self.bus:
                self.bus_event(c, 0, 0, 0)   # state unknown = channel reset
                self.bus[c] = (1, 0, 0)
        return pb.ResetResult(ok=True)

    def StartLog(self, request, context):
        return pb.LogStatus(active=False)

    StopLog = StartLog
    GetLogStatus = StartLog


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--host", default="127.0.0.1", help="address to listen on (0.0.0.0 = all)")
    ap.add_argument("--port", type=int, default=50051)
    ap.add_argument("--bus-errors", action="store_true", help="simulate bus errors on demo1 every 40 s")
    args = ap.parse_args()

    server = grpc.server(futures.ThreadPoolExecutor(max_workers=16))
    pb_grpc.add_CanStreamServicer_to_server(Server(args.bus_errors), server)
    server.add_insecure_port(f"{args.host}:{args.port}")
    server.start()
    print(f"caneo demo server on {args.host}:{args.port} - channels {', '.join(CHANNELS)}"
          f"{' (with bus errors on demo1)' if args.bus_errors else ''}; Ctrl+C stops")
    try:
        server.wait_for_termination()
    except KeyboardInterrupt:
        server.stop(0)


if __name__ == "__main__":
    main()
