#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "taixia.h"

namespace esphome {
namespace taixia {

static const char *const TAG = "taixia";
static const uint8_t RESPONSE_LENGTH = 255;

// Framing limits for the non-blocking receiver in loop().
static const uint8_t MIN_FRAME_LENGTH = 6;
static const uint8_t MAX_FRAME_LENGTH = 200;
// Hard cap on the accumulation buffer. A full appliance status response is
// ~115 bytes, so this leaves ample room for a partial frame plus a queued one.
static const size_t RX_BUFFER_MAX = 512;
// If a frame stays incomplete for this long, treat it as truncated and
// resynchronise rather than waiting for bytes that will never arrive.
static const uint32_t RX_STALE_MS = 250;
// Panasonic CZ-T007 virtual-IR power-off frame via hidden Service ID 0x70.
// Triggers native factory mold-dry (drying) when the indoor unit's conditions
// are met, unlike standard TaiSEIA 06:01:80:00:00:87 which hard-powers off.
static const uint8_t PANASONIC_IR_POWER_OFF_CMD[13] = {
    0x0D, 0x01, 0x70, 0x02, 0x20, 0xE0, 0x04, 0x80, 0x98, 0x33, 0x51, 0x00, 0xC0};
static const uint32_t PANASONIC_IR_ACK_TIMEOUT_MS = 350;
static const uint32_t PANASONIC_IR_POST_ACK_DELAY_MS = 250;

  void TaiXia::dump_config() {
    ESP_LOGCONFIG(TAG, "TaiXIA:");
    ESP_LOGCONFIG(TAG, "    SA_ID: %x", this->sa_id_);
    ESP_LOGCONFIG(TAG, "    Panasonic IR power-off: %s", this->panasonic_ir_power_off_ ? "YES" : "NO");
    check_uart_settings(9600);
  }

  // ---=== Calc XOR ===---
  uint8_t TaiXia::checksum(const uint8_t *data, uint8_t len) {
    uint8_t crc = 0x0;
    while (len--) {
      crc ^= *data++;
    }
    return crc;
  }

  bool TaiXia::write_command_(const uint8_t *command, uint8_t *response, uint8_t len, uint8_t rlen, uint32_t timeout) {
    ESP_LOGV(TAG, "command %x %x %x %x %x %x, wait %d us", command[0], command[1], command[2], command[3], command[4], command[5], this->response_time_);

    if (response == nullptr)
      return true;

    this->flush();

    this->write_array(command, len);

    if (this->response_time_ != 0) {
      delayMicroseconds(this->response_time_);
      while (!available() && timeout > 0) {
        timeout--;
        if (timeout == 0) {
            ESP_LOGE(TAG, "command timeout!");
            return false;
        }
      }
    }
    this->flush();

    // wait for data
    bool ret = this->read_array(response, rlen);
    this->flush();
    uint8_t crc = this->checksum(response, rlen - 1);
    if (crc != response[rlen - 1])
        return false;
    return ret;
  }

  bool TaiXia::write_command_(const uint8_t *command, uint8_t *response, uint8_t len, uint8_t rlen) {
    return this->write_command_(command, response, len, rlen, 6000);
  }

  void TaiXia::get_info_() {
    uint8_t i;
    this->buffer_.clear();

    this->send(6, 0, 0x00, SERVICE_ID_READ_VERSION, 0xFFFF);
    this->readline(false);

    if ((this->buffer_[0] >= 0x0) && (this->buffer_[1] == 0x0) && (this->buffer_[2] == SERVICE_ID_READ_VERSION)) {
      if (this->version_textsensor_ != nullptr) {
        std::string version;
        version = format_hex_pretty(this->buffer_[3]) + "." + format_hex_pretty(this->buffer_[4]);
        this->version_textsensor_->publish_state(version);
      }
    }
    this->buffer_.clear();

    this->send(6, 0, 0x00, SERVICE_ID_READ_SA_ID, 0xFFFF);
    if (this->response_time_ != 0) {
      delayMicroseconds(this->response_time_);
    }
    this->readline(false);

    if ((this->buffer_[0] >= 0x0) && (this->buffer_[1] == 0x0) && (this->buffer_[2] == SERVICE_ID_READ_SA_ID)) {
      if (this->sa_id_textsensor_ != nullptr) {
        std::string sa_id;
        sa_id = format_hex_pretty(this->buffer_[3]) + format_hex_pretty(this->buffer_[4]);
        this->sa_id_textsensor_->publish_state(sa_id);
      }
      // if not preset sa_id
      if (this->sa_id_ == 0)
        this->sa_id_ = this->buffer_[3] << 8 | this->buffer_[4];
    }
    this->buffer_.clear();

    this->send(6, 0, 0x00, SERVICE_ID_READ_BRAND, 0xFFFF);
    if (this->response_time_ != 0) {
      delayMicroseconds(this->response_time_);
    }
    this->readline(false);

    if ((this->buffer_[0] >= 0x0) && (this->buffer_[1] == 0x0) && (this->buffer_[2] == SERVICE_ID_READ_BRAND)) {
      std::string brand;
      for (i = 3; i < this->buffer_[0]; i++) {
        if (this->buffer_[i] != 0x0) {
          brand = brand + str_sprintf("%c", this->buffer_[i]);
        } else {
          break;
        }
      }
      if (this->brand_textsensor_ != nullptr) {
        this->brand_textsensor_->publish_state(brand);
      }
    }
    this->buffer_.clear();

    this->send(6, 0, 0x00, SERVICE_ID_READ_MODEL, 0xFFFF);
    if (this->response_time_ != 0) {
      delayMicroseconds(this->response_time_);
    }
    this->readline(false);

    if ((this->buffer_[0] >= 0x0) && (this->buffer_[1] == 0x0) && (this->buffer_[2] == SERVICE_ID_READ_MODEL)) {
      std::string model;
      for (i = 3; i < this->buffer_[0]; i++) {
        if (this->buffer_[i] != 0x0) {
          model = model + str_sprintf("%c", this->buffer_[i]);
        } else {
          break;
        }
      }
      if (this->model_textsensor_ != nullptr) {
        this->model_textsensor_->publish_state(model);
      }
    }
    this->buffer_.clear();

    this->send(6, 0, 0x00, SERVICE_ID_READ_SERVICES, 0xFFFF);
    if (this->response_time_ != 0) {
      delayMicroseconds(this->response_time_);
    }
    this->readline(false);

    uint8_t len = this->buffer_[0];
    uint8_t crc = 0;
    if (len >= 6) {
      uint8_t data = 0;
      for (i = 0; i < len - 1; i++) {
        data = this->buffer_[i];
        crc ^= data++;
      }
    }

    // compatible with Panasonic which do not include service id of read services in response
    if ((this->buffer_[0] >= 0x0)
//        && (this->buffer_[1] == 0x0) && (this->buffer_[2] == SERVICE_ID_READ_SERVICES)
        && crc == this->buffer_[len - 1]
      ) {
      std::string services;
      uint8_t start = 1;
      if (this->buffer_[2] == SERVICE_ID_READ_SERVICES)
        start = 3;

      for (i = start; i < this->buffer_[0]; i++) {
        services = services + format_hex_pretty(this->buffer_[i]) + " ";
      }
      if (this->services_textsensor_ != nullptr) {
        this->services_textsensor_->publish_state(services);
      }
    }
    this->buffer_.clear();
  }

  void TaiXia::setup() {
    uint8_t i, j, k;

    if (this->version_ < 3.0)
      return;

    this->send(6, 0, 0x00, SERVICE_ID_REGISTER, 0xFFFF);
    this->readline(false);

//    uint8_t crc = this->checksum(this->buffer_, this->buffer_[0] - 1);
    if ((this->buffer_[0] >= 0x0) && (this->buffer_[1] == 0x0) && (this->buffer_[2] == SERVICE_ID_REGISTER)) {

      std::string brand;
      for (i = 8; i < this->buffer_[0]; i++) {
        if (this->buffer_[i] != 0x0) {
          brand = brand + str_sprintf("%c", this->buffer_[i]);
        } else {
          break;
        }
      }

      std::string model;
      for (j = i + 1; j < this->buffer_[0]; j++) {
        if (this->buffer_[j] != 0x0) {
          model = model + str_sprintf("%c", this->buffer_[j]);
        } else {
          break;
        }
      }

      std::string services;
      for (k = j + 1; k < this->buffer_[0]; k++) {
        services = services + format_hex_pretty(this->buffer_[k]) + " ";
      }

      if (this->sa_id_textsensor_ != nullptr) {
        std::string sa_id;
        sa_id = format_hex_pretty(this->buffer_[6]) + format_hex_pretty(this->buffer_[7]);
        this->sa_id_textsensor_->publish_state(sa_id);
      }
      if (this->brand_textsensor_ != nullptr) {
        this->brand_textsensor_->publish_state(brand);
      }
      if (this->model_textsensor_ != nullptr) {
        this->model_textsensor_->publish_state(model);
      }
      if (this->services_textsensor_ != nullptr) {
        this->services_textsensor_->publish_state(services);
      }
      if (this->version_textsensor_ != nullptr) {
        std::string version;
        version = format_hex_pretty(this->buffer_[3]) + "." + format_hex_pretty(this->buffer_[4]);
        this->version_textsensor_->publish_state(version);
      }

      // if not preset sa_id
      if (this->sa_id_ == 0)
        this->sa_id_ = this->buffer_[6] << 8 | this->buffer_[7];
      } else {
        this->get_info_();
      }
  }

  void TaiXia::schedule_status_poll(uint32_t delay_ms) {
    this->status_poll_pending_ = true;
    this->status_poll_due_ms_ = millis() + delay_ms;
  }

  bool TaiXia::power_off_climate() {
    if (this->panasonic_ir_power_off_) {
      // Preserve any already-buffered RX bytes for loop().
      while (this->available() && (this->rx_.size() < RX_BUFFER_MAX)) {
        uint8_t c;
        if (!this->read_byte(&c)) {
          break;
        }
        this->rx_.push_back(c);
        this->rx_last_byte_ms_ = millis();
      }

      this->flush();
      this->write_array(PANASONIC_IR_POWER_OFF_CMD, sizeof(PANASONIC_IR_POWER_OFF_CMD));
      this->flush();

      // Wait for the 13-byte 0D:01:70 ACK with a self-contained millisecond
      // timeout so the shared write_command_() path for other brands is untouched.
      std::vector<uint8_t> ack_buf;
      ack_buf.reserve(32);
      const uint32_t start_ms = millis();
      while (millis() - start_ms < PANASONIC_IR_ACK_TIMEOUT_MS) {
        while (this->available()) {
          uint8_t c;
          if (!this->read_byte(&c)) {
            break;
          }
          ack_buf.push_back(c);
        }

        while (!ack_buf.empty()) {
          const uint8_t flen = ack_buf[0];
          if (flen < MIN_FRAME_LENGTH || flen > MAX_FRAME_LENGTH) {
            ack_buf.erase(ack_buf.begin());
            continue;
          }
          if (ack_buf.size() < flen) {
            break;
          }
          if (this->checksum(ack_buf.data(), flen - 1) == ack_buf[flen - 1]) {
            if (flen == sizeof(PANASONIC_IR_POWER_OFF_CMD) &&
                ack_buf[1] == SA_ID_CLIMATE && ack_buf[2] == 0x70) {
              ack_buf.erase(ack_buf.begin(), ack_buf.begin() + flen);
              for (uint8_t b : ack_buf) {
                if (this->rx_.size() < RX_BUFFER_MAX) {
                  this->rx_.push_back(b);
                }
              }
              if (!ack_buf.empty()) {
                this->rx_last_byte_ms_ = millis();
              }
              ESP_LOGD(TAG, "Panasonic 0x70 virtual-IR power-off ACKed");
              this->schedule_status_poll(PANASONIC_IR_POST_ACK_DELAY_MS);
              return true;
            }
            for (size_t k = 0; k < flen && this->rx_.size() < RX_BUFFER_MAX; k++) {
              this->rx_.push_back(ack_buf[k]);
            }
            this->rx_last_byte_ms_ = millis();
            ack_buf.erase(ack_buf.begin(), ack_buf.begin() + flen);
          } else {
            ack_buf.erase(ack_buf.begin());
          }
        }
        delay(1);
      }

      for (uint8_t b : ack_buf) {
        if (this->rx_.size() < RX_BUFFER_MAX) {
          this->rx_.push_back(b);
        }
      }
      ESP_LOGW(TAG, "Panasonic 0x70 power-off ACK timed out, falling back to standard 0x80=0");
    }

    uint8_t response[6] = {0};
    uint8_t cmd[6] = {0x06, SA_ID_CLIMATE, (uint8_t) (WRITE | SERVICE_ID_CLIMATE_STATUS), 0x00, 0x00, 0x00};
    cmd[5] = this->checksum(cmd, 5);
    return this->send_cmd(cmd, response, 6);
  }

  void TaiXia::switch_command(uint8_t sa_id, uint8_t service_id, bool onoff) {
    ESP_LOGV(TAG, "switch command: %d %d %d %x", this->sa_id_, sa_id, service_id, onoff);
    if (this->sa_id_ != sa_id)
      return;

    if ((sa_id == SA_ID_CLIMATE) && (service_id == SERVICE_ID_CLIMATE_STATUS) && !onoff &&
        this->panasonic_ir_power_off_) {
      this->power_off_climate();
      return;
    }

    uint8_t response[RESPONSE_LENGTH];
    uint8_t cmd[6] = {0x06, sa_id, (uint8_t)(WRITE | service_id), 0x00, 0x00, 0x00};
    if (onoff)
      cmd[4] = 0x01;
    else
      cmd[4] = 0x00;
    cmd[5] = this->checksum(cmd, 5);

    this->write_command_(cmd, response, 6, 6);
  }

  void TaiXia::set_number(uint8_t sa_id, uint8_t service_id, float value) {
    ESP_LOGV(TAG, "set number: %d %d %f", sa_id, service_id, value);
    if (this->sa_id_ != sa_id)
      return;

    uint8_t response[RESPONSE_LENGTH];
    uint8_t cmd[6] = {0x06, sa_id, (uint8_t)(WRITE | service_id), 0x00, 0x00, 0x00};

    cmd[3] = (int(value) & 0xFF00) >> 8;
    cmd[4] = int(value) & 0xFF;
    cmd[5] = this->checksum(cmd, 5);
    this->write_command_(cmd, response, 6, 6);
  }

  void TaiXia::get_number(uint8_t sa_id, uint8_t service_id, uint8_t *response) {
    ESP_LOGV(TAG, "get number: %x %x %x", this->sa_id_ , sa_id, service_id);
    if (this->sa_id_ != sa_id)
      return;

    uint8_t cmd[6] = {0x06, sa_id, service_id, 0xFF, 0xFF, 0x00};
    cmd[5] = this->checksum(cmd, 5);

    uint8_t ret = this->write_command_(cmd, response, 6, 6);
  }

  bool TaiXia::read_climate_status_() {
    uint8_t response[6];
    uint8_t buffer[RESPONSE_LENGTH];
    uint8_t cmd[6] = {0x06, 0x00, 0x00, 0xFF, 0xFF, 0x00};
    uint8_t ret = 0;
    uint8_t i = 3;
    uint32_t timeout = 60000;

    memset(response, 0x00, 6);
    memset(buffer, 0x00, RESPONSE_LENGTH);

    cmd[1] = this->sa_id_;
    cmd[2] = SERVICE_ID_CLIMATE_STATUS;
    cmd[5] = this->checksum(cmd, 5);
    this->write_command_(cmd, response, 6, 6, timeout);
    buffer[i++] = response[2];
    buffer[i++] = response[3];
    buffer[i++] = response[4];

    timeout = 60000;
    cmd[1] = this->sa_id_;
    cmd[2] = SERVICE_ID_CLIMATE_MODE;
    cmd[5] = this->checksum(cmd, 5);
    this->write_command_(cmd, response, 6, 6, timeout);
    buffer[i++] = response[2];
    buffer[i++] = response[3];
    buffer[i++] = response[4];

    timeout = 60000;
    cmd[1] = this->sa_id_;
    cmd[2] = SERVICE_ID_CLIMATE_FAN_SPEED;
    cmd[5] = this->checksum(cmd, 5);

    this->write_command_(cmd, response, 6, 6, timeout);
    buffer[i++] = response[2];
    buffer[i++] = response[3];
    buffer[i++] = response[4];

    timeout = 60000;
    cmd[1] = this->sa_id_;
    cmd[2] = SERVICE_ID_CLIMATE_TARGET_TEMPERATURE;
    cmd[5] = this->checksum(cmd, 5);
    this->write_command_(cmd, response, 6, 6, timeout);
    buffer[i++] = response[2];
    buffer[i++] = response[3];
    buffer[i++] = response[4];

    timeout = 60000;
    cmd[1] = this->sa_id_;
    cmd[2] = SERVICE_ID_CLIMATE_TEMPERATURE_INDOOR;
    cmd[5] = this->checksum(cmd, 5);
    this->write_command_(cmd, response, 6, 6, timeout);
    buffer[i++] = response[2];
    buffer[i++] = response[3];
    buffer[i++] = response[4];

    timeout = 60000;
    cmd[1] = this->sa_id_;
    cmd[2] = SERVICE_ID_CLIMATE_OFF_TIME;
    cmd[5] = this->checksum(cmd, 5);
    this->write_command_(cmd, response, 6, 6, timeout);
    buffer[i++] = response[2];
    buffer[i++] = response[3];
    buffer[i++] = response[4];

    timeout = 60000;
    cmd[1] = this->sa_id_;
    cmd[2] = SERVICE_ID_CLIMATE_ON_TIMER;
    cmd[5] = this->checksum(cmd, 5);

    this->write_command_(cmd, response, 6, 6, timeout);
    buffer[i++] = response[2];
    buffer[i++] = response[3];
    buffer[i++] = response[4];

    timeout = 60000;
    cmd[1] = this->sa_id_;
    cmd[2] = SERVICE_ID_CLIMATE_SWING_HORIZONTAL;
    cmd[5] = this->checksum(cmd, 5);

    this->write_command_(cmd, response, 6, 6, timeout);
    buffer[i++] = response[2];
    buffer[i++] = response[3];
    buffer[i++] = response[4];

    buffer[i] = this->checksum(cmd, i);

    this->buffer_.clear();
    buffer[0] = i;
    for (uint8_t j = 0; j < i; j++) {
      this->buffer_.push_back(buffer[j]);
    }

    ESP_LOGV(TAG, "cmd buffer: %x %x %x %x %x %x", this->buffer_[0], this->buffer_[1], this->buffer_[2], this->buffer_[3], this->buffer_[4], this->buffer_[5]);
    for (auto &listener : this->listeners_)
      listener->on_response(this->sa_id_, this->buffer_);

    this->buffer_.clear();

    return true;
  }

  bool TaiXia::read_sa_status() {
    if (this->sa_id_ == 1)
      return this->read_climate_status_();
    return false;
  }

  void TaiXia::button_command(uint8_t sa_id, uint8_t service_id, uint8_t value) {
    if (service_id == 0x00)
      this->get_info_();
    else {
      uint8_t response[RESPONSE_LENGTH];
      uint8_t cmd[6] = {0x06, sa_id, (uint8_t)(WRITE | service_id), 0x00, 0x00, 0x00};
      cmd[4] = value;
      cmd[5] = this->checksum(cmd, 5);

      this->write_command_(cmd, response, 6, 6);
    }
  }

  void TaiXia::readline(bool handle_response) {
      uint8_t c, len;
      uint8_t response[255];
      read_byte(&c);

      this->len_ = c;
      this->buffer_.push_back(c);

      len = this->len_ - 1;
      if ((this->max_length_ > 6) && (len >= this->max_length_))
          len = this->max_length_;

      // wait for data
      read_array(response, len);

      for (uint8_t i = 0; i < len; i++) {
        this->buffer_.push_back(response[i]);
      }

      if (handle_response) {
        auto crc = this->checksum(response, len - 1) ^ (len + 1);
        if (crc == response[len - 1]) {
          for (auto &listener : this->listeners_)
            listener->on_response(this->sa_id_, this->buffer_);
        }
        this->buffer_.clear();
      }
  }

  // Non-blocking receiver.
  //
  // The previous implementation called readline() in a loop, which used
  // read_array() to wait for a whole frame to arrive. A full status response is
  // 115 bytes; at 9600 baud that takes ~120ms, but read_array()'s timeout is
  // hard-coded to 100ms and consumes nothing when it expires. Every poll
  // therefore blocked the main loop for seconds and left the stream misaligned,
  // so the next iteration read a byte from the middle of a frame and mistook it
  // for a length. With only a 1-byte XOR checksum, roughly 1 in 256 of those
  // misaligned frames passed validation and fed garbage to the listeners.
  //
  // Instead, drain whatever the UART already holds, then parse only complete
  // frames. An incomplete frame is left for the next loop() call rather than
  // waited on, so this never blocks.
  void TaiXia::loop() {
    const uint32_t now = millis();
    uint8_t c;

    while (this->available() && (this->rx_.size() < RX_BUFFER_MAX)) {
      if (!this->read_byte(&c)) {
        break;
      }
      this->rx_.push_back(c);
      this->rx_last_byte_ms_ = now;
    }

    // Should not happen in practice; drop everything and resynchronise.
    if (this->rx_.size() >= RX_BUFFER_MAX) {
      ESP_LOGW(TAG, "RX buffer overflow, discarding %u bytes", (unsigned) this->rx_.size());
      this->rx_.clear();
      return;
    }

    while (!this->rx_.empty()) {
      const uint8_t len = this->rx_[0];

      // Implausible length: this byte cannot be a frame start. Drop only this
      // one byte. The rest of the buffer may already hold a complete frame, so
      // clearing it would throw away valid data and leave the stream misaligned
      // again -- the very failure this receiver exists to avoid.
      if (len < MIN_FRAME_LENGTH || len > MAX_FRAME_LENGTH) {
        this->rx_.erase(this->rx_.begin());
        continue;
      }

      if (this->rx_.size() < len) {
        // Still arriving. Wait for the next loop() unless the stream has gone
        // quiet, in which case this is a truncated frame and we resynchronise.
        if (now - this->rx_last_byte_ms_ > RX_STALE_MS) {
          this->rx_.erase(this->rx_.begin());
        }
        break;
      }

      // The checksum is the XOR of the whole frame including the length byte,
      // i.e. XOR of the first len-1 bytes equals the last one.
      if (this->checksum(this->rx_.data(), len - 1) == this->rx_[len - 1]) {
        this->buffer_.assign(this->rx_.begin(), this->rx_.begin() + len);
        for (auto &listener : this->listeners_)
          listener->on_response(this->sa_id_, this->buffer_);
        this->buffer_.clear();
        this->rx_.erase(this->rx_.begin(), this->rx_.begin() + len);
      } else {
        // Most likely misalignment rather than corruption, so advance by a
        // single byte. Dropping the whole candidate frame would skip past the
        // real start of the next one.
        this->rx_.erase(this->rx_.begin());
      }
    }

    if (this->status_poll_pending_ &&
        static_cast<int32_t>(millis() - this->status_poll_due_ms_) >= 0 &&
        this->rx_.empty()) {
      this->status_poll_pending_ = false;
      if (this->version_ < 3.0) {
        this->read_sa_status();
      } else {
        this->send(6, 0, SA_ID_ALL, SERVICE_ID_READ_STATUS, 0xFFFF);
      }
    }
  }

  bool TaiXia::send(uint8_t packet_length, uint8_t data_type, uint8_t sa_id, uint8_t service_id, uint16_t data) {
    uint8_t frame[255];

    if (this->protocol_ != data_type)
      data_type = this->protocol_;

    if (data_type == 1) {
      frame[0] = packet_length;
      frame[1] = sa_id;
      frame[2] = service_id;
      // ....
    } else {
      frame[0] = packet_length;
      frame[1] = sa_id;
      frame[2] = service_id;
      frame[3] = data >> 8;
      frame[4] = data >> 0;
      auto crc = this->checksum(frame, 5);
      frame[5] =  crc;
    }

    this->write_array(frame, packet_length);
    this->flush();
    if (this->response_time_ != 0) {
      delayMicroseconds(this->response_time_);
    }
    return true;
  }

  void TaiXiaListener::on_response(uint16_t sa_id, std::vector<uint8_t> &response) {
//    if ((this->sa_id_ != 0xffff) && (this->sa_id_ != sa_id))
//      return;
    this->handle_response(response);
  }

}  // namespace taixia
}  // namespace esphome
