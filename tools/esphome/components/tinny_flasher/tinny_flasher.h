#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/modbus/modbus.h"
#include "esphome/components/uart/uart.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"

#include <string>
#include <vector>

namespace esphome::tinny_flasher {

/// Flashes a tinnymodbus satellite over the shared modbus hub:
/// main app (0x06 reg 0 = 1) -> bootloader at boot baud -> 32 byte pages (non standard 0x10 without
/// byte count) -> back to main app (0x06 reg 0 = 0) -> verify version and variant.
/// Everything runs as a state machine in loop(), frames go through the hub queue.
/// While idle it polls the target satellite (0x1000 block + version) every update_interval.
class TinnyFlasher : public PollingComponent, public modbus::ModbusClientDevice {
 public:
  void set_hub(modbus::ModbusClientHub *hub) {
    this->hub_ = hub;
    this->set_parent(hub);
  }
  void set_uart(uart::UARTComponent *uart) { this->uart_ = uart; }
  void set_baud_rates(uint32_t main_baud, uint32_t boot_baud) {
    this->main_baud_ = main_baud;
    this->boot_baud_ = boot_baud;
  }
  void add_firmware(const char *name, const uint8_t *data, size_t size) {
    this->firmwares_.push_back({name, data, size});
  }
  void add_paused(PollingComponent *component) { this->paused_.push_back(component); }
  void set_status_sensor(text_sensor::TextSensor *sensor) { this->status_sensor_ = sensor; }
  void set_progress_sensor(sensor::Sensor *sensor) { this->progress_sensor_ = sensor; }
  void set_temperature_sensor(sensor::Sensor *sensor) { this->temperature_sensor_ = sensor; }
  void set_humidity_sensor(sensor::Sensor *sensor) { this->humidity_sensor_ = sensor; }
  void set_co2_sensor(sensor::Sensor *sensor) { this->co2_sensor_ = sensor; }
  void set_illuminance_sensor(sensor::Sensor *sensor) { this->illuminance_sensor_ = sensor; }
  void set_dallas_sensor(sensor::Sensor *sensor) { this->dallas_sensor_ = sensor; }
  void set_version_sensor(text_sensor::TextSensor *sensor) { this->version_sensor_ = sensor; }
  void set_variant_sensor(text_sensor::TextSensor *sensor) { this->variant_sensor_ = sensor; }
  void set_vcc_sensor(sensor::Sensor *sensor) { this->vcc_sensor_ = sensor; }
  void set_chip_temperature_sensor(sensor::Sensor *sensor) { this->chip_temperature_sensor_ = sensor; }
  void set_temperature_offset_sensor(sensor::Sensor *sensor) { this->temperature_offset_sensor_ = sensor; }
  void set_humidity_offset_sensor(sensor::Sensor *sensor) { this->humidity_offset_sensor_ = sensor; }
  void set_address_sensor(sensor::Sensor *sensor) { this->address_sensor_ = sensor; }
  void set_i2c_scan_sensor(text_sensor::TextSensor *sensor) { this->i2c_scan_sensor_ = sensor; }
  void set_address_check_sensor(text_sensor::TextSensor *sensor) { this->address_check_sensor_ = sensor; }
  void set_scan_result_sensor(text_sensor::TextSensor *sensor) { this->scan_result_sensor_ = sensor; }
  void set_scan_count_sensor(sensor::Sensor *sensor) { this->scan_count_sensor_ = sensor; }
  /// Diagnostic registers (Vcc, chip temperature, offsets, address, I2C scan) are read every N-th update.
  void set_slow_every(uint8_t n) { this->slow_every_ = n == 0 ? 1 : n; }
  /// Called with the new address after change_address() succeeded.
  template<typename F> void add_on_address_changed_callback(F &&callback) {
    this->address_changed_callback_.add(std::forward<F>(callback));
  }

  void setup() override;
  void update() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  /// Satellite that is polled and used by flash()/enter_boot()/leave_boot().
  void set_target(uint8_t address);
  void set_default_target(uint8_t address) { this->target_ = address; }
  uint8_t get_target() const { return this->target_; }
  /// Flash firmware `name` (a key of `firmwares:`) into the satellite at `address`.
  bool flash(uint8_t address, const std::string &name);
  /// Only switch the satellite into the bootloader (and leave it there).
  bool enter_boot(uint8_t address);
  /// Start the main app of a satellite sitting in the bootloader (e.g. after an interrupted flash).
  bool leave_boot(uint8_t address);
  /// Change the modbus address of the satellite at `address` to `new_address` (stored in its EEPROM).
  /// The new address is probed first and must be free; afterwards the target follows the satellite.
  bool change_address(uint8_t address, uint8_t new_address);
  /// Check that the satellite at `address` answers (variant + version), result in address_check.
  /// Runs automatically after change_address(), which also checks that the old address went silent.
  bool check_address(uint8_t address);
  /// Look for satellites at the addresses first..last, result in scan_result / scan_count.
  bool scan(uint8_t first, uint8_t last);
  /// Calibration offsets of the target satellite (-12.8..12.7, 0.1 steps, stored in its EEPROM).
  bool set_temperature_offset(float offset);
  bool set_humidity_offset(float offset);
  /// Stop a running operation, the bus goes back to the main baud rate.
  void abort();
  bool is_busy() const { return this->state_ >= State::DRAIN; }

  // modbus::ModbusClientDevice
  void on_response(std::span<const uint8_t> request_pdu, std::span<const uint8_t> response_pdu) override;
  void on_error(std::span<const uint8_t> request_pdu, modbus::ExceptionCode exception_code) override;
  bool on_no_response(std::span<const uint8_t> request_pdu) override;
  void on_not_sent(std::span<const uint8_t> request_pdu) override;

 protected:
  struct Firmware {
    const char *name;
    const uint8_t *data;
    size_t size;
  };

  enum class Mode : uint8_t { FLASH, ENTER_BOOT, LEAVE_BOOT, SET_ADDRESS, CHECK_ADDRESS, WRITE_REGISTER, SCAN };
  enum class State : uint8_t {
    IDLE,
    MONITOR_BLOCK,   // polling: 0x1000 block
    MONITOR_VERSION, // polling: software version
    MONITOR_SLOW,    // polling: diagnostic registers, step slow_step_ of the SLOW_READS table
    // everything from here on is an operation (is_busy())
    DRAIN,          // pollers paused, waiting for the hub queue to empty
    TO_BOOT,        // mode switch sent at main baud
    BOOT_SETTLE,    // bus at boot baud, give the bootloader time
    BOOT_PROBE,     // read holding 0, bootloader answers 1
    BOOT_CHECK,     // full size page frames to the protected loader area, refused with exception 2
    WRITE_PAGE,     // page sent, waiting for the echo
    TO_MAIN,        // mode switch sent at boot baud
    MAIN_SETTLE,    // bus at main baud, give the app time to start
    VERIFY_VERSION, // read software version
    VERIFY_VARIANT, // read status register (variant in high byte)
    ADDR_PROBE,     // new address must stay silent
    ADDR_WRITE,     // holding 1 = new address, sent to the old address
    ADDR_VERIFY,    // holding 2 read back from the new address
    CHECK_OLD,      // after an address change: the old address must be silent
    CHECK_VARIANT,  // input 0x1000 (variant) from the checked address
    CHECK_VERSION,  // software version from the checked address
    SCAN_VARIANT,   // bus scan: input 0x1000 (variant) from scan_address_
    SCAN_VERSION,   // bus scan: software version from scan_address_
    REG_WRITE,      // single register write (calibration offsets)
  };
  enum class Result : uint8_t { NONE, OK, EXCEPTION, NO_RESPONSE };

  bool start_(Mode mode, uint8_t address, const Firmware *firmware);
  void enter_(State state);
  void send_page_();
  void set_baud_(uint32_t baud);
  void next_boot_baud_(const char *reason);
  void send_boot_check_();
  void pause_pollers_(bool pause);
  void finish_(const std::string &message);
  void fail_(const std::string &message);
  void status_(const std::string &message);
  void address_check_(const std::string &message);
  void scan_next_();
  void scan_done_();
  void progress_(float percent);
  const Firmware *find_firmware_(const std::string &name) const;
  void publish_block_(bool valid);
  void apply_target_();
  void monitor_slow_next_();
  void publish_slow_(uint8_t step, bool valid);
  void clear_slow_();

  modbus::ModbusClientHub *hub_{nullptr};
  uart::UARTComponent *uart_{nullptr};
  uint32_t main_baud_{38400};
  uint32_t boot_baud_{9600};
  // the bootloader's software UART follows the RC oscillator, the rate is searched around boot_baud_
  std::vector<uint32_t> boot_bauds_;
  uint8_t boot_baud_index_{0};
  uint32_t found_boot_baud_{0};
  uint8_t boot_checks_{0};
  std::vector<Firmware> firmwares_;
  std::vector<PollingComponent *> paused_;
  text_sensor::TextSensor *status_sensor_{nullptr};
  sensor::Sensor *progress_sensor_{nullptr};
  sensor::Sensor *temperature_sensor_{nullptr};
  sensor::Sensor *humidity_sensor_{nullptr};
  sensor::Sensor *co2_sensor_{nullptr};
  sensor::Sensor *illuminance_sensor_{nullptr};
  sensor::Sensor *dallas_sensor_{nullptr};
  text_sensor::TextSensor *version_sensor_{nullptr};
  text_sensor::TextSensor *variant_sensor_{nullptr};
  sensor::Sensor *vcc_sensor_{nullptr};
  sensor::Sensor *chip_temperature_sensor_{nullptr};
  sensor::Sensor *temperature_offset_sensor_{nullptr};
  sensor::Sensor *humidity_offset_sensor_{nullptr};
  sensor::Sensor *address_sensor_{nullptr};
  text_sensor::TextSensor *i2c_scan_sensor_{nullptr};
  text_sensor::TextSensor *address_check_sensor_{nullptr};
  text_sensor::TextSensor *scan_result_sensor_{nullptr};
  sensor::Sensor *scan_count_sensor_{nullptr};
  struct ScanHit {
    uint8_t address;
    std::string variant;
    std::string version;
  };
  std::vector<ScanHit> scan_hits_;
  uint8_t scan_first_{1};
  uint8_t scan_last_{20};
  uint8_t scan_address_{1};
  uint8_t old_address_{0};
  bool old_answers_{false};
  std::string check_variant_;
  CallbackManager<void(uint8_t)> address_changed_callback_;

  uint8_t slow_every_{6};
  uint8_t slow_countdown_{0};  // 0 = read the diagnostic registers in the next poll
  uint8_t slow_step_{0};
  uint8_t new_address_{0};
  uint16_t write_register_{0};
  uint16_t write_value_{0};

  uint8_t target_{1};
  uint8_t block_len_{8};
  bool target_pending_{false};

  Mode mode_{Mode::FLASH};
  State state_{State::IDLE};
  const Firmware *firmware_{nullptr};
  uint16_t offset_{0};
  uint8_t tries_{0};
  uint32_t state_start_{0};
  uint32_t flash_start_{0};
  int8_t last_percent_{-1};
  std::string version_;

  // no idle sleeping of the main loop while a flash runs
  HighFrequencyLoopRequester high_freq_;

  Result result_{Result::NONE};
  modbus::ExceptionCode exception_{};
  std::vector<uint8_t> response_;
};

}  // namespace esphome::tinny_flasher
