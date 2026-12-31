//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_alpha.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Publish the causal EEG alpha estimate through Scan's existing observation commands.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_alpha.h"
#include <mne/core/core.h>
#include <mne/dsp/alpha_feedback_p.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace mne;

namespace
{

using Alpha = mne::detail::AlphaFeedback;

/** @brief An observation only: no signal output or participant display. @since 3.0.0 */
class ScanAlpha final : public Node
{
public:
    ScanAlpha(std::string channel, const std::atomic<bool>& runEnded, ScanAlphaTicks ticks)
    : m_channel(std::move(channel))
    , m_runEnded(runEnded)
    , m_ticks(ticks)
    {
    }

    NodeSpec spec() const override
    {
        return {.type = "alpha_feedback", .inputs = {"in"}, .outputs = {}};
    }

    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override
    {
        reset();
        m_kernel.reset();
        if (inputs.size() != 1 || !inputs.front().info || max_samples < 1) {
            return engine_error(EngineErrorCode::ShapeMismatch, "alpha_feedback needs one input with EEG channel information");
        }
        const SignalInfo& signal = inputs.front();
        const auto& channels = signal.info->chs;
        if (std::ssize(channels) != signal.channels || m_channel.empty() || std::ranges::count(channels, m_channel, &ChannelInfo::ch_name) != 1) {
            return engine_error(EngineErrorCode::InvalidParameter, "alpha_feedback needs a unique channel name");
        }
        const auto pick = std::ranges::find(channels, m_channel, &ChannelInfo::ch_name);
        if (pick->kind != FIFFV_EEG_CH || pick->unit != FIFF_UNIT_V || has_channel(signal.info->bads, m_channel)) {
            return engine_error(EngineErrorCode::InvalidParameter, "alpha_feedback needs a good EEG channel in volts");
        }
        if (!std::isfinite(signal.sfreq) || signal.sfreq <= 26.0 || signal.sfreq > 100000.0) {
            return engine_error(EngineErrorCode::InvalidParameter, "alpha_feedback needs a sampling rate above 26 Hz and at most 100 kHz");
        }
        m_iPick = pick - channels.begin();
        m_iChannels = signal.channels;
        m_dRate = signal.sfreq;
        m_iWindow = static_cast<int>(std::lround(m_dRate));
        m_samples.resize(static_cast<std::size_t>(max_samples));
        m_kernel.emplace(m_dRate, m_iWindow, m_iWindow / 4, 4, 100e-6);
        return std::vector<SignalInfo>{};
    }

    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView>) noexcept MNE_NONBLOCKING override
    {
        if (!m_kernel) {
            return std::unexpected(EngineErrorCode::NotPrepared);
        }
        if (inputs.size() != 1 || inputs.front().channels() != m_iChannels || inputs.front().sfreq() != m_dRate ||
            inputs.front().samples() < 1 || inputs.front().samples() > std::ssize(m_samples) || !inputs.front().data().data()) {
            reset();
            return std::unexpected(EngineErrorCode::ShapeMismatch);
        }
        const BlockView& block = inputs.front();
        if (block.first_sample() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max() - (block.samples() - 1))) {
            reset();
            return std::unexpected(EngineErrorCode::InvalidParameter);
        }
        const auto started = m_ticks();
        const auto last = static_cast<std::int64_t>(block.first_sample()) + (block.samples() - 1);
        const double* data = block.data().data();
        for (Eigen::Index i = 0; i < block.samples(); ++i) {
            m_samples[static_cast<std::size_t>(i)] = data[i * m_iChannels + m_iPick];
        }
        m_kernel->process(static_cast<std::int64_t>(block.first_sample()), std::span(m_samples.data(), static_cast<std::size_t>(block.samples())),
                          [this, started, last](Alpha::Update update) noexcept {
                              m_latest.back() = {update, started, last - update.sample};
                              m_latest.publish(m_ticks());
                          });
        return {};
    }

    void reset() noexcept MNE_NONBLOCKING override
    {
        if (m_kernel) {
            m_kernel->reset();
        }
        if (m_latest.version() != 0) {
            m_latest.back() = {};
            m_latest.publish();
        }
    }

    std::vector<PublishedResultInfo> published_results() const override
    {
        return {{.name = "alpha", .kind = ResultKind::Other, .description = "EEG alpha power in V² and frozen-baseline z-score at the last sample of the window."}};
    }

    EngineExpected<JSONObject> result_summary(std::string_view name) const override
    {
        if (name != "alpha") {
            return engine_error(EngineErrorCode::UnknownData, "alpha_feedback publishes only alpha");
        }
        Publication publication;
        std::uint64_t written = 0;
        const auto version = m_latest.read(publication, &written);
        const auto& update = publication.update;
        JSONObject result{{"name", "alpha"}, {"kind", "other"}, {"version", version}, {"sample", update.sample}, {"channel", m_channel}, {"sfreq", m_dRate}, {"window", m_iWindow}, {"hop", m_iWindow / 4}, {"status", "waiting"}, {"power_v2", nullptr}, {"z_score", nullptr}};
        if (update.sample < 0) {
            return result;
        }
        const auto now = m_ticks();
        result.insert("block_tail_samples", publication.tail);
        result.insert("window_span_ns", static_cast<std::int64_t>(std::llround((m_iWindow - 1) * 1e9 / m_dRate)));
        if (written >= publication.started) {
            result.insert("block_to_update_ns", CycleClock::to_nanoseconds(written - publication.started).count());
        }
        const auto age = now >= written ? CycleClock::to_nanoseconds(now - written) : std::chrono::nanoseconds::max();
        if (now >= written) {
            result.insert("age_ns", age.count());
        }
        if (m_runEnded.load()) {
            result.insert("status", "stopped");
        } else if (written < publication.started || age >= std::chrono::seconds(1)) {
            result.insert("status", "stale");
        } else if (update.status == Alpha::Status::Gap) {
            result.insert("status", "gap");
        } else if (update.status == Alpha::Status::Rejected) {
            result.insert("status", "rejected");
        } else {
            result.insert("power_v2", update.power);
            if (update.zScore) {
                result.insert("status", "feedback");
                result.insert("z_score", *update.zScore);
            } else {
                result.insert("status", update.status == Alpha::Status::ZeroVariance ? "zero_variance" : "calibrating");
            }
        }
        return result;
    }

private:
    std::string m_channel;
    const std::atomic<bool>& m_runEnded;
    ScanAlphaTicks m_ticks;
    Eigen::Index m_iPick = 0;
    Eigen::Index m_iChannels = 0;
    double m_dRate = 0.0;
    int m_iWindow = 0;
    std::vector<double> m_samples;
    std::optional<Alpha> m_kernel;
    struct Publication
    {
        Alpha::Update update{-1, Alpha::Status::Gap};
        std::uint64_t started = 0;
        std::int64_t tail = 0;
    };
    LatestValue<Publication> m_latest{Publication{}};
};

} // namespace

//=============================================================================================================

void mne::register_scan_alpha(NodeRegistry& nodes, const std::atomic<bool>& runEnded, ScanAlphaTicks ticks)
{
    nodes.register_node("alpha_feedback", "Causal EEG alpha power and z-score for observation.",
                        [&runEnded, ticks](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
                            return std::make_shared<ScanAlpha>(attributes["channel"].to_std_string(), runEnded, ticks);
                        });
}
