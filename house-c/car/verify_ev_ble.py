"""Verify House C's BT24 link directly, with an opt-in lifted-wheel exercise."""

import argparse
import asyncio
from contextlib import asynccontextmanager
import json
import logging


ADDRESS = "48:87:2D:C6:E0:6D"
SERVICE = "0000ffe0-0000-1000-8000-00805f9b34fb"
UART = "0000ffe1-0000-1000-8000-00805f9b34fb"
DISCOVERY_TIMEOUT = 30
CONNECTION_TIMEOUT = 30
MAX_ATTEMPTS = 3
RETRY_DELAY = 1
CLEANUP_TIMEOUT = 10
HEARTBEAT_INTERVAL = 0.4
STATUS_INTERVAL = 0.25
STATE_TIMEOUT = 3
PREFLIGHT_TIMEOUT = 10
DRIVING_TIMEOUT = 12
GATT_WRITE_TIMEOUT = 2
ACK_TIMEOUT = 2
TRACKING_PATTERNS = {1, 2, 3, 4, 6}
LOG = logging.getLogger(__name__)


class NotificationLines:
    """Reassemble UART lines independently of ATT notification boundaries."""

    def __init__(self):
        self.pending = bytearray()
        self.discard = False

    def feed(self, chunk):
        for byte in chunk:
            if byte == 10:
                if self.pending and not self.discard:
                    try:
                        data = json.loads(self.pending.decode("ascii"))
                    except (ValueError, RecursionError):
                        data = None
                    if isinstance(data, dict):
                        yield data
                self.pending.clear()
                self.discard = False
            elif not self.discard:
                if len(self.pending) == 127:
                    self.pending.clear()
                    self.discard = True
                else:
                    self.pending.append(byte)


@asynccontextmanager
async def connected_bt24(address, notification):
    from bleak import BleakClient, BleakScanner
    from bleak.exc import BleakError

    active_client = None
    for attempt in range(1, MAX_ATTEMPTS + 1):
        client = None
        subscribed = None
        stage = "discovery"
        try:
            try:
                LOG.info("Attempt %d/%d: scanning for %s for up to %ds",
                         attempt, MAX_ATTEMPTS, address, DISCOVERY_TIMEOUT)
                device = await BleakScanner.find_device_by_address(address, timeout=DISCOVERY_TIMEOUT)
                if device is None:
                    raise TimeoutError(f"No BT24 advertisement found for {address} after {DISCOVERY_TIMEOUT}s")
                LOG.info("Discovered %s at %s", device.name or "BT24", device.address)

                stage = "GATT connection"
                client = BleakClient(device, timeout=CONNECTION_TIMEOUT)

                def relay(sender, chunk, source=client):
                    if active_client is source:
                        notification(sender, chunk)

                LOG.info("Opening GATT session for %s, timeout %ds", device.address, CONNECTION_TIMEOUT)
                async with asyncio.timeout(CONNECTION_TIMEOUT):
                    await client.connect()
                    LOG.info("GATT connected to %s", device.address)
                    service = client.services.get_service(SERVICE)
                    channel = service.get_characteristic(UART) if service else None
                    if channel is None or not {"read", "write", "notify"} <= set(channel.properties):
                        raise RuntimeError("FFE1 did not expose the expected read, write and notify properties")
                    stage = "FFE1 notification subscription"
                    await client.start_notify(channel, relay)
                    subscribed = channel
            except (BleakError, OSError) as exc:
                LOG.warning("Attempt %d/%d failed during %s: %s", attempt, MAX_ATTEMPTS, stage,
                            str(exc) or type(exc).__name__)
                if attempt == MAX_ATTEMPTS:
                    raise
            else:
                active_client = client
                LOG.info("Subscribed to FFE1 notifications")
                # Exercise failures after this point never restart connection setup.
                yield client, channel
                return
        finally:
            active_client = None
            if client is not None:
                try:
                    if subscribed is not None and client.is_connected:
                        try:
                            await asyncio.wait_for(client.stop_notify(subscribed), CLEANUP_TIMEOUT)
                            LOG.info("Stopped FFE1 notifications")
                        except (BleakError, OSError) as exc:
                            LOG.warning("Could not stop FFE1 notifications: %s", exc)
                finally:
                    try:
                        await asyncio.wait_for(client.disconnect(), CLEANUP_TIMEOUT)
                    except (BleakError, OSError) as exc:
                        LOG.error("Could not cleanly disconnect %s: %s", address, exc)
                        raise
                    LOG.info("Disconnected BLE client for %s", address)
        LOG.info("Waiting %ds before the next connection attempt", RETRY_DELAY)
        await asyncio.sleep(RETRY_DELAY)


async def verify(address, exercise):
    from bleak.exc import BleakError

    decoder = NotificationLines()
    write_lock = asyncio.Lock()
    pending = {}
    unconfirmed = set()
    latest = {}
    telemetry_sequence = 0
    telemetry_arrived = asyncio.Event()
    received_notification = False
    start_sent = False

    def notification(sender, chunk):
        nonlocal latest, telemetry_sequence, received_notification
        if not received_notification:
            LOG.info("Received first FFE1 notification (%d bytes)", len(chunk))
            received_notification = True
        LOG.debug("FFE1 notification fragment: %d bytes", len(chunk))
        for packet in decoder.feed(chunk):
            print(json.dumps(packet), flush=True)
            if packet.get("type") == "telemetry":
                latest = packet
                telemetry_sequence += 1
                telemetry_arrived.set()
            elif packet.get("type") == "ack":
                name = packet.get("cmd")
                LOG.info("Arduino acknowledgement for %s: ok=%s, code=%s",
                         name, packet.get("ok"), packet.get("code"))
                waiter = pending.get(name) if isinstance(name, str) else None
                if waiter is not None and not waiter.done():
                    waiter.set_result(packet)

    async with connected_bt24(address, notification) as (client, channel):
        loop = asyncio.get_running_loop()

        async def write(data):
            await asyncio.wait_for(client.write_gatt_char(channel, data, response=True), GATT_WRITE_TIMEOUT)

        async def command(name, *, fragmented=False):
            nonlocal start_sent
            data = (name + "\n").encode("ascii")
            waiter = loop.create_future()
            sent = False
            try:
                async with write_lock:
                    if name in pending or name in unconfirmed or (name == "START" and start_sent):
                        raise RuntimeError(f"Cannot safely send {name} again on this connection")
                    pending[name] = waiter
                    sent = True
                    if name == "START":
                        start_sent = True
                    LOG.info("Sending %s%s", name, " in two fragments" if fragmented else "")
                    for part in (data[:3], data[3:]) if fragmented else (data,):
                        await write(part)
                # The firmware ACK names the command. Do not hold the GATT lock while
                # waiting for it, so a pending STATUS or START cannot block HEARTBEAT.
                try:
                    ack = await asyncio.wait_for(waiter, ACK_TIMEOUT)
                except TimeoutError as exc:
                    raise TimeoutError(f"No Arduino acknowledgement for {name}; command was not replayed") from exc
                if ack.get("ok") is not True:
                    raise RuntimeError(f"Unexpected {name} acknowledgement: {ack}")
            finally:
                if sent:
                    del pending[name]
                    if not waiter.done() or waiter.cancelled():
                        unconfirmed.add(name)
                waiter.cancel()

        async def fresh_telemetry(after):
            while telemetry_sequence <= after:
                telemetry_arrived.clear()
                await telemetry_arrived.wait()
            return latest

        async def status(*, fragmented=False):
            previous = telemetry_sequence
            await command("STATUS", fragmented=fragmented)
            return await asyncio.wait_for(fresh_telemetry(previous), STATE_TIMEOUT)

        async def expect_state(*states, timeout=STATE_TIMEOUT, tracking=False, stopped=False):
            description = "/".join(states) + (" with a valid tracking pattern" if tracking else "")
            try:
                async with asyncio.timeout(timeout):
                    while True:
                        packet = await status()
                        state = packet.get("state")
                        line = packet.get("line")
                        if state in states:
                            if stopped and (packet.get("left"), packet.get("right")) != (0, 0):
                                raise RuntimeError(f"Nonzero effort reported in {state}: {packet}")
                            if not tracking or type(line) is int and line in TRACKING_PATTERNS:
                                return
                        if states == ("DRIVING",) and state in {"LINK_LOST", "ERROR", "STOPPED", "PARKED"}:
                            raise RuntimeError(f"Vehicle stopped before reaching DRIVING: {packet}")
                        await asyncio.sleep(STATUS_INTERVAL)
            except TimeoutError as exc:
                raise TimeoutError(f"Timed out waiting for {description}; latest telemetry: {latest}") from exc

        if not exercise:
            await status(fragmented=True)
            await status()
            return

        async def reset_to_idle():
            await command("RESET")
            await expect_state("IDLE", stopped=True)

        async def heartbeat():
            due = loop.time()
            while True:
                await asyncio.sleep(max(0, due - loop.time()))
                due += HEARTBEAT_INTERVAL
                try:
                    async with asyncio.timeout_at(due):
                        await command("HEARTBEAT")
                except TimeoutError as exc:
                    raise TimeoutError("HEARTBEAT did not complete before the next keepalive deadline") from exc

        async def active_run():
            await command("START")
            await expect_state("DRIVING", timeout=DRIVING_TIMEOUT)
            await command("STOP")
            await expect_state("STOPPED", stopped=True)
            await reset_to_idle()

        async def run_with_heartbeat():
            keepalive = asyncio.create_task(heartbeat())
            motion = asyncio.create_task(active_run())
            try:
                done, _ = await asyncio.wait((keepalive, motion), return_when=asyncio.FIRST_COMPLETED)
                if keepalive in done:
                    await keepalive
                await motion
            finally:
                for task in (motion, keepalive):
                    task.cancel()
                await asyncio.gather(motion, keepalive, return_exceptions=True)

        async def cleanup_stop():
            if not client.is_connected:
                LOG.warning("BLE disconnected before cleanup STOP; relying on the firmware heartbeat timeout")
                return
            LOG.info("Sending cleanup STOP before disconnect")
            before_stop = telemetry_sequence
            if "STOP" in unconfirmed:
                # An earlier STOP may still ACK. Send the safe command, but that ACK
                # cannot be correlated to either write.
                async with write_lock:
                    await write(b"STOP\n")
                LOG.warning("Cleanup STOP written; its firmware acknowledgement cannot be correlated")
            else:
                await command("STOP")
            if "STATUS" in unconfirmed:
                async with asyncio.timeout(STATE_TIMEOUT):
                    packet = await fresh_telemetry(before_stop)
                    while packet.get("state") not in {"STOPPED", "LINK_LOST"}:
                        packet = await fresh_telemetry(telemetry_sequence)
                    if (packet.get("left"), packet.get("right")) != (0, 0):
                        raise RuntimeError(f"Nonzero effort after STOP: {packet}")
            else:
                await expect_state("STOPPED", "LINK_LOST", stopped=True)

        completed = False
        try:
            await status(fragmented=True)
            await reset_to_idle()
            LOG.info("Waiting for a valid tracking pattern before START")
            await expect_state("IDLE", timeout=PREFLIGHT_TIMEOUT, tracking=True, stopped=True)
            await run_with_heartbeat()
            completed = True
        finally:
            if not completed:
                try:
                    await cleanup_stop()
                except (BleakError, OSError, RuntimeError) as exc:
                    LOG.warning("Cleanup STOP could not be confirmed; relying on the firmware heartbeat timeout: %s", exc)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--address", default=ADDRESS)
    parser.add_argument("--exercise", action="store_true",
                        help="Send START with heartbeats. Use only with all wheels lifted and a fixed centered line.")
    args = parser.parse_args()
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    try:
        asyncio.run(verify(args.address, args.exercise))
    except KeyboardInterrupt:
        LOG.info("BLE verification interrupted")
        raise SystemExit(130) from None
    except Exception as exc:
        LOG.error("BLE verification failed: %s", str(exc) or type(exc).__name__)
        raise SystemExit(1) from exc
