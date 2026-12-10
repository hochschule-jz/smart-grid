"""BT24 UART transport for the ev-car child of gateway-c."""

import asyncio
from collections import OrderedDict
from concurrent.futures import CancelledError
import json
import math
import re
from threading import Event, Lock, Thread, current_thread
from time import monotonic

from bleak import BleakClient, BleakScanner
from bleak.exc import BleakError
from thingsboard_gateway.connectors.connector import Connector
from thingsboard_gateway.gateway.constant_enums import Status
from thingsboard_gateway.gateway.entities.converted_data import ConvertedData
from thingsboard_gateway.gateway.entities.rpc_request import RPCType
from thingsboard_gateway.gateway.entities.rpc_response import RPCResponse
from thingsboard_gateway.tb_utility.tb_logger import init_logger


DEVICE = "ev-car"
ADDRESS = "48:87:2D:C6:E0:6D"
SERVICE = "0000ffe0-0000-1000-8000-00805f9b34fb"
UART = "0000ffe1-0000-1000-8000-00805f9b34fb"
METHODS = {
    "startVehicle": "START",
    "stopVehicle": "STOP",
    "resetVehicle": "RESET",
    "getVehicleStatus": "STATUS",
}
ACTIVE = {"READY", "DRIVING", "RECOVERING", "TURNING"}
STATIONARY = {"IDLE", "STOPPED", "PARKED", "ERROR", "LINK_LOST"}
ACK_ERRORS = {"already_started", "reset_required", "invalid_command"}
DISCOVERY_TIMEOUT = 30
CONNECTION_TIMEOUT = 30
RETRY_DELAYS = (1, 2, 30)
STABLE_CONNECTION_SECONDS = 30
HEARTBEAT_INTERVAL = 0.4
WRITE_TIMEOUT = 1.2
ACK_TIMEOUT = 2
RPC_TIMEOUT = 4
TELEMETRY_TIMEOUT = 8
START_ID_TTL = 120
START_ID_CAPACITY = 256


class CommandError(Exception):
    """A stable error code safe to return to ThingsBoard."""


class CleanupError(Exception):
    """The OS did not confirm release of the BLE client."""


class NotificationLines:
    """Reassemble the firmware's 127-byte ASCII lines across notifications."""

    def __init__(self):
        self.pending = bytearray()
        self.discard = False

    def feed(self, chunk):
        for byte in chunk:
            if byte == 10:
                if self.pending and not self.discard:
                    try:
                        packet = json.loads(self.pending.decode("ascii"))
                    except (ValueError, RecursionError):
                        packet = None
                    if isinstance(packet, dict):
                        yield packet
                self.pending.clear()
                self.discard = False
            elif not self.discard:
                if len(self.pending) == 127:
                    self.pending.clear()
                    self.discard = True
                else:
                    self.pending.append(byte)


def telemetry_values(packet):
    state, line, left, right, reason = (packet.get(key) for key in
                                        ("state", "line", "left", "right", "reason"))
    if (not isinstance(state, str) or state not in ACTIVE | STATIONARY
            or type(line) is not int or not 0 <= line <= 7
            or any(type(effort) is not int or not -255 <= effort <= 255 for effort in (left, right))
            or state in STATIONARY and (left or right)
            or not isinstance(reason, str) or not re.fullmatch(r"[a-z_]{1,32}", reason)):
        return None
    return {"state": state, "line": line, "left": left, "right": right, "reason": reason}


class VehicleSession:
    """Owns the GATT operations and command correlation for one connection."""

    def __init__(self, client, connector):
        self.client = client
        self.connector = connector
        self.channel = None
        self.subscribed = False
        self.ready = False
        self.done = asyncio.Event()
        self.failure = "ble_disconnected"
        self.decoder = NotificationLines()
        self.write_lock = asyncio.Lock()
        self.pending = {}
        self.requests = set()
        self.telemetry_arrived = asyncio.Event()
        self.telemetry_seq = 0
        self.latest = None
        self.last_sample = monotonic()
        self.heartbeat = None
        self.needs_stop = False
        self.saw_active = False
        self.started_at = 0

    def fail(self, reason):
        if not self.done.is_set():
            self.failure = reason
            self.done.set()
            self.telemetry_arrived.set()
            for waiter in self.pending.values():
                if not waiter.done():
                    # A dropped link never leaves a caller waiting for the ACK deadline.
                    waiter.set_result(None)

    def notification(self, sender, chunk):
        if self.done.is_set() or sender.handle != self.channel.handle:
            return
        for packet in self.decoder.feed(chunk):
            if packet.get("type") == "ack":
                self._receive_ack(packet)
            elif packet.get("type") == "telemetry":
                snapshot = telemetry_values(packet)
                if snapshot is not None:
                    self._receive_telemetry(snapshot)

    def _receive_ack(self, packet):
        command = packet.get("cmd")
        code = packet.get("code")
        ok = packet.get("ok")
        if not isinstance(command, str) or not isinstance(code, str):
            return
        waiter = self.pending.get(command)
        if waiter is None or waiter.done():
            return
        if (ok is True and code == "accepted") or (ok is False and code in ACK_ERRORS):
            waiter.set_result(code)

    def _receive_telemetry(self, snapshot):
        self.latest = snapshot
        self.last_sample = monotonic()
        self.telemetry_seq += 1
        self.telemetry_arrived.set()
        state = snapshot["state"]
        if state in ACTIVE:
            self.saw_active = True
            self.needs_stop = True
            if self.ready and self.heartbeat is None and not self.requests & {"STOP", "RESET"}:
                self.fail("unexpected_active_state")
        elif state != "IDLE" or self.saw_active or self.last_sample - self.started_at >= 1:
            # An IDLE frame already in the UART when START was sent may arrive first.
            self.needs_stop = False
            self.cancel_heartbeat()
        self.connector.publish(snapshot)

    async def command(self, name):
        waiter = None
        written = False
        try:
            async with self.write_lock:
                if self.done.is_set():
                    raise CommandError(self.failure)
                if name == "HEARTBEAT" and self.heartbeat is not asyncio.current_task():
                    return
                if name in self.pending:
                    raise CommandError("rpc_busy")
                if name == "START":
                    if self.heartbeat is not None or "HEARTBEAT" in self.pending or self.requests & {"STOP", "RESET"}:
                        raise CommandError("rpc_busy")
                    if not self.latest or self.latest["state"] != "IDLE" or self.needs_stop:
                        raise CommandError("reset_required")
                    if not self.connector.cloud_connected():
                        raise CommandError("gateway_offline")
                    self.saw_active = False
                    self.needs_stop = True
                    self.started_at = monotonic()
                    self.heartbeat = asyncio.create_task(self._keepalive())
                sequence = self.telemetry_seq
                waiter = asyncio.get_running_loop().create_future()
                self.pending[name] = waiter
                async with asyncio.timeout(WRITE_TIMEOUT):
                    await self.client.write_gatt_char(self.channel, (name + "\n").encode("ascii"), response=True)
                written = True
            # Match the command echoed by Arduino, independently of other in-flight commands.
            async with asyncio.timeout(ACK_TIMEOUT):
                code = await waiter
            if self.done.is_set():
                raise CommandError(self.failure)
            if code != "accepted":
                if name in {"START", "STOP", "RESET"}:
                    self.cancel_heartbeat()
                    self.fail("movement_command_rejected")
                raise CommandError(code)
            if name in {"STOP", "RESET"}:
                self.needs_stop = False
            return sequence
        except TimeoutError as exc:
            reason = "arduino_ack_timeout" if written else "ble_write_timeout"
            self.fail(reason)
            raise CommandError(reason) from exc
        except (BleakError, OSError) as exc:
            self.fail("ble_error")
            raise CommandError("ble_error") from exc
        except asyncio.CancelledError:
            if waiter is not None:
                # The firmware echoes names without transaction IDs. Retire the session
                # before accepting another command after an ambiguous cancellation.
                self.fail("command_interrupted")
            raise
        finally:
            if waiter is not None:
                self.pending.pop(name)
                waiter.cancel()

    async def status(self):
        sequence = await self.command("STATUS")
        while self.telemetry_seq <= sequence:
            self.telemetry_arrived.clear()
            if self.done.is_set():
                raise CommandError(self.failure)
            await self.telemetry_arrived.wait()
        if self.done.is_set():
            raise CommandError(self.failure)
        return self.latest.copy()

    def cancel_heartbeat(self):
        # An ordinary stop lets an in-flight heartbeat ACK settle. The write lock
        # checks this reference so a waiting heartbeat cannot write after STOP/RESET.
        self.heartbeat = None

    async def _keepalive(self):
        loop = asyncio.get_running_loop()
        own_task = asyncio.current_task()
        due = loop.time() + HEARTBEAT_INTERVAL
        try:
            while self.heartbeat is own_task and not self.done.is_set():
                await asyncio.sleep(max(0, due - loop.time()))
                if self.heartbeat is not own_task or self.done.is_set():
                    return
                if not self.connector.cloud_connected():
                    self.fail("gateway_offline")
                    return
                due += HEARTBEAT_INTERVAL
                async with asyncio.timeout_at(due):
                    await self.command("HEARTBEAT")
        except (TimeoutError, CommandError):
            self.fail("heartbeat_failed")
        finally:
            if self.heartbeat is own_task:
                self.heartbeat = None

    async def request(self, name, deadline):
        if self.done.is_set():
            raise CommandError(self.failure)
        if monotonic() >= deadline:
            raise CommandError("rpc_timeout")
        if name in self.requests or (name in {"START", "RESET"} and self.requests & {"START", "STOP", "RESET"}):
            raise CommandError("rpc_busy")
        self.requests.add(name)
        try:
            if name in {"STOP", "RESET"}:
                self.cancel_heartbeat()
            async with asyncio.timeout(max(0, deadline - monotonic())):
                if name == "STATUS":
                    return {"command": name, "ack": "accepted", "telemetry": await self.status()}
                await self.command(name)
                return {"command": name, "ack": "accepted"}
        except TimeoutError as exc:
            self.fail("rpc_timeout")
            raise CommandError("rpc_timeout") from exc
        finally:
            self.requests.remove(name)


class HouseCEvBleConnector(Thread, Connector):
    def __init__(self, gateway, config, connector_type):
        super().__init__(name=config["name"], daemon=True)
        self._gateway = gateway
        self._config = config
        self._type = connector_type
        self._address = config.get("address", ADDRESS)
        if not isinstance(self._address, str) or not re.fullmatch(r"(?:[\da-fA-F]{2}:){5}[\da-fA-F]{2}", self._address):
            raise ValueError("Configure a Windows BT24 address")
        if config.get("deviceName", DEVICE) != DEVICE or config.get("characteristic", UART) != UART:
            raise ValueError("The House C BLE transport expects ev-car and FFE1")
        self._log = init_logger(gateway, "house_c_ev_ble", config.get("logLevel", "INFO"),
                                enable_remote_logging=False, is_connector_logger=True)
        self._lock = Lock()
        self._closing = Event()
        self._loop = None
        self._shutdown = None
        self._session = None
        self._start_ids = OrderedDict()
        self._rpc_slots = set()

    def open(self):
        with self._lock:
            if self.ident is None and not self._closing.is_set():
                self.start()

    def close(self):
        with self._lock:
            self._closing.set()
            if self._loop is not None:
                self._loop.call_soon_threadsafe(self._shutdown.set)
        if self.ident is not None and current_thread() is not self:
            self.join(timeout=10)
            if self.is_alive():
                self._log.error("EV BLE worker did not stop within 10 seconds")

    def get_id(self):
        return self._config["id"]

    def get_name(self):
        return self.name

    def get_type(self):
        return self._type

    def get_config(self):
        return self._config

    def is_connected(self):
        with self._lock:
            return self._available()

    def _available(self):
        session = self._session
        return (not self._closing.is_set() and session is not None and session.ready
                and not session.done.is_set())

    def is_stopped(self):
        return not self.is_alive()

    def on_attributes_update(self, content):
        return None

    def cloud_connected(self):
        return self._gateway.tb_client.is_connected()

    def publish(self, snapshot):
        data = ConvertedData(DEVICE)
        data.add_to_telemetry(snapshot.copy())
        try:
            status = self._gateway.send_to_storage(self.get_name(), self.get_id(), data)
            if status != Status.SUCCESS:
                self._log.warning("Gateway storage rejected ev-car telemetry")
        except Exception as exc:
            self._log.error("ev-car telemetry publish failed (%s)", type(exc).__name__)

    def _reserve_start_id(self, request_id):
        now = monotonic()
        while self._start_ids and next(iter(self._start_ids.values())) <= now:
            self._start_ids.popitem(last=False)
        if type(request_id) is not int or request_id in self._start_ids:
            raise CommandError("invalid_or_duplicate_start_id")
        if len(self._start_ids) >= START_ID_CAPACITY:
            raise CommandError("rpc_busy")
        self._start_ids[request_id] = now + START_ID_TTL

    def _submit(self, name, request_id, timeout):
        budget = min(timeout, RPC_TIMEOUT) if type(timeout) in (int, float) else RPC_TIMEOUT
        if budget <= 0 or not math.isfinite(budget):
            raise CommandError("rpc_timeout")
        deadline = monotonic() + budget
        with self._lock:
            if not self._available():
                raise CommandError("ble_unavailable")
            if name in self._rpc_slots:
                raise CommandError("rpc_busy")
            if name == "START":
                self._reserve_start_id(request_id)
            self._rpc_slots.add(name)
            work = asyncio.run_coroutine_threadsafe(self._session.request(name, deadline), self._loop)
        try:
            return work.result(timeout=budget + 0.1)
        except TimeoutError as exc:
            work.cancel()
            raise CommandError("rpc_timeout") from exc
        except CancelledError as exc:
            raise CommandError("ble_unavailable") from exc
        finally:
            with self._lock:
                self._rpc_slots.remove(name)

    def server_side_rpc_handler(self, rpc_request):
        device = getattr(rpc_request, "device_name", None)
        response = RPCResponse(rpc_request.id, device=device)
        try:
            if rpc_request.rpc_type != RPCType.DEVICE or device != DEVICE:
                raise CommandError("unsupported_rpc_target")
            name = METHODS.get(rpc_request.method_name)
            if name is None:
                raise CommandError("unsupported_method")
            params = rpc_request.params
            if params is not None and params is not True and params != {}:
                raise CommandError("invalid_params")
            result = self._submit(name, rpc_request.id, rpc_request.timeout)
        except CommandError as exc:
            response.set_error_msg(str(exc))
            if rpc_request.rpc_type == RPCType.DEVICE and device == DEVICE:
                self._log.debug("EV RPC failed (%s)", str(exc))
        else:
            response.set_message(result)
            self._log.debug("Arduino acknowledged %s", name)
        return response

    async def _release(self, session):
        session.fail("ble_unavailable")
        session.cancel_heartbeat()
        if session.channel is not None and session.client.is_connected:
            try:
                # Let any in-flight write finish before issuing STOP or unsubscribing.
                async with asyncio.timeout(2 * WRITE_TIMEOUT + 0.1):
                    async with session.write_lock:
                        if session.needs_stop and session.client.is_connected:
                            # NUL then LF invalidates a partial UART command before STOP.
                            await session.client.write_gatt_char(session.channel, b"\x00\nSTOP\n", response=True)
                            self._log.info("Cleanup STOP written; firmware acknowledgement unavailable")
            except (BleakError, OSError) as exc:
                self._log.warning("BLE writes could not be drained (%s); firmware heartbeat timeout applies",
                                  type(exc).__name__)
        if session.subscribed and session.client.is_connected:
            try:
                async with asyncio.timeout(2):
                    await session.client.stop_notify(session.channel)
            except (BleakError, OSError) as exc:
                self._log.warning("BLE unsubscribe failed (%s)", type(exc).__name__)
        try:
            async with asyncio.timeout(4):
                await session.client.disconnect()
        except (BleakError, OSError) as exc:
            raise CleanupError from exc
        if session.client.is_connected:
            raise CleanupError

    async def _connect_and_serve(self, mark_ready):
        async with asyncio.timeout(DISCOVERY_TIMEOUT):
            device = await BleakScanner.find_device_by_address(self._address, timeout=DISCOVERY_TIMEOUT)
        if device is None:
            raise CommandError("advertisement_missing")
        client = BleakClient(device, timeout=CONNECTION_TIMEOUT,
                             disconnected_callback=lambda _: session.fail("ble_disconnected"))
        session = VehicleSession(client, self)
        try:
            async with asyncio.timeout(CONNECTION_TIMEOUT):
                await client.connect()
                service = client.services.get_service(SERVICE)
                session.channel = service.get_characteristic(UART) if service else None
                if session.channel is None or not {"read", "write", "notify"} <= set(session.channel.properties):
                    raise CommandError("ffe1_unavailable")
                await client.start_notify(session.channel, session.notification)
                session.subscribed = True
            async with asyncio.timeout(RPC_TIMEOUT):
                snapshot = await session.status()
                if snapshot["state"] in ACTIVE:
                    # A previous controller may have lost its connection mid-maneuver.
                    await session.command("STOP")
                    if (await session.status())["state"] not in STATIONARY:
                        raise CommandError("vehicle_still_active")
            with self._lock:
                session.ready = True
                self._session = session
            self._log.info("EV BLE ready; ev-car telemetry received on FFE1")
            stable_at = monotonic() + STABLE_CONNECTION_SECONDS
            while not session.done.is_set():
                try:
                    await asyncio.wait_for(session.done.wait(), timeout=1)
                except TimeoutError:
                    if monotonic() - session.last_sample >= TELEMETRY_TIMEOUT:
                        session.fail("telemetry_timeout")
                    elif stable_at is not None and monotonic() >= stable_at:
                        mark_ready()
                        stable_at = None
            raise CommandError(session.failure)
        finally:
            with self._lock:
                self._session = None
            cleanup = asyncio.create_task(self._release(session))
            try:
                await asyncio.shield(cleanup)
            except asyncio.CancelledError:
                await cleanup
                raise

    async def _supervise(self):
        failures = 0

        def mark_ready():
            nonlocal failures
            failures = 0

        while True:
            try:
                self._log.info("Scanning for BT24 (attempt %d/%d)", failures + 1, len(RETRY_DELAYS))
                await self._connect_and_serve(mark_ready)
            except CleanupError:
                self._log.error("BLE client release failed; restart the connector to reconnect")
                # Stay unavailable until close. Gateway must not replace this worker
                # while the old Windows GATT handle might still be held.
                await asyncio.Future()
            except (CommandError, OSError, BleakError) as exc:
                delay = RETRY_DELAYS[failures]
                failures = (failures + 1) % len(RETRY_DELAYS)
                self._log.warning("EV BLE session ended (%s); retry in %gs",
                                  str(exc) if isinstance(exc, CommandError) else type(exc).__name__, delay)
                await asyncio.sleep(delay)

    async def _main(self):
        with self._lock:
            self._loop = asyncio.get_running_loop()
            self._shutdown = asyncio.Event()
            if self._closing.is_set():
                self._shutdown.set()
        supervisor = asyncio.create_task(self._supervise())
        shutdown = asyncio.create_task(self._shutdown.wait())
        try:
            await asyncio.wait((supervisor, shutdown), return_when=asyncio.FIRST_COMPLETED)
        finally:
            shutdown.cancel()
            supervisor.cancel()
            await asyncio.gather(shutdown, return_exceptions=True)
            try:
                await supervisor
            except asyncio.CancelledError:
                pass
            finally:
                with self._lock:
                    self._loop = None

    def run(self):
        try:
            asyncio.run(self._main())
        except Exception as exc:
            self._log.error("EV BLE worker stopped after an unexpected %s", type(exc).__name__)
