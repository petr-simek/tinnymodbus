#include "tinny_flasher.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace esphome::tinny_flasher {

static const char *const TAG = "tinny_flasher";

static constexpr uint16_t PAGE_SIZE = 32;
static constexpr uint8_t FC_WRITE_PAGES = 0x10;
static constexpr uint8_t PAGE_TRIES = 5;
static constexpr uint8_t PROBE_TRIES = 5;
static constexpr uint32_t DRAIN_TIMEOUT_MS = 15000;
static constexpr uint32_t BOOT_SETTLE_MS = 300;
// the first frame after garbage at a wrong baud rate gets lost
static constexpr uint8_t BAUD_PROBE_TRIES = 2;
// short frames pass at rates where 40 byte pages already fail, so the rate is confirmed with pages
static constexpr uint8_t BOOT_CHECKS = 3;
static constexpr uint16_t BOOT_CHECK_ADDRESS = 0x1C00;
// boot baud candidates relative to boot_baud_rate, the soft UART of the bootloader is only
// as accurate as the internal RC oscillator
static const float BOOT_BAUD_FACTORS[] = {1.00f, 0.99f, 0.98f, 1.01f, 0.97f, 1.02f, 0.96f, 1.03f, 0.95f};
static constexpr uint32_t MAIN_SETTLE_MS = 1000;
// a free address must stay silent, one retry against a lost frame
static constexpr uint8_t ADDR_PROBE_TRIES = 2;

// diagnostic registers read every slow_every_ updates (see MODBUS.md)
struct SlowRead {
  bool holding;
  uint16_t address;
  uint8_t count;
};
enum SlowStep : uint8_t { SLOW_VCC, SLOW_CHIP_TEMP, SLOW_TEMP_OFFSET, SLOW_HUMI_OFFSET, SLOW_ADDRESS, SLOW_I2C_SCAN };
static const SlowRead SLOW_READS[] = {
    {true, 0x0003, 2},   // Vcc, FP32
    {true, 0x0004, 2},   // chip temperature, FP32
    {true, 0x0011, 1},   // temperature offset, int8 0.1 °C
    {true, 0x0021, 1},   // humidity offset, int8 0.1 %RH
    {true, 0x0002, 1},   // slave address from EEPROM
    {false, 0x1200, 4},  // I2C scan, first 4 answering addresses
};
static constexpr uint8_t SLOW_COUNT = sizeof(SLOW_READS) / sizeof(SLOW_READS[0]);

// firmware variant in the high byte of input register 0x1000 (see MODBUS.md)
static const char *variant_name(uint8_t variant) {
  switch (variant) {
    case 1:
      return "sht";
    case 2:
      return "ds";
    case 3:
      return "co2";
    case 4:
      return "shtds";
    case 5:
      return "co2ds";
    default:
      return "?";
  }
}

void TinnyFlasher::setup() {
  this->set_address(this->target_);
  this->status_("Ready");
}

void TinnyFlasher::set_target(uint8_t address) {
  if (address == 0 || address > 247 || address == this->target_)
    return;
  this->target_ = address;
  if (this->state_ == State::IDLE) {
    this->apply_target_();
  } else {
    // polling or flashing: switch once the running transaction is over
    this->target_pending_ = true;
  }
}

void TinnyFlasher::apply_target_() {
  this->target_pending_ = false;
  this->block_len_ = 8;
  this->set_address(this->target_);
  this->response_.clear();
  this->publish_block_(false);
  this->clear_slow_();
  if (this->version_sensor_ != nullptr)
    this->version_sensor_->publish_state("");
  if (this->variant_sensor_ != nullptr)
    this->variant_sensor_->publish_state("");
  // a restored number may set the target before setup()
  if (this->is_ready())
    this->update();
}

void TinnyFlasher::update() {
  if (this->state_ != State::IDLE || !this->is_ready())
    return;
  this->enter_(State::MONITOR_BLOCK);
  this->read_input_registers(0x1000, this->block_len_);
}

void TinnyFlasher::publish_block_(bool valid) {
  auto reg = [this](int i) -> uint16_t { return (this->response_[2 + 2 * i] << 8) | this->response_[3 + 2 * i]; };
  auto pub = [](sensor::Sensor *s, float v) {
    if (s != nullptr)
      s->publish_state(v);
  };
  valid = valid && this->response_.size() >= 16;
  if (!valid) {
    pub(this->temperature_sensor_, NAN);
    pub(this->humidity_sensor_, NAN);
    pub(this->co2_sensor_, NAN);
    pub(this->illuminance_sensor_, NAN);
    pub(this->dallas_sensor_, NAN);
    return;
  }
  // 0x1007 first DS18B20 (firmware 0.69+)
  pub(this->dallas_sensor_,
      (this->response_.size() < 18 || reg(7) == 0x8000) ? NAN : (int16_t) reg(7) / 100.0f);
  // 0x8000 / 0xFFFFFFFF mark an invalid value
  pub(this->temperature_sensor_, reg(1) == 0x8000 ? NAN : (int16_t) reg(1) / 100.0f);
  pub(this->humidity_sensor_, reg(2) == 0x8000 ? NAN : (int16_t) reg(2) / 100.0f);
  pub(this->co2_sensor_, reg(4) == 0x8000 ? NAN : (float) reg(4));
  const uint32_t lux = ((uint32_t) reg(5) << 16) | reg(6);
  pub(this->illuminance_sensor_, lux == 0xFFFFFFFF ? NAN : lux / 10.0f);
  if (this->variant_sensor_ != nullptr)
    this->variant_sensor_->publish_state(variant_name(this->response_[2]));
}

void TinnyFlasher::clear_slow_() {
  this->slow_countdown_ = 0;
  for (auto *s : {this->vcc_sensor_, this->chip_temperature_sensor_, this->temperature_offset_sensor_,
                  this->humidity_offset_sensor_, this->address_sensor_}) {
    if (s != nullptr)
      s->publish_state(NAN);
  }
  if (this->i2c_scan_sensor_ != nullptr)
    this->i2c_scan_sensor_->publish_state("");
}

void TinnyFlasher::monitor_slow_next_() {
  // indexed by SlowStep, the I2C scan is a text sensor
  sensor::Sensor *const sensors[] = {this->vcc_sensor_, this->chip_temperature_sensor_,
                                     this->temperature_offset_sensor_, this->humidity_offset_sensor_,
                                     this->address_sensor_, nullptr};
  for (; this->slow_step_ < SLOW_COUNT; this->slow_step_++) {
    const bool used = this->slow_step_ == SLOW_I2C_SCAN ? this->i2c_scan_sensor_ != nullptr
                                                        : sensors[this->slow_step_] != nullptr;
    if (!used)
      continue;
    const SlowRead &r = SLOW_READS[this->slow_step_];
    this->enter_(State::MONITOR_SLOW);
    if (r.holding) {
      this->read_holding_registers(r.address, r.count);
    } else {
      this->read_input_registers(r.address, r.count);
    }
    return;
  }
  this->enter_(State::IDLE);
}

void TinnyFlasher::publish_slow_(uint8_t step, bool valid) {
  const SlowRead &r = SLOW_READS[step];
  valid = valid && this->response_.size() >= 2u + 2u * r.count;
  auto reg = [this](int i) -> uint16_t { return (this->response_[2 + 2 * i] << 8) | this->response_[3 + 2 * i]; };
  auto fp32 = [&]() -> float {
    const uint32_t u = ((uint32_t) reg(0) << 16) | reg(1);
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
  };
  auto pub = [](sensor::Sensor *s, float v) {
    if (s != nullptr)
      s->publish_state(v);
  };
  switch (step) {
    case SLOW_VCC:
      pub(this->vcc_sensor_, valid ? fp32() : NAN);
      break;
    case SLOW_CHIP_TEMP:
      pub(this->chip_temperature_sensor_, valid ? fp32() : NAN);
      break;
    case SLOW_TEMP_OFFSET:
      // int8 offset, the high byte is 0x00 or sign extended depending on firmware
      pub(this->temperature_offset_sensor_, valid ? (int8_t) (reg(0) & 0xFF) / 10.0f : NAN);
      break;
    case SLOW_HUMI_OFFSET:
      pub(this->humidity_offset_sensor_, valid ? (int8_t) (reg(0) & 0xFF) / 10.0f : NAN);
      break;
    case SLOW_ADDRESS:
      pub(this->address_sensor_, valid ? (float) (reg(0) & 0xFF) : NAN);
      break;
    case SLOW_I2C_SCAN: {
      if (this->i2c_scan_sensor_ == nullptr)
        break;
      if (!valid) {
        this->i2c_scan_sensor_->publish_state("n/a");
        break;
      }
      std::string found;
      for (int i = 0; i < r.count; i++) {
        const uint8_t a = reg(i) & 0xFF;
        if (a == 0)
          continue;
        char buf[8];
        snprintf(buf, sizeof(buf), "%s0x%02X", found.empty() ? "" : " ", a);
        found += buf;
      }
      this->i2c_scan_sensor_->publish_state(found.empty() ? "none" : found);
      break;
    }
    default:
      break;
  }
}

void TinnyFlasher::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Tinny flasher:\n"
                "  Main baud rate: %" PRIu32 "\n"
                "  Boot baud rate: %" PRIu32 "\n"
                "  Paused pollers: %u",
                this->main_baud_, this->boot_baud_, (unsigned) this->paused_.size());
  for (const auto &fw : this->firmwares_)
    ESP_LOGCONFIG(TAG, "  Firmware '%s': %u bytes", fw.name, (unsigned) fw.size);
}

const TinnyFlasher::Firmware *TinnyFlasher::find_firmware_(const std::string &name) const {
  for (const auto &fw : this->firmwares_) {
    if (name == fw.name)
      return &fw;
  }
  return nullptr;
}

bool TinnyFlasher::flash(uint8_t address, const std::string &name) {
  const Firmware *fw = this->find_firmware_(name);
  if (fw == nullptr) {
    this->status_("Error: unknown firmware '" + name + "'");
    return false;
  }
  return this->start_(Mode::FLASH, address, fw);
}

bool TinnyFlasher::scan(uint8_t first, uint8_t last) {
  if (first == 0 || last > 247 || first > last) {
    this->status_("Error: invalid scan range " + std::to_string(first) + "-" + std::to_string(last));
    return false;
  }
  if (this->is_busy()) {
    ESP_LOGW(TAG, "Busy, request ignored");
    return false;
  }
  this->scan_first_ = first;
  this->scan_last_ = last;
  return this->start_(Mode::SCAN, this->target_, nullptr);
}

void TinnyFlasher::scan_next_() {
  if (this->scan_address_ > this->scan_last_) {
    this->scan_done_();
    return;
  }
  const unsigned total = this->scan_last_ - this->scan_first_ + 1;
  const unsigned done = this->scan_address_ - this->scan_first_;
  this->progress_(100.0f * done / total);
  this->status_("Scanning " + std::to_string(this->scan_address_) + " (" + std::to_string(this->scan_first_) + "-" +
                std::to_string(this->scan_last_) + "), found " + std::to_string(this->scan_hits_.size()));
  this->set_address(this->scan_address_);
  this->enter_(State::SCAN_VARIANT);
  this->read_input_registers(0x1000, 1);
}

void TinnyFlasher::scan_done_() {
  this->progress_(100);
  // grouped by variant + version: "sht 0.70: 1,2,5 | ds 0.70: 7"
  std::vector<std::pair<std::string, std::string>> groups;
  for (const auto &hit : this->scan_hits_) {
    ESP_LOGI(TAG, "Scan: satellite %u, variant %s, version %s", hit.address, hit.variant.c_str(),
             hit.version.c_str());
    const std::string key = hit.variant + " " + hit.version;
    auto it = std::find_if(groups.begin(), groups.end(), [&](const auto &g) { return g.first == key; });
    if (it == groups.end()) {
      groups.emplace_back(key, std::to_string(hit.address));
    } else {
      it->second += "," + std::to_string(hit.address);
    }
  }
  std::string result;
  for (const auto &g : groups) {
    if (!result.empty())
      result += " | ";
    result += g.first + ": " + g.second;
  }
  if (result.empty())
    result = "none";
  // Home Assistant cuts states at 255 characters
  if (result.size() > 250)
    result = result.substr(0, 247) + "...";
  if (this->scan_result_sensor_ != nullptr)
    this->scan_result_sensor_->publish_state(result);
  if (this->scan_count_sensor_ != nullptr)
    this->scan_count_sensor_->publish_state(this->scan_hits_.size());
  this->set_address(this->target_);
  this->finish_("Scan " + std::to_string(this->scan_first_) + "-" + std::to_string(this->scan_last_) + ": " +
                std::to_string(this->scan_hits_.size()) + " found");
}

bool TinnyFlasher::check_address(uint8_t address) {
  if (this->is_busy()) {
    ESP_LOGW(TAG, "Busy, request ignored");
    return false;
  }
  return this->start_(Mode::CHECK_ADDRESS, address, nullptr);
}

void TinnyFlasher::address_check_(const std::string &message) {
  if (this->address_check_sensor_ != nullptr)
    this->address_check_sensor_->publish_state(message);
}

bool TinnyFlasher::change_address(uint8_t address, uint8_t new_address) {
  if (new_address == 0 || new_address > 247) {
    this->status_("Error: invalid new address " + std::to_string(new_address));
    return false;
  }
  if (new_address == address) {
    this->status_("Error: new address is the same as the old one");
    return false;
  }
  if (this->is_busy()) {
    ESP_LOGW(TAG, "Busy, request ignored");
    return false;
  }
  this->new_address_ = new_address;
  return this->start_(Mode::SET_ADDRESS, address, nullptr);
}

static bool offset_value(float offset, uint16_t *value) {
  if (std::isnan(offset))
    return false;
  const long v = lroundf(offset * 10.0f);
  if (v < -128 || v > 127)
    return false;
  *value = (uint16_t) (int16_t) v;  // sign extended, the firmware takes 0x00xx or 0xFFxx
  return true;
}

bool TinnyFlasher::set_temperature_offset(float offset) {
  if (this->is_busy() || !offset_value(offset, &this->write_value_)) {
    ESP_LOGW(TAG, "Temperature offset %.1f not written (busy or out of range)", offset);
    return false;
  }
  this->write_register_ = 0x0011;
  return this->start_(Mode::WRITE_REGISTER, this->target_, nullptr);
}

bool TinnyFlasher::set_humidity_offset(float offset) {
  if (this->is_busy() || !offset_value(offset, &this->write_value_)) {
    ESP_LOGW(TAG, "Humidity offset %.1f not written (busy or out of range)", offset);
    return false;
  }
  this->write_register_ = 0x0021;
  return this->start_(Mode::WRITE_REGISTER, this->target_, nullptr);
}

bool TinnyFlasher::enter_boot(uint8_t address) { return this->start_(Mode::ENTER_BOOT, address, nullptr); }

bool TinnyFlasher::leave_boot(uint8_t address) { return this->start_(Mode::LEAVE_BOOT, address, nullptr); }

void TinnyFlasher::abort() {
  if (this->is_busy())
    this->fail_("aborted");
}

bool TinnyFlasher::start_(Mode mode, uint8_t address, const Firmware *firmware) {
  if (this->is_busy()) {
    ESP_LOGW(TAG, "Busy, request ignored");
    return false;
  }
  if (address == 0 || address > 247) {
    this->status_("Error: invalid address " + std::to_string(address));
    return false;
  }
  this->mode_ = mode;
  this->firmware_ = firmware;
  this->offset_ = 0;
  this->block_len_ = 8;
  this->target_ = address;
  this->target_pending_ = false;
  this->set_address(address);
  this->version_.clear();
  this->flash_start_ = millis();
  this->last_percent_ = -1;
  if (mode == Mode::FLASH)
    this->progress_(0);

  if (mode == Mode::FLASH) {
    ESP_LOGI(TAG, "Flashing '%s' (%u bytes) into satellite %u", firmware->name, (unsigned) firmware->size, address);
  }
  this->boot_bauds_.clear();
  if (this->found_boot_baud_ != 0)
    this->boot_bauds_.push_back(this->found_boot_baud_);
  for (float factor : BOOT_BAUD_FACTORS) {
    const uint32_t baud = (uint32_t) (this->boot_baud_ * factor);
    if (baud != this->found_boot_baud_)
      this->boot_bauds_.push_back(baud);
  }
  this->boot_baud_index_ = 0;
  this->status_("Pausing modbus polling");
  this->high_freq_.start();
  this->pause_pollers_(true);
  this->enter_(State::DRAIN);
  return true;
}

void TinnyFlasher::enter_(State state) {
  this->state_ = state;
  this->tries_ = 0;
  this->state_start_ = millis();
  this->result_ = Result::NONE;
  this->response_.clear();
}

void TinnyFlasher::loop() {
  if (this->state_ == State::IDLE)
    return;

  const uint32_t elapsed = millis() - this->state_start_;
  const Result result = this->result_;

  switch (this->state_) {
    case State::IDLE:
      break;

    case State::MONITOR_BLOCK:
      if (result == Result::NONE)
        break;
      if (this->target_pending_) {
        // answer of the previous satellite
        this->enter_(State::IDLE);
        this->apply_target_();
        break;
      }
      if (result == Result::EXCEPTION && this->block_len_ == 8) {
        // firmware before 0.69 has no DS18B20 register 0x1007
        this->block_len_ = 7;
        this->enter_(State::MONITOR_BLOCK);
        this->read_input_registers(0x1000, this->block_len_);
        break;
      }
      this->publish_block_(result == Result::OK);
      if (result == Result::EXCEPTION && this->variant_sensor_ != nullptr)
        this->variant_sensor_->publish_state("old firmware (no 0x1000 block)");
      if (result == Result::NO_RESPONSE) {
        if (this->variant_sensor_ != nullptr)
          this->variant_sensor_->publish_state("no answer");
        if (this->version_sensor_ != nullptr)
          this->version_sensor_->publish_state("");
        this->clear_slow_();
        this->enter_(State::IDLE);
        break;
      }
      this->enter_(State::MONITOR_VERSION);
      this->read_holding_registers(0x0001, 2);
      break;

    case State::MONITOR_VERSION:
      if (result == Result::NONE)
        break;
      if (this->target_pending_) {
        this->enter_(State::IDLE);
        this->apply_target_();
        break;
      }
      if (result == Result::OK && this->response_.size() >= 6 && this->version_sensor_ != nullptr)
        this->version_sensor_->publish_state(std::string(reinterpret_cast<const char *>(&this->response_[2]), 4));
      if (this->slow_countdown_ > 0) {
        this->slow_countdown_--;
        this->enter_(State::IDLE);
        break;
      }
      this->slow_countdown_ = this->slow_every_ - 1;
      this->slow_step_ = 0;
      this->monitor_slow_next_();
      break;

    case State::MONITOR_SLOW:
      if (result == Result::NONE)
        break;
      if (this->target_pending_) {
        this->enter_(State::IDLE);
        this->apply_target_();
        break;
      }
      if (result == Result::NO_RESPONSE) {
        // satellite went away, the next block poll reports it
        this->slow_countdown_ = 0;
        this->enter_(State::IDLE);
        break;
      }
      // 0x06 busy: I2C scan while a DS18B20 converts, keep the last value
      if (!(result == Result::EXCEPTION && this->exception_ == modbus::ExceptionCode::SERVER_DEVICE_BUSY))
        this->publish_slow_(this->slow_step_, result == Result::OK);
      this->slow_step_++;
      this->monitor_slow_next_();
      break;

    case State::DRAIN:
      // let frames of the paused controllers finish before touching the baud rate
      if (!this->hub_->tx_buffer_empty() || this->hub_->tx_blocked()) {
        if (elapsed > DRAIN_TIMEOUT_MS)
          this->fail_("modbus queue did not drain");
        break;
      }
      if (this->mode_ == Mode::SET_ADDRESS) {
        this->set_baud_(this->main_baud_);
        this->status_("Checking address " + std::to_string(this->new_address_) + " is free");
        this->set_address(this->new_address_);
        this->enter_(State::ADDR_PROBE);
        this->read_holding_registers(0x0002, 1);
      } else if (this->mode_ == Mode::SCAN) {
        this->set_baud_(this->main_baud_);
        this->scan_hits_.clear();
        this->scan_address_ = this->scan_first_;
        this->last_percent_ = -1;
        if (this->scan_result_sensor_ != nullptr)
          this->scan_result_sensor_->publish_state("scanning...");
        this->scan_next_();
      } else if (this->mode_ == Mode::CHECK_ADDRESS) {
        this->set_baud_(this->main_baud_);
        this->status_("Checking address " + std::to_string(this->target_));
        this->address_check_("checking " + std::to_string(this->target_) + "...");
        this->old_address_ = 0;
        this->old_answers_ = false;
        this->enter_(State::CHECK_VARIANT);
        this->read_input_registers(0x1000, 1);
      } else if (this->mode_ == Mode::WRITE_REGISTER) {
        this->set_baud_(this->main_baud_);
        this->status_("Writing register");
        this->enter_(State::REG_WRITE);
        this->write_single_register(this->write_register_, this->write_value_);
      } else if (this->mode_ == Mode::LEAVE_BOOT) {
        this->status_("Searching bootloader");
        this->set_baud_(this->boot_bauds_[0]);
        this->enter_(State::BOOT_SETTLE);
      } else {
        this->set_baud_(this->main_baud_);
        this->status_("Switching to bootloader");
        this->enter_(State::TO_BOOT);
        this->write_single_register(0x0000, 0x0001);
      }
      break;

    case State::TO_BOOT:
      if (result == Result::NONE)
        break;
      // no answer or an exception is fine: the satellite may already sit in the bootloader,
      // the probe at boot baud decides
      this->status_("Searching bootloader");
      this->set_baud_(this->boot_bauds_[0]);
      this->enter_(State::BOOT_SETTLE);
      break;

    case State::BOOT_SETTLE:
      if (elapsed < BOOT_SETTLE_MS)
        break;
      this->enter_(State::BOOT_PROBE);
      this->read_holding_registers(0x0000, 1);
      break;

    case State::BOOT_PROBE:
      if (result == Result::NONE)
        break;
      if (result == Result::OK && this->response_.size() >= 4 && this->response_[3] == 0x01) {
        this->boot_checks_ = 0;
        this->send_boot_check_();
        break;
      }
      // retries of a missing answer are done by the hub, see on_no_response()
      this->next_boot_baud_(result == Result::OK ? "not in boot mode" : "no answer");
      break;

    case State::BOOT_CHECK: {
      if (result == Result::NONE)
        break;
      if (result != Result::EXCEPTION || this->exception_ != modbus::ExceptionCode::ILLEGAL_DATA_ADDRESS) {
        this->next_boot_baud_("page frame check failed");
        break;
      }
      if (++this->boot_checks_ < BOOT_CHECKS) {
        this->send_boot_check_();
        break;
      }
      this->found_boot_baud_ = this->uart_->get_baud_rate();
      ESP_LOGI(TAG, "Bootloader answers at %" PRIu32 " baud", this->found_boot_baud_);
      if (this->mode_ == Mode::ENTER_BOOT) {
        this->finish_("In bootloader (" + std::to_string(this->found_boot_baud_) + " baud)");
      } else if (this->mode_ == Mode::LEAVE_BOOT) {
        this->status_("Starting main app");
        this->enter_(State::TO_MAIN);
        this->write_single_register(0x0000, 0x0000);
      } else {
        // offset_ is kept: after a failed page the flash continues at the new baud rate
        this->status_("Flashing");
        this->send_page_();
      }
      break;
    }

    case State::WRITE_PAGE:
      if (result == Result::NONE)
        break;
      if (result == Result::OK) {
        this->offset_ += PAGE_SIZE;
        this->progress_(100.0f * std::min<size_t>(this->offset_, this->firmware_->size) / this->firmware_->size);
        if (this->offset_ < this->firmware_->size) {
          this->send_page_();
        } else {
          ESP_LOGI(TAG, "%u bytes written in %" PRIu32 " ms", (unsigned) this->firmware_->size,
                   millis() - this->flash_start_);
          this->status_("Starting main app");
          this->enter_(State::TO_MAIN);
          this->write_single_register(0x0000, 0x0000);
        }
        break;
      }
      if (result == Result::NO_RESPONSE) {
        // the RC oscillator of the satellite drifted: continue at the next working baud rate
        ESP_LOGW(TAG, "Page 0x%04X failed at %" PRIu32 " baud", this->offset_, this->uart_->get_baud_rate());
        this->next_boot_baud_("page failed");
        break;
      }
      {
        char buf[64];
        snprintf(buf, sizeof(buf), "page 0x%04X refused (exception 0x%02X)", this->offset_,
                 static_cast<uint8_t>(this->exception_));
        this->fail_(buf);
      }
      break;

    case State::TO_MAIN:
      if (result == Result::NONE)
        break;
      this->set_baud_(this->main_baud_);
      this->enter_(State::MAIN_SETTLE);
      break;

    case State::MAIN_SETTLE:
      if (elapsed < MAIN_SETTLE_MS)
        break;
      this->enter_(State::VERIFY_VERSION);
      this->read_holding_registers(0x0001, 2);
      break;

    case State::VERIFY_VERSION:
      if (result == Result::NONE)
        break;
      if (result == Result::OK && this->response_.size() >= 6) {
        this->version_.assign(reinterpret_cast<const char *>(&this->response_[2]), 4);
        this->enter_(State::VERIFY_VARIANT);
        this->read_input_registers(0x1000, 1);
        break;
      }
      this->fail_("main app does not answer (still in bootloader?)");
      break;

    case State::VERIFY_VARIANT: {
      if (result == Result::NONE)
        break;
      std::string msg = "OK, version " + this->version_;
      if (this->found_boot_baud_ != 0 && this->found_boot_baud_ != this->boot_baud_)
        msg += ", boot " + std::to_string(this->found_boot_baud_) + " baud";
      if (result == Result::OK && this->response_.size() >= 4) {
        const char *variant = variant_name(this->response_[2]);
        msg += std::string(", variant ") + variant;
        if (this->mode_ == Mode::FLASH && strcmp(variant, this->firmware_->name) != 0 &&
            strcmp(variant, "?") != 0) {
          this->fail_(msg + " (expected " + this->firmware_->name + ")");
          break;
        }
      } else {
        msg += " (no variant register)";
      }
      this->finish_(msg);
      if (this->version_sensor_ != nullptr)
        this->version_sensor_->publish_state(this->version_);
      break;
    }

    case State::ADDR_PROBE:
      if (result == Result::NONE)
        break;
      if (result != Result::NO_RESPONSE) {
        this->set_address(this->target_);
        this->fail_("address " + std::to_string(this->new_address_) + " is already used");
        break;
      }
      this->status_("Changing address " + std::to_string(this->target_) + " -> " +
                    std::to_string(this->new_address_));
      this->set_address(this->target_);
      this->enter_(State::ADDR_WRITE);
      this->write_single_register(0x0001, this->new_address_);
      break;

    case State::ADDR_WRITE:
      if (result == Result::NONE)
        break;
      if (result == Result::EXCEPTION) {
        char buf[48];
        snprintf(buf, sizeof(buf), "address change refused (exception 0x%02X)", static_cast<uint8_t>(this->exception_));
        this->fail_(buf);
        break;
      }
      // a lost echo does not mean the write failed, the read back decides
      this->set_address(this->new_address_);
      this->enter_(State::ADDR_VERIFY);
      this->read_holding_registers(0x0002, 1);
      break;

    case State::ADDR_VERIFY: {
      if (result == Result::NONE)
        break;
      const uint8_t old_address = this->target_;
      if (result != Result::OK || this->response_.size() < 4 || this->response_[3] != this->new_address_) {
        this->set_address(old_address);
        this->address_check_("FAIL " + std::to_string(old_address) + " -> " + std::to_string(this->new_address_) +
                             ": no answer at the new address");
        this->fail_("satellite does not answer at address " + std::to_string(this->new_address_));
        break;
      }
      // the satellite moved, from now on the target is the new address
      this->target_ = this->new_address_;
      this->target_pending_ = false;
      this->slow_countdown_ = 0;
      this->old_address_ = old_address;
      this->address_changed_callback_.call(this->target_);
      this->status_("Checking address " + std::to_string(old_address) + " is silent");
      this->set_address(old_address);
      this->enter_(State::CHECK_OLD);
      this->read_holding_registers(0x0002, 1);
      break;
    }

    case State::CHECK_OLD:
      if (result == Result::NONE)
        break;
      this->old_answers_ = result != Result::NO_RESPONSE;
      this->status_("Checking address " + std::to_string(this->target_));
      this->set_address(this->target_);
      this->enter_(State::CHECK_VARIANT);
      this->read_input_registers(0x1000, 1);
      break;

    case State::CHECK_VARIANT:
      if (result == Result::NONE)
        break;
      if (result == Result::NO_RESPONSE) {
        this->address_check_("FAIL: no answer at " + std::to_string(this->target_));
        this->fail_("satellite does not answer at address " + std::to_string(this->target_));
        break;
      }
      // firmware without the 0x1000 block answers with an exception, it still answers
      this->check_variant_ = (result == Result::OK && this->response_.size() >= 4)
                                 ? std::string(variant_name(this->response_[2]))
                                 : std::string("old fw");
      this->enter_(State::CHECK_VERSION);
      this->read_holding_registers(0x0001, 2);
      break;

    case State::SCAN_VARIANT:
      if (result == Result::NONE)
        break;
      if (result == Result::NO_RESPONSE) {
        this->scan_address_++;
        this->scan_next_();
        break;
      }
      // an exception is an answer too (firmware without the 0x1000 block)
      this->scan_hits_.push_back({this->scan_address_,
                                  (result == Result::OK && this->response_.size() >= 4)
                                      ? std::string(variant_name(this->response_[2]))
                                      : std::string("old"),
                                  "?"});
      this->enter_(State::SCAN_VERSION);
      this->read_holding_registers(0x0001, 2);
      break;

    case State::SCAN_VERSION:
      if (result == Result::NONE)
        break;
      if (result == Result::OK && this->response_.size() >= 6)
        this->scan_hits_.back().version.assign(reinterpret_cast<const char *>(&this->response_[2]), 4);
      this->scan_address_++;
      this->scan_next_();
      break;

    case State::CHECK_VERSION: {
      if (result == Result::NONE)
        break;
      if (result != Result::OK || this->response_.size() < 6) {
        this->address_check_("FAIL: no version from " + std::to_string(this->target_));
        this->fail_("satellite does not answer at address " + std::to_string(this->target_));
        break;
      }
      const std::string version(reinterpret_cast<const char *>(&this->response_[2]), 4);
      std::string msg = "OK ";
      if (this->old_address_ != 0)
        msg += std::to_string(this->old_address_) + " -> ";
      msg += std::to_string(this->target_) + ": " + this->check_variant_ + " " + version;
      if (this->old_address_ != 0) {
        if (this->old_answers_) {
          // a second satellite had the same old address
          msg = "WARN " + msg.substr(3) + ", old address " + std::to_string(this->old_address_) +
                " still answers (duplicate?)";
        } else {
          msg += ", " + std::to_string(this->old_address_) + " silent";
        }
      }
      this->address_check_(msg);
      if (this->version_sensor_ != nullptr)
        this->version_sensor_->publish_state(version);
      this->finish_(msg);
      this->update();
      break;
    }

    case State::REG_WRITE:
      if (result == Result::NONE)
        break;
      if (result != Result::OK) {
        char buf[64];
        snprintf(buf, sizeof(buf), "register 0x%04X not written (%s)", this->write_register_,
                 result == Result::EXCEPTION ? "exception" : "no answer");
        this->fail_(buf);
        break;
      }
      this->slow_countdown_ = 0;
      this->finish_("Register written");
      this->update();
      break;
  }
}

void TinnyFlasher::send_page_() {
  // non standard 0x10: bootloader expects no byte count, 16 registers = 32 bytes of data
  uint8_t pdu[5 + PAGE_SIZE];
  pdu[0] = FC_WRITE_PAGES;
  pdu[1] = this->offset_ >> 8;
  pdu[2] = this->offset_ & 0xFF;
  pdu[3] = 0x00;
  pdu[4] = PAGE_SIZE / 2;
  memset(&pdu[5], 0xFF, PAGE_SIZE);
  const size_t len = std::min<size_t>(PAGE_SIZE, this->firmware_->size - this->offset_);
  for (size_t i = 0; i < len; i++)
    pdu[5 + i] = progmem_read_byte(&this->firmware_->data[this->offset_ + i]);

  this->enter_(State::WRITE_PAGE);
  if (!this->queue_pdu(std::span<const uint8_t>(pdu, sizeof(pdu))))
    this->fail_("page refused by modbus hub");
}

void TinnyFlasher::next_boot_baud_(const char *reason) {
  ESP_LOGD(TAG, "Bootloader at %" PRIu32 " baud: %s", this->uart_->get_baud_rate(), reason);
  if (++this->boot_baud_index_ >= this->boot_bauds_.size()) {
    this->fail_("bootloader does not answer");
    return;
  }
  this->set_baud_(this->boot_bauds_[this->boot_baud_index_]);
  this->enter_(State::BOOT_SETTLE);
}

void TinnyFlasher::send_boot_check_() {
  uint8_t pdu[5 + PAGE_SIZE];
  pdu[0] = FC_WRITE_PAGES;
  pdu[1] = BOOT_CHECK_ADDRESS >> 8;
  pdu[2] = BOOT_CHECK_ADDRESS & 0xFF;
  pdu[3] = 0x00;
  pdu[4] = PAGE_SIZE / 2;
  memset(&pdu[5], 0xFF, PAGE_SIZE);
  this->enter_(State::BOOT_CHECK);
  if (!this->queue_pdu(std::span<const uint8_t>(pdu, sizeof(pdu))))
    this->fail_("check frame refused by modbus hub");
}

void TinnyFlasher::set_baud_(uint32_t baud) {
  if (this->uart_->get_baud_rate() == baud)
    return;
  ESP_LOGD(TAG, "Bus baud rate %" PRIu32, baud);
  this->uart_->flush();
  this->uart_->set_baud_rate(baud);
#if defined(USE_ESP8266) || defined(USE_ESP32)
  this->uart_->load_settings(false);
#else
  ESP_LOGW(TAG, "UART baud rate change is not supported on this platform");
#endif
  // recompute modbus frame timing for the new baud rate
  this->hub_->setup();
}

void TinnyFlasher::pause_pollers_(bool pause) {
  for (auto *component : this->paused_) {
    if (pause) {
      component->stop_poller();
    } else {
      component->start_poller();
    }
  }
}

void TinnyFlasher::finish_(const std::string &message) {
  ESP_LOGI(TAG, "Satellite %u: %s", this->address_, message.c_str());
  this->enter_(State::IDLE);
  // also after enter_boot(): the bootloader waits, the other satellites stay reachable
  this->set_baud_(this->main_baud_);
  this->pause_pollers_(false);
  this->high_freq_.stop();
  this->status_(message);
  if (this->target_pending_)
    this->apply_target_();
}

void TinnyFlasher::fail_(const std::string &message) {
  ESP_LOGE(TAG, "Satellite %u: %s", this->address_, message.c_str());
  this->enter_(State::IDLE);
  this->clear_tx_queue_for_device();
  this->set_baud_(this->main_baud_);
  this->pause_pollers_(false);
  this->high_freq_.stop();
  this->status_("Error: " + message);
  if (this->target_pending_)
    this->apply_target_();
}

void TinnyFlasher::status_(const std::string &message) {
  if (this->status_sensor_ != nullptr)
    this->status_sensor_->publish_state(message);
}

void TinnyFlasher::progress_(float percent) {
  // whole percents only, ~100 updates per flash
  const int8_t whole = (int8_t) percent;
  if (this->progress_sensor_ == nullptr || whole == this->last_percent_)
    return;
  this->last_percent_ = whole;
  this->progress_sensor_->publish_state(whole);
}

void TinnyFlasher::on_response(std::span<const uint8_t> request_pdu, std::span<const uint8_t> response_pdu) {
  if (this->state_ == State::WRITE_PAGE) {
    // echo: fc, start address, register count
    if (response_pdu.size() < 5 || response_pdu[0] != FC_WRITE_PAGES || response_pdu[1] != request_pdu[1] ||
        response_pdu[2] != request_pdu[2]) {
      ESP_LOGW(TAG, "Unexpected page echo");
      this->result_ = Result::NO_RESPONSE;
      return;
    }
  }
  this->response_.assign(response_pdu.begin(), response_pdu.end());
  this->result_ = Result::OK;
}

void TinnyFlasher::on_error(std::span<const uint8_t> request_pdu, modbus::ExceptionCode exception_code) {
  // the boot baud check expects exception 2 for the protected loader area
  if (this->state_ == State::BOOT_CHECK) {
    ESP_LOGV(TAG, "Boot check answered with exception 0x%02X", static_cast<uint8_t>(exception_code));
  } else if (this->state_ == State::MONITOR_SLOW) {
    // registers missing in this variant / firmware (e.g. no I2C scan in ds)
    ESP_LOGD(TAG, "Exception 0x%02X for register 0x%04X", static_cast<uint8_t>(exception_code),
             SLOW_READS[this->slow_step_].address);
  } else {
    ESP_LOGW(TAG, "Exception 0x%02X for function 0x%02X", static_cast<uint8_t>(exception_code),
             request_pdu.empty() ? 0 : request_pdu[0]);
  }
  this->exception_ = exception_code;
  this->result_ = Result::EXCEPTION;
}

bool TinnyFlasher::on_no_response(std::span<const uint8_t> request_pdu) {
  // let the hub resend the same frame (a new identical frame would be merged into the timed out one)
  uint8_t max_tries = 0;
  switch (this->state_) {
    case State::BOOT_PROBE:
      max_tries = BAUD_PROBE_TRIES;
      break;
    case State::VERIFY_VERSION:
    case State::ADDR_VERIFY:
    case State::REG_WRITE:
      max_tries = PROBE_TRIES;
      break;
    case State::CHECK_VARIANT:
    case State::CHECK_VERSION:
    case State::SCAN_VERSION:
      max_tries = PROBE_TRIES;
      break;
    case State::ADDR_PROBE:
    case State::CHECK_OLD:
    case State::SCAN_VARIANT:
      max_tries = ADDR_PROBE_TRIES;
      break;
    case State::WRITE_PAGE:
      max_tries = PAGE_TRIES;
      break;
    default:
      break;
  }
  if (++this->tries_ < max_tries) {
    ESP_LOGW(TAG, "No answer (function 0x%02X, offset 0x%04X), retry %u", request_pdu.empty() ? 0 : request_pdu[0],
             this->offset_, this->tries_);
    return true;
  }
  this->result_ = Result::NO_RESPONSE;
  return false;
}

void TinnyFlasher::on_not_sent(std::span<const uint8_t> request_pdu) { this->result_ = Result::NO_RESPONSE; }

}  // namespace esphome::tinny_flasher
