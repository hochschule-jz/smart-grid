import asyncio
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch


path = Path(__file__).resolve().parents[1] / "car" / "verify_ev_ble.py"
spec = importlib.util.spec_from_file_location("verify_ev_ble", path)
verification = importlib.util.module_from_spec(spec)
spec.loader.exec_module(verification)


class FakeBleakError(Exception):
    pass


class FakeBluetooth:
    def __init__(self, *, discoverable=(True,), setup=(None,), start_result=None, stop_notify_fails=False,
                 blank_polls=0, ready_delay=0, delayed_status=False, unsafe_state=None):
        self.discoverable = iter(discoverable)
        self.setup = iter(setup)
        self.start_result = start_result
        self.stop_notify_fails = stop_notify_fails
        self.blank_polls = blank_polls
        self.ready_delay = ready_delay
        self.delayed_status = delayed_status
        self.unsafe_state = unsafe_state
        self.device = SimpleNamespace(name="BT24", address=verification.ADDRESS)
        self.channel = SimpleNamespace(properties=["read", "write", "notify"])
        self.scans = []
        self.clients = []
        self.events = []
        self.writes = []
        self.start_sent = asyncio.Event()
        self.timeline = []

    def modules(self):
        return {
            "bleak": SimpleNamespace(
                BleakClient=self.make_client,
                BleakScanner=SimpleNamespace(find_device_by_address=self.discover),
            ),
            "bleak.exc": SimpleNamespace(BleakError=FakeBleakError),
        }

    async def discover(self, address, timeout):
        self.scans.append((address, timeout))
        return self.device if next(self.discoverable, True) else None

    def make_client(self, device, timeout):
        client = FakeClient(self, device, timeout, next(self.setup, None))
        self.clients.append(client)
        return client


class FakeClient:
    def __init__(self, backend, device, timeout, setup_failure):
        self.backend = backend
        self.device = device
        self.timeout = timeout
        self.setup_failure = setup_failure
        self.is_connected = False
        self.pending = bytearray()
        self.services = SimpleNamespace(get_service=self.service)
        self.state = "IDLE"
        self.started_at = None
        self.last_heartbeat = None
        self.writing = False
        self.delayed_states = set()

    def service(self, uuid):
        assert uuid == verification.SERVICE
        return SimpleNamespace(get_characteristic=self.characteristic)

    def characteristic(self, uuid):
        assert uuid == verification.UART
        return self.backend.channel

    async def connect(self):
        self.backend.events.append("connect")
        for previous in self.backend.clients[:-1]:
            assert not previous.is_connected
        self.is_connected = True
        if self.setup_failure == "connect":
            raise FakeBleakError("GATT failure after opening a session")
        if self.setup_failure == "timeout":
            await asyncio.Event().wait()

    async def start_notify(self, characteristic, callback):
        assert characteristic is self.backend.channel
        self.backend.events.append("subscribe")
        self.callback = callback
        if self.setup_failure == "subscribe":
            callback(characteristic, bytearray(b'{"partial":'))
            raise FakeBleakError("FFE1 subscription failed")

    async def stop_notify(self, characteristic):
        assert characteristic is self.backend.channel
        self.backend.events.append("unsubscribe")
        if self.backend.stop_notify_fails:
            raise FakeBleakError("unsubscribe failed")

    async def disconnect(self):
        self.backend.events.append("disconnect")
        self.is_connected = False

    async def write_gatt_char(self, characteristic, data, response):
        assert characteristic is self.backend.channel and response
        assert not self.writing, "GATT writes overlapped"
        self.writing = True
        try:
            await asyncio.sleep(0)
            self.receive_write(characteristic, data)
        finally:
            self.writing = False

    def receive_write(self, characteristic, data):
        self.backend.writes.append(data)
        self.pending.extend(data)
        if not self.pending.endswith(b"\n"):
            return
        command = self.pending.decode("ascii").strip()
        self.pending.clear()
        now = asyncio.get_running_loop().time()
        if self.state in {"READY", "DRIVING"} and now - self.last_heartbeat >= 2:
            self.state = "LINK_LOST"
        if command == "START":
            assert self.backend.blank_polls == 0
            self.state = "READY"
            self.last_heartbeat = self.started_at = now
            self.backend.start_sent.set()
            if self.backend.start_result == "write_error":
                raise FakeBleakError("connection dropped after transmitting START")
            if self.backend.start_result == "no_ack":
                return
        elif command == "RESET":
            self.state = "IDLE"
        elif command == "STOP" and self.state != "LINK_LOST":
            self.state = "STOPPED"
        elif command == "HEARTBEAT":
            self.last_heartbeat = now
        elif command == "STATUS" and self.state == "READY" and now - self.started_at >= self.backend.ready_delay:
            self.state = "DRIVING"

        self.backend.timeline.append((command, now, self.state))
        line = 0 if self.state == "READY" else 2
        if command == "STATUS" and self.state == "IDLE" and self.backend.blank_polls:
            line = 0
            self.backend.blank_polls -= 1
        effort = 200 if self.state == "DRIVING" or self.state == self.backend.unsafe_state else 0
        telemetry = {"type": "telemetry", "state": self.state, "line": line, "left": effort, "right": effort}
        ack = {"type": "ack", "cmd": command, "ok": True}
        if command == "STATUS" and self.backend.delayed_status and self.state in {"READY", "STOPPED"}:
            if self.state not in self.delayed_states:
                self.delayed_states.add(self.state)
                self.notify(characteristic, telemetry)
                asyncio.get_running_loop().call_later(0.65, self.notify, characteristic, ack)
                return
        self.notify(characteristic, ack, telemetry)

    def notify(self, characteristic, *packets):
        frame = "".join(json.dumps(packet) + "\n" for packet in packets).encode("ascii")
        for start in range(0, len(frame), 20):
            self.callback(characteristic, bytearray(frame[start:start + 20]))


class VerificationTests(unittest.IsolatedAsyncioTestCase):
    async def run_probe(self, backend, exercise=False):
        with patch.dict(sys.modules, backend.modules()), patch.object(verification, "RETRY_DELAY", 0):
            with contextlib.redirect_stdout(io.StringIO()):
                await verification.verify(verification.ADDRESS, exercise)

    def test_fragmented_coalesced_and_invalid_notifications(self):
        decoder = verification.NotificationLines()
        self.assertEqual(list(decoder.feed(b'{"type":"ack",')), [])
        self.assertEqual(
            list(decoder.feed(b'"ok":true}\n{"state":"IDLE"}\r\n\xff\n')),
            [{"type": "ack", "ok": True}, {"state": "IDLE"}],
        )
        self.assertEqual(list(decoder.feed(b"x" * 128 + b'{"ok":true}\n{"ok":false}\n')), [{"ok": False}])

    async def test_default_probe_writes_only_status(self):
        backend = FakeBluetooth()
        with self.assertLogs(verification.LOG, "INFO") as logs:
            await self.run_probe(backend)
        self.assertEqual(backend.scans, [(verification.ADDRESS, 30)])
        self.assertIs(backend.clients[0].device, backend.device)
        self.assertEqual(backend.clients[0].timeout, 30)
        self.assertEqual(backend.writes, [b"STA", b"TUS\n", b"STATUS\n"])
        self.assertEqual(backend.events, ["connect", "subscribe", "unsubscribe", "disconnect"])
        self.assertIn("Arduino acknowledgement for STATUS", "\n".join(logs.output))

    async def test_discovery_misses_are_bounded(self):
        backend = FakeBluetooth(discoverable=(False, False, False))
        with self.assertLogs(verification.LOG, "WARNING"), self.assertRaisesRegex(TimeoutError, "No BT24"):
            await self.run_probe(backend)
        self.assertEqual(backend.scans, [(verification.ADDRESS, 30)] * 3)
        self.assertEqual(backend.clients, [])
        self.assertEqual(backend.writes, [])

    async def test_known_device_is_rediscovered_after_setup_failure(self):
        backend = FakeBluetooth(setup=("connect", "subscribe", None))
        with self.assertLogs(verification.LOG, "WARNING"):
            await self.run_probe(backend)
        self.assertEqual(len(backend.scans), 3)
        self.assertEqual(backend.events, [
            "connect", "disconnect",
            "connect", "subscribe", "disconnect",
            "connect", "subscribe", "unsubscribe", "disconnect",
        ])
        self.assertEqual(backend.writes, [b"STA", b"TUS\n", b"STATUS\n"])

    async def test_discovery_retry_can_recover_without_a_partial_client(self):
        backend = FakeBluetooth(discoverable=(False, True))
        with self.assertLogs(verification.LOG, "WARNING"):
            await self.run_probe(backend)
        self.assertEqual(backend.scans, [(verification.ADDRESS, 30)] * 2)
        self.assertEqual(len(backend.clients), 1)
        self.assertEqual(backend.events, ["connect", "subscribe", "unsubscribe", "disconnect"])

    async def test_gatt_timeouts_close_partial_clients_on_all_three_attempts(self):
        backend = FakeBluetooth(setup=("timeout",) * 3)
        with patch.object(verification, "CONNECTION_TIMEOUT", 0.01):
            with self.assertLogs(verification.LOG, "WARNING"), self.assertRaises(TimeoutError):
                await self.run_probe(backend)
        self.assertEqual(backend.events, ["connect", "disconnect"] * 3)
        self.assertEqual(backend.writes, [])

    async def test_start_ack_timeout_stops_without_retrying(self):
        backend = FakeBluetooth(start_result="no_ack")
        with patch.object(verification, "ACK_TIMEOUT", 0.7):
            with self.assertRaisesRegex(TimeoutError, "No Arduino acknowledgement for START"):
                await self.run_probe(backend, exercise=True)
        self.assertEqual(backend.writes.count(b"START\n"), 1)
        start = backend.writes.index(b"START\n")
        stop = backend.writes.index(b"STOP\n")
        self.assertIn(b"HEARTBEAT\n", backend.writes[start + 1:stop])
        self.assertEqual(backend.writes[stop + 1:], [b"STATUS\n"])
        self.assertEqual(len(backend.clients), 1)
        self.assertEqual(backend.events[-2:], ["unsubscribe", "disconnect"])

    async def test_uncertain_start_write_is_not_replayed(self):
        backend = FakeBluetooth(start_result="write_error")
        with self.assertRaisesRegex(FakeBleakError, "after transmitting START"):
            await self.run_probe(backend, exercise=True)
        self.assertEqual(backend.writes.count(b"START\n"), 1)
        self.assertEqual(backend.writes[-2:], [b"STOP\n", b"STATUS\n"])
        self.assertEqual(len(backend.clients), 1)
        self.assertFalse(backend.clients[0].is_connected)

    async def test_cleanup_on_cancellation_even_when_unsubscribe_fails(self):
        backend = FakeBluetooth(start_result="no_ack", stop_notify_fails=True)
        with self.assertLogs(verification.LOG, "WARNING"):
            task = asyncio.create_task(self.run_probe(backend, exercise=True))
            await asyncio.wait_for(backend.start_sent.wait(), 1)
            task.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await task
        self.assertEqual(backend.writes.count(b"START\n"), 1)
        self.assertEqual(backend.writes[-2:], [b"STOP\n", b"STATUS\n"])
        self.assertEqual(backend.events[-2:], ["unsubscribe", "disconnect"])

    async def test_waits_for_line_and_keeps_heartbeats_during_delayed_tracking(self):
        backend = FakeBluetooth(blank_polls=4, ready_delay=2.3, delayed_status=True)
        with patch.object(verification, "STATUS_INTERVAL", 0.05):
            await self.run_probe(backend, exercise=True)
        names = [name for name, _, _ in backend.timeline]
        start = names.index("START")
        stop = names.index("STOP")
        self.assertEqual(names.count("START"), 1)
        self.assertGreaterEqual(names[:start].count("STATUS"), 5)
        self.assertEqual(names.count("RESET"), 2)
        self.assertEqual(names[-1], "STATUS")
        self.assertEqual(backend.timeline[-1][2], "IDLE")
        self.assertIn(("STATUS", "STOPPED"), [(name, state) for name, _, state in backend.timeline[stop:]])
        beats = [at for name, at, _ in backend.timeline[start:stop] if name == "HEARTBEAT"]
        self.assertGreaterEqual(len(beats), 5)
        self.assertTrue(all(b - a < 0.65 for a, b in zip(beats, beats[1:])))
        self.assertIn("HEARTBEAT", names[stop + 1:])
        self.assertFalse(any(state == "LINK_LOST" for _, _, state in backend.timeline))

    async def test_invalid_line_times_out_without_starting_and_still_stops(self):
        backend = FakeBluetooth(blank_polls=100)
        with patch.object(verification, "PREFLIGHT_TIMEOUT", 0.15):
            with self.assertRaisesRegex(TimeoutError, "valid tracking pattern"):
                await self.run_probe(backend, exercise=True)
        self.assertNotIn(b"START\n", backend.writes)
        self.assertEqual(backend.writes[-2:], [b"STOP\n", b"STATUS\n"])
        self.assertEqual(backend.timeline[-1][2], "STOPPED")

    async def test_driving_deadline_still_stops_after_start(self):
        backend = FakeBluetooth(ready_delay=5)
        with patch.object(verification, "DRIVING_TIMEOUT", 0.35):
            with self.assertRaisesRegex(TimeoutError, "Timed out waiting for DRIVING"):
                await self.run_probe(backend, exercise=True)
        self.assertEqual(backend.writes.count(b"START\n"), 1)
        self.assertEqual(backend.writes[-2:], [b"STOP\n", b"STATUS\n"])

    async def test_reset_ack_alone_cannot_confirm_zero_effort(self):
        backend = FakeBluetooth(unsafe_state="IDLE")
        with self.assertRaisesRegex(RuntimeError, "Nonzero effort reported in IDLE"):
            await self.run_probe(backend, exercise=True)
        self.assertNotIn(b"START\n", backend.writes)
        self.assertEqual(backend.writes[-2:], [b"STOP\n", b"STATUS\n"])


if __name__ == "__main__":
    unittest.main()
