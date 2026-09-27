"""
  tinny.py (shared helpers for the tinnymodbus examples, pymodbus >= 3.10)

  Register map is documented in MODBUS.md.
"""

import argparse
import logging
import os
import sys

from pymodbus.client import ModbusSerialClient
from pymodbus.exceptions import ModbusException

MAIN_BAUD = 38400
BOOT_BAUD = 9600
DEFAULT_PORT = os.environ.get('TINNY_PORT', '/dev/ttyACM0')

DATATYPE = ModbusSerialClient.DATATYPE

# input registers 0x1000-0x1006 (cached measurements)
REG_DATA = 0x1000
REG_DATA_LEN = 8
REG_FRC = 0x1010

INVALID16 = 0x8000
INVALID32 = 0xFFFFFFFF

VARIANTS = {1: 'sht (SHT31 + BH1750)', 2: 'ds (DS18B20)', 3: 'co2 (SCD41)',
            4: 'shtds (SHT31 + BH1750 + DS18B20)', 5: 'co2ds (SCD41 + DS18B20)'}
STATUS_FLAGS = ['temp', 'humi', 'pres', 'co2', 'lux', 'ds']


class TinnyError(Exception):
    pass


def parser(description, idslave=True):
    """Argument parser with the usual '[idslave] ... [port]' layout."""
    p = argparse.ArgumentParser(description=description)
    if idslave:
        p.add_argument('idslave', type=lambda s: int(s, 0), nargs='?', default=1,
                       help='modbus slave address (default 1)')
    return p


def add_port(p):
    """Serial port as trailing positional (remote-flash.sh) or -p/--port."""
    p.add_argument('port', nargs='?',
                   help='serial port (default $TINNY_PORT or %s)' % DEFAULT_PORT)
    p.add_argument('-p', '--port', dest='port_opt', metavar='PORT', help='serial port')
    return p


def finish(args):
    args.port = args.port_opt or args.port or DEFAULT_PORT
    return args


def connect(port, baudrate=MAIN_BAUD, timeout=1.0, retries=1):
    # missing answers are reported by the scripts themselves
    logging.getLogger('pymodbus').setLevel(logging.CRITICAL)
    client = ModbusSerialClient(port=port, baudrate=baudrate, timeout=timeout, retries=retries)
    if not client.connect():
        sys.exit('cannot open %s' % port)
    return client


def _check(result, what):
    if result.isError():
        raise TinnyError('%s: %s' % (what, result))
    return result


def read_holding(client, dev, address, count=1):
    try:
        r = client.read_holding_registers(address, count=count, device_id=dev)
    except ModbusException as e:
        raise TinnyError('0x03 0x%04x: %s' % (address, e)) from e
    return _check(r, '0x03 0x%04x' % address).registers


def read_input(client, dev, address, count=1):
    try:
        r = client.read_input_registers(address, count=count, device_id=dev)
    except ModbusException as e:
        raise TinnyError('0x04 0x%04x: %s' % (address, e)) from e
    return _check(r, '0x04 0x%04x' % address).registers


def write(client, dev, address, value):
    try:
        r = client.write_register(address, value & 0xFFFF, device_id=dev)
    except ModbusException as e:
        raise TinnyError('0x06 0x%04x: %s' % (address, e)) from e
    return _check(r, '0x06 0x%04x' % address)


def s16(value):
    return value - 0x10000 if value & 0x8000 else value


def to_float(registers):
    return ModbusSerialClient.convert_from_registers(registers, DATATYPE.FLOAT32)


def to_int32(registers):
    return ModbusSerialClient.convert_from_registers(registers, DATATYPE.INT32)


def version(client, dev):
    regs = read_holding(client, dev, 0x0001, 2)
    return ''.join(chr(b) for r in regs for b in (r >> 8, r & 0xFF))


def read_data(client, dev):
    """Read and decode the 0x1000 block, invalid values are None."""
    try:
        r = read_input(client, dev, REG_DATA, REG_DATA_LEN)
    except TinnyError:
        # firmware before the DS18B20 register 0x1007
        r = read_input(client, dev, REG_DATA, REG_DATA_LEN - 1) + [INVALID16]
    lux = (r[5] << 16) | r[6]

    def scaled(v, scale):
        return None if v == INVALID16 else s16(v) / scale

    return {
        'variant': r[0] >> 8,
        'status': r[0] & 0xFF,
        'temp': scaled(r[1], 100),
        'humi': scaled(r[2], 100),
        'pres': scaled(r[3], 10),
        'co2': None if r[4] == INVALID16 else r[4],
        'lux': None if lux == INVALID32 else lux / 10,
        'ds': scaled(r[7], 100),
    }


def fmt(value, unit, decimals=2):
    return '---' if value is None else '%.*f %s' % (decimals, value, unit)


# the bootloader's software UART is only as accurate as the internal RC oscillator,
# so its real baud rate may be a few percent off 9600
BOOT_BAUD_FACTORS = (1.00, 0.99, 0.98, 1.01, 0.97, 1.02, 0.96, 1.03, 0.95)
BOOT_PROBE_COUNT = 3


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def frame(data):
    crc = crc16(data)
    return bytes(data) + bytes([crc & 0xFF, crc >> 8])


def boot_bauds():
    env = os.environ.get('TINNY_BOOT_BAUD')
    return [int(env)] if env else [round(BOOT_BAUD * f) for f in BOOT_BAUD_FACTORS]


def boot_baud_ok(port, dev, baud):
    """Bootloader answers at `baud`: boot mode read, then BOOT_PROBE_COUNT full size page frames
    to the protected loader area 0x1C00 (refused with exception 2, nothing is written).
    Short frames alone pass at rates where 40 byte pages already fail."""
    import serial  # pylint: disable=import-outside-toplevel
    with serial.Serial(port, baud, timeout=0.3) as ser:
        # the first frame after garbage at a wrong baud rate gets lost, so two attempts
        for _ in range(2):
            ser.reset_input_buffer()
            ser.write(frame([dev, 0x03, 0x00, 0x00, 0x00, 0x01]))
            if ser.read(7) == frame([dev, 0x03, 0x02, 0x00, 0x01]):
                break
        else:
            return False
        probe = frame([dev, 0x10, 0x1C, 0x00, 0x00, 0x10] + [0xFF] * 32)
        for _ in range(BOOT_PROBE_COUNT):
            ser.reset_input_buffer()
            ser.write(probe)
            if ser.read(5) != frame([dev, 0x90, 0x02]):
                return False
    return True


def find_boot_baud(port, dev, verbose=True, start=0):
    """First baud rate (from candidate `start`) the bootloader reliably answers at, or None."""
    candidates = boot_bauds()
    for baud in candidates[start:]:
        if boot_baud_ok(port, dev, baud):
            if verbose:
                print('bootloader answers at %d baud' % baud)
            return baud
        if verbose:
            print('bootloader: %d baud does not work' % baud)
    return None


def offset_to_reg(value):
    """0.1 units offset (-12.8 .. 12.7) -> register value."""
    raw = round(value * 10)
    if not -128 <= raw <= 127:
        raise TinnyError('offset %s out of range -12.8 .. 12.7' % value)
    return raw & 0xFF
