"""JSON-line converters for the ThingsBoard IoT Gateway serial connector.

The Arduino prints one compact JSON object per line, e.g.
    {"soc":73.5,"charge_w":10,"discharge_w":0,"mode":"charge"}
Every key becomes a telemetry key of the device. Lines starting with '#' are debug output and are skipped.

An RPC from ThingsBoard is written back as one JSON line:
    {"method":"setMode","params":"charge"}

Copy this file into <venv>/.../site-packages/thingsboard_gateway/extensions/serial/
and reference the classes in the connector config:
    "converter": "JsonLineUplinkConverter",
    "downlink_converter": "JsonLineDownlinkConverter"
"""

import json

from thingsboard_gateway.connectors.converter import Converter
from thingsboard_gateway.gateway.constants import REPORT_STRATEGY_PARAMETER
from thingsboard_gateway.gateway.entities.converted_data import ConvertedData
from thingsboard_gateway.gateway.entities.report_strategy_config import ReportStrategyConfig
from thingsboard_gateway.gateway.entities.telemetry_entry import TelemetryEntry
from thingsboard_gateway.tb_utility.tb_utility import TBUtility


class JsonLineUplinkConverter(Converter):
    """Turns one JSON line from the serial port into telemetry (and optional attributes)."""

    def __init__(self, config, logger):
        self._log = logger
        self.__config = config
        self.__device_name = config.get('deviceName', config.get('name', 'SerialDevice'))
        self.__device_type = config.get('deviceType', config.get('type', 'default'))
        self.__attribute_keys = set(config.get('attributeKeys', []))
        self.__report_strategy = None
        if config.get(REPORT_STRATEGY_PARAMETER):
            self.__report_strategy = ReportStrategyConfig(config.get(REPORT_STRATEGY_PARAMETER))

    def convert(self, config, data: bytes):
        text = data.decode('utf-8', errors='replace').strip()

        # RPC response path (only used with "withResponse": true)
        if config is not None:
            try:
                return {"result": json.loads(text)}
            except ValueError:
                return {"result": text}

        converted = ConvertedData(self.__device_name, self.__device_type)
        if not text or text.startswith('#'):
            if text:
                self._log.debug("%s: %s", self.__device_name, ascii(text))
            return converted
        try:
            payload = json.loads(text)
        except ValueError:
            self._log.warning("%s: skipped line that is not JSON: %s", self.__device_name, ascii(text))
            return converted
        if not isinstance(payload, dict):
            self._log.warning("%s: skipped JSON that is not an object: %s", self.__device_name, ascii(text))
            return converted

        telemetry = {}
        for key, value in payload.items():
            dp_key = TBUtility.convert_key_to_datapoint_key(key, self.__report_strategy, {}, self._log)
            if key in self.__attribute_keys:
                converted.add_to_attributes(dp_key, value)
            else:
                telemetry[dp_key] = value
        if telemetry:
            converted.add_to_telemetry(TelemetryEntry(telemetry))
        return converted


class JsonLineDownlinkConverter(Converter):
    """Writes an RPC as one JSON line: {"method":"<method>","params":<params>}\\n."""

    def __init__(self, config, logger):
        self._log = logger
        self.__config = config

    def convert(self, config, data) -> bytes:
        line = json.dumps({"method": config.get("method"), "params": data}, separators=(',', ':'))
        self._log.debug("Downlink line: %s", line)
        return (line + "\n").encode('utf-8')
