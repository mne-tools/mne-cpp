//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     noise_reduction_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NoiseReductionStream definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "noise_reduction_stream.h"

#include "display_correction.h"
#include "raw_display_buffer.h"
#include <mne/base/string_utils.h>
#include <mne/core/projection.h>
#include <mne/dsp/eeg_reference.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/dsp/filter/fir_stream_filter.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/math/linalg_kernels.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <format>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

constexpr std::array<std::pair<const char*, const char*>, 4> kFilterTypes{{{"bandpass", "BPF"}, {"lowpass", "LPF"}, {"highpass", "HPF"}, {"bandstop", "NOTCH"}}};

/** Whether the 2.x filter filters a channel of this kind for the filter_channels setting. */
bool filtered(const ChannelInfo& ch, const std::string& channels)
{
    const std::array<std::pair<int, const char*>, 5> kinds{{{FIFFV_MEG_CH, "MEG"}, {FIFFV_EEG_CH, "EEG"}, {FIFFV_EOG_CH, "EOG"}, {FIFFV_ECG_CH, "ECG"}, {FIFFV_EMG_CH, "EMG"}}};
    const auto kind = std::ranges::find(kinds, ch.kind, &std::pair<int, const char*>::first);
    return kind != kinds.end() && (channels == "All" || channels == kind->second);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** @brief SSP and compensator: one channels-by-channels operator. */
struct NoiseReductionStream::Correction
{
    bool active = false;
    MatrixXd op;
};

/** @brief The FIR filter of the filtered rows and the delay line of the others. */
struct NoiseReductionStream::Filter
{
    bool active = false;
    FIRStreamFilter fir;
    std::vector<Index> rows;    /**< Filtered rows. */
    std::vector<Index> delayed; /**< Rows delayed by the group delay. */
    Index delay = 0;            /**< Group delay in samples, taps / 2. */
    MatrixXd work;              /**< The filtered rows of a block. */
    MatrixXd history;           /**< The last delay samples of every delayed row. */
    RowVectorXd line;           /**< History and block of one delayed row. */
};

/** @brief SPHARA after the bad rows were zeroed: one channels-by-channels operator. */
struct NoiseReductionStream::Sphara
{
    bool active = false;
    MatrixXd op;
};

//=============================================================================================================

NoiseReductionStream::NoiseReductionStream(Settings settings)
: m_settings(std::move(settings))
, m_correction(std::make_unique<Correction>())
, m_filter(std::make_unique<Filter>())
, m_sphara(std::make_unique<Sphara>())
{
}

//=============================================================================================================

NoiseReductionStream::~NoiseReductionStream() = default;

//=============================================================================================================

NodeSpec NoiseReductionStream::spec() const
{
    // The delay depends on whether the filter is on, which changes live
    return {.type = "noise_reduction_stream", .inputs = {"in"}, .outputs = {"out"}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

std::unique_ptr<NoiseReductionStream::Correction> NoiseReductionStream::make_correction() const
{
    auto correction = std::make_unique<Correction>();
    if (!m_settings.ssp && m_settings.compensator == 0) {
        return correction;
    }
    const Index n = m_info->nchan;
    DisplayCorrection kernel;
    kernel.reset(static_cast<int>(n));
    MatrixXd op = MatrixXd::Identity(n, n);
    if (m_settings.ssp) {
        // Every projector on; the columns of bad channels zeroed (DisplayCorrection, as 2.x)
        Info all = *m_info;
        for (Projection& projection : all.projs) {
            projection.active = true;
        }
        kernel.update_projection(all);
        if (kernel.projector().rows() == n && kernel.projector().cols() == n) {
            op = kernel.projector();
        }
    }
    if (m_settings.compensator != 0) {
        kernel.update_compensator(*m_info, m_settings.compensator);
        if (kernel.compensator().rows() == n && kernel.compensator().cols() == n) {
            op = op * kernel.compensator();
        }
    }
    correction->active = true;
    correction->op = std::move(op);
    return correction;
}

//=============================================================================================================

EngineExpected<std::unique_ptr<NoiseReductionStream::Filter>> NoiseReductionStream::make_filter() const
{
    auto filter = std::make_unique<Filter>();
    if (!m_settings.filter) {
        return filter;
    }
    const double sfreq = m_info->sfreq;
    const double nyquist = sfreq / 2.0;
    const auto type = std::ranges::find(kFilterTypes, m_settings.filter_type, &std::pair<const char*, const char*>::first);
    const bool band = m_settings.filter_type == "bandpass" || m_settings.filter_type == "bandstop";
    if (type == kFilterTypes.end() || m_settings.l_freq < 0.0 || m_settings.h_freq > nyquist || (band && m_settings.h_freq <= m_settings.l_freq)) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("no {} filter from {} to {} Hz at {} Hz", m_settings.filter_type, m_settings.l_freq, m_settings.h_freq, sfreq));
    }
    // The design of the 2.x filter panel: an even order, the edges normalized to Nyquist
    double center = m_settings.l_freq;
    double bandwidth = 0.0;
    if (m_settings.filter_type == "lowpass") {
        center = m_settings.h_freq;
    } else if (band) {
        bandwidth = m_settings.h_freq - m_settings.l_freq;
        center = m_settings.l_freq + bandwidth / 2.0;
    }
    const int taps = m_settings.taps % 2 != 0 ? m_settings.taps - 1 : m_settings.taps;
    const FilterKernel kernel("NoiseReductionStream", FilterKernel::filter_type_index(type->second), taps, center / nyquist, bandwidth / nyquist,
                              m_settings.transition / nyquist, sfreq, std::max(FilterKernel::design_method_index(m_settings.design), 0));
    if (kernel.coefficients().size() == 0) {
        return engine_error(EngineErrorCode::InvalidParameter, "the filter design gives no coefficients");
    }
    for (Index row = 0; row < m_info->nchan; ++row) {
        (filtered(m_info->chs[static_cast<std::size_t>(row)], m_settings.filter_channels) ? filter->rows : filter->delayed).push_back(row);
    }
    filter->active = true;
    filter->delay = kernel.filter_order() / 2;
    filter->fir = FIRStreamFilter(kernel.coefficients(), static_cast<int>(filter->rows.size()), std::max<Index>(1, m_maxSamples));
    filter->work = MatrixXd::Zero(std::ssize(filter->rows), m_maxSamples);
    filter->history = MatrixXd::Zero(std::ssize(filter->delayed), filter->delay);
    filter->line = RowVectorXd::Zero(filter->delay + m_maxSamples);
    return filter;
}

//=============================================================================================================

std::unique_ptr<NoiseReductionStream::Sphara> NoiseReductionStream::make_sphara() const
{
    auto sphara = std::make_unique<Sphara>();
    if (!m_settings.sphara) {
        return sphara;
    }
    // The SPHARA bases and operator of the real-time viewer
    RawDisplayBuffer bases;
    bases.set_info(m_info);
    bases.load_sphara_bases(m_settings.sphara_dir.empty() ? resource_path("general/sphara").string() : m_settings.sphara_dir);
    bases.update_sphara_options(m_settings.sphara_system, m_settings.sphara_first, m_settings.sphara_second);
    MatrixXd op = MatrixXd(bases.sphara_operator());
    // Bad channels are zeroed before the operator, so they are not smeared into the others
    for (const std::string& bad : m_info->bads) {
        if (const int index = index_of(m_info->ch_names, bad); index >= 0 && index < op.cols()) {
            op.col(index).setZero();
        }
    }
    sphara->active = true;
    sphara->op = std::move(op);
    return sphara;
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> NoiseReductionStream::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    if (inputs.size() != 1 || !inputs.front().info || inputs.front().channels != inputs.front().info->nchan) {
        return engine_error(EngineErrorCode::ShapeMismatch, "noise reduction needs one input with the measurement info of its channels");
    }
    m_info = inputs.front().info;
    if (m_settings.eeg_reference && needs_eeg_average_ref_proj(*m_info)) {
        // An inactive projector, as MNE-Python's set_eeg_reference(projection=True); ssp applies it with the others
        auto referenced = std::make_shared<Info>(*m_info);
        MatrixXd unchanged;
        set_eeg_reference(unchanged, *referenced, {}, true);
        m_info = std::move(referenced);
    }
    m_maxSamples = std::max<Index>(1, max_samples);
    m_work = MatrixXd::Zero(m_info->nchan, m_maxSamples);
    m_correction = make_correction();
    auto filter = make_filter();
    if (!filter) {
        return std::unexpected(filter.error());
    }
    m_filter = std::move(*filter);
    m_sphara = make_sphara();
    SignalInfo output = inputs.front();
    output.info = m_info;
    return std::vector<SignalInfo>{output};
}

//=============================================================================================================

BlockResult NoiseReductionStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING
{
    if (m_maxSamples == 0) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || outputs.size() != 1 || inputs.front().channels() != m_work.rows() || outputs.front().channels() != m_work.rows() ||
        inputs.front().samples() > m_maxSamples || outputs.front().samples() != inputs.front().samples()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    reduce(inputs.front(), outputs.front());
    return {};
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void NoiseReductionStream::reduce(const BlockView& input, const BlockWriteView& output) noexcept MNE_NONBLOCKING
{
    // Both block views and complete columns of the prepared workspace are contiguous.
    static_assert(!MatrixXd::IsRowMajor);
    const Index samples = input.samples();
    auto work = m_work.leftCols(samples);
    const auto in = input.data();
    auto out = output.data();
    const MatrixView<double> scratch(m_work.data(), m_work.rows(), samples);
    if (m_correction->active) {
        const auto& op = m_correction->op;
        if (!linalg::matrix_product(MatrixView<const double>(op.data(), op.rows(), op.cols()),
                                    MatrixView<const double>(in.data(), in.rows(), in.cols()), scratch)) {
            out.setZero();
            return;
        }
    } else {
        work = in;
    }

    Filter& filter = *m_filter;
    if (filter.active) {
        auto filtered = filter.work.leftCols(samples);
        for (std::size_t i = 0; i < filter.rows.size(); ++i) {
            filtered.row(static_cast<Index>(i)) = work.row(filter.rows[i]);
        }
        static_cast<void>(filter.fir.process(filtered));
        for (std::size_t i = 0; i < filter.rows.size(); ++i) {
            work.row(filter.rows[i]) = filtered.row(static_cast<Index>(i));
        }
        // The other channels by the group delay: the line holds a row's history followed by the block
        for (std::size_t i = 0; i < filter.delayed.size(); ++i) {
            const auto row = static_cast<Index>(i);
            filter.line.head(filter.delay) = filter.history.row(row);
            filter.line.segment(filter.delay, samples) = work.row(filter.delayed[i]);
            work.row(filter.delayed[i]) = filter.line.head(samples);
            filter.history.row(row) = filter.line.segment(samples, filter.delay);
        }
    }

    if (m_sphara->active) {
        const auto& op = m_sphara->op;
        if (!linalg::matrix_product(MatrixView<const double>(op.data(), op.rows(), op.cols()), scratch,
                                    MatrixView<double>(out.data(), out.rows(), out.cols()))) {
            out.setZero();
        }
    } else {
        out = work;
    }
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void NoiseReductionStream::reset() noexcept
{
    if (m_filter->active) {
        m_filter->fir.reset();
        m_filter->history.setZero();
    }
}

//=============================================================================================================

const NoiseReductionStream::Settings& NoiseReductionStream::settings() const noexcept
{
    return m_settings;
}

//=============================================================================================================

std::vector<NodeParameterInfo> NoiseReductionStream::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(14);
    const auto flag = [](const char* id, const char* label, const char* group, const char* description) {
        return NodeParameterInfo{.id = id, .label = label, .group = group, .description = description, .type = NodeParameterType::Bool, .default_value = false};
    };
    infos.push_back(flag("ssp", "SSP", "Projectors", "Apply every SSP projector of the measurement info."));
    NodeParameterInfo reference = flag("eeg_reference", "EEG average reference", "Projectors",
                                       "Add the average reference projector of the good EEG channels, as MNE-Python's set_eeg_reference(projection=True); an EEG source "
                                       "estimate needs it, SSP applies it.");
    reference.apply = ParameterApply::Restart;
    infos.push_back(std::move(reference));
    infos.push_back({.id = "compensator",
                     .label = "Compensator",
                     .group = "Projectors",
                     .description = "Compensation grade (CTF 1-3, BabyMEG 101); 0 for none.",
                     .type = NodeParameterType::Int,
                     .minimum = 0.0,
                     .maximum = 1000.0,
                     .default_value = std::int64_t{0}});
    infos.push_back(flag("filter", "Filter", "Filter", "Apply the causal FIR filter."));
    infos.push_back({.id = "filter_type",
                     .label = "Filter type",
                     .group = "Filter",
                     .description = "Band pass, low pass, high pass or band stop.",
                     .type = NodeParameterType::Choice,
                     .options = {"bandpass", "lowpass", "highpass", "bandstop"},
                     .default_value = std::string("bandpass")});
    infos.push_back({.id = "l_freq",
                     .label = "From",
                     .group = "Filter",
                     .description = "Lower edge of the filter.",
                     .type = NodeParameterType::Double,
                     .unit = "Hz",
                     .minimum = 0.0,
                     .step = 0.5,
                     .default_value = 1.0});
    infos.push_back({.id = "h_freq",
                     .label = "To",
                     .group = "Filter",
                     .description = "Upper edge of the filter.",
                     .type = NodeParameterType::Double,
                     .unit = "Hz",
                     .minimum = 0.0,
                     .step = 0.5,
                     .default_value = 40.0});
    infos.push_back({.id = "taps",
                     .label = "Order",
                     .group = "Filter",
                     .description = "Order of the FIR filter; the output lags by half of it.",
                     .type = NodeParameterType::Int,
                     .minimum = 4.0,
                     .maximum = 4096.0,
                     .step = 2.0,
                     .default_value = std::int64_t{128}});
    infos.push_back({.id = "transition",
                     .label = "Transition band",
                     .group = "Filter",
                     .description = "Width of the transition bands.",
                     .type = NodeParameterType::Double,
                     .unit = "Hz",
                     .minimum = 0.0,
                     .step = 0.1,
                     .default_value = 0.1});
    infos.push_back({.id = "design",
                     .label = "Design method",
                     .group = "Filter",
                     .description = "Design method of the FIR filter.",
                     .type = NodeParameterType::Choice,
                     .options = {"Cosine", "Tschebyscheff"},
                     .default_value = std::string("Cosine")});
    infos.push_back({.id = "filter_channels",
                     .label = "Apply filter to",
                     .group = "Filter",
                     .description = "Channels the filter applies to, by kind; All for MEG, EEG, EOG, ECG and EMG.",
                     .type = NodeParameterType::Choice,
                     .options = {"All", "MEG", "EEG", "EOG", "ECG", "EMG"},
                     .default_value = std::string("All")});
    infos.push_back(flag("sphara", "SPHARA", "SPHARA", "Apply SPHARA spatial noise reduction."));
    infos.push_back({.id = "sphara_system",
                     .label = "System",
                     .group = "SPHARA",
                     .description = "Sensor system of the SPHARA basis.",
                     .type = NodeParameterType::Choice,
                     .options = {"VectorView", "BabyMEG", "EEG"},
                     .default_value = std::string("VectorView")});
    infos.push_back({.id = "sphara_first",
                     .label = "First group",
                     .group = "SPHARA",
                     .description = "Basis functions of the first sensor group (VectorView gradiometers, BabyMEG inner layer, EEG).",
                     .type = NodeParameterType::Int,
                     .minimum = 1.0,
                     .maximum = 1000.0,
                     .default_value = std::int64_t{102}});
    infos.push_back({.id = "sphara_second",
                     .label = "Second group",
                     .group = "SPHARA",
                     .description = "Basis functions of the second sensor group (VectorView magnetometers).",
                     .type = NodeParameterType::Int,
                     .minimum = 1.0,
                     .maximum = 1000.0,
                     .default_value = std::int64_t{102}});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> NoiseReductionStream::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> NoiseReductionStream::parameter(std::string_view id) const
{
    const Settings& s = m_settings;
    if (id == "ssp" || id == "filter" || id == "sphara") {
        return NodeParameterValue(id == "ssp" ? s.ssp : (id == "filter" ? s.filter : s.sphara));
    }
    if (id == "eeg_reference") {
        return NodeParameterValue(s.eeg_reference);
    }
    if (id == "compensator" || id == "taps" || id == "sphara_first" || id == "sphara_second") {
        const int value = id == "compensator" ? s.compensator : (id == "taps" ? s.taps : (id == "sphara_first" ? s.sphara_first : s.sphara_second));
        return NodeParameterValue(std::int64_t{value});
    }
    if (id == "l_freq" || id == "h_freq" || id == "transition") {
        return NodeParameterValue(id == "l_freq" ? s.l_freq : (id == "h_freq" ? s.h_freq : s.transition));
    }
    if (id == "filter_type" || id == "design" || id == "filter_channels" || id == "sphara_system") {
        return NodeParameterValue(id == "filter_type" ? s.filter_type : (id == "design" ? s.design : (id == "filter_channels" ? s.filter_channels : s.sphara_system)));
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("noise reduction has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::shared_ptr<Node>> NoiseReductionStream::replacement(std::string_view id, const NodeParameterValue& value) const
{
    if (id != "eeg_reference") {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("noise reduction has no parameter '{}' that needs a restart", id));
    }
    Settings settings = m_settings;
    settings.eeg_reference = std::get<bool>(value);
    return std::shared_ptr<Node>(std::make_shared<NoiseReductionStream>(std::move(settings)));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> NoiseReductionStream::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    Settings next = m_settings;
    enum class Step : std::uint8_t
    {
        CorrectionStep,
        FilterStep,
        SpharaStep
    };
    Step step = Step::FilterStep;
    if (id == "ssp") {
        next.ssp = std::get<bool>(value);
        step = Step::CorrectionStep;
    } else if (id == "compensator") {
        next.compensator = static_cast<int>(std::get<std::int64_t>(value));
        step = Step::CorrectionStep;
    } else if (id == "filter") {
        next.filter = std::get<bool>(value);
    } else if (id == "filter_type") {
        next.filter_type = std::get<std::string>(value);
    } else if (id == "l_freq") {
        next.l_freq = std::get<double>(value);
    } else if (id == "h_freq") {
        next.h_freq = std::get<double>(value);
    } else if (id == "taps") {
        next.taps = static_cast<int>(std::get<std::int64_t>(value));
    } else if (id == "transition") {
        next.transition = std::get<double>(value);
    } else if (id == "design") {
        next.design = std::get<std::string>(value);
    } else if (id == "filter_channels") {
        next.filter_channels = std::get<std::string>(value);
    } else if (id == "sphara" || id == "sphara_system" || id == "sphara_first" || id == "sphara_second") {
        step = Step::SpharaStep;
        if (id == "sphara") {
            next.sphara = std::get<bool>(value);
        } else if (id == "sphara_system") {
            next.sphara_system = std::get<std::string>(value);
        } else {
            (id == "sphara_first" ? next.sphara_first : next.sphara_second) = static_cast<int>(std::get<std::int64_t>(value));
        }
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("noise reduction has no parameter '{}'", id));
    }
    const Settings previous = std::exchange(m_settings, next);
    if (m_maxSamples == 0) {
        return std::unique_ptr<ParameterChange>();
    }
    // The new step, built here on the control side; the commit swaps the pointers
    switch (step) {
        case Step::CorrectionStep:
            return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<std::unique_ptr<Correction>>>(m_correction, make_correction()));
        case Step::SpharaStep:
            return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<std::unique_ptr<Sphara>>>(m_sphara, make_sphara()));
        case Step::FilterStep:
            break;
    }
    auto filter = make_filter();
    if (!filter) {
        m_settings = previous;
        return std::unexpected(filter.error());
    }
    return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<std::unique_ptr<Filter>>>(m_filter, std::move(*filter)));
}
