//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    FilterStream definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "filter_stream.h"

#include <mne/dsp/filter/iir_design.h>

#include <mne/core/constants.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <algorithm>
#include <format>
#include <string>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

// FilterStream::Parameters::family is value-initialised in the header, where IirFamily is only declared
static_assert(IirFamily{} == IirFamily::Butterworth);

constexpr std::array<const char*, 4> kTypeNames{"lowpass", "highpass", "bandpass", "bandstop"};
constexpr std::array<IirFamily, 5> kFamilies{IirFamily::Butterworth, IirFamily::ChebyshevI, IirFamily::ChebyshevII, IirFamily::Elliptic, IirFamily::Bessel};

std::string type_name(IIRFilter::FilterType type)
{
    switch (type) {
        case IIRFilter::LowPass:
            return kTypeNames[0];
        case IIRFilter::HighPass:
            return kTypeNames[1];
        case IIRFilter::BandPass:
            return kTypeNames[2];
        case IIRFilter::BandStop:
            return kTypeNames[3];
    }
    return kTypeNames[2];
}

/** @p settings with the parameter @p id set to @p value, or InvalidParameter. */
EngineExpected<FilterStream::Settings> with_value(FilterStream::Settings settings, std::string_view id, const NodeParameterValue& value)
{
    if (id == "type") {
        const std::string& name = std::get<std::string>(value);
        if (name == kTypeNames[0]) {
            settings.type = IIRFilter::LowPass;
        } else if (name == kTypeNames[1]) {
            settings.type = IIRFilter::HighPass;
        } else if (name == kTypeNames[2]) {
            settings.type = IIRFilter::BandPass;
        } else {
            settings.type = IIRFilter::BandStop;
        }
    } else if (id == "order") {
        settings.order = static_cast<int>(std::get<std::int64_t>(value));
    } else if (id == "l_freq") {
        settings.l_freq = std::get<double>(value);
    } else if (id == "h_freq") {
        settings.h_freq = std::get<double>(value);
    } else if (id == "family") {
        const std::string& name = std::get<std::string>(value);
        const auto found = std::ranges::find_if(kFamilies, [&](IirFamily f) { return iir_family_name(f) == name; });
        if (found == kFamilies.end()) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("unknown filter family '{}': butter, cheby1, cheby2, ellip or bessel", name));
        }
        settings.family = *found;
    } else if (id == "rp") {
        settings.rp = std::get<double>(value);
    } else if (id == "rs") {
        settings.rs = std::get<double>(value);
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a filter has no parameter '{}'", id));
    }
    return settings;
}

} // namespace

//=============================================================================================================

/** New sections and their state; the commit keeps the running state when the number of sections stays the same. */
class FilterStream::SectionsChange final : public ParameterChange
{
public:
    SectionsChange(FilterStream& node, std::vector<IIRBiquad> sections, MatrixXd state)
    : m_node(&node)
    , m_sections(std::move(sections))
    , m_state(std::move(state))
    {
    }

    MNE_NONBLOCKING_UNCHECKED_BEGIN
    void commit() noexcept MNE_NONBLOCKING override
    {
        // Same shape: the filter continues from its state; the copy goes into storage of that size
        if (m_state.rows() == m_node->m_state.rows() && m_state.cols() == m_node->m_state.cols()) {
            m_state = m_node->m_state;
        }
        m_node->m_sections.swap(m_sections);
        m_node->m_state.swap(m_state);
    }
    MNE_NONBLOCKING_UNCHECKED_END

private:
    FilterStream* m_node;
    std::vector<IIRBiquad> m_sections;
    MatrixXd m_state;
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FilterStream::FilterStream(Settings settings)
: m_settings(std::move(settings))
{
}

//=============================================================================================================

NodeSpec FilterStream::spec() const
{
    return {.type = "filter_stream", .inputs = {"in"}, .outputs = {"out"}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> FilterStream::prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a filter has one input, not {}", inputs.size()));
    }
    const SignalInfo& in = inputs.front();
    auto sections = design(m_settings, in.sfreq);
    if (!sections) {
        return std::unexpected(sections.error());
    }
    m_sections = std::move(*sections);

    m_rows.clear();
    if (!m_settings.picks.empty()) {
        for (const int pick : m_settings.picks) {
            if (pick < 0 || pick >= in.channels) {
                return engine_error(EngineErrorCode::InvalidParameter, std::format("pick {} is not one of {} channels", pick, in.channels));
            }
            m_rows.push_back(pick);
        }
    } else {
        for (Index row = 0; row < in.channels; ++row) {
            const bool stim = in.info && row < std::ssize(in.info->chs) && in.info->chs[static_cast<std::size_t>(row)].kind == FIFFV_STIM_CH;
            if (!stim) {
                m_rows.push_back(static_cast<int>(row));
            }
        }
    }
    m_channels = in.channels;
    m_sfreq = in.sfreq;
    m_state = MatrixXd::Zero(std::ssize(m_rows), 2 * std::ssize(m_sections));
    return std::vector<SignalInfo>{in};
}

//=============================================================================================================

BlockResult FilterStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING
{
    return process_partition(inputs, outputs, 0, m_channels);
}

//=============================================================================================================

Index FilterStream::partition_units() const noexcept
{
    return m_channels;
}

//=============================================================================================================

BlockResult FilterStream::process_partition(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs, Index first, Index end) noexcept MNE_NONBLOCKING
{
    if (inputs.size() != 1 || outputs.size() != 1) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    if (inputs[0].channels() != m_channels || outputs[0].channels() != m_channels || first < 0 || end < first || end > m_channels) {
        return std::unexpected(m_channels == 0 ? EngineErrorCode::NotPrepared : EngineErrorCode::ShapeMismatch);
    }
    auto out = outputs[0].data();
    out.middleRows(first, end - first) = inputs[0].data().middleRows(first, end - first);
    const Index samples = out.cols();
    if (samples == 0) {
        return {};
    }
    for (std::size_t r = 0; r < m_rows.size(); ++r) {
        if (m_rows[r] < first || m_rows[r] >= end) {
            continue;
        }
        const auto row = static_cast<Index>(r);
        for (std::size_t k = 0; k < m_sections.size(); ++k) {
            const auto column = static_cast<Index>(2 * k);
            IIRFilter::runSection(m_sections[k], &out(m_rows[r], 0), samples, out.outerStride(), m_state(row, column), m_state(row, column + 1));
        }
    }
    return {};
}

//=============================================================================================================

void FilterStream::reset() noexcept
{
    m_state.setZero();
}

//=============================================================================================================

const FilterStream::Settings& FilterStream::settings() const
{
    return m_settings;
}

//=============================================================================================================

const std::vector<IIRBiquad>& FilterStream::sections() const
{
    return m_sections;
}

//=============================================================================================================

EngineExpected<std::vector<IIRBiquad>> FilterStream::design(const Settings& settings, double sfreq)
{
    const double nyquist = sfreq / 2.0;
    const bool lower = settings.type != IIRFilter::LowPass;
    const bool upper = settings.type != IIRFilter::HighPass;
    if ((lower && (settings.l_freq <= 0.0 || settings.l_freq >= nyquist)) || (upper && (settings.h_freq <= 0.0 || settings.h_freq >= nyquist)) ||
        (lower && upper && settings.l_freq >= settings.h_freq)) {
        return engine_error(EngineErrorCode::InvalidParameter,
                            std::format("cut-offs {} and {} Hz do not fit a sampling rate of {} Hz", settings.l_freq, settings.h_freq, sfreq));
    }
    if (settings.order < 1) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("filter order {} is below one", settings.order));
    }
    if (settings.family == IirFamily::Butterworth) {
        return settings.type == IIRFilter::LowPass ? IIRFilter::designButterworth(settings.order, settings.type, settings.h_freq, 0.0, sfreq)
                                                   : IIRFilter::designButterworth(settings.order, settings.type, settings.l_freq, settings.h_freq, sfreq);
    }
    // The other prototypes as scipy.signal.iirfilter(order, Wn, rp, rs, btype, ftype, output="sos")
    std::vector<double> wn;
    if (lower) {
        wn.push_back(settings.l_freq / nyquist);
    }
    if (upper) {
        wn.push_back(settings.h_freq / nyquist);
    }
    constexpr std::array<FilterBand, 4> kBands{FilterBand::LowPass, FilterBand::HighPass, FilterBand::BandPass, FilterBand::BandStop};
    Expected<ZeroPoleGain> zpk = iirfilter_zpk(settings.order, wn, kBands[static_cast<std::size_t>(settings.type)], settings.family, settings.rp, settings.rs);
    if (!zpk) {
        return engine_error(EngineErrorCode::InvalidParameter, zpk.error().what());
    }
    return zpk_to_sos(*zpk);
}

//=============================================================================================================

std::vector<NodeParameterInfo> FilterStream::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(7);
    infos.push_back({.id = "type",
                     .label = "Type",
                     .group = "Filter",
                     .description = "Low-pass, high-pass, band-pass or band-stop.",
                     .type = NodeParameterType::Choice,
                     .options = {kTypeNames.begin(), kTypeNames.end()},
                     .default_value = std::string(kTypeNames[2]),
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "order",
                     .label = "Order",
                     .group = "Filter",
                     .description = "Order of the prototype; a band-pass or band-stop has twice as many poles.",
                     .type = NodeParameterType::Int,
                     .minimum = 1.0,
                     .maximum = 16.0,
                     .step = 1.0,
                     .default_value = std::int64_t{4},
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "l_freq",
                     .label = "High-pass cut-off",
                     .group = "Filter",
                     .description = "Lower cut-off of high-pass, band-pass and band-stop filters.",
                     .type = NodeParameterType::Double,
                     .unit = "Hz",
                     .minimum = 0.0,
                     .step = 0.1,
                     .default_value = 1.0,
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "h_freq",
                     .label = "Low-pass cut-off",
                     .group = "Filter",
                     .description = "Upper cut-off of low-pass, band-pass and band-stop filters.",
                     .type = NodeParameterType::Double,
                     .unit = "Hz",
                     .minimum = 0.0,
                     .step = 1.0,
                     .default_value = 40.0,
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "family",
                     .label = "Family",
                     .group = "Filter",
                     .description = "The prototype: butter (Butterworth, -3 dB at the cut-off), cheby1 (pass-band ripple rp, the cut-off ends it), cheby2 "
                                    "(stop-band attenuation rs, which begins at the cut-off), ellip (rp and rs), bessel (maximally flat delay).",
                     .type = NodeParameterType::Choice,
                     .options = {"butter", "cheby1", "cheby2", "ellip", "bessel"},
                     .default_value = std::string("butter"),
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "rp",
                     .label = "Pass-band ripple",
                     .group = "Filter",
                     .description = "Ripple of the pass band of Chebyshev I and elliptic filters.",
                     .type = NodeParameterType::Double,
                     .unit = "dB",
                     .minimum = 0.001,
                     .step = 0.1,
                     .default_value = 1.0,
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "rs",
                     .label = "Stop-band attenuation",
                     .group = "Filter",
                     .description = "Attenuation of the stop band of Chebyshev II and elliptic filters.",
                     .type = NodeParameterType::Double,
                     .unit = "dB",
                     .minimum = 1.0,
                     .step = 1.0,
                     .default_value = 40.0,
                     .apply = ParameterApply::BlockBoundary});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> FilterStream::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> FilterStream::parameter(std::string_view id) const
{
    if (id == "type") {
        return type_name(m_settings.type);
    }
    if (id == "order") {
        return NodeParameterValue(std::int64_t{m_settings.order});
    }
    if (id == "l_freq") {
        return NodeParameterValue(m_settings.l_freq);
    }
    if (id == "h_freq") {
        return NodeParameterValue(m_settings.h_freq);
    }
    if (id == "family") {
        return NodeParameterValue(std::string(iir_family_name(m_settings.family)));
    }
    if (id == "rp") {
        return NodeParameterValue(m_settings.rp);
    }
    if (id == "rs") {
        return NodeParameterValue(m_settings.rs);
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a filter has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> FilterStream::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    auto settings = with_value(m_settings, id, value);
    if (!settings) {
        return std::unexpected(settings.error());
    }
    if (m_sfreq <= 0.0) {
        m_settings = std::move(*settings);
        return std::unique_ptr<ParameterChange>();
    }
    auto sections = design(*settings, m_sfreq);
    if (!sections) {
        return std::unexpected(sections.error());
    }
    MatrixXd state = MatrixXd::Zero(std::ssize(m_rows), 2 * std::ssize(*sections));
    m_settings = std::move(*settings);
    return std::unique_ptr<ParameterChange>(std::make_unique<SectionsChange>(*this, std::move(*sections), std::move(state)));
}
