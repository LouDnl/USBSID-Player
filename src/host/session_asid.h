/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session_asid.h
 * Session output to an ASID receiver on a MIDI port, paced on the wall
 * clock. Ports are chosen by name, their numbers change on a replug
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

#pragma once
#ifndef _US_HOST_SESSION_ASID_H_
#define _US_HOST_SESSION_ASID_H_

#include <string>
#include <vector>

#include "session.h"
#include "sid_asid.h"

namespace usbsid {

/** @brief A MIDI output port: stable name and place among ports of same name */
struct AsidPort {
  std::string name;
  int nth = 0;  /* 0 based */
};

/** @brief Port name without the numbers RtMidi appends (ALSA client:port, Windows index) */
std::string asid_port_name(const std::string & full);

/**
 * @brief List MIDI output ports
 *
 * @param ports  filled, empty on failure
 * @return false without a MIDI system
 */
bool asid_list_ports(std::vector<AsidPort> & ports);

/**
 * @brief An ASID receiver on a MIDI port
 *
 * Takes 4 SIDs and FM/OPL, writes to further SIDs are dropped
 */
class AsidSessionSink final : public SessionSink
{
  public:
    /**
     * @param port      name as asid_port_name() gives it, empty refuses to open
     * @param nth       place among ports of that name, 0 based
     * @param prg_sids  SIDs of a PRG/P00, 1 to 4
     */
    explicit AsidSessionSink(std::string port, int nth = 0, uint8_t prg_sids = 1);
    ~AsidSessionSink(void) override;

    const char * name(void) const override { return "asid"; }
    SidBackend & backend(void) override { return live_; }
    SidBackend * seek_backend(void) override { return &quiet_; }
    bool attach(Machine & machine) override;
    bool prepare(Machine & machine, const SidFile * tune) override;
    bool frame_done(const std::atomic<bool> & stopping) override;
    bool wall_clock(void) const override { return true; }
    void silence(Machine & machine) override;
    void restore(Machine & machine) override;
    void detach(Machine & machine) override;
    void song_started(uint16_t song, uint32_t length_ms, bool more) override;

    /** @brief Why attach() or frame_done() failed, empty for no failure */
    const std::string & error(void) const { return error_; }

  private:
    /** @brief Backend of the machine: sends while not held, records FM/OPL registers */
    class Live final : public SidBackend
    {
      public:
        explicit Live(AsidSessionSink & sink) : sink_(sink) { set_backend_type(SidBackendType::ASID); }
        void write(addr_t reg, data_t value, uint16_t cycles) override;
        void wait(uint16_t cycles) override { (void)cycles; }
        void flush(void) override;
        void reset(void) override;
      private:
        AsidSessionSink & sink_;
    };

    /** @brief Backend of a seek: records FM/OPL registers only */
    class Quiet final : public SidBackend
    {
      public:
        explicit Quiet(AsidSessionSink & sink) : sink_(sink) {}
        void write(addr_t reg, data_t value, uint16_t cycles) override
        {
          (void)cycles;
          sink_.record_(reg, value);
        }
        void wait(uint16_t cycles) override { (void)cycles; }
        void flush(void) override {}
        void reset(void) override { sink_.forget_(); }
      private:
        AsidSessionSink & sink_;
    };

    bool open_(void);
    bool present_(void);
    void record_(addr_t reg, data_t value);
    void forget_(void);
    void send_fm_(uint8_t index, data_t value);
    void hush_(void);
    void check_speed_(void);

    std::string port_;
    int nth_;
    uint8_t prg_sids_;
    ASIDBackend asid_;
    Live live_;
    Quiet quiet_;
    std::string error_;
    std::string opened_;            /* name present_() looks for */
    size_t opened_count_ = 0;       /* ports of that name at open */
    Machine * machine_ = nullptr;
    const SidFile * tune_ = nullptr;
    uint16_t song_ = 0;
    int multiplier_ = 1;            /* in the last environment message */
    unsigned frames_ = 0;           /* of the song, up to kSpeedFrames */
    unsigned alive_ = 0;            /* frames since the last port check */
    bool is_open_ = false;
    bool held_ = false;
    uint8_t sent_chips_ = 0;        /* SIDs written since the last hush */
    bool sent_fm_ = false;

    data_t fm_[256] = { 0 };
    bool fm_written_[256] = { false };
    uint8_t fm_index_ = 0;
};

} /* namespace usbsid */

#endif /* _US_HOST_SESSION_ASID_H_ */
