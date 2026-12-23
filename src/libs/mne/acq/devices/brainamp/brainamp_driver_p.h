//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brainamp_driver_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrainAmp driver lifecycle and block polling, independent of the adapter's native I/O.
 */

#ifndef ACQ_BRAINAMP_DRIVER_P_H
#define ACQ_BRAINAMP_DRIVER_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brainamp_transport.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>

namespace mne::detail
{

/**
 * Owns one open adapter. Only the adapter knows the kernel driver requests and setup layout.
 * @since 3.0.0
 */
template<typename Adapter>
class BrainAmpDriver final : public BrainAmpTransport
{
public:
    BrainAmpDriver(Adapter adapter, bool usb, std::uint32_t version)
    : m_adapter(adapter)
    , m_usb(usb)
    , m_version(version)
    {
    }

    ~BrainAmpDriver() override
    {
        stop();
        m_adapter.close();
    }

    BrainAmpDriver(const BrainAmpDriver&) = delete;
    BrainAmpDriver& operator=(const BrainAmpDriver&) = delete;

    std::string description() const override
    {
        return std::format("{} adapter, driver {}.{:02}.{:04}", m_usb ? "USB" : "ISA/PCI", m_version / 1000000,
                           (m_version % 1000000) / 10000, m_version % 10000);
    }

    std::array<BrainAmpAmplifier, 4> amplifiers() override
    {
        std::array<std::uint16_t, 4> types{};
        std::array<BrainAmpAmplifier, 4> slots{};
        if (m_adapter.queryTypes(types)) {
            for (std::size_t i = 0; i < slots.size(); ++i) {
                slots[i] = static_cast<BrainAmpAmplifier>(types[i]);
            }
        }
        return slots;
    }

    StreamError setup(const BrainAmpSetup& setup) override
    {
        if (auto error = m_adapter.configure(setup); !error.ok()) {
            return error;
        }
        return m_adapter.setActiveHigh();
    }

    StreamError start() override
    {
        if (auto error = m_adapter.start(); !error.ok()) {
            return error;
        }
        m_running = true;
        return {};
    }

    void stop() override
    {
        if (m_running) {
            m_adapter.stop();
            m_running = false;
        }
    }

    StreamExpected<bool> read(std::span<std::int16_t> block) override
    {
        const auto state = m_adapter.errorState();
        if (!state) {
            return state.error();
        }
        if (*state != 0) {
            return StreamError(StreamErrorCode::DeviceIo, std::format("BrainAmp reports acquisition error {}", *state));
        }
        const auto bytes = m_adapter.readBytes(std::as_writable_bytes(block));
        if (!bytes) {
            return bytes.error();
        }
        return *bytes == block.size_bytes();
    }

private:
    Adapter m_adapter;
    bool m_usb;
    std::uint32_t m_version;
    bool m_running = false;
};

} // namespace mne::detail

#endif // ACQ_BRAINAMP_DRIVER_P_H
