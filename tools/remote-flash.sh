#!/bin/sh

ADDR=${1:-4}
PORT=${2:-/dev/ttyUSB0}
HEX=${3:-../main.hex}

# main app -> bootloader (its baud rate is searched, the soft UART follows the RC oscillator)
# -> 32 byte pages -> main app -> verify version and variant
exec python3 ./examples/pymodbus3.x/modbus-flash.py "$ADDR" "$HEX" "$PORT"
