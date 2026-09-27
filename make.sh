#!/bin/bash

# clean
rm -rf build/*
mkdir -p build
rm -f main.hex boot.hex  # keep main_<variant>.hex of other variants
rm -rf *.eep

##
## Enabled DEVICES
##-DSHT21 -DSI1145-DBME280
##   DS18B20  (1w    | temperature)
##   SHT21    (i2c   | temperature + humidity + optional calibration)
##   SHT31    (i2c   | temperature + humidity + optional calibration)
##   SI1145   (i2c   | light: visible, infra, uv)
##   BH1750   (i2c   | light: visible)
##   BMP280   (i2c   | temperature + pressure + optional calibration)
##   BME280   (i2c   | temperature + pressure + humidity + optional calibration)
##   CALIBRATION (software logic | enable support for temperature and humdidity calibration +/- 12,7 °C / %RH)
##   

##
## Firmware variant: ./make.sh [sht|ds|co2|all]
##   sht  SHT31 + BH1750 (BH1750 optional, detected at runtime) - strop / tlacitko SHT
##   ds   DS18B20 (1wire shares PB4 with I2C SDA)                - tlacitko Dallas
##   co2  SCD41                                                  - tlacitko CO2
##   shtds SHT31 + BH1750 + DS18B20 (1wire shares PB4 with SDA)   - tlacitko SHT + Dallas
##   co2ds SCD41 + DS18B20 (1wire shares PB4 with SDA)            - tlacitko CO2 + Dallas
##   all  all variants with the same version (main_<variant>.hex, for the ESPHome flasher)
##
VARIANT="${1:-sht}"
case "$VARIANT" in
    sht) DEVS_ENABLE="-DSHT31 -DBH1750" ;;
    ds)  DEVS_ENABLE="-DDS18B20" ;;
    co2) DEVS_ENABLE="-DSCD41" ;;
    # I2C at ~90 kHz: slow I2C holds SDA low long enough for the DS18B20 to see a reset
    shtds) DEVS_ENABLE="-DSHT31 -DBH1750 -DDS18B20 -DI2C_SLOWMODE=0" ;;
    co2ds) DEVS_ENABLE="-DSCD41 -DDS18B20 -DI2C_SLOWMODE=0" ;;
    all) "$0" sht && for v in ds co2 shtds co2ds; do SKIP_VERSION_BUMP=1 "$0" $v || exit 1; done
         exit 0 ;;
    *)   echo "Usage: $0 [sht|ds|co2|shtds|co2ds|all]"; exit 1 ;;
esac
echo "Variant: $VARIANT ($DEVS_ENABLE)"

# ---------- AUTO-INCREMENT SOFTWARE VERSION ----------
if [ -z "$SKIP_VERSION_BUMP" ]; then
VERSION_FILE="main.c"   # nebo main.c – tam kde máš SWVers
VERSION_TAG='SWVers'

# najdi aktuální verzi jako string 0.05
CURRENT=$(grep "$VERSION_TAG" "$VERSION_FILE" | sed -n 's/.*"\(.*\)".*/\1/p')

echo "Current version: $CURRENT"

# rozděl na celé a desetinné místo
MAJOR=${CURRENT%.*}
MINOR=${CURRENT#*.}

# převedeme minor na integer
MINOR=$((10#$MINOR + 1))

# pokud přeteče 99 → udělej 0 a zvedni major
if [ "$MINOR" -ge 100 ]; then
    MINOR=0
    MAJOR=$((MAJOR + 1))
fi

# sestav novou verzi se dvěma čísly za tečkou
NEW=$(printf "%d.%02d" "$MAJOR" "$MINOR")

echo "New version: $NEW"

# přepiš v souboru
sed -i "s/\"$CURRENT\"/\"$NEW\"/" "$VERSION_FILE"
fi
# ------------------------------------------------------

# 1280 byte
# boot reserve
ENTRYADDR=0x1C00

CFLAGS="-Wall $DEVS_ENABLE -DAPPADDR=$ENTRYADDR -DF_CPU=8000000 -mrelax -mmcu=attiny85 -ffunction-sections -Os -funsigned-char -funsigned-bitfields -fpack-struct -fshort-enums -Wstrict-prototypes -std=gnu99 -MMD -MP -I./libs -I./devs"

echo
echo "GCC for AVR (8.0.1 is recommended, LTO code size fits/smaller)."
echo

##
## MAIN
##

avr-gcc -c $CFLAGS -flto -MF build/ds18b20.o.d  -Wa,-adhlns=build/ds18b20.lst    devs/ds18b20.c  -o build/ds18b20.o
avr-gcc -c $CFLAGS -flto -MF build/scd41.o.d    -Wa,-adhlns=build/scd41.lst      devs/scd41.c    -o build/scd41.o
avr-gcc -c $CFLAGS -flto -MF build/sht31.o.d    -Wa,-adhlns=build/sht31.lst      devs/sht31.c    -o build/sht31.o
avr-gcc -c $CFLAGS -flto -MF build/bh1750.o.d   -Wa,-adhlns=build/bh1750.lst     devs/bh1750.c   -o build/bh1750.o
avr-gcc -c $CFLAGS -flto -MF build/bmp280.o.d   -Wa,-adhlns=build/bmp280.lst     devs/bmp280.c   -o build/bmp280.o
avr-gcc -c $CFLAGS -flto -MF build/bme280.o.d   -Wa,-adhlns=build/bme280.lst     devs/bme280.c   -o build/bme280.o

avr-gcc -c $CFLAGS -flto -MF build/eeprom.o.d   -Wa,-adhlns=build/eeprom.c.lst   libs/eeprom.c   -o build/eeprom.o
avr-gcc -c $CFLAGS -flto -MF build/crc8.o.d     -Wa,-adhlns=build/crc8.lst       libs/crc8.c     -o build/crc8.o
avr-gcc -c $CFLAGS -flto -MF build/crc16.o.d    -Wa,-adhlns=build/crc16.lst      libs/crc16.c    -o build/crc16.o
avr-gcc -c $CFLAGS -flto -MF build/1wire.o.d    -Wa,-adhlns=build/1wire.lst      libs/1wire.c    -o build/1wire.o
avr-gcc -c $CFLAGS       -MF build/softi2c.o.d  -Wa,-adhlns=build/softi2c.lst    libs/softi2c.c  -o build/softi2c.o
avr-gcc -c $CFLAGS -flto -MF build/usiuartx.o.d -Wa,-adhlns=build/usiuartx.c.lst libs/usiuartx.c -o build/usiuartx.o
avr-gcc -c $CFLAGS -flto -MF build/atsens.o.d -Wa,-adhlns=build/atsens.c.lst libs/atsens.c -o build/atsens.o
# main.c
avr-gcc -c $CFLAGS -flto -MF build/main.o.d     -Wa,-adhlns=build/main.lst       main.c          -o build/main.o

avr-gcc $CFLAGS -flto -o build/main.elf \
                build/main.o build/usiuartx.o build/crc16.o build/crc8.o build/atsens.o build/sht31.o build/scd41.o  \
                build/bh1750.o build/bmp280.o build/bme280.o build/1wire.o build/softi2c.o build/ds18b20.o \
                build/eeprom.o -Wl,--relax,--gc-sections,-Map=build/main.map


echo "MAIN:"
avr-size --format=avr --mcu=attiny85 build/main.elf


avr-objcopy -j .text -j .data -O ihex build/main.elf main.hex
cp main.hex main_$VARIANT.hex
avr-objcopy -j .eeprom --no-change-warnings --change-section-lma .eeprom=0x0000 -O ihex build/main.elf boot.eep

MAINSIZE=$(avr-size --format=avr --mcu=attiny85 build/main.elf | grep Program | awk '{print $2}')
printf "MAIN: 0x0000 - 0x%04x \n\n" $MAINSIZE


##
## BOOT LOADER
##

avr-gcc -c $CFLAGS -flto -MF build/crt1.o.d     -Wa,-adhlns=build/crt1.c.lst     crt1.S          -o build/crt1.o
avr-gcc -c $CFLAGS -flto -MF build/softuart.o.d -Wa,-adhlns=build/softuart.c.lst libs/softuart.c -o build/softuart.o
avr-gcc -c $CFLAGS -flto -MF build/pgmflash.o.d -Wa,-adhlns=build/pgmflash.lst   libs/pgmflash.c -o build/pgmflash.o
avr-gcc -c $CFLAGS -flto -MF build/eeprom.o.d   -Wa,-adhlns=build/eeprom.c.lst   libs/eeprom.c   -o build/eeprom.o
# boot.c
avr-gcc -c $CFLAGS -flto -MF build/boot.o.d     -Wa,-adhlns=build/boot.lst       boot.c          -o build/boot.o

avr-gcc $CFLAGS -flto -ffreestanding -nostartfiles -o build/boot.elf build/crt1.o \
                build/boot.o build/softuart.o build/crc16.o \
                build/eeprom.o build/pgmflash.o \
        -Wl,--relax,--section-start=.text=$ENTRYADDR,--gc-sections,-Map=build/boot.map


echo "BOOT:"
avr-size --format=avr --mcu=attiny85 build/boot.elf
avr-objcopy -j .text -j .data -O ihex build/boot.elf boot.hex

BOOTSIZE=$(avr-size --format=avr --mcu=attiny85 build/boot.elf | grep Program | awk '{print $2}')
printf "BOOT: 0x%04x - 0x%04x \n\n" $ENTRYADDR $(( $ENTRYADDR+$BOOTSIZE ))

## check if main overlap boot
if [ $(( $MAINSIZE )) -ge $(( $ENTRYADDR )) ]
then
  printf "ERROR main end [0x%04x] overlap boot begin [0x%04x]\n\n" $MAINSIZE $ENTRYADDR
  rm -rf build/*
  rm -rf *.hex
  rm -rf *.eep
  exit 1
fi
