//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     alpha_feedback_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private causal single-channel alpha power and normalization kernel.
 */

#ifndef DSP_ALPHA_FEEDBACK_P_H
#define DSP_ALPHA_FEEDBACK_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace mne::detail
{

/**
 * One-sided rectangular periodogram integrated over bins in [8, 13] Hz. Report the inclusive last sample
 * of each trailing window, starting one window into each contiguous run. Never use a window sharing even
 * one sample with the current estimate in its reference population. A rejected window never enters it.
 * @since 3.0.0
 */
class AlphaFeedback
{
public:
    enum class Baseline
    {
        Frozen,
        Sliding
    };
    enum class Status
    {
        Gap,
        Rejected,
        Calibrating,
        ZeroVariance,
        Feedback
    };

    struct Update
    {
        std::int64_t sample;
        Status status;
        double power = 0.0;                /**< Input units squared; unavailable on Gap or Rejected. */
        std::optional<double> zScore = {}; /**< Absent means blank immediately. */

        bool operator==(const Update&) const = default;
    };

    /**
     * Prepare off the real-time thread. Window and hop are in samples. Reject magnitudes above the positive
     * limit in input units. Use the first (Frozen) or last (Sliding) history eligible clean powers, ddof=0.
     * @since 3.0.0
     */
    AlphaFeedback(double sampleRate, int window, int hop, int history, double limit, Baseline baseline = Baseline::Frozen)
    : m_iHop(hop)
    , m_iHistory(history)
    , m_dLimit(limit)
    , m_baseline(baseline)
    {
        if (!std::isfinite(sampleRate) || sampleRate <= 26.0 || window < 2 || hop < 1 || hop > window || history < 2 ||
            !std::isfinite(limit) || limit <= 0.0) {
            throw std::invalid_argument("Invalid alpha feedback settings");
        }
        m_iFirstBin = static_cast<int>(std::ceil(8.0 * window / sampleRate));
        m_iLastBin = static_cast<int>(std::floor(13.0 * window / sampleRate));
        if (m_iFirstBin > m_iLastBin) {
            throw std::invalid_argument("No alpha bin in this window");
        }
        m_vSignal.resize(window);
        m_vRoots.resize(window);
        for (int k = 0; k < window; ++k) {
            const double phase = 2.0 * std::numbers::pi * k / window;
            m_vRoots[k] = {std::cos(phase), std::sin(phase)};
        }
        // At most this many prior hops can overlap the current window and must wait before admission.
        const int pending = baseline == Baseline::Sliding ? (window - 1) / hop : 0;
        m_vPowers.resize(static_cast<std::size_t>(history) + pending);
        reset();
    }

    /** Forget the sample clock, signal history and calibration. @since 3.0.0 */
    void reset() noexcept MNE_NONBLOCKING
    {
        m_iLast = -1;
        m_iRemaining = m_vSignal.size();
        m_iWrite = m_iClean = m_iNext = m_iCount = 0;
    }

    /**
     * Consume consecutive samples beginning at the given nonnegative absolute index. The nonblocking sink
     * receives every hop and immediate blanks for discontinuities and invalid samples, even between hops.
     * Gaps restart calibration. Non-finite or excessive samples invalidate all overlapping hops. Flat
     * windows are also rejected. Rejections preserve the previous history of clean powers.
     * @since 3.0.0
     */
    template<typename Sink>
    void process(std::int64_t first, std::span<const double> samples, Sink&& sink) noexcept MNE_NONBLOCKING
    {
        static_assert(std::is_nothrow_invocable_v<Sink&, Update>);
        if (samples.empty()) {
            return;
        }
        if (first < 0 || samples.size() - 1 > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max() - first)) {
            reset();
            sink(Update{first, Status::Gap});
            return;
        }
        const bool gap = m_iLast >= 0 && first - 1 != m_iLast;
        if (gap) {
            reset();
            sink(Update{first, Status::Gap});
        }
        for (std::size_t i = 0; i < samples.size(); ++i) {
            m_iLast = first + static_cast<std::int64_t>(i);
            const double value = samples[i];
            const bool valid = std::isfinite(value) && std::abs(value) <= m_dLimit;
            m_vSignal[m_iWrite] = valid ? value : 0.0;
            m_iWrite = (m_iWrite + 1) % m_vSignal.size();
            if (!valid) {
                m_iClean = 0;
            } else if (m_iClean < m_vSignal.size()) {
                ++m_iClean;
            }
            if (--m_iRemaining == 0) {
                m_iRemaining = m_iHop;
                sink(m_iClean == m_vSignal.size() ? evaluate() : Update{m_iLast, Status::Rejected});
            } else if (!valid && !(gap && i == 0)) {
                sink(Update{m_iLast, Status::Rejected});
            }
        }
    }

private:
    struct Root
    {
        double real, imag;
    };
    struct Power
    {
        std::int64_t sample;
        double value;
    };

    double bandPower() const noexcept MNE_NONBLOCKING
    {
        const auto n = m_vSignal.size();
        double mean = 0.0;
        double low = m_vSignal.front();
        double high = low;
        for (const double value : m_vSignal) {
            mean += value;
            low = std::min(low, value);
            high = std::max(high, value);
        }
        if (low == high) {
            return std::numeric_limits<double>::quiet_NaN();
        }
        mean /= static_cast<double>(n);
        double sum = 0.0;
        for (int bin = m_iFirstBin; bin <= m_iLastBin; ++bin) {
            double real = 0.0;
            double imag = 0.0;
            std::size_t phase = 0;
            // A circular shift rotates the DFT but preserves its magnitude. Read the ring in storage order.
            for (const double value : m_vSignal) {
                real += (value - mean) * m_vRoots[phase].real;
                imag -= (value - mean) * m_vRoots[phase].imag;
                phase += bin;
                if (phase >= n) {
                    phase -= n;
                }
            }
            sum += real * real + imag * imag;
        }
        // All bins are strictly between DC and Nyquist: one-sided density 2/(fs*N) times df = fs/N.
        const double power = 2.0 * sum / (static_cast<double>(n) * static_cast<double>(n));
        // Roundoff from a purely out-of-band tone must not become a variable reference population.
        const double range = high - low;
        return power < 1e-24 * range * range ? 0.0 : power;
    }

    Update evaluate() noexcept MNE_NONBLOCKING
    {
        const double power = bandPower();
        if (!std::isfinite(power)) {
            return {m_iLast, Status::Rejected};
        }
        Update result{m_iLast, Status::Calibrating, power};
        double mean = 0.0;
        double scatter = 0.0;
        int count = 0;
        auto index = m_iNext;
        for (std::size_t i = 0; i < m_iCount && count < m_iHistory; ++i) {
            index = index == 0 ? m_vPowers.size() - 1 : index - 1;
            const auto& prior = m_vPowers[index];
            if (m_iLast - prior.sample < static_cast<std::int64_t>(m_vSignal.size())) {
                continue;
            }
            const double delta = prior.value - mean;
            mean += delta / ++count;
            scatter += delta * (prior.value - mean);
        }
        if (count == m_iHistory) {
            result.status = Status::ZeroVariance;
            const double sd = std::sqrt(scatter / count);
            // Repeated equal-power tones can differ by roundoff. The floor is relative, not tied to volts.
            if (std::isfinite(sd) && sd > 1e-12 * mean) {
                const double score = (power - mean) / sd;
                if (std::isfinite(score)) {
                    result.status = Status::Feedback;
                    result.zScore = score;
                }
            }
        }
        if (m_iCount < m_vPowers.size() || m_baseline == Baseline::Sliding) {
            m_vPowers[m_iNext] = {m_iLast, power};
            m_iNext = (m_iNext + 1) % m_vPowers.size();
            if (m_iCount < m_vPowers.size()) {
                ++m_iCount;
            }
        }
        return result;
    }

    int m_iHop;
    int m_iHistory;
    double m_dLimit;
    Baseline m_baseline;
    int m_iFirstBin, m_iLastBin;
    std::vector<double> m_vSignal;
    std::vector<Root> m_vRoots;
    std::vector<Power> m_vPowers;
    std::int64_t m_iLast;
    std::size_t m_iRemaining, m_iWrite, m_iClean, m_iNext, m_iCount;
};

} // namespace mne::detail

#endif // DSP_ALPHA_FEEDBACK_P_H
