from collections import deque
from datetime import datetime, timezone, timedelta
from http.client import HTTPConnection
from http.server import ThreadingHTTPServer
import json
from threading import Event, Thread
import time
import unittest

from gateway import Cache, ClockSync, DashboardHandler, LineReader, parse_frame, read_serial


class GatewayTests(unittest.TestCase):
    def setUp(self):
        self.now = 0.0
        self.wall = datetime(2026, 12, 1, 9, 41, 33, tzinfo=timezone(timedelta(hours=8)))
        self.cache = Cache("TEST", monotonic=lambda: self.now, wall=lambda: self.wall)
        self.cache.connection(True)

    def test_concatenated_fragmented_and_overlong_lines(self):
        reader = LineReader()
        self.assertEqual(list(reader.feed(b"ENV,1,20")), [])
        lines = list(reader.feed(b"8,630\r\nACK,255,0\nTIME,255,INVALID\nERR,2,TIMEOUT\n"))
        self.assertEqual([parse_frame(line) for line in lines], [
            ("ENV", 1, 208, 630), ("ACK", 255, 0), ("TIME", 255, "INVALID", None), ("ERR", 2, "TIMEOUT")])
        self.assertEqual(list(reader.feed(b"x" * 300 + b"\nENV,3,208,630\n")), [b"ENV,3,208,630"])
        for bad in (b"ENV,1,16,1001", b"ACK,256,1", b"ACK,12,7", b"TIME,1,OK,ABC", b"\xff"):
            with self.assertRaises(ValueError):
                parse_frame(bad)

    def test_error_staleness_disconnect_and_bounded_history(self):
        self.now = 7
        self.assertFalse(self.cache.snapshot()["stale"])
        self.now += 0.01
        self.assertTrue(self.cache.snapshot()["stale"])
        for seq in range(1, 182):
            self.cache.record(("ENV", seq, 208, 630))
        live = self.cache.snapshot()
        self.assertEqual(len(live["history"]), 180)
        self.assertEqual(live["history"][0]["sequence"], 2)
        self.assertEqual(live["latest"]["sequence"], 181)
        self.now += 7.01
        self.cache.record(("ERR", 182, "CHECKSUM"))
        error = self.cache.snapshot()
        self.assertEqual(error["sensor"], "error")
        self.assertEqual(error["latest"], live["latest"])
        self.assertTrue(error["stale"])
        self.cache.connection(False)
        self.assertFalse(self.cache.snapshot()["connected"])
        self.cache.connection(True)
        self.assertEqual(self.cache.snapshot()["sensor"], "waiting")
        self.cache.record(("ENV", 1, 208, 630))
        self.assertFalse(self.cache.snapshot()["stale"])
        self.assertEqual(self.cache.snapshot()["sensor"], "ok")
        self.assertEqual(Cache("TEST").snapshot()["history"], [])

    def run_probe(self, initial_pos):
        status, queued = self.cache.request_sync()
        self.assertEqual(status, 202)
        self.assertEqual(queued["state"], "queued")
        sent = deque()

        def send(data):
            sent.append(data)
            return len(data)

        sync = ClockSync(self.cache, self.cache.take_sync(), send)
        sync.probe()
        pos, ack = initial_pos, 252
        for _ in range(7 - initial_pos):
            self.assertEqual(sent.popleft(), b"\xff")
            pos, ack = (pos + 1) % 7, (ack + 1) % 256
            sync.frame(("ACK", ack, pos))
        self.assertFalse(sent)
        sync.frame(("TIME", ack, "INVALID", None))
        payload = bytes.fromhex("1A 0C 01 02 09 29 21")
        self.assertEqual(sent.popleft(), payload)
        self.assertEqual(self.cache.snapshot()["sync"]["state"], "running")
        for pos in range(1, 8):
            ack = (ack + 1) % 256
            sync.frame(("ACK", ack, pos % 7))
        self.assertEqual(self.cache.snapshot()["sync"]["state"], "running")
        return sync, ack, payload

    def test_sync_from_every_boundary_rollover_and_matching_result(self):
        for start in range(7):
            with self.subTest(start=start):
                sync, ack, payload = self.run_probe(start)
                sync.frame(("TIME", ack, "OK", payload))
                self.assertEqual(self.cache.snapshot()["sync"]["state"], "ok")

    def test_sync_rejection_timeout_and_wrong_clock(self):
        for result, echo, expected in (("INVALID", None, "rejected"), ("OK", b"wrong", "failed")):
            sync, ack, _ = self.run_probe(3)
            sync.frame(("TIME", ack, result, echo))
            self.assertEqual(self.cache.snapshot()["sync"]["state"], expected)
        sync, ack, payload = self.run_probe(0)
        self.now += 2.0
        sync.frame(("TIME", ack, "OK", payload))
        self.assertEqual(self.cache.snapshot()["sync"]["state"], "timeout")

    def test_worker_real_path_with_fake_serial_only(self):
        cache = Cache("TEST", wall=lambda: self.wall)
        stop = Event()
        writes = []

        class FakeBoard:
            def __init__(self):
                self.pending = bytearray()
                self.pos, self.ack = 4, 252

            @property
            def in_waiting(self):
                return len(self.pending)

            def reset_input_buffer(self):
                self.pending[:] = b"ENV,10,208,630\n"

            def read(self, size):
                stop.wait(0.001)
                size = min(size, 11)
                chunk = self.pending[:size]
                del self.pending[:size]
                return bytes(chunk)

            def write(self, data):
                writes.append(data)
                for byte in data:
                    self.pos, self.ack = (self.pos + 1) % 7, (self.ack + 1) % 256
                    self.pending.extend(f"ACK,{self.ack},{self.pos}\n".encode())
                    if self.pos == 0:
                        self.pending.extend(b"ERR,11,CHECKSUM\n")
                        result = "INVALID" if byte == 255 else "OK," + data.hex().upper()
                        self.pending.extend(f"TIME,{self.ack},{result}\n".encode())
                return len(data)

            def __enter__(self):
                return self

            def __exit__(self, *_):
                pass

        def until(predicate):
            end = time.monotonic() + 2
            while not predicate():
                self.assertLess(time.monotonic(), end, "worker did not reach expected state")
                time.sleep(0.005)

        worker = Thread(target=read_serial, args=(cache, stop, FakeBoard), daemon=True)
        worker.start()
        try:
            until(lambda: cache.snapshot()["latest"] is not None)
            self.assertEqual(cache.request_sync()[0], 202)
            until(lambda: cache.snapshot()["sync"]["state"] == "ok")
            self.assertEqual(writes, [b"\xff"] * 3 + [bytes.fromhex("1A 0C 01 02 09 29 21")])
            self.assertEqual(cache.snapshot()["sensor"], "error")
            self.assertEqual(cache.snapshot()["latest"]["sequence"], 10)
        finally:
            stop.set()
            worker.join(timeout=2)
        self.assertFalse(cache.snapshot()["connected"])

    def test_http_cache_and_sync_queue(self):
        with ThreadingHTTPServer(("127.0.0.1", 0), DashboardHandler) as server:
            server.cache = self.cache
            runner = Thread(target=server.serve_forever, daemon=True)
            runner.start()
            client = HTTPConnection(*server.server_address, timeout=2)
            try:
                for route in ("/", "/style.css", "/app.js"):
                    client.request("GET", route)
                    response = client.getresponse()
                    self.assertTrue(response.read())
                    self.assertEqual(response.status, 200)
                client.request("GET", "/api/data")
                self.assertIsNone(json.loads(client.getresponse().read())["latest"])
                client.request("POST", "/api/sync")
                response = client.getresponse()
                response.read()
                self.assertEqual(response.status, 403)
                for expected in (202, 409):
                    client.request("POST", "/api/sync", headers={"X-Env-Station": "sync"})
                    response = client.getresponse()
                    response.read()
                    self.assertEqual(response.status, expected)
                self.cache.connection(False)
                self.assertEqual(self.cache.snapshot()["sync"]["state"], "failed")
                client.request("POST", "/api/sync", headers={"X-Env-Station": "sync"})
                response = client.getresponse()
                response.read()
                self.assertEqual(response.status, 503)
            finally:
                client.close()
                server.shutdown()
                runner.join(timeout=2)


if __name__ == "__main__":
    unittest.main()
