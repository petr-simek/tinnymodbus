# ESPHome Modbus Flasher

ESP32 + RS485 converter that flashes tinnymodbus satellites over the bus and reads
the selected satellite. Built on the `tinny_flasher` external component
(`components/tinny_flasher`), tested with ESPHome 2026.9.

## Features

- **Flash firmware** of any variant (`sht`, `ds`, `co2`) into a satellite chosen in Home Assistant
- Firmware is embedded at compile time straight from `main_<variant>.hex`, no conversion step
- Non-blocking: runs as a state machine on the ESPHome modbus queue, ~12 s per satellite
- Finds the bootloader's real baud rate (9600 +-5 %, see below), retries lost pages,
  verifies version and variant after the flash
- Manual **Switch to boot / main mode** to recover a satellite stuck in the bootloader
- Reads the selected satellite: temperature, humidity, CO2, illuminance, version, variant

## Build

1. Build all firmware variants (same version for all of them):

   ```bash
   ./make.sh all        # repo root -> main_sht.hex, main_ds.hex, main_co2.hex
   ```

2. Create `secrets.yaml` from `secrets.yaml.example`.

3. Check the RS485 pins in the `substitutions` of `modbus-flasher.yaml`
   (default TX GPIO17, RX GPIO16; add `flow_control_pin` to `modbus:` if your
   converter needs DE/RE).

4. Compile and upload:

   ```bash
   esphome run modbus-flasher.yaml
   ```

After changing the satellite firmware run `./make.sh all` again and re-upload the flasher.

## Usage (Home Assistant)

| Entity | |
| --- | --- |
| **Modbus Slave ID** | satellite to read / flash |
| **Firmware** | variant to flash (`sht`, `ds`, `co2`) |
| **Flash firmware** | switch to bootloader, write, start main app, verify |
| **Abort flash** | stop, bus goes back to 38400 baud |
| **Switch to boot / main mode** | manual mode switch (recovery) |
| **Flash status** / **Flash progress** | `OK, version 0.68, variant sht` or `Error: ...` |
| Temperature, Humidity, CO2, Illuminance, Software version, Firmware variant | values of the selected satellite |

If a flash fails midway the satellite stays in the bootloader (it only answers at
9600 baud). Just press **Flash firmware** again, the flasher finds the bootloader
itself, or **Switch to main mode** if the old application is still intact.

## Using the component on another board

The component works on any ESPHome node that owns the RS485 bus, so the satellites
can be flashed in place. List the node's `modbus_controller`s under `pause:`, they
are stopped while flashing (the bus runs at 9600 baud then):

```yaml
external_components:
  - source:
      type: local
      path: /path/to/tinnymodbus/tools/esphome/components
    components: [tinny_flasher]

tinny_flasher:
  id: flasher
  modbus_id: rs485_bus
  uart_id: rs485
  firmwares:
    sht: /path/to/tinnymodbus/main_sht.hex
  pause: [a1, a1_slow, a2, a2_slow]
  status:
    name: "Satellite flash status"
```

and call `id(flasher).flash(address, "sht")` from a button. ESPHome's default
`turnaround_time` of 600 ms makes the flash take ~90 s, lower it on the `modbus:`
hub to speed it up.

## Protocol

**Main app** (38400 baud): write `0x0001` to holding register `0x0000` (fc 0x06),
the satellite answers and jumps into the bootloader.

**Bootloader** (9600 baud):

- fc 0x03 register `0x0000` returns `1` (boot mode), `0x0001` the loader version
- pages of 32 bytes: `addr 0x10 page_hi page_lo 0x00 0x10 <32 bytes> crc` - a
  non-standard fc 0x10 **without** the byte count field (40 bytes), answered with
  the usual 8 byte echo. Page addresses are flash byte addresses `0x0000-0x1BE0`.
- write `0x0000` to register `0x0000` (fc 0x06) starts the main app

### Bootloader baud rate

The bootloader talks through a cycle counted software UART running at 1 MHz, so its
baud rate follows the internal RC oscillator of the ATtiny85. A satellite measured
on the bench answered reliably only around 9500 baud, plain 9600 failed. The
flasher therefore tries 9600 and then +-1..5 %, accepts a rate only after the boot
mode read and three full size (40 byte) page frames to the protected loader area
0x1C00 (refused with exception 2, nothing is written - short frames alone pass at
rates where pages already fail) and switches to the next rate if a page fails later.
The found rate is remembered until reboot and shown in the status.

## Component API

| Method | |
| --- | --- |
| `flash(address, "variant")` | full flash sequence |
| `enter_boot(address)` / `leave_boot(address)` | manual mode switch |
| `abort()` | stop a running operation |
| `set_target(address)` | satellite to poll |
| `is_busy()` | a flash / mode switch is running |
