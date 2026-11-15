"""tinny_flasher: flash tinnymodbus satellites over the existing RS485 modbus bus.

Firmware images (Intel HEX from make.sh) are embedded at compile time.
"""

from pathlib import Path

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import modbus, sensor, text_sensor, uart
from esphome.const import (
    CONF_ADDRESS,
    CONF_CO2,
    CONF_HUMIDITY,
    CONF_ID,
    CONF_ILLUMINANCE,
    CONF_TEMPERATURE,
    CONF_UART_ID,
    CONF_VERSION,
    DEVICE_CLASS_CARBON_DIOXIDE,
    DEVICE_CLASS_HUMIDITY,
    DEVICE_CLASS_ILLUMINANCE,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_VOLTAGE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_LUX,
    UNIT_PARTS_PER_MILLION,
    UNIT_PERCENT,
    UNIT_VOLT,
)

DEPENDENCIES = ["modbus", "uart"]
AUTO_LOAD = ["sensor", "text_sensor"]

CONF_FIRMWARES = "firmwares"
CONF_PAUSE = "pause"
CONF_STATUS = "status"
CONF_PROGRESS = "progress"
CONF_MAIN_BAUD_RATE = "main_baud_rate"
CONF_BOOT_BAUD_RATE = "boot_baud_rate"
CONF_VARIANT = "variant"
CONF_DALLAS = "dallas"
CONF_VCC = "vcc"
CONF_CHIP_TEMPERATURE = "chip_temperature"
CONF_TEMPERATURE_OFFSET = "temperature_offset"
CONF_HUMIDITY_OFFSET = "humidity_offset"
CONF_SLAVE_ADDRESS = "slave_address"
CONF_I2C_SCAN = "i2c_scan"
CONF_SLOW_EVERY = "slow_every"
CONF_ON_ADDRESS_CHANGED = "on_address_changed"
CONF_ADDRESS_CHECK = "address_check"
CONF_SCAN_RESULT = "scan_result"
CONF_SCAN_COUNT = "scan_count"

# bootloader lives at 0x1C00, it refuses pages above 0x1BE0
BOOTLOADER_START = 0x1C00
PAGE_SIZE = 32

tinny_flasher_ns = cg.esphome_ns.namespace("tinny_flasher")
TinnyFlasher = tinny_flasher_ns.class_(
    "TinnyFlasher", cg.PollingComponent, modbus.ModbusClientDevice
)


def parse_intel_hex(path: Path) -> bytes:
    """Flat image from address 0, gaps filled with 0xFF."""
    image = bytearray()
    upper = 0
    for lineno, line in enumerate(path.read_text().splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        if not line.startswith(":"):
            raise cv.Invalid(f"{path}:{lineno}: not an Intel HEX record")
        raw = bytes.fromhex(line[1:])
        if sum(raw) & 0xFF:
            raise cv.Invalid(f"{path}:{lineno}: checksum error")
        count, addr, rtype, data = raw[0], (raw[1] << 8) | raw[2], raw[3], raw[4:-1]
        if len(data) != count:
            raise cv.Invalid(f"{path}:{lineno}: bad record length")
        if rtype == 0x00:
            start = upper + addr
            if start + count > len(image):
                image.extend(b"\xff" * (start + count - len(image)))
            image[start : start + count] = data
        elif rtype == 0x01:
            break
        elif rtype == 0x02:
            upper = ((data[0] << 8) | data[1]) << 4
        elif rtype == 0x04:
            upper = ((data[0] << 8) | data[1]) << 16
        # 0x03 / 0x05 (start address) are irrelevant for AVR flash images
    if not image:
        raise cv.Invalid(f"{path}: no data")
    if len(image) > BOOTLOADER_START:
        raise cv.Invalid(
            f"{path}: image is {len(image)} bytes, it would overwrite the bootloader at 0x{BOOTLOADER_START:04X}"
        )
    return bytes(image)


def validate_firmwares(value):
    value = cv.Schema({cv.valid_name: cv.file_})(value)
    if not value:
        raise cv.Invalid("at least one firmware is required")
    return value


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TinnyFlasher),
            cv.GenerateID(modbus.CONF_MODBUS_ID): cv.use_id(modbus.ModbusClient),
            cv.Required(CONF_UART_ID): cv.use_id(uart.UARTComponent),
            # satellite that is polled / flashed (changeable at runtime with set_target())
            cv.Optional(CONF_ADDRESS, default=1): cv.int_range(min=1, max=247),
            cv.Required(CONF_FIRMWARES): validate_firmwares,
            cv.Optional(CONF_PAUSE, default=[]): cv.ensure_list(
                cv.use_id(cg.PollingComponent)
            ),
            cv.Optional(CONF_MAIN_BAUD_RATE, default=38400): cv.positive_int,
            cv.Optional(CONF_BOOT_BAUD_RATE, default=9600): cv.positive_int,
            cv.Optional(CONF_STATUS): text_sensor.text_sensor_schema(
                icon="mdi:chip", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_PROGRESS): sensor.sensor_schema(
                unit_of_measurement=UNIT_PERCENT,
                icon="mdi:progress-upload",
                accuracy_decimals=0,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            # values of the target satellite (0x1000 block, see MODBUS.md)
            cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
                unit_of_measurement=UNIT_CELSIUS,
                accuracy_decimals=2,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_HUMIDITY): sensor.sensor_schema(
                unit_of_measurement=UNIT_PERCENT,
                accuracy_decimals=2,
                device_class=DEVICE_CLASS_HUMIDITY,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_CO2): sensor.sensor_schema(
                unit_of_measurement=UNIT_PARTS_PER_MILLION,
                accuracy_decimals=0,
                device_class=DEVICE_CLASS_CARBON_DIOXIDE,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_ILLUMINANCE): sensor.sensor_schema(
                unit_of_measurement=UNIT_LUX,
                accuracy_decimals=1,
                device_class=DEVICE_CLASS_ILLUMINANCE,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_DALLAS): sensor.sensor_schema(
                unit_of_measurement=UNIT_CELSIUS,
                accuracy_decimals=2,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_VERSION): text_sensor.text_sensor_schema(
                icon="mdi:tag", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_VARIANT): text_sensor.text_sensor_schema(
                icon="mdi:chip", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            # diagnostic holding registers, read every slow_every updates
            cv.Optional(CONF_SLOW_EVERY, default=6): cv.int_range(min=1, max=255),
            cv.Optional(CONF_VCC): sensor.sensor_schema(
                unit_of_measurement=UNIT_VOLT,
                accuracy_decimals=2,
                device_class=DEVICE_CLASS_VOLTAGE,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_CHIP_TEMPERATURE): sensor.sensor_schema(
                unit_of_measurement=UNIT_CELSIUS,
                accuracy_decimals=1,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_TEMPERATURE_OFFSET): sensor.sensor_schema(
                unit_of_measurement=UNIT_CELSIUS,
                icon="mdi:thermometer-plus",
                accuracy_decimals=1,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_HUMIDITY_OFFSET): sensor.sensor_schema(
                unit_of_measurement=UNIT_PERCENT,
                icon="mdi:water-plus",
                accuracy_decimals=1,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_SLAVE_ADDRESS): sensor.sensor_schema(
                icon="mdi:numeric",
                accuracy_decimals=0,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_I2C_SCAN): text_sensor.text_sensor_schema(
                icon="mdi:magnify", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            # result of change_address() / check_address()
            cv.Optional(CONF_ADDRESS_CHECK): text_sensor.text_sensor_schema(
                icon="mdi:check-network-outline"
            ),
            # result of scan(first, last)
            cv.Optional(CONF_SCAN_RESULT): text_sensor.text_sensor_schema(
                icon="mdi:format-list-numbered"
            ),
            cv.Optional(CONF_SCAN_COUNT): sensor.sensor_schema(
                icon="mdi:counter", accuracy_decimals=0
            ),
            cv.Optional(CONF_ON_ADDRESS_CHANGED): automation.validate_automation({}),
        }
    )
    .extend(cv.polling_component_schema("10s"))
)

FINAL_VALIDATE_SCHEMA = modbus.final_validate_modbus_device(
    "tinny_flasher", role="client"
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    hub = await cg.get_variable(config[modbus.CONF_MODBUS_ID])
    cg.add(var.set_hub(hub))
    cg.add(var.set_uart(await cg.get_variable(config[CONF_UART_ID])))
    cg.add(var.set_baud_rates(config[CONF_MAIN_BAUD_RATE], config[CONF_BOOT_BAUD_RATE]))
    cg.add(var.set_default_target(config[CONF_ADDRESS]))

    for name, path in config[CONF_FIRMWARES].items():
        image = parse_intel_hex(Path(path))
        arr = cg.progmem_array(
            cv.declare_id(cg.uint8)(f"{config[CONF_ID].id}_fw_{name}"), list(image)
        )
        cg.add(var.add_firmware(name, arr, len(image)))

    for pid in config[CONF_PAUSE]:
        cg.add(var.add_paused(await cg.get_variable(pid)))

    if status := config.get(CONF_STATUS):
        cg.add(var.set_status_sensor(await text_sensor.new_text_sensor(status)))
    if progress := config.get(CONF_PROGRESS):
        cg.add(var.set_progress_sensor(await sensor.new_sensor(progress)))
    for key, setter in (
        (CONF_TEMPERATURE, var.set_temperature_sensor),
        (CONF_HUMIDITY, var.set_humidity_sensor),
        (CONF_CO2, var.set_co2_sensor),
        (CONF_ILLUMINANCE, var.set_illuminance_sensor),
        (CONF_DALLAS, var.set_dallas_sensor),
        (CONF_VCC, var.set_vcc_sensor),
        (CONF_CHIP_TEMPERATURE, var.set_chip_temperature_sensor),
        (CONF_TEMPERATURE_OFFSET, var.set_temperature_offset_sensor),
        (CONF_HUMIDITY_OFFSET, var.set_humidity_offset_sensor),
        (CONF_SLAVE_ADDRESS, var.set_address_sensor),
        (CONF_SCAN_COUNT, var.set_scan_count_sensor),
    ):
        if conf := config.get(key):
            cg.add(setter(await sensor.new_sensor(conf)))
    if conf := config.get(CONF_VERSION):
        cg.add(var.set_version_sensor(await text_sensor.new_text_sensor(conf)))
    if conf := config.get(CONF_VARIANT):
        cg.add(var.set_variant_sensor(await text_sensor.new_text_sensor(conf)))
    if conf := config.get(CONF_I2C_SCAN):
        cg.add(var.set_i2c_scan_sensor(await text_sensor.new_text_sensor(conf)))
    if conf := config.get(CONF_SCAN_RESULT):
        cg.add(var.set_scan_result_sensor(await text_sensor.new_text_sensor(conf)))
    if conf := config.get(CONF_ADDRESS_CHECK):
        cg.add(var.set_address_check_sensor(await text_sensor.new_text_sensor(conf)))
    cg.add(var.set_slow_every(config[CONF_SLOW_EVERY]))
    for conf in config.get(CONF_ON_ADDRESS_CHANGED, []):
        await automation.build_callback_automation(
            var, "add_on_address_changed_callback", [(cg.uint8, "x")], conf
        )
