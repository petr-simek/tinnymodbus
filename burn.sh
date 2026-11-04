#!/bin/bash

# ISP burn of bootloader + main app (Arduino as ISP).
#
#   ./make.sh all                      # boot.hex, boot.eep, main_<variant>.hex
#   ./burn.sh [sht|ds|co2] [--keep-eeprom]
#
# ISP_PORT selects the programmer port (default /dev/ttyACM0).
# --keep-eeprom keeps address, offsets and OSCCAL calibration of an already deployed
# satellite (the chip erase clears the EEPROM otherwise).
#
# A new satellite starts with address 1 and the factory OSCCAL, then:
#   tools/examples/pymodbus3.x/calibrate.py 1 -p /dev/ttyUSB0 --save
#   tools/examples/pymodbus3.x/mainmode-chgaddr.py 1 <address> /dev/ttyUSB0

# http://eleccelerator.com/fusecalc/fusecalc.php?chip=attiny85
#
# Low Fuse 0xE2: Int. RC Osc. 8MHz; Start-up time PWRDWN/RESET: 6CK/14CK+64ms;[CKSEL=0010 SUT=10]; default value
# High Fuse 0xDD: Brown-out detection level at VCC=2,7V;[BODLEVEL=101]; Serial program downloading (SPI) enable
# Extended Fuse 0xFE: Self Programming enable

set -e

FUSE_FLAGS='-U lfuse:w:0xE2:m -U hfuse:w:0xDD:m -U efuse:w:0xFE:m'
PORT=${ISP_PORT:-/dev/ttyACM0}
VARIANT=sht
KEEP_EEPROM=0
for arg in "$@"; do
    case "$arg" in
        sht|ds|co2|shtds|co2ds) VARIANT=$arg ;;
        --keep-eeprom)          KEEP_EEPROM=1 ;;
        *) echo "Usage: $0 [sht|ds|co2|shtds|co2ds] [--keep-eeprom]"; exit 1 ;;
    esac
done

MAIN_HEX=main_$VARIANT.hex
for f in boot.hex boot.eep $MAIN_HEX; do
    [ -f "$f" ] || { echo "$f missing, run ./make.sh all"; exit 1; }
done

AVRDUDE="avrdude -pattiny85 -carduino -P$PORT -b19200"

EEPROM_FILE=boot.eep
if [ $KEEP_EEPROM -eq 1 ]; then
    EEPROM_FILE=$(mktemp --suffix=.eep)
    $AVRDUDE -U eeprom:r:$EEPROM_FILE:i
    echo "EEPROM saved to $EEPROM_FILE"
fi

# chip erase, fuses, bootloader, EEPROM (verified)
$AVRDUDE $FUSE_FLAGS -e -U flash:w:boot.hex -U eeprom:w:$EEPROM_FILE
# main app next to the bootloader (no erase)
$AVRDUDE -D -U flash:w:$MAIN_HEX

echo "burned: bootloader + $MAIN_HEX"
