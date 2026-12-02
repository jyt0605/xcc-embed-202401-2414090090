import argparse
import json
import math
import threading
import time
from collections import deque
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import serial
from serial.tools import list_ports


STATIC = Path(__file__).resolve().parent / "static"
STALE_SECONDS = 7
SYNC_SECONDS = 3
PACKET_SIZE = 7
PROBE = b"\xff" * PACKET_SIZE


def parse_message(line):
    fields = line.split(",")
    try:
        if line == "Hello World":
            return ("boot",)
        if len(fields) == 5 and fields[0] == "ENV" and fields[4] == "OK":
            sequence, temperature, humidity = int(fields[1]), float(fields[2]), float(fields[3])
            if (0 <= sequence <= 0xFFFFFFFF and math.isfinite(temperature)
                    and -50 <= temperature <= 80 and 0 <= humidity <= 100):
                return ("env", sequence, temperature, humidity)
        if len(fields) == 3 and fields[:2] == ["ERR", "DHT11"]:
            code = int(fields[2])
            if 0 <= code <= 255:
                return ("error", code)
        if len(fields) == 2 and fields[0] == "ACK":
            count = int(fields[1])
            if 0 <= count <= 255:
                return ("ack", count)
        if len(fields) == 2 and fields[0] == "TIME" and fields[1] in ("OK", "INVALID"):
            return ("time", fields[1])
    except ValueError:
        pass
    return ()


class LineBuffer:
    def __init__(self):
        self.pending = bytearray()
        self.discard = False

    def feed(self, data):
        for byte in data:
            if byte == 10:
                if not self.discard:
                    yield self.pending.decode("ascii", errors="replace").rstrip("\r")
                self.pending.clear()
                self.discard = False
            elif not self.discard:
                if len(self.pending) == 128:
                    self.pending.clear()
                    self.discard = True
                else:
                    self.pending.append(byte)


class ClockSync:
    def __init__(self, deadline):
        self.deadline = deadline
        self.phase = "probe"
        self.acks = 0
        self.last_ack = None
        self.boundary = None
        self.sent_at = None

    def advance(self, event, device):
        if event[0] == "ack":
            count = event[1]
            if self.last_ack is not None and count != (self.last_ack + 1) % 256:
                raise ValueError("串口 ACK 计数不连续")
            self.last_ack = count
            self.acks += 1
        elif event[0] == "time":
            if self.phase == "date":
                if self.acks != PACKET_SIZE:
                    raise ValueError("校时包的应答边界不匹配")
                return event[1]
            if (event[1] != "INVALID" or self.boundary is not None
                    or not 1 <= self.acks <= PACKET_SIZE):
                raise ValueError("探测包的应答边界不匹配")
            if self.phase == "padding" and self.acks != PACKET_SIZE:
                raise ValueError("补齐字节的应答边界不匹配")
            self.boundary = self.acks

        if self.phase == "probe" and self.acks == PACKET_SIZE and self.boundary is not None:
            padding = self.boundary % PACKET_SIZE
            if padding:
                device.write(PROBE[:padding])
                self.phase, self.acks, self.boundary = "padding", PACKET_SIZE - padding, None
            else:
                self.send_date(device)
        elif self.phase == "padding" and self.boundary is not None:
            self.send_date(device)
        return None

    def send_date(self, device):
        now = datetime.now()
        if not 2000 <= now.year <= 2099:
            raise ValueError("电脑日期超出开发板支持的 2000–2099 年")
        payload = bytes((now.year - 2000, now.month, now.day, now.isoweekday(),
                         now.hour, now.minute, now.second))
        device.write(payload)
        self.sent_at = now.isoformat(sep=" ", timespec="seconds")
        self.phase, self.acks = "date", 0


class Station:
    def __init__(self, port, verbose=False):
        self.port = port
        self.verbose = verbose
        self.lock = threading.Lock()
        self.stop = threading.Event()
        self.connected = False
        self.connection_error = None
        self.sensor_status = "waiting"
        self.sensor_error = None
        self.received = None
        self.history = deque(maxlen=180)
        self.sync = {"status": "idle"}
        self.sync_deadline = None

    def snapshot(self):
        with self.lock:
            age = None if self.received is None else time.monotonic() - self.received
            return {
                "port": self.port,
                "connected": self.connected,
                "connection_error": self.connection_error,
                "stale": age is None or age > STALE_SECONDS,
                "age_seconds": None if age is None else int(age),
                "sensor_status": self.sensor_status,
                "sensor_error": self.sensor_error,
                "latest": self.history[-1] if self.history else None,
                "history": list(self.history),
                "sync": self.sync,
            }

    def queue_sync(self):
        with self.lock:
            if not self.connected:
                return 503, {"error": "串口未连接"}
            if self.sync_deadline is not None:
                return 409, {"error": "已有校时请求正在处理"}
            self.sync_deadline = time.monotonic() + SYNC_SECONDS
            self.sync = {"status": "pending"}
            return 202, self.sync

    def finish_sync(self, status, **details):
        with self.lock:
            self.sync = {"status": status, **details}
            self.sync_deadline = None

    def record(self, event):
        with self.lock:
            kind = event[0]
            latest = self.history[-1] if self.history else None
            reset = kind == "boot" or (kind == "env" and latest is not None
                                       and event[1] < latest["sequence"])
            if reset:
                self.sync = {"status": "idle"}
                self.sync_deadline = None
                self.sensor_status = "waiting"
                self.sensor_error = None
                # Keep the last real reading visible, but invalidate its freshness.
                self.received = None
            if kind == "env":
                _, sequence, temperature, humidity = event
                if not self.history or sequence != latest["sequence"] or self.received is None:
                    received = datetime.now().isoformat(timespec="seconds")
                    self.history.append({
                        "sequence": sequence, "temperature": temperature,
                        "humidity": humidity, "received_at": received,
                    })
                    self.received = time.monotonic()
                    self.sensor_status = "ok"
                    self.sensor_error = None
            elif kind == "error":
                self.sensor_status, self.sensor_error = "error", event[1]
            return reset

    def read_serial(self, device):
        lines = LineBuffer()
        transaction = None
        # Let responses already in flight drain before starting a new request.
        last_reply = time.monotonic()
        while not self.stop.is_set():
            for line in lines.feed(device.read(min(device.in_waiting or 1, 1024))):
                if self.verbose:
                    print(line, flush=True)
                event = parse_message(line)
                if not event:
                    continue
                if self.record(event):
                    transaction = None
                if event[0] not in ("ack", "time"):
                    continue
                last_reply = time.monotonic()
                if transaction is None or last_reply >= transaction.deadline:
                    continue
                try:
                    result = transaction.advance(event, device)
                except ValueError as error:
                    self.finish_sync("error", message=str(error))
                    transaction = None
                else:
                    if result == "OK":
                        self.finish_sync("ok", time=transaction.sent_at)
                        transaction = None
                    elif result == "INVALID":
                        self.finish_sync("error", message="开发板拒绝了日期时间")
                        transaction = None

            with self.lock:
                deadline = self.sync_deadline
            if deadline is None:
                continue
            now = time.monotonic()
            if now >= deadline:
                self.finish_sync("error", message="3 秒内未收到完整的开发板确认")
                transaction = None
            elif transaction is None and now - last_reply >= 0.15:
                transaction = ClockSync(deadline)
                device.write(PROBE)

    def run(self):
        while not self.stop.is_set():
            try:
                with serial.Serial(self.port, 115200, timeout=0.05, write_timeout=0.25) as device:
                    with self.lock:
                        self.connected = True
                        self.connection_error = None
                        self.sensor_status = "waiting"
                        self.sensor_error = None
                    print(f"{self.port}: 115200 8N1 connected", flush=True)
                    self.read_serial(device)
            except (OSError, serial.SerialException) as error:
                with self.lock:
                    self.connected = False
                    if self.connection_error != str(error):
                        print(f"{self.port}: {error}", flush=True)
                    self.connection_error = str(error)
                    if self.sync_deadline is not None:
                        self.sync = {"status": "error", "message": "校时期间串口断开"}
                        self.sync_deadline = None
                self.stop.wait(1)


class Handler(BaseHTTPRequestHandler):
    def respond(self, status, data, content_type):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        self.wfile.write(data)

    def json(self, status, data):
        self.respond(status, json.dumps(data, ensure_ascii=False).encode(), "application/json; charset=utf-8")

    def do_GET(self):
        if self.path == "/api/data":
            self.json(200, self.server.station.snapshot())
            return
        static = {
            "/": ("index.html", "text/html"),
            "/style.css": ("style.css", "text/css"),
            "/app.js": ("app.js", "text/javascript"),
        }.get(self.path)
        if static:
            file, content_type = static
            self.respond(200, (STATIC / file).read_bytes(), content_type + "; charset=utf-8")
        else:
            self.send_error(404)

    def do_POST(self):
        if self.path != "/api/sync":
            self.send_error(404)
            return
        origin = self.headers.get("Origin")
        if origin is not None and origin != "http://" + self.headers.get("Host", ""):
            self.json(403, {"error": "请在监测页面操作校时"})
            return
        status, data = self.server.station.queue_sync()
        self.json(status, data)

    def log_message(self, format, *args):
        pass


def main():
    parser = argparse.ArgumentParser(description="STM32 USART1 to local web")
    parser.add_argument("--list", action="store_true", help="list serial ports")
    parser.add_argument("--port", help="serial port, e.g. COM5")
    parser.add_argument("--host", default="0.0.0.0", help="HTTP bind address")
    parser.add_argument("--http-port", type=int, default=8765)
    parser.add_argument("--verbose", action="store_true", help="print UART lines")
    args = parser.parse_args()
    if args.list:
        for port in sorted(list_ports.comports()):
            print(f"{port.device}\t{port.description}")
        return
    if not args.port:
        parser.error("use --list to find the port, then pass --port COMx")

    station = Station(args.port, args.verbose)
    with ThreadingHTTPServer((args.host, args.http_port), Handler) as http:
        http.station = station
        worker = threading.Thread(target=station.run, daemon=True)
        worker.start()
        print(f"Local: http://127.0.0.1:{args.http_port}/   (bind {args.host})", flush=True)
        try:
            http.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            station.stop.set()
            worker.join()


if __name__ == "__main__":
    main()
