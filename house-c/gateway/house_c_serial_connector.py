"""House C's single-owner serial transport for ThingsBoard Gateway 3.8.7."""

import json
import re
from collections import deque
from concurrent.futures import Future
from dataclasses import dataclass
from datetime import datetime, timezone
from logging import ERROR, INFO, WARNING
from threading import Event, Lock, Thread, current_thread
from time import monotonic
from uuid import uuid4

import serial
from thingsboard_gateway.connectors.connector import Connector
from thingsboard_gateway.extensions.serial.json_line_converter import JsonLineUplinkConverter
from thingsboard_gateway.gateway.entities.rpc_request import RPCType
from thingsboard_gateway.gateway.entities.rpc_response import RPCResponse
from thingsboard_gateway.tb_utility.tb_logger import init_logger


DEVICE = "house-c-consumer"
BOOLEAN_METHODS = ("setVehiclePresent", "setCharging")
MOMENTARY_METHODS = (
    "startSimulation", "pauseSimulation", "resumeSimulation", "stopSimulation", "resetSimulation"
)
METHODS = (*BOOLEAN_METHODS, *MOMENTARY_METHODS, "setScenario")
SCENARIOS = ("v2h", "h2v", "auto")
SIMULATION_STATES = ("uninitialized", "ready", "running", "paused", "stopped", "blocked", "completed", "error")
SYSTEM_STATES = (
    "initializing", "ready", "waiting_for_vehicle", "vehicle_detected", "vehicle_departed",
    "v2h_active", "h2v_active", "auto_idle", "paused", "completed", "stopped", "blocked", "error",
)

READ_SIZE = 256
MAX_FRAME = 1024
QUEUE_SIZE = 16
QUEUE_TTL = 2.0
READ_TIMEOUT = 0.05
WRITE_TIMEOUT = 1.0
STARTUP_DELAY = 1.0
TELEMETRY_TIMEOUT = 15.0
MIN_BACKOFF = 0.5
MAX_BACKOFF = 8.0


def firmware_snapshot(frame):
    try:
        snapshot = json.loads(frame.decode("utf-8"))
    except (ValueError, RecursionError):
        return None
    if (
        isinstance(snapshot, dict)
        and snapshot.get("system_status") in SYSTEM_STATES
        and snapshot.get("simulation_status") in SIMULATION_STATES
        and snapshot.get("scenario") in ("unset", *SCENARIOS)
        and type(snapshot.get("car_present")) is bool
        and snapshot.get("command_status") in ("none", "applied", "rejected")
        and isinstance(snapshot.get("command_reason"), str)
    ):
        return snapshot
    return None


def command_bytes(method, params):
    if method in BOOLEAN_METHODS:
        valid = type(params) is bool
    elif method in MOMENTARY_METHODS:
        valid = params is True
    else:
        valid = params in SCENARIOS
    if not valid:
        return None
    return (json.dumps({"method": method, "params": params}, separators=(",", ":")) + "\n").encode("ascii")


@dataclass
class PendingWrite:
    request_id: int | str
    method: str
    data: bytes
    connection: str
    expires: float
    result: Future


class HouseCSerialConnector(Thread, Connector):
    def __init__(self, gateway, config, connector_type):
        super().__init__(name=config["name"], daemon=True)
        devices = config.get("devices", [])
        if len(devices) != 1 or devices[0].get("deviceName", devices[0].get("name")) != DEVICE:
            raise ValueError(f"Configure exactly one device named {DEVICE}")
        device = devices[0]
        self._port_name = device.get("port", "COM3")
        if not isinstance(self._port_name, str) or not re.fullmatch(r"COM[1-9][0-9]*", self._port_name, re.IGNORECASE):
            raise ValueError("Configure a Windows COM port for House C")
        self._port_name = self._port_name.upper()
        if device.get("baudrate", 9600) != 9600 or device.get("delimiter", "\n") != "\n":
            raise ValueError("House C requires 9600 baud and LF framing")
        rpc_config = device.get("serverSideRpc", [])
        if (
            len(rpc_config) != len(METHODS)
            or {entry.get("method") for entry in rpc_config} != set(METHODS)
            or any(entry.get("withResponse", False) for entry in rpc_config)
        ):
            raise ValueError("Configure the eight House C RPC methods with withResponse disabled")
        self._dtr = device.get("dtr", False)
        self._rts = device.get("rts", False)
        if type(self._dtr) is not bool or type(self._rts) is not bool:
            raise ValueError("DTR and RTS states must be boolean")
        self._gateway = gateway
        self._config = config
        self._type = connector_type
        self._log = init_logger(gateway, "house_c_serial_reliable", config.get("logLevel", "INFO"),
                                enable_remote_logging=False, is_connector_logger=True)
        self._uplink = JsonLineUplinkConverter(device, self._log)
        self._lock = Lock()
        self._stop_requested = Event()
        self._launched = False
        self._pending = deque()
        self._connection = None
        self._ready = False

    def _event(self, level, message, *args):
        now = datetime.now(timezone.utc).isoformat(timespec="milliseconds")
        self._log.log(level, "%s device=%s " + message, now, DEVICE, *args)

    def open(self):
        with self._lock:
            if not self._launched and not self._stop_requested.is_set():
                self.start()
                self._launched = True

    def close(self):
        with self._lock:
            self._stop_requested.set()
            self._discard_pending("connector_stopped")
            launched = self._launched
        if launched and current_thread() is not self:
            self.join()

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
            return self._ready and not self._stop_requested.is_set()

    def is_stopped(self):
        return not self.is_alive()

    def on_attributes_update(self, content):
        # House C accepts device RPC and publishes telemetry.
        return None

    def server_side_rpc_handler(self, rpc_request):
        response = RPCResponse(rpc_request.id, device=rpc_request.device_name)
        if rpc_request.rpc_type != RPCType.DEVICE or rpc_request.device_name != DEVICE:
            response.set_error_msg("unsupported_rpc_target")
            return response
        method = rpc_request.method_name
        request_id = rpc_request.id if type(rpc_request.id) is int else "unknown"
        with self._lock:
            connection = self._connection
        self._event(INFO, "rpc_received connection=%s id=%s method=%s",
                    connection, request_id, method if method in METHODS else "unsupported")
        if method not in METHODS:
            response.set_error_msg("unsupported_method")
            return response
        data = command_bytes(method, rpc_request.params)
        if data is None:
            response.set_error_msg("invalid_params")
            return response
        result = self._submit(request_id, method, data, connection, rpc_request.timeout)
        if "error" in result:
            self._event(INFO, "rpc_transport_error connection=%s id=%s method=%s error=%s",
                        connection, request_id, method, result["error"])
            response.set_error_msg(result["error"])
        else:
            response.set_message(result)
        return response

    def _submit(self, request_id, method, data, connection, timeout):
        # Gateway 3.8.7 exposes the request timeout in seconds. Cap local queue residence separately.
        ttl = min(QUEUE_TTL, timeout) if type(timeout) in (float, int) and timeout > 0 else QUEUE_TTL
        expires = monotonic() + ttl
        with self._lock:
            if self._stop_requested.is_set():
                return {"error": "connector_stopped"}
            if connection is None or self._connection is None:
                return {"error": "port_unavailable"}
            if connection != self._connection:
                return {"error": "connection_changed"}
            if not self._ready:
                return {"error": "firmware_not_ready"}
            if len(self._pending) >= QUEUE_SIZE:
                return {"error": "queue_full"}
            command = PendingWrite(request_id, method, data, connection, expires, Future())
            self._pending.append(command)

        try:
            return command.result.result(timeout=max(0, expires - monotonic()))
        except TimeoutError:
            with self._lock:
                if command in self._pending:
                    self._pending.remove(command)
                    return {"error": "queue_expired"}
            # A write which started in time may still be in the OS. Its outcome is uncertain
            # if the driver exceeds its configured timeout. The command is never sent again.
            try:
                return command.result.result(timeout=WRITE_TIMEOUT + READ_TIMEOUT)
            except TimeoutError:
                return {"error": "write_outcome_unknown"}

    def _discard_pending(self, reason):
        # Call while holding the state lock.
        while self._pending:
            self._pending.popleft().result.set_result({"error": reason})

    def _write_next(self, port, connection):
        with self._lock:
            if self._stop_requested.is_set() or not self._ready:
                return True
            now = monotonic()
            while self._pending and self._pending[0].expires <= now:
                self._pending.popleft().result.set_result({"error": "queue_expired"})
            if not self._pending:
                return True
            command = self._pending.popleft()
        if command.connection != connection:
            command.result.set_result({"error": "connection_changed"})
            return True

        requested = len(command.data)
        actual = None
        try:
            actual = port.write(command.data)
            error = None if actual == requested else "serial_short_write"
        except OSError as exc:  # Includes pySerial's serial and timeout exceptions.
            error = type(exc).__name__

        if error is not None:
            with self._lock:
                self._ready = False
                self._discard_pending("connection_lost")
            self._event(ERROR, "write_failed connection=%s id=%s method=%s requested=%d written=%s cause=%s",
                        connection, command.request_id, command.method, requested, actual, error)
            code = "serial_short_write" if actual is not None else "serial_write_failed"
            command.result.set_result({"error": f"{code} (requested={requested}, written={actual})"})
            return False

        self._event(INFO, "write_complete connection=%s id=%s method=%s requested=%d written=%d",
                    connection, command.request_id, command.method, requested, actual)
        command.result.set_result({"transport": "written", "requested_bytes": requested, "written_bytes": actual,
                                   "arduino_execution": "unconfirmed"})
        return True

    def _publish(self, frame, snapshot, connection):
        self._event(INFO, "telemetry_valid connection=%s bytes=%d system_status=%s simulation_status=%s",
                    connection, len(frame) + 1, snapshot["system_status"], snapshot["simulation_status"])
        try:
            converted = self._uplink.convert(None, frame)
            self._gateway.send_to_storage(self.get_name(), self.get_id(), converted)
        except Exception as exc:
            self._event(ERROR, "telemetry_publish_failed connection=%s cause=%s", connection, type(exc).__name__)

    def _frames(self, port, connection):
        buffer = bytearray()
        overflow = False
        while not self._stop_requested.is_set():
            chunk = port.read(READ_SIZE)
            for byte in chunk:
                if byte == 10:
                    if buffer and not overflow:
                        yield bytes(buffer)
                    buffer.clear()
                    overflow = False
                elif not overflow:
                    if len(buffer) == MAX_FRAME:
                        overflow = True
                        buffer.clear()
                        self._event(WARNING, "telemetry_frame_too_long connection=%s", connection)
                    else:
                        buffer.append(byte)
            # Service writes even if the latest read timed out or contained only part of a frame.
            yield None

    def _serve(self, port, connection):
        last_valid = monotonic()
        not_before = last_valid + STARTUP_DELAY
        initializing = False
        for frame in self._frames(port, connection):
            now = monotonic()
            if frame is None:
                if now - last_valid >= TELEMETRY_TIMEOUT:
                    self._event(WARNING, "telemetry_timeout connection=%s", connection)
                    return
                if not self._write_next(port, connection):
                    return
                continue
            snapshot = firmware_snapshot(frame)
            if snapshot is None:
                self._event(WARNING, "telemetry_invalid connection=%s bytes=%d", connection, len(frame) + 1)
                continue
            last_valid = now
            boot = snapshot["system_status"] == "initializing"
            became_ready = False
            with self._lock:
                if boot:
                    self._ready = False
                    self._discard_pending("firmware_initializing")
                elif not self._ready and now >= not_before and not self._stop_requested.is_set():
                    self._ready = True
                    became_ready = True
            if boot and not initializing:
                self._event(INFO, "firmware_initializing connection=%s", connection)
            initializing = boot
            self._publish(frame, snapshot, connection)
            if became_ready:
                self._event(INFO, "rpc_ready connection=%s", connection)

    def _run_connection(self, connection, delay):
        port = None
        operation = "open"
        self._event(INFO, "port_open_attempt connection=%s port=%s dtr=%s rts=%s",
                    connection, self._port_name, self._dtr, self._rts)
        try:
            port = serial.Serial(port=None, baudrate=9600, bytesize=serial.EIGHTBITS,
                                 parity=serial.PARITY_NONE, stopbits=serial.STOPBITS_ONE,
                                 timeout=READ_TIMEOUT, write_timeout=WRITE_TIMEOUT,
                                 xonxoff=False, rtscts=False, dsrdtr=False, exclusive=True)
            port.dtr = self._dtr
            port.rts = self._rts
            port.port = self._port_name
            port.open()
            with self._lock:
                self._connection = connection
            self._event(INFO, "port_open connection=%s port=%s", connection, self._port_name)
            operation = "read"
            self._serve(port, connection)
        except OSError as exc:
            self._event(WARNING, "serial_error connection=%s operation=%s cause=%s",
                        connection, operation, type(exc).__name__)
        finally:
            with self._lock:
                if self._ready:
                    delay = MIN_BACKOFF
                self._ready = False
                self._connection = None
                reason = "connector_stopped" if self._stop_requested.is_set() else "connection_lost"
                self._discard_pending(reason)
            if port is not None:
                try:
                    port.close()
                    self._event(INFO, "port_closed connection=%s port=%s", connection, self._port_name)
                except OSError as exc:
                    self._event(ERROR, "port_close_failed connection=%s cause=%s", connection, type(exc).__name__)
                    # Do not open a new handle while release of the original is uncertain.
                    self._stop_requested.set()
        return delay

    def run(self):
        session = uuid4().hex[:12]
        self._event(INFO, "worker_started session=%s", session)
        attempt = 0
        delay = MIN_BACKOFF
        try:
            while not self._stop_requested.is_set():
                attempt += 1
                connection = f"{session}-{attempt}"
                delay = self._run_connection(connection, delay)
                if not self._stop_requested.is_set():
                    self._event(INFO, "reconnect_scheduled connection=%s delay_s=%.2f", connection, delay)
                    self._stop_requested.wait(delay)
                delay = min(delay * 2, MAX_BACKOFF)
        finally:
            self._event(INFO, "worker_stopped session=%s", session)
