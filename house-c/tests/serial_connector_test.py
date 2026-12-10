"""Offline tests using the installed Gateway API and an in-memory Windows serial stand-in."""

import json
import logging
import re
import threading
import time
import unittest
from concurrent.futures import ThreadPoolExecutor
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
from queue import Empty, Queue
from types import SimpleNamespace
from unittest.mock import patch

from thingsboard_gateway.gateway.entities.rpc_request import DeviceRPCRequest


GATEWAY = Path(__file__).resolve().parents[1] / "gateway"
SPEC = spec_from_file_location("HouseCSerialConnector", GATEWAY / "house_c_serial_connector.py")
transport = module_from_spec(SPEC)
# Match TBModuleLoader's loading convention, including its lack of a sys.modules entry.
SPEC.loader.exec_module(transport)

READY = {
    "system_status": "ready", "simulation_status": "uninitialized",
    "scenario": "unset", "car_present": False, "command_status": "none", "command_reason": "none",
    "charge_w": 0, "discharge_w": 0,
}
BOOT = dict(READY, system_status="initializing")
RESET = b'{"method":"resetSimulation","params":true}\n'


def frame(payload):
    return json.dumps(payload).encode() + b"\n"


def wait_for(predicate, seconds=3):
    deadline = time.monotonic() + seconds
    while not predicate():
        if time.monotonic() >= deadline:
            raise AssertionError("Timed out waiting for the fake serial worker")
        time.sleep(0.002)


class LogCapture(logging.Handler):
    def __init__(self):
        super().__init__()
        self.messages = []

    def emit(self, record):
        self.messages.append(record.getMessage())


class FakePort:
    def __init__(self, factory, settings, open_error=None):
        self.factory = factory
        self.settings = settings
        self.open_error = open_error
        self.dtr = None
        self.rts = None
        self.port = None
        self.owner = threading.get_ident()
        self.is_open = False
        self.first_read_at = None
        self.closed = False
        self.input = Queue()
        self.writes = []
        self.write_result = None

    def open(self):
        self.check_owner()
        if self.open_error:
            raise self.open_error
        if self.factory.active is not None:
            raise AssertionError("A second handle was opened")
        if self.dtr is not False or self.rts is not False:
            raise AssertionError("Unexpected modem-control state at open")
        if self.port != "COM3":
            raise AssertionError("Expected the configured port")
        self.factory.active = self
        self.is_open = True

    def read(self, size):
        self.check_owner()
        if not self.is_open:
            raise AssertionError("Read against a closed handle")
        if self.first_read_at is None:
            self.first_read_at = time.monotonic()
        try:
            item = self.input.get(timeout=self.settings["timeout"])
        except Empty:
            return b""
        if callable(item):
            item = item()
        if isinstance(item, Exception):
            raise item
        if len(item) > size:
            raise AssertionError("Test chunk larger than requested read")
        return item

    def write(self, data):
        self.check_owner()
        if not self.is_open:
            raise AssertionError("Write against a closed handle")
        self.writes.append(data)
        if isinstance(self.write_result, Exception):
            raise self.write_result
        return len(data) if self.write_result is None else self.write_result

    def close(self):
        self.check_owner()
        if self.factory.active is self:
            self.factory.active = None
        self.closed = True
        self.is_open = False

    def check_owner(self):
        if threading.get_ident() != self.owner:
            raise AssertionError("Serial API called outside the owning worker")

    def feed(self, data, size=transport.READ_SIZE):
        for start in range(0, len(data), size):
            self.input.put(data[start:start + size])

    def block_read(self, result=b""):
        entered, release = threading.Event(), threading.Event()

        def held_read():
            entered.set()
            if not release.wait(2):
                raise AssertionError("Test never released its controlled read")
            return result

        self.input.put(held_read)
        if not entered.wait(1):
            raise AssertionError("Worker never entered the controlled read")
        return release


class PortFactory:
    def __init__(self):
        self.active = None
        self.instances = []
        self.open_failures = Queue()

    def __call__(self, **settings):
        try:
            failure = self.open_failures.get_nowait()
        except Empty:
            failure = None
        port = FakePort(self, settings, open_error=failure)
        self.instances.append(port)
        return port


class SerialConnectorTests(unittest.TestCase):
    def setUp(self):
        self.ports = PortFactory()
        self.telemetry = []
        self.gateway = SimpleNamespace(send_to_storage=self.record_telemetry)
        self.log_capture = LogCapture()
        logger = logging.Logger("house-c-offline")
        logger.addHandler(self.log_capture)
        settings = patch.multiple(transport, STARTUP_DELAY=0.035, READ_TIMEOUT=0.005,
                                  MIN_BACKOFF=0.010, MAX_BACKOFF=0.040, QUEUE_TTL=0.12)
        settings.start()
        self.addCleanup(settings.stop)
        port_mock = patch.object(transport.serial, "Serial", side_effect=self.ports)
        port_mock.start()
        self.addCleanup(port_mock.stop)
        logger_mock = patch.object(transport, "init_logger", return_value=logger)
        logger_mock.start()
        self.addCleanup(logger_mock.stop)
        self.config = json.loads((GATEWAY / "serial.example.json").read_text(encoding="utf-8"))
        self.config["devices"][0]["port"] = "COM3"
        self.config["id"] = "connector-id"
        self.connector = transport.HouseCSerialConnector(self.gateway, self.config, "serial")
        self.addCleanup(self.connector.close)
        self.executor = ThreadPoolExecutor(max_workers=8)
        self.addCleanup(self.executor.shutdown)

    def record_telemetry(self, name, connector_id, data):
        self.telemetry.append((name, connector_id, data.to_dict()))

    def rpc(self, method="resetSimulation", params=True, request_id=1, **fields):
        request = DeviceRPCRequest({"device": "house-c-consumer", **fields,
                                    "data": {"id": request_id, "method": method, "params": params}})
        return self.connector.server_side_rpc_handler(request).message

    def start(self):
        self.connector.open()
        return self.active_port()

    def active_port(self):
        wait_for(lambda: self.ports.active is not None)
        return self.ports.active

    def ready(self, port):
        self.wait_out_startup_delay(port)
        port.feed(frame(READY))
        wait_for(self.connector.is_connected)

    def wait_out_startup_delay(self, port):
        wait_for(lambda: port.first_read_at is not None
                 and time.monotonic() >= port.first_read_at + transport.STARTUP_DELAY)

    def pending(self, count):
        def is_pending():
            with self.connector._lock:
                return len(self.connector._pending) == count
        wait_for(is_pending)

    def test_single_owner_and_all_eight_methods(self):
        port = self.start()
        self.connector.open()
        self.ready(port)
        commands = (
            ("setScenario", "v2h"), ("setScenario", "h2v"), ("setScenario", "auto"),
            ("setVehiclePresent", True), ("setVehiclePresent", False),
            ("setCharging", True), ("setCharging", False),
            ("startSimulation", True), ("pauseSimulation", True), ("resumeSimulation", True),
            ("stopSimulation", True), ("resetSimulation", True),
        )
        for request_id, (method, param) in enumerate(commands):
            data = (json.dumps({"method": method, "params": param}, separators=(",", ":")) + "\n").encode()
            self.assertEqual(self.rpc(method, param, request_id), {"result": {
                "transport": "written", "requested_bytes": len(data), "written_bytes": len(data),
                "arduino_execution": "unconfirmed",
            }})
            self.assertEqual(port.writes[-1], data)
        self.assertEqual(len(port.writes), len(commands))
        self.assertEqual(len(self.ports.instances), 1)
        self.assertEqual(port.owner, self.connector.ident)
        self.assertEqual(port.settings, {
            "port": None, "baudrate": 9600, "bytesize": 8, "parity": "N", "stopbits": 1,
            "timeout": transport.READ_TIMEOUT, "write_timeout": transport.WRITE_TIMEOUT,
            "xonxoff": False, "rtscts": False, "dsrdtr": False, "exclusive": True,
        })

    def test_read_and_rpc_callbacks_do_not_overlap_on_port(self):
        port = self.start()
        self.ready(port)
        release = port.block_read()
        try:
            first = self.executor.submit(self.rpc, "setScenario", "h2v")
            self.pending(1)
            second = self.executor.submit(self.rpc, "resetSimulation", True)
            self.pending(2)
            self.assertEqual(port.writes, [])
        finally:
            release.set()
        self.assertIn("result", first.result(1))
        self.assertIn("result", second.result(1))
        self.assertEqual(port.writes, [b'{"method":"setScenario","params":"h2v"}\n', RESET])

    def test_reconnect_keeps_rpc_routing_and_discards_queued_commands(self):
        original = self.start()
        self.ready(original)
        release = original.block_read(transport.serial.SerialException("test-only raw exception"))
        try:
            old = self.executor.submit(self.rpc)
            self.pending(1)
        finally:
            release.set()
        self.assertEqual(old.result(1), {"error": "connection_lost"})
        wait_for(lambda: self.ports.active is not None and self.ports.active is not original)
        replacement = self.active_port()
        self.assertTrue(original.closed)
        self.assertEqual(original.owner, replacement.owner)
        self.assertEqual(self.rpc(), {"error": "firmware_not_ready"})
        self.ready(replacement)
        self.assertEqual(original.writes, [])
        self.assertEqual(replacement.writes, [])
        self.assertIn("result", self.rpc())
        self.assertEqual(replacement.writes, [RESET])
        messages = "\n".join(self.log_capture.messages)
        self.assertIn("operation=read cause=SerialException", messages)
        self.assertIn("reconnect_scheduled", messages)
        self.assertNotIn("test-only raw exception", messages)

    def test_short_write_is_a_failure_and_is_not_replayed(self):
        first = self.start()
        self.ready(first)
        first.write_result = 12
        self.assertEqual(self.rpc(), {"error": "serial_short_write (requested=43, written=12)"})
        wait_for(lambda: self.ports.active is not None and self.ports.active is not first)
        second = self.active_port()
        self.ready(second)
        self.assertEqual(first.writes, [RESET])
        self.assertEqual(second.writes, [])
        self.assertIn("requested=43 written=12", "\n".join(self.log_capture.messages))

    def test_write_exception_reports_unknown_byte_count(self):
        port = self.start()
        self.ready(port)
        port.write_result = transport.serial.SerialTimeoutException("test-only raw exception")
        self.assertEqual(self.rpc(), {"error": "serial_write_failed (requested=43, written=None)"})
        wait_for(lambda: port.closed)
        messages = "\n".join(self.log_capture.messages)
        self.assertIn("requested=43 written=None cause=SerialTimeoutException", messages)
        self.assertNotIn("test-only raw exception", messages)

    def test_missing_port_has_bounded_backoff(self):
        for _ in range(5):
            self.ports.open_failures.put(transport.serial.SerialException("test-only missing device"))
        self.connector.open()
        wait_for(lambda: len(self.ports.instances) >= 2)
        self.assertEqual(self.rpc(), {"error": "port_unavailable"})
        port = self.active_port()
        messages = "\n".join(self.log_capture.messages)
        delays = [float(delay) for delay in re.findall(r"delay_s=([\d.]+)", messages)]
        self.assertEqual(delays, [0.01, 0.02, 0.04, 0.04, 0.04])
        self.assertTrue(all(attempt.closed for attempt in self.ports.instances[:5]))
        self.assertEqual(port.writes, [])

    def test_silence_reopens_even_if_the_driver_handle_looks_open(self):
        with patch.object(transport, "TELEMETRY_TIMEOUT", 0.075):
            port = self.start()
            wait_for(lambda: port.closed)
            wait_for(lambda: len(self.ports.instances) >= 2)
            self.assertIn("telemetry_timeout", "\n".join(self.log_capture.messages))

    def test_split_frames_persist_across_empty_reads_and_oversize_is_bounded(self):
        port = self.start()
        port.feed(b"x" * (transport.MAX_FRAME + 100) + b"\n")
        port.feed(b'{"foo":"test-only invalid frame"}\n')
        wait_for(lambda: any("telemetry_invalid" in line for line in self.log_capture.messages))
        self.assertEqual(self.telemetry, [])
        self.assertEqual(self.rpc(), {"error": "firmware_not_ready"})
        payload = dict(READY, ev_soc=90.0, scenario="v2h", simulation_status="ready", ev_capacity_wh=50)
        raw = frame(payload)
        self.wait_out_startup_delay(port)
        port.feed(raw[:65])
        port.input.put(b"")
        port.input.put(b"")
        port.feed(raw[65:-1])
        port.input.put(b"")
        self.assertEqual(self.telemetry, [])
        port.feed(b"\n")
        wait_for(lambda: len(self.telemetry) == 1)
        name, connector_id, converted = self.telemetry[0]
        self.assertEqual((name, connector_id), ("Arduino Serial", "connector-id"))
        self.assertEqual(converted["deviceName"], "house-c-consumer")
        self.assertEqual(converted["telemetry"][0]["values"], payload)
        self.assertTrue(self.connector.is_connected())
        self.assertNotIn("test-only invalid frame", "\n".join(self.log_capture.messages))

    def test_startup_delay_and_initializing_frames_gate_commands(self):
        with patch.object(transport, "STARTUP_DELAY", 0.2):
            port = self.start()
            port.feed(frame(READY))
            wait_for(lambda: len(self.telemetry) == 1)
            self.assertEqual(self.rpc(), {"error": "firmware_not_ready"})
            self.wait_out_startup_delay(port)
            port.feed(frame(BOOT))
            wait_for(lambda: len(self.telemetry) == 2)
            self.assertEqual(self.rpc(), {"error": "firmware_not_ready"})
            self.ready(port)
            self.assertEqual(port.writes, [])
            self.assertIn("result", self.rpc())
            self.assertRegex("\n".join(self.log_capture.messages),
                             r"\d{4}-\d{2}-\d{2}T[^ ]+ device=house-c-consumer firmware_initializing connection=")

    def test_startup_frame_on_open_handle_clears_queued_commands(self):
        port = self.start()
        self.ready(port)
        release = port.block_read(frame(BOOT))
        try:
            pending = self.executor.submit(self.rpc)
            self.pending(1)
        finally:
            release.set()
        self.assertEqual(pending.result(1), {"error": "firmware_initializing"})
        self.assertEqual(self.rpc(), {"error": "firmware_not_ready"})
        self.ready(port)
        self.assertEqual(port.writes, [])

    def test_queue_capacity_and_expiration(self):
        port = self.start()
        self.ready(port)
        with patch.object(transport, "QUEUE_SIZE", 1):
            release = port.block_read()
            try:
                queued = self.executor.submit(self.rpc)
                self.pending(1)
                self.assertEqual(self.rpc(), {"error": "queue_full"})
                self.assertEqual(queued.result(1), {"error": "queue_expired"})
                self.pending(0)
            finally:
                release.set()
        self.assertIn("result", self.rpc("stopSimulation"))
        self.assertEqual(port.writes, [b'{"method":"stopSimulation","params":true}\n'])

    def test_clean_shutdown_cancels_queue_and_releases_port(self):
        port = self.start()
        self.ready(port)
        release = port.block_read()
        try:
            pending = self.executor.submit(self.rpc)
            self.pending(1)
            closing = self.executor.submit(self.connector.close)
            self.assertEqual(pending.result(1), {"error": "connector_stopped"})
        finally:
            release.set()
        closing.result(1)
        self.assertTrue(port.closed)
        self.assertTrue(self.connector.is_stopped())
        self.assertFalse(self.connector.is_connected())
        self.assertEqual(port.writes, [])
        self.assertIn("worker_stopped", "\n".join(self.log_capture.messages))

    def test_invalid_requests_and_duplicate_device_configuration(self):
        port = self.start()
        self.ready(port)
        self.assertEqual(self.rpc("resetSimulation", False), {"error": "invalid_params"})
        self.assertEqual(self.rpc("setVehiclePresent", "true"), {"error": "invalid_params"})
        self.assertEqual(self.rpc("setScenario", ["v2h"]), {"error": "invalid_params"})
        self.assertEqual(self.rpc("test-only unsupported method"), {"error": "unsupported_method"})
        self.assertEqual(self.rpc(device="test-only unknown target"), {"error": "unsupported_rpc_target"})
        self.assertEqual(port.writes, [])
        self.assertNotIn("test-only", "\n".join(self.log_capture.messages))
        self.config["devices"].append(self.config["devices"][0])
        with self.assertRaisesRegex(ValueError, "exactly one"):
            transport.HouseCSerialConnector(self.gateway, self.config, "serial")


if __name__ == "__main__":
    unittest.main()
