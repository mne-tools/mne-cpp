//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tmsi_driver_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    TMSi rate negotiation, frame accounting and impedance acquisition.
 */

#ifndef ACQ_TMSI_DRIVER_P_H
#define ACQ_TMSI_DRIVER_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "tmsi_transport.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <thread>

namespace mne::detail
{

/**
 * The TMSi driver protocol above the SDK calls. The SDK counts bytes and uses millihertz in both directions.
 * @since 3.0.0
 */
class TMSiAcquisition : public TMSiTransport
{
public:
    std::vector<TMSiChannel> channels() const final
    {
        return m_channels;
    }

    StreamExpected<double> setup(const TMSiSetup& setup) final
    {
        if (m_channels.empty()) {
            return StreamError(StreamErrorCode::DeviceIo, "the TMSi amplifier reports no channels");
        }
        if (auto error = setImpedanceMode(false); !error.ok()) {
            return error;
        }
        if (auto error = setReference(setup.commonAverage); !error.ok()) {
            return error;
        }
        m_requestedMilliHz = static_cast<std::uint32_t>(std::lround(setup.rate * 1000.0));
        const auto rate = setRateMilliHz(m_requestedMilliHz);
        if (!rate) {
            return rate.error();
        }
        return *rate / 1000.0;
    }

    StreamExpected<std::size_t> read(std::span<std::int32_t> frames) final
    {
        const auto bytes = readBytes(frames);
        if (!bytes) {
            return bytes.error();
        }
        const std::size_t frameBytes = m_channels.size() * sizeof(std::int32_t);
        if (frameBytes == 0 || *bytes > frames.size_bytes() || *bytes % frameBytes != 0) {
            return StreamError(StreamErrorCode::DeviceIo, "invalid TMSi sample byte count");
        }
        return *bytes / frameBytes;
    }

    StreamExpected<std::vector<double>> impedances(std::chrono::milliseconds timeout) final
    {
        if (auto error = setImpedanceMode(true); !error.ok()) {
            return error;
        }
        // Capture the original failure before another SDK call can overwrite the last error.
        auto result = measureImpedances(timeout);
        stop();
        if (auto error = setImpedanceMode(false); !error.ok() && result) {
            return error;
        }
        return result;
    }

protected:
    std::vector<TMSiChannel> m_channels;

private:
    virtual StreamError setImpedanceMode(bool enabled) = 0;
    virtual StreamError setReference(bool commonAverage) = 0;
    virtual StreamExpected<std::uint32_t> setRateMilliHz(std::uint32_t requested) = 0;
    virtual StreamExpected<std::size_t> readBytes(std::span<std::int32_t> frames) = 0;

    StreamExpected<std::vector<double>> measureImpedances(std::chrono::milliseconds timeout)
    {
        if (auto rate = setRateMilliHz(m_requestedMilliHz); !rate) {
            return rate.error();
        }
        if (auto error = start(); !error.ok()) {
            return error;
        }
        std::vector<std::int32_t> sample(m_channels.size() * 16);
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (true) {
            const auto got = read(sample);
            if (!got) {
                return got.error();
            }
            if (*got > 0) {
                break;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                return StreamError(StreamErrorCode::Timeout, "the TMSi amplifier sent no impedances");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        // The first complete frame holds ohms, not raw signal values. Keep ExG channels in device order.
        std::vector<double> ohms;
        for (std::size_t c = 0; c < m_channels.size(); ++c) {
            if (m_channels[c].type == TMSiChannelType::Exg) {
                ohms.push_back(static_cast<double>(sample[c]));
            }
        }
        return ohms;
    }

    std::uint32_t m_requestedMilliHz = 2048000;
};

} // namespace mne::detail

#endif // ACQ_TMSI_DRIVER_P_H
