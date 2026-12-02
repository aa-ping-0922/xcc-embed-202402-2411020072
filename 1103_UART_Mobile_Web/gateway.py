"""Read STM32 telemetry and serve the local dashboard."""
import argparse
from collections import deque
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from ipaddress import IPv4Address
import json
import logging
from pathlib import Path
import re
import threading
import time
from urllib.parse import urlsplit

WEB = Path(__file__).resolve().parent / "web"
MAX_HISTORY = 180
STALE_SECONDS = 7.0
REPLY_SECONDS = 1.5
ERRORS = {"TIMEOUT", "PULSE", "CHECKSUM", "DATA", "TIMER"}
LOG = logging.getLogger("gateway")
STATIC = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/style.css": ("style.css", "text/css; charset=utf-8"),
    "/app.js": ("app.js", "text/javascript; charset=utf-8"),
}


def local_now():
    return datetime.now().astimezone()


def timestamp(now):
    return now.isoformat(timespec="milliseconds")


def pack_clock(now):
    if not 2000 <= now.year <= 2099:
        raise ValueError("电脑年份超出 2000–2099")
    return bytes((now.year - 2000, now.month, now.day, now.isoweekday(),
                  now.hour, now.minute, now.second))


def number(text, lower, upper):
    if not re.fullmatch(r"-?[0-9]{1,10}", text):
        raise ValueError("invalid number")
    value = int(text)
    if not lower <= value <= upper:
        raise ValueError("number outside range")
    return value


def parse_frame(line):
    kind, *parts = line.decode("ascii").split(",")
    if kind == "ENV" and len(parts) == 3:
        seq, temp, humidity = parts
        return kind, number(seq, 0, 2**32 - 1), number(temp, -2559, 2559), number(humidity, 0, 1000)
    if kind == "ERR" and len(parts) == 2 and parts[1] in ERRORS:
        return kind, number(parts[0], 0, 2**32 - 1), parts[1]
    if kind == "ACK" and len(parts) == 2:
        return kind, number(parts[0], 0, 255), number(parts[1], 0, 6)
    if kind == "TIME" and len(parts) in (2, 3):
        ack = number(parts[0], 0, 255)
        if parts[1:] == ["INVALID"]:
            return kind, ack, "INVALID", None
        if len(parts) == 3 and parts[1] == "OK" and re.fullmatch(r"[0-9A-F]{14}", parts[2]):
            return kind, ack, "OK", bytes.fromhex(parts[2])
    raise ValueError("unknown frame or invalid fields")


class LineReader:
    def __init__(self):
        self.buffer = bytearray()
        self.discard = False

    def feed(self, chunk):
        for byte in chunk:
            if byte == 10:
                if self.buffer and not self.discard:
                    yield bytes(self.buffer).rstrip(b"\r")
                self.buffer.clear()
                self.discard = False
            elif not self.discard:
                if len(self.buffer) < 63:
                    self.buffer.append(byte)
                else:
                    self.buffer.clear()
                    self.discard = True


class Cache:
    def __init__(self, port, monotonic=time.monotonic, wall=local_now):
        self.port = port
        self.monotonic = monotonic
        self.wall = wall
        self.lock = threading.Lock()
        self.connected = False
        self.connected_at = None
        self.history = deque(maxlen=MAX_HISTORY)
        self.last_valid_at = None
        self.sensor = "waiting"
        self.error = None
        self.sequence = None
        self.sync = None
        self.next_id = 0

    def connection(self, connected):
        with self.lock:
            self.connected = connected
            self.connected_at = self.monotonic() if connected else None
            self.sensor = "waiting"
            self.error = None
            if not connected and self.sync and self.sync["state"] in {"queued", "running"}:
                self.sync.update(state="failed", detail="串口已断开，请重新连接后校时")

    def record(self, msg):
        with self.lock:
            self.sequence = msg[1]
            if msg[0] == "ENV":
                self.last_valid_at = self.monotonic()
                self.history.append(dict(sequence=msg[1], temperature=msg[2] / 10,
                                         humidity=msg[3] / 10, received_at=timestamp(self.wall())))
                self.sensor, self.error = "ok", None
            else:
                self.sensor, self.error = "error", msg[2]

    def request_sync(self):
        with self.lock:
            if not self.connected:
                return 503, {"detail": "串口未连接"}
            if self.sync and self.sync["state"] in {"queued", "running"}:
                return 409, {"detail": "已有校时正在处理", "id": self.sync["id"]}
            self.next_id += 1
            self.sync = dict(id=self.next_id, state="queued", detail="已排队，等待开发板确认")
            return 202, dict(self.sync)

    def take_sync(self):
        with self.lock:
            if self.sync and self.sync["state"] == "queued":
                self.sync.update(state="running", detail="正在与开发板通信")
                return self.sync["id"]
        return None

    def finish_sync(self, request_id, state, detail, **fields):
        with self.lock:
            if self.sync and self.sync["id"] == request_id and self.sync["state"] == "running":
                self.sync.update(state=state, detail=detail, **fields)

    def snapshot(self):
        with self.lock:
            now = self.monotonic()
            age = None if self.last_valid_at is None else now - self.last_valid_at
            age_reference = self.last_valid_at if age is not None else self.connected_at
            return dict(port=self.port, connected=self.connected, sensor=self.sensor,
                        error=self.error, sequence=self.sequence, age_seconds=age,
                        stale=age_reference is not None and now - age_reference > STALE_SECONDS,
                        latest=self.history[-1] if self.history else None,
                        history=list(self.history), history_limit=MAX_HISTORY,
                        sync=dict(self.sync) if self.sync else None)


class ClockSync:
    def __init__(self, cache, request_id, send):
        self.cache = cache
        self.id = request_id
        self.send = send
        self.phase = "probe"
        self.ack = None
        self.position = None
        self.probes = 0
        self.formal_count = 0
        self.payload = None
        self.sent_at = None
        self.deadline = 0.0
        self.done = False

    def write(self, data):
        if self.send(data) != len(data):
            raise OSError("incomplete serial write")
        self.deadline = self.cache.monotonic() + REPLY_SECONDS

    def probe(self):
        self.probes += 1
        self.write(b"\xff")

    def finish(self, state, detail, **extra):
        self.done = True
        self.cache.finish_sync(self.id, state, detail, **extra)
        LOG.info("sync id=%s state=%s detail=%s", self.id, state, detail)

    def tick(self):
        if not self.done and self.cache.monotonic() >= self.deadline:
            self.finish("timeout", "等待开发板回复超时，请检查固件和串口")

    def frame(self, msg):
        self.tick()
        if self.done:
            return
        if msg[0] == "ACK":
            _, ack, pos = msg
            if self.ack is not None and ((self.ack + 1) % 256 != ack or (self.position + 1) % 7 != pos):
                self.finish("failed", "ACK 计数或组包位置不连续")
                return
            self.ack, self.position = ack, pos
            if self.phase == "probe" and pos != 0:
                if self.probes < 7:
                    self.probe()
                else:
                    self.finish("failed", "无法确认七字节边界")
            elif self.phase == "formal":
                self.formal_count += 1
                if self.formal_count > 7 or pos != self.formal_count % 7:
                    self.finish("failed", "正式校时应答数量或位置不符")
        elif msg[0] == "TIME":
            _, ack, result, echo = msg
            if self.ack is None or self.ack != ack or self.position != 0:
                self.finish("failed", "TIME 与对应 ACK 不匹配")
                return
            if self.phase == "probe":
                if result != "INVALID":
                    self.finish("failed", "探测没有得到预期的 TIME INVALID")
                    return
                self.sent_at = self.cache.wall()
                try:
                    self.payload = pack_clock(self.sent_at)
                except ValueError as exc:
                    self.finish("failed", str(exc))
                    return
                self.phase = "formal"
                LOG.info("sync id=%s probe_bytes=%s invalid_ack=%s tx=%s", self.id, self.probes, ack,
                         self.payload.hex(" ").upper())
                self.write(self.payload)
            elif self.formal_count != 7:
                self.finish("failed", "正式校时没有收到完整的七个 ACK")
            elif result == "INVALID":
                self.finish("rejected", "开发板拒绝了正式校时包")
            elif echo != self.payload:
                self.finish("failed", "开发板确认的时间与本次发送值不符")
            else:
                self.finish("ok", "开发板已确认校时成功", applied_at=timestamp(self.sent_at), ack=ack)


def read_serial(cache, stop, open_port):
    last_error = None
    last_log_at = 0.0
    while not stop.is_set():
        try:
            with open_port() as port:
                # Discard backlog from earlier sessions. Position is rediscovered with probe ACKs.
                port.reset_input_buffer()
                reader = LineReader()
                sync = None
                cache.connection(True)
                last_error = None
                LOG.info("opened %s at 115200 8N1", cache.port)
                while not stop.is_set():
                    chunk = port.read(min(port.in_waiting or 1, 512))
                    for line in reader.feed(chunk):
                        try:
                            msg = parse_frame(line)
                        except ValueError:
                            LOG.debug("ignored invalid serial frame: %r", line)
                            continue
                        LOG.debug("RX %s", line.decode("ascii"))
                        if msg[0] in {"ENV", "ERR"}:
                            cache.record(msg)
                        elif sync and not sync.done:
                            sync.frame(msg)
                    if sync and not sync.done:
                        sync.tick()
                    if sync is None or sync.done:
                        request = cache.take_sync()
                        if request is not None:
                            sync = ClockSync(cache, request, port.write)
                            sync.probe()
        except OSError as exc:
            error = str(exc)
            now = time.monotonic()
            if error != last_error or now - last_log_at >= 15.0:
                LOG.info("serial unavailable: %s", exc)
                last_error, last_log_at = error, now
        finally:
            cache.connection(False)
        stop.wait(1.0)


class DashboardHandler(BaseHTTPRequestHandler):
    def send_bytes(self, status, payload, content_type):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Security-Policy", "default-src 'self'; object-src 'none'; frame-ancestors 'none'")
        self.end_headers()
        self.wfile.write(payload)

    def send_json(self, status, body):
        self.send_bytes(status, json.dumps(body, ensure_ascii=False).encode(), "application/json; charset=utf-8")

    def do_GET(self):
        route = urlsplit(self.path).path
        if route == "/api/data":
            self.send_json(200, self.server.cache.snapshot())
        elif route in STATIC:
            name, content_type = STATIC[route]
            self.send_bytes(200, (WEB / name).read_bytes(), content_type)
        else:
            self.send_json(404, {"detail": "路径不存在"})

    def do_POST(self):
        if urlsplit(self.path).path != "/api/sync":
            self.send_json(404, {"detail": "路径不存在"})
            return
        # A browser on a different origin cannot make this request without CORS permission.
        host = self.headers.get("Host", "")
        origin = self.headers.get("Origin")
        if self.headers.get("X-Env-Station") != "sync" or (origin and origin != "http://" + host):
            self.send_json(403, {"detail": "请从本站页面发起校时"})
            return
        status, body = self.server.cache.request_sync()
        self.send_json(status, body)

    def log_message(self, fmt, *args):
        LOG.debug("http %s", fmt % args)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serial", default="COM7", help="USB serial port (default COM7)")
    parser.add_argument("--bind", type=IPv4Address, default="127.0.0.1", help="HTTP listen IPv4")
    parser.add_argument("--port", type=int, default=8765, help="HTTP port (default 8765)")
    parser.add_argument("--verbose", action="store_true", help="log complete serial frames")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("--port must be in 1–65535")
    try:
        import serial
    except ImportError:
        parser.exit(2, "Run with pyserial: uv run --with pyserial python gateway.py\n")
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(asctime)s %(levelname)s %(message)s")
    cache = Cache(args.serial)
    stop = threading.Event()
    try:
        with ThreadingHTTPServer((str(args.bind), args.port), DashboardHandler) as server:
            server.cache = cache
            worker = threading.Thread(target=read_serial, args=(cache, stop, lambda: serial.Serial(
                args.serial, 115200, bytesize=serial.EIGHTBITS, parity=serial.PARITY_NONE,
                stopbits=serial.STOPBITS_ONE, timeout=0.12, write_timeout=0.6,
                xonxoff=False, rtscts=False, dsrdtr=False)), daemon=True)
            worker.start()
            LOG.info("HTTP listening on %s:%s", args.bind, args.port)
            try:
                server.serve_forever()
            except KeyboardInterrupt:
                pass
            finally:
                stop.set()
                worker.join(timeout=2)
    except OSError as exc:
        parser.exit(1, f"HTTP startup failed: {exc}\n")


if __name__ == "__main__":
    main()
