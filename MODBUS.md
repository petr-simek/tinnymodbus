# MODBUS data documentation



> Firmware variants (`./make.sh [sht|ds|co2|shtds|co2ds|all]`, `VARIANT=... ./build_and_flash.sh`)

  | Variant | Sensors                                   | Status high byte |
  | ------- | ----------------------------------------- | ---------------- |
  | sht     | SHT31 + BH1750 (BH1750 optional)          | 0x01             |
  | ds      | DS18B20 (1wire on PB4, shared with SDA)   | 0x02             |
  | co2     | SCD41                                     | 0x03             |
  | shtds   | SHT31 + BH1750 + DS18B20                  | 0x04             |
  | co2ds   | SCD41 + DS18B20                           | 0x05             |

  DS18B20 and I2C SDA share PB4. The DS18B20 drives the line on every low pulse while
  it converts and takes SDA lows longer than ~200 us as a reset (answered with a presence
  pulse that looks like an I2C ACK). The shtds / co2ds variants therefore pause I2C from
  the start of a conversion until the scratchpads are read (~1.5 s every ~8 s) and run
  I2C at ~90 kHz instead of ~25 kHz. 1wire reads run with interrupts enabled so modbus
  frames are never lost, a disturbed 1wire read fails its CRC and is repeated.

  Sensors are measured in background and cached, requests are answered
  immediately from RAM (SHT31 ~4 s, BH1750 ~2 s, SCD41 30 s low power mode,
  DS18B20 ~8 s). A value is kept for up to 3 failed reads, then reported
  as invalid.



> Sensors data management (mainapp MODE)



  **Input Registers (0x04) - data block (read any part in one request)**

  | Addr   | Type     | Content                                              | Invalid     |
  | ------ | -------- | ---------------------------------------------------- | ----------- |
  | 0x1000 | U_WORD   | Status: high byte variant, low byte valid flags      |             |
  |        |          |   bit0 temp, bit1 humidity, bit2 pressure,           |             |
  |        |          |   bit3 CO2, bit4 lux                                 |             |
  | 0x1001 | S_WORD   | Temperature x100 (°C), calibration offset applied   | 0x8000      |
  | 0x1002 | S_WORD   | Relative humidity x100 (%), offset applied           | 0x8000      |
  | 0x1003 | S_WORD   | Pressure x10 (hPa) - reserved                        | 0x8000      |
  | 0x1004 | U_WORD   | CO2 (ppm)                                            | 0x8000      |
  | 0x1005 | U_DWORD  | Illuminance x10 (lux), 2 regs, high word first       | 0xFFFFFFFF  |
  | 0x1007 | S_WORD   | First DS18B20 temperature x100 (°C), no offset       | 0x8000      |

  Temperature 0x1001 is SHT31 / SCD41, or the first DS18B20 in the ds variant.
  Status bit5 = DS18B20 valid. Firmware before 0.69 has only 0x1000-0x1006.

  Unknown address or wrong register count returns **0x02 Illegal data address**.

  **Input Registers (0x04) - other**

  | Addr (regs)     | Length (type)     |                          Action                            |
  | --------------- | ----------------- | ---------------------------------------------------------- |
  | 0x1010 (1 regs) | 2 byte (int16_t)  | SCD41: correction of last forced calibration (ppm)         |
  |                 |                   |   0x8000 when not done or failed                           |
  | 0x1200 (1-4)    | 2-8 byte          | I2C scan: first 1-4 answering addresses, 0 = none          |
  |                 |                   |   **0x06 Server device busy** while a DS18B20 converts     |

  **Input Registers (0x04) - legacy (kept for old ESPHome configs)**

  | Addr (regs)     | Length (type)     |                          Action                            |
  | --------------- | ----------------- | ---------------------------------------------------------- |
  | 0x0000 (1 regs) | 2 byte (uint16_t) | 1WIRE: Maximum amount of devices permitted (8)             |
  | 0x0001 (1 regs) | 2 byte (uint16_t) | 1WIRE: Amount of devices found (search runs in background) |
  | 0x01xx (4 regs) | 8 byte (uint64_t) | 1WIRE: 64bit unique dID of device XX in table              |
  | 0x02xx (2 regs) | 4 byte (float)    | 1WIRE: Temperature of device XX (Celsius), NaN on error    |
  | 0x1220 (2 regs) | 4 byte (float)    | I2C: Illuminance from BH1750 device (Lux), NaN on error    |
  | 0x1250 (2 regs) | 4 byte (float)    | I2C: Temperature from SHT31 device (Celsius), NaN on error |
  | 0x1251 (2 regs) | 4 byte (float)    | I2C: R humidity from SHT31 device (%), NaN on error        |
  | 0x1260 (2 regs) | 4 byte (int32_t)  | I2C: CO2 from SCD41 device (ppm)                           |
  | 0x1261 (2 regs) | 4 byte (int32_t)  | I2C: Temperature x100 from SCD41 device (Celsius)          |
  | 0x1262 (2 regs) | 4 byte (int32_t)  | I2C: R humidity x100 from SCD41 device (%)                 |

  **Holding Registers (0x03)**

  | Addr (regs)     | Length (type)     |                          Action                            |
  | --------------- | ----------------- | ---------------------------------------------------------- |
  | 0x0000 (1 regs) | 2 byte (uint16_t) | Running mode (0/mainapp 1/bootload)                        |
  | 0x0001 (2 regs) | 4 byte (char[4])  | Software version string (ASCII)                            |
  | 0x0002 (1 regs) | 2 byte (uint16_t) | Slave address (0x01-0xfe valid range)                      |
  | 0x0003 (2 regs) | 4 byte (float)    | Chip Vcc (V)                                               |
  | 0x0004 (2 regs) | 4 byte (float)    | Chip internal temperature (Celsius)                        |
  | 0x0011 (1 regs) | 2 byte (int16_t)  | Temperature calibration offset (0.1 °C, -128..127)         |
  | 0x0021 (1 regs) | 2 byte (int16_t)  | Humidity calibration offset (0.1 %RH, -128..127)           |
  | 0x00C0 (1 regs) | 2 byte (uint16_t) | OSCCAL register (RC oscillator calibration, live value)    |
  | 0x00C1 (1 regs) | 2 byte (uint16_t) | Last clock measurement (1 us ticks of the satellite clock) |
  | 0x00C2 (1 regs) | 2 byte (uint16_t) | OSCCAL stored in EEPROM (0xFF = factory value)             |

  **Write Registers (0x06)**

  | Addr (regs)     | Length (type)     |                          Action                            |
  | --------------- | ----------------- | ---------------------------------------------------------- |
  | 0x0000 (1 regs) | 2 byte (uint16_t) | Change running MODE (0/mainapp 1/bootload)                 |
  |                 |                   |   **0x03 Invalid data value (must be 0x0001)**             |
  | 0x0001 (1 regs) | 2 byte (uint16_t) | Change slave address                                       |
  |                 |                   |   **0x03 Invalid data value (must be in 0x01-0xfe range)** |
  | 0x0011 (1 regs) | 2 byte (int8_t)   | Temperature offset in 0.1 °C (0..255 or sign extended)     |
  |                 |                   |   **0x03 Invalid data value**                              |
  | 0x0021 (1 regs) | 2 byte (int8_t)   | Humidity offset in 0.1 %RH (0..255 or sign extended)       |
  |                 |                   |   **0x03 Invalid data value**                              |
  | 0x00C0 (1 regs) | 2 byte (uint16_t) | Set OSCCAL (0-255, stepwise, not stored)                   |
  | 0x00C1 (1 regs) | 2 byte (uint16_t) | Measure the low time of the next N (1-32) 0x00 bytes the   |
  |                 |                   |   master sends at 38400 (9 bits each, result in 0x00C1)    |
  | 0x00C2 (1 regs) | 2 byte (uint16_t) | 1 = store current OSCCAL in EEPROM, 0 = factory value      |
  |                 |                   |   (used by the main app and the bootloader at start)       |
  |                 |                   |   see tools/examples/pymodbus3.x/calibrate.py              |
  | 0x1263 (1 regs) | 2 byte (uint16_t) | SCD41: Set ambient pressure (700-1400 hPa)                 |
  |                 |                   |   **0x03 Invalid data value (must be 700-1400)**           |
  | 0x1264 (1 regs) | 2 byte (uint16_t) | SCD41: Forced calibration CO2 reference (400-2000 ppm)     |
  |                 |                   |   **0x03 Invalid data value (must be 400-2000)**           |
  |                 |                   |   Answered immediately, result in input reg 0x1010         |



> Firmware upgrade (bootload MODE)

  9600 baud, software UART at 8 MHz (833 cycles per bit), it loads the OSCCAL
  calibration from EEPROM at start. Older bootloaders (1 MHz software UART) have
  a narrow window and follow the uncalibrated RC oscillator:
  real satellites may only answer a few percent off (one measured at ~9500).
  `tools/examples/pymodbus3.x/modbus-flash.py` and the ESPHome `tinny_flasher` search
  the rate (`TINNY_BOOT_BAUD` forces one in the python tools). Page frames to 0x1C00
  are refused with exception 0x02 without writing, they serve as a harmless probe.



  **Write Multiple Registers (0x10)**

  | Addr (regs)     | Length (type)     |                          Action                            |
  | --------------- | ----------------- | ---------------------------------------------------------- |
  | 0xXXXX (16 regs)| 32 byte (uint16_t)| Burn data to flash 0x0000-0x1C000 (32 byte at once)        |
  |                 |                   |  **0x02 Illegal data address (only 0x0000-0x1C000, x32)**  |

  **Holding Registers (0x03)**

  | Addr (regs)     | Length (type)     |                          Action                            |
  | --------------- | ----------------- | ---------------------------------------------------------- |
  | 0x0000 (1 regs) | 2 byte (uint16_t) | Running mode (0/mainapp 1/bootload)                        |
  | 0x0001 (2 regs) | 4 byte (char[4])  | Software version string (ASCII)                            |

  **Write Registers (0x06)**

  | Addr (regs)     | Length (type)     |                          Action                            |
  | --------------- | ----------------- | ---------------------------------------------------------- |
  | 0x0000 (1 regs) | 2 byte (uint16_t) |  Change running MODE (0/mainapp 1/bootload)                |
  |                 |                   |    **0x03 Invalid data value  (must be 0x00)**             |
