"""Exercise the Gateway 3.8.7 connector interface with an in-memory BT24."""

import asyncio
import json
import logging
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory
from time import monotonic
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from bleak.exc import BleakError
from thingsboard_gateway.gateway.constant_enums import Status
from thingsboard_gateway.gateway.entities.rpc_request import create_rpc_request_from_dict
from thingsboard_gateway.tb_utility.tb_loader import TBModuleLoader

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "gateway"))
import house_c_ev_ble_connector as ev


def frame(**values):
    return json.dumps(values, separators=(",", ":")).encode("ascii") + b"\n"


def rpc(method, number=1, *, device="ev-car", params=None, timeout=4):
    return create_rpc_request_from_dict({
        "device": device, "timeout": timeout,
        "data": {"id": number, "method": method, "params": params},
    })


class Gateway:
    def __init__(self):
        self.samples = []
        self.online = True
        self.tb_client = SimpleNamespace(is_connected=lambda: self.online)

    def send_to_storage(self, connector, connector_id, data):
        self.samples.append((connector, connector_id, data.to_dict()))
        return Status.SUCCESS


class Radio:
    def __init__(self):
        self.state = "IDLE"
        self.line = 2
        self.clients = []
        self.scans = []
        self.ack = {}
        self.omit_status = False
        self.fail_writes = set()
        self.missing = False
        self.overlap = False
        self.connection_overlap = False
        self.fail_disconnect = False

    async def find(self, address, *, timeout):
        self.scans.append((monotonic(), address, timeout))
        return None if self.missing else SimpleNamespace(address=address)

    def client(self, device, *, timeout, disconnected_callback):
        self.connection_overlap |= any(client.is_connected for client in self.clients)
        client = Client(self, device, timeout, disconnected_callback)
        self.clients.append(client)
        return client


class Client:
    def __init__(self, radio, device, timeout, disconnected_callback):
        self.radio = radio
        self.loop = asyncio.get_running_loop()
        self.address = device.address
        self.timeout = timeout
        self.disconnected_callback = disconnected_callback
        self.is_connected = False
        self.notify = None
        self.unsubscribed = False
        self.released = False
        self.writes = []
        self.writing = False
        self.channel = SimpleNamespace(handle=22, properties=["read", "write", "notify"])
        self.services = SimpleNamespace(get_service=self.get_service)

    def get_service(self, uuid):
        if uuid != ev.SERVICE:
            return None
        return SimpleNamespace(get_characteristic=lambda uuid: self.channel if uuid == ev.UART else None)

    async def connect(self):
        self.is_connected = True

    async def start_notify(self, channel, callback):
        assert channel is self.channel
        self.notify = callback

    async def stop_notify(self, channel):
        assert channel is self.channel
        self.unsubscribed = True

    async def disconnect(self):
        if self.radio.fail_disconnect:
            raise BleakError("simulated cleanup failure")
        self.is_connected = False
        self.released = True

    def drop(self):
        self.is_connected = False
        self.disconnected_callback(self)

    def sample(self):
        moving = self.radio.state == "DRIVING"
        return frame(type="telemetry", state=self.radio.state, line=self.radio.line,
                     left=200 if moving else 0, right=-170 if moving else 0, reason="none")

    def ack(self, name, ok=True, code="accepted"):
        return frame(type="ack", cmd=name, ok=ok, code=code)

    def emit(self, data):
        self.notify(self.channel, data)

    async def write_gatt_char(self, channel, data, *, response):
        assert channel is self.channel and response is True
        self.radio.overlap |= self.writing
        self.writing = True
        try:
            self.writes.append((monotonic(), data))
            await asyncio.sleep(.005)
            name = data.decode("ascii").strip().split("\n")[-1]
            if name in self.radio.fail_writes:
                raise BleakError("simulated GATT write failure")
            if name == "STOP" and self.radio.state != "LINK_LOST":
                self.radio.state = "STOPPED"
            elif name == "RESET":
                self.radio.state = "IDLE"
            elif name == "START":
                self.radio.state = "READY"
            ack = self.radio.ack.get(name, self.ack(name))
            sample = b""
            if name in {"START", "STOP", "RESET"} or name == "STATUS" and not self.radio.omit_status:
                sample = self.sample()
            payload = ack + sample
            self.emit(payload[:13])
            self.emit(payload[13:])
        finally:
            self.writing = False

    def sent(self, command):
        return [stamp for stamp, data in self.writes if data == command]


async def eventually(predicate, timeout=3):
    async with asyncio.timeout(timeout):
        while not predicate():
            await asyncio.sleep(.01)


class ProtocolTest(unittest.TestCase):
    def test_fragmented_combined_and_bounded_notifications(self):
        decoder = ev.NotificationLines()
        self.assertEqual(list(decoder.feed(b'{"type":')), [])
        self.assertEqual(list(decoder.feed(b'"ack"}\r\n' + b"x" * 128 + b'{"a":1}\n'
                                           b'\xff\n[]\n{}\n{"a":2}\n')),
                         [{"type": "ack"}, {}, {"a": 2}])
        self.assertEqual(len(decoder.pending), 0)
        self.assertIsNone(ev.telemetry_values({"state": "IDLE", "line": True, "left": 0, "right": 0,
                                               "reason": "none"}))
        self.assertIsNone(ev.telemetry_values({"state": "PARKED", "line": 7, "left": 1, "right": 0,
                                               "reason": "none"}))

    def test_installed_gateway_loader_finds_example_connector(self):
        config = json.loads((ROOT / "gateway/ev_ble.example.json").read_text())
        kind = "house_c_ev_ble"
        with TemporaryDirectory(dir=ROOT / "tests") as temp:
            extension = Path(temp, kind)
            extension.mkdir()
            shutil.copyfile(ROOT / "gateway/house_c_ev_ble_connector.py", extension / "connector.py")
            with patch.object(TBModuleLoader, "PATHS", [temp]), patch.object(TBModuleLoader, "LOADED_CONNECTORS", {}):
                cls = TBModuleLoader.import_module(kind, "HouseCEvBleConnector")
            with patch.dict(cls.__init__.__globals__, init_logger=lambda *a, **k: logging.getLogger("test-ev-ble")):
                connector = cls(Gateway(), config, kind)
                self.assertEqual(connector.get_id(), config["id"])
                self.assertEqual(connector.get_type(), kind)
                self.assertTrue(connector.is_stopped())


class ConnectorTest(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.radio = Radio()
        self.gateway = Gateway()
        self.enterContext(patch.object(ev, "BleakScanner", SimpleNamespace(find_device_by_address=self.radio.find)))
        self.enterContext(patch.object(ev, "BleakClient", self.radio.client))
        self.enterContext(patch.object(ev, "RETRY_DELAYS", (.025, .04, .1)))
        self.enterContext(patch.object(ev, "ACK_TIMEOUT", .35))
        self.enterContext(patch.object(ev, "init_logger", return_value=logging.getLogger("test-ev-ble")))
        config = json.loads((ROOT / "gateway/ev_ble.example.json").read_text())
        self.initial_config = config
        self.connector = ev.HouseCEvBleConnector(self.gateway, config, "house_c_ev_ble")

    async def asyncTearDown(self):
        await asyncio.to_thread(self.connector.close)
        self.assertTrue(self.connector.is_stopped())
        self.assertFalse(self.radio.overlap)
        self.assertFalse(self.radio.connection_overlap)

    async def connect(self):
        self.connector.open()
        self.connector.open()
        await eventually(self.connector.is_connected)
        return self.radio.clients[-1]

    async def call(self, method, *args, **kwargs):
        return (await asyncio.to_thread(self.connector.server_side_rpc_handler, rpc(method, *args, **kwargs))).message

    async def test_device_contract_and_live_telemetry(self):
        self.assertEqual(await self.call("getVehicleStatus"), {"error": "ble_unavailable"})
        client = await self.connect()
        self.assertEqual(len(self.radio.clients), 1)
        self.assertEqual((client.address, client.timeout), (ev.ADDRESS, 30))
        self.assertEqual(self.radio.scans[0][1:], (ev.ADDRESS, 30))
        self.assertEqual(await self.call("startVehicle", device="house-c-consumer"), {"error": "unsupported_rpc_target"})
        self.assertEqual(await self.call("setScenario"), {"error": "unsupported_method"})
        self.assertEqual(await self.call("startVehicle", params="START\n"), {"error": "invalid_params"})
        self.radio.line = 4
        response = await self.call("getVehicleStatus")
        self.assertEqual(response["result"]["ack"], "accepted")
        self.assertEqual(response["result"]["telemetry"]["line"], 4)
        connector, connector_id, record = self.gateway.samples[-1]
        self.assertEqual((connector, connector_id), (self.initial_config["name"], self.initial_config["id"]))
        self.assertEqual(record["deviceName"], "ev-car")
        self.assertEqual(record["telemetry"][0]["values"], response["result"]["telemetry"])
        self.assertEqual(client.sent(b"START\n"), [])

    async def test_heartbeat_during_startup_and_driving_then_terminal_park(self):
        client = await self.connect()
        self.assertEqual(await self.call("startVehicle", 3, params=True),
                         {"result": {"command": "START", "ack": "accepted"}})
        await eventually(lambda: len(client.sent(b"HEARTBEAT\n")) == 2)
        self.radio.state = "DRIVING"
        moving = await self.call("getVehicleStatus")
        self.assertEqual(moving["result"]["telemetry"]["right"], -170)
        await eventually(lambda: len(client.sent(b"HEARTBEAT\n")) == 3)
        self.radio.state = "TURNING"
        self.assertEqual((await self.call("getVehicleStatus"))["result"]["telemetry"]["state"], "TURNING")
        await eventually(lambda: len(client.sent(b"HEARTBEAT\n")) == 4)
        times = client.sent(b"HEARTBEAT\n")
        self.assertTrue(all(.33 < end - start < .48 for start, end in zip(times, times[1:])), times)
        self.radio.state = "PARKED"
        parked = await self.call("getVehicleStatus")
        self.assertEqual(parked["result"]["telemetry"]["state"], "PARKED")
        await asyncio.sleep(.45)
        self.assertEqual(client.sent(b"HEARTBEAT\n"), times)
        self.assertEqual(await self.call("startVehicle", 4), {"error": "reset_required"})
        self.assertEqual(await self.call("resetVehicle"), {"result": {"command": "RESET", "ack": "accepted"}})
        self.assertEqual((await self.call("getVehicleStatus"))["result"]["telemetry"]["state"], "IDLE")
        self.assertEqual(await self.call("startVehicle", 3), {"error": "invalid_or_duplicate_start_id"})

    async def test_stop_bypasses_pending_start_ack(self):
        client = await self.connect()
        self.radio.ack["START"] = b""
        start = asyncio.create_task(self.call("startVehicle"))
        await eventually(lambda: bool(client.sent(b"START\n")))
        self.assertEqual(await self.call("stopVehicle"), {"result": {"command": "STOP", "ack": "accepted"}})
        self.assertFalse(start.done())
        client.loop.call_soon_threadsafe(client.emit, client.ack("START"))
        self.assertEqual(await start, {"result": {"command": "START", "ack": "accepted"}})
        await asyncio.sleep(.45)
        self.assertEqual(client.sent(b"HEARTBEAT\n"), [])
        self.assertEqual((await self.call("getVehicleStatus"))["result"]["telemetry"]["state"], "STOPPED")
        self.assertEqual(client.sent(b"\x00\nSTOP\n"), [])

    async def test_gatt_write_without_matching_arduino_ack_fails_and_is_never_replayed(self):
        client = await self.connect()
        self.radio.ack["START"] = client.ack("STATUS")
        self.assertEqual(await self.call("startVehicle", 99), {"error": "arduino_ack_timeout"})
        await eventually(lambda: len(self.radio.clients) == 2 and self.connector.is_connected())
        second = self.radio.clients[-1]
        self.assertTrue(client.released)
        self.assertTrue(client.unsubscribed)
        self.assertEqual(len(client.sent(b"\x00\nSTOP\n")), 1)
        self.assertEqual(second.sent(b"START\n"), [])
        self.assertEqual(second.sent(b"HEARTBEAT\n"), [])
        self.assertEqual(await self.call("startVehicle", 99), {"error": "invalid_or_duplicate_start_id"})
        self.assertEqual(second.sent(b"START\n"), [])

    async def test_link_drop_ignores_old_fragments_and_requires_fresh_start(self):
        first = await self.connect()
        await self.call("startVehicle", 7)
        first.loop.call_soon_threadsafe(first.emit, b'{"type":"telemetry"')
        first.loop.call_soon_threadsafe(first.drop)
        # BT24 returns before the firmware watchdog expires.
        await eventually(lambda: len(self.radio.clients) == 2 and self.connector.is_connected())
        second = self.radio.clients[-1]
        first.loop.call_soon_threadsafe(first.emit, b',"state":"IDLE","line":7,"left":0,"right":0,"reason":"none"}\n')
        self.assertEqual([data for _, data in second.writes], [b"STATUS\n", b"STOP\n", b"STATUS\n"])
        self.assertEqual((await self.call("getVehicleStatus"))["result"]["telemetry"]["state"], "STOPPED")
        self.assertFalse(any(record["telemetry"][0]["values"]["line"] == 7 for _, _, record in self.gateway.samples))
        self.assertEqual(await self.call("startVehicle", 8), {"error": "reset_required"})
        await self.call("resetVehicle")
        self.assertEqual((await self.call("getVehicleStatus"))["result"]["telemetry"]["state"], "IDLE")
        self.assertEqual(await self.call("startVehicle", 9),
                         {"result": {"command": "START", "ack": "accepted"}})
        self.assertEqual(len(second.sent(b"START\n")), 1)
        await self.call("stopVehicle")

    async def test_platform_disconnect_cuts_heartbeat_and_attempts_stop(self):
        client = await self.connect()
        await self.call("startVehicle")
        await eventually(lambda: bool(client.sent(b"HEARTBEAT\n")))
        self.gateway.online = False
        await eventually(lambda: client.released)
        self.assertEqual(len(client.sent(b"HEARTBEAT\n")), 1)
        self.assertEqual(len(client.sent(b"\x00\nSTOP\n")), 1)
        await eventually(self.connector.is_connected)
        self.assertEqual(self.radio.clients[-1].sent(b"START\n"), [])

    async def test_missing_heartbeat_ack_stops_without_transmitting_another_heartbeat(self):
        client = await self.connect()
        self.radio.ack["HEARTBEAT"] = b""
        await self.call("startVehicle")
        await eventually(lambda: client.released)
        self.assertEqual(len(client.sent(b"HEARTBEAT\n")), 1)
        self.assertEqual(len(client.sent(b"\x00\nSTOP\n")), 1)
        self.assertEqual(self.radio.state, "STOPPED")
        await eventually(self.connector.is_connected)
        self.assertEqual(self.radio.clients[-1].sent(b"START\n"), [])

    async def test_shutdown_stops_active_vehicle_and_releases_client(self):
        client = await self.connect()
        await self.call("startVehicle")
        await asyncio.to_thread(self.connector.close)
        self.assertTrue(client.unsubscribed)
        self.assertTrue(client.released)
        self.assertEqual(len(client.sent(b"\x00\nSTOP\n")), 1)
        self.assertEqual(self.radio.state, "STOPPED")
        self.assertEqual(await self.call("stopVehicle"), {"error": "ble_unavailable"})

    async def test_discovery_retry_cooldown(self):
        self.radio.missing = True
        self.connector.open()
        await eventually(lambda: len(self.radio.scans) >= 4)
        scans = [stamp for stamp, _, _ in self.radio.scans]
        # Windows event-loop timers can round to the system clock tick (~16 ms).
        self.assertGreaterEqual(scans[3] - scans[2], .08)
        self.assertEqual(await self.call("startVehicle"), {"error": "ble_unavailable"})
        self.radio.missing = False
        await eventually(self.connector.is_connected)
        self.assertEqual(self.radio.clients[0].sent(b"START\n"), [])

    async def test_no_reconnect_when_windows_cannot_release_client(self):
        client = await self.connect()
        self.radio.fail_disconnect = True
        client.loop.call_soon_threadsafe(client.drop)
        await eventually(lambda: not self.connector.is_connected())
        await asyncio.sleep(.2)
        self.assertFalse(self.connector.is_stopped())
        self.assertEqual(len(self.radio.clients), 1)
        self.assertEqual(await self.call("startVehicle"), {"error": "ble_unavailable"})

    async def test_status_ack_requires_a_new_frame_and_does_not_return_cached_data(self):
        await self.connect()
        self.radio.omit_status = True
        self.assertEqual(await self.call("getVehicleStatus", timeout=.12), {"error": "rpc_timeout"})

    async def test_write_failure_and_firmware_rejection_are_errors(self):
        first = await self.connect()
        self.radio.fail_writes.add("RESET")
        self.assertEqual(await self.call("resetVehicle"), {"error": "ble_error"})
        await eventually(lambda: first.released and self.connector.is_connected())
        second = self.radio.clients[-1]
        self.radio.ack["START"] = second.ack("START", ok=False, code="reset_required")
        self.assertEqual(await self.call("startVehicle"), {"error": "reset_required"})
        self.assertEqual(len(second.sent(b"START\n")), 1)


if __name__ == "__main__":
    unittest.main()
