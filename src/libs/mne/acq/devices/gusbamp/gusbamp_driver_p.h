//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     gusbamp_driver_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Coordinated startup and transfer queues for a chain of g.USBamps.
 */

#ifndef ACQ_GUSBAMP_DRIVER_P_H
#define ACQ_GUSBAMP_DRIVER_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "gusbamp_transport.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <format>
#include <utility>

namespace mne::detail
{

inline constexpr std::size_t kGusbampQueue = 4; // transfers per unit, so none is lost while one is copied

/**
 * Owns the opened units, master first. Each unit supplies native event and device I/O; the driver keeps
 * the units on the same slot even when only some transfers finish before a timeout.
 * @since 3.0.0
 */
template<typename Unit>
class GUSBampDriver final : public GUSBampTransport
{
public:
    GUSBampDriver() = default;
    GUSBampDriver(const GUSBampDriver&) = delete;
    GUSBampDriver& operator=(const GUSBampDriver&) = delete;

    ~GUSBampDriver() override
    {
        stop();
        for (auto& device : m_units) {
            device.io.close();
        }
    }

    /** Takes ownership of an open unit before the first start. @since 3.0.0 */
    void addUnit(Unit unit)
    {
        m_units.emplace_back(std::move(unit));
    }

    std::vector<std::string> serials() const override
    {
        std::vector<std::string> out;
        for (const auto& device : m_units) {
            out.push_back(device.io.serial);
        }
        return out;
    }

    std::string description() const override
    {
        std::string text = "g.USBamp";
        for (std::size_t u = 0; u < m_units.size(); ++u) {
            text += (u == 0 ? " " : ", ") + m_units[u].io.serial + (u == 0 && m_units.size() > 1 ? " (master)" : "");
        }
        return text;
    }

    StreamError start(const GUSBampSetup& setup) override
    {
        if (m_units.empty() || !m_transfers.empty()) {
            return StreamErrorCode::InvalidState;
        }
        if (setup.inputs.empty() || setup.inputs.size() > kGusbampInputs || setup.scans == 0) {
            return StreamErrorCode::InvalidParameter;
        }
        for (std::size_t u = 0; u < m_units.size(); ++u) {
            if (auto error = m_units[u].io.configure(setup, u == 0); !error.ok()) {
                return error;
            }
        }
        m_transfers.resize(m_units.size());
        // Start slaves before the master so every unit sees the first clock edge.
        for (std::size_t n = 0; n < m_units.size(); ++n) {
            const std::size_t u = (n + 1) % m_units.size();
            if (auto error = m_units[u].begin(setup.transfer_bytes(u)); !error.ok()) {
                stop();
                return error;
            }
        }
        m_next = 0;
        m_completed = 0;
        return {};
    }

    void stop() override
    {
        if (m_transfers.empty()) {
            return;
        }
        for (auto& device : m_units) {
            device.end();
        }
        m_transfers.clear();
    }

    StreamExpected<std::span<const std::span<const std::byte>>> read(std::chrono::milliseconds timeout) override
    {
        if (m_transfers.empty()) {
            return StreamErrorCode::InvalidState;
        }
        if (m_completed == m_units.size()) {
            // The caller has copied the last complete set. Only now may the driver reuse those buffers.
            for (auto& device : m_units) {
                if (auto error = device.submit(m_next); !error.ok()) {
                    return error;
                }
            }
            m_next = (m_next + 1) % kGusbampQueue;
            m_completed = 0;
        }
        // Windows auto-reset events are consumed by a successful wait. Do not wait for them twice on retry.
        while (m_completed < m_units.size()) {
            auto& device = m_units[m_completed];
            const auto bytes = device.io.wait(m_next, timeout);
            if (!bytes) {
                return bytes.error();
            }
            device.pending[m_next] = false;
            const auto& buffer = device.buffers[m_next];
            if (*bytes != buffer.size()) {
                return StreamError(StreamErrorCode::DeviceIo,
                                   std::format("g.USBamp {} delivered {} of {} bytes", device.io.serial, *bytes, buffer.size()));
            }
            m_transfers[m_completed++] = buffer;
        }
        return std::span<const std::span<const std::byte>>(m_transfers);
    }

    StreamExpected<std::vector<double>> impedances(std::span<const std::uint8_t> inputs) override
    {
        if (!m_transfers.empty()) {
            return StreamError(StreamErrorCode::InvalidState, "the g.USBamp measures impedances only while stopped");
        }
        std::vector<double> ohms;
        ohms.reserve(m_units.size() * inputs.size());
        for (auto& device : m_units) {
            for (const std::uint8_t input : inputs) {
                const auto value = device.io.impedance(input);
                if (!value) {
                    return value.error();
                }
                ohms.push_back(*value);
            }
        }
        return ohms;
    }

private:
    struct Device
    {
        explicit Device(Unit unit)
        : io(std::move(unit))
        {
        }

        StreamError begin(std::size_t bytes)
        {
            for (std::size_t q = 0; q < kGusbampQueue; ++q) {
                buffers[q].clear();
                buffers[q].resize(bytes);
                if (auto error = io.prepare(q); !error.ok()) {
                    return error;
                }
                ++prepared;
            }
            if (auto error = io.start(); !error.ok()) {
                return error;
            }
            started = true;
            for (std::size_t q = 0; q < kGusbampQueue; ++q) {
                if (auto error = submit(q); !error.ok()) {
                    return error;
                }
            }
            return {};
        }

        StreamError submit(std::size_t slot)
        {
            if (!pending[slot]) {
                if (auto error = io.queue(slot, buffers[slot]); !error.ok()) {
                    return error;
                }
                pending[slot] = true;
            }
            return {};
        }

        void end()
        {
            for (std::size_t q = 0; q < prepared; ++q) {
                if (pending[q]) {
                    io.drain(q);
                    pending[q] = false;
                }
            }
            if (started) {
                io.stop();
                started = false;
            }
            for (std::size_t q = 0; q < prepared; ++q) {
                io.release(q);
            }
            prepared = 0;
        }

        Unit io;
        std::array<std::vector<std::byte>, kGusbampQueue> buffers;
        std::array<bool, kGusbampQueue> pending{};
        std::size_t prepared = 0;
        bool started = false;
    };

    std::vector<Device> m_units;
    std::size_t m_next = 0;
    std::size_t m_completed = 0;
    std::vector<std::span<const std::byte>> m_transfers;
};

} // namespace mne::detail

#endif // ACQ_GUSBAMP_DRIVER_P_H
