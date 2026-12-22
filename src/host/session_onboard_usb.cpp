/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session_onboard_usb.cpp
 * OnboardDevice on the USBSID driver, see session_onboard.h
 * Send commands and read replies with timeouts: driver writes block without
 * limit on some hosts, firmware without onboard player never answers play time
 * requests. Upload goes through driver and has no timeout
 *
 * This file is part of USBSID-Player (https://github.com/LouDnl/USBSID-Player)
 * File author: LouD
 *
 * Copyright (c) 2026 LouD
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include <memory>

#include "USBSID.h"
#include "session_onboard.h"

namespace usbsid {

namespace {

/* Timeout of one command or reply */
constexpr int kTimeoutMs = 500;

/** @brief First board driver finds */
class UsbOnboardDevice final : public OnboardDevice
{
  public:
    ~UsbOnboardDevice(void) override { close(); }

    bool open(void) override
    {
      close();
      /* Closed driver instance cannot be opened again */
      dev_ = std::make_unique<USBSID_NS::USBSID_Class>();
      /* Passive: no mute, bus clear or clock query that would disturb playing tune */
      dev_->USBSID_SetPassive(true);
      if (dev_->USBSID_Init(false, false) < 0 || !dev_->USBSID_isOpen()) {
        close();
        return false;
      }
      return true;
    }

    void close(void) override
    {
      if (!dev_) return;
      dev_->USBSID_Close();
      dev_.reset();
    }

    bool lost(void) override { return !dev_ || dev_->USBSID_IsDeviceLost(); }

    int has_player(void) override
    {
      uint8_t reply[1] = { 0 };
      if (xfer(USBSID_NS::US_FEATURES, 0, 0, 0, 0, reply, 1) != 1) return -1;
      return (reply[0] & USBSID_NS::US_FEATURE_EMULATOR) != 0 ? 1 : 0;
    }

    int sid_count(void) override
    {
      uint8_t reply[1] = { 0 };
      if (xfer(USBSID_NS::READ_NUMSIDS, 0, 0, 0, 0, reply, 1) != 1) return -1;
      return reply[0];
    }

    bool upload(const data_t * bytes, size_t len, bool is_sid) override
    {
      return dev_ && dev_->USBSID_UploadTune(bytes, len,
        is_sid ? USBSID_NS::UPLOAD_FILE_SID : USBSID_NS::UPLOAD_FILE_PRG) >= 0;
    }

    bool set_playtime(uint32_t ms) override
    {
      return send(USBSID_NS::UPLOAD_SID_PLAYTIME,
                  static_cast<uint8_t>(ms >> 24), static_cast<uint8_t>(ms >> 16),
                  static_cast<uint8_t>(ms >> 8), static_cast<uint8_t>(ms));
    }

    bool load(uint8_t arg) override { return send(USBSID_NS::SID_PLAYER_TUNE, 0, arg); }

    bool command(OnboardCommand cmd) override
    {
      switch (cmd) {
        case OnboardCommand::Start: return send(USBSID_NS::SID_PLAYER_START);
        case OnboardCommand::Stop:  return send(USBSID_NS::SID_PLAYER_STOP);
        case OnboardCommand::Pause: return send(USBSID_NS::SID_PLAYER_PAUSE);
        case OnboardCommand::Prev:  return send(USBSID_NS::SID_PLAYER_PREV);
      }
      return false;
    }

    bool mute(uint8_t chip, uint8_t voice, bool muted) override
    {
      return send(USBSID_NS::SID_PLAYER_MUTE, chip, voice, muted ? 1 : 0);
    }

    bool ffwd(bool on) override { return send(USBSID_NS::SID_PLAYER_FFWD, on ? 1 : 0); }

    long play_time(void) override
    {
      uint8_t reply[4] = { 0 };
      if (xfer(USBSID_NS::SID_PLAYER_TIME, 0, 0, 0, 0, reply, 4) != 4) return -1;
      return static_cast<long>((static_cast<uint32_t>(reply[0]) << 24) |
                               (static_cast<uint32_t>(reply[1]) << 16) |
                               (static_cast<uint32_t>(reply[2]) << 8) |
                               static_cast<uint32_t>(reply[3]));
    }

  private:
    /**
     * @brief Send one config command and read want reply bytes
     *
     * @return bytes read, negative on failure
     */
    int xfer(uint8_t sub, uint8_t a, uint8_t b, uint8_t c, uint8_t d,
             uint8_t * reply, int want)
    {
      if (!dev_) return -1;
      const uint8_t out[6] = {
        static_cast<uint8_t>(USBSID_NS::COMMAND << 6 | USBSID_NS::CONFIG), sub, a, b, c, d };
      return dev_->USBSID_Xfer(out, sizeof(out), reply, want, kTimeoutMs);
    }

    /** @brief Send command without reply, true when sent */
    bool send(uint8_t sub, uint8_t a = 0, uint8_t b = 0, uint8_t c = 0, uint8_t d = 0)
    {
      return xfer(sub, a, b, c, d, nullptr, 0) == 0;
    }

    std::unique_ptr<USBSID_NS::USBSID_Class> dev_;
};

} /* namespace */

std::unique_ptr<OnboardDevice> make_onboard_usb_device(void)
{
  return std::make_unique<UsbOnboardDevice>();
}

} /* namespace usbsid */
