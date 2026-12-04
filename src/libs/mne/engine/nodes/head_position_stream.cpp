//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     head_position_stream.cpp
 * @author   Chiran Doshi <chiran.doshi@childrens.harvard.edu>;
 *           Limin Sun <limin.sun@childrens.harvard.edu>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     March, 2015
 * @brief    Definition of the HeadPositionStream Class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "head_position_stream.h"

#include <mne/base/log.h>
#include <mne/base/realtime.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/inv/hpi/hpi_model_parameters.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <utility>
#include <format>
#include <exception>
#include <algorithm>
#include <numeric>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

HeadPositionStream::HeadPositionStream(std::shared_ptr<Info> info, Settings settings)
: m_info(std::move(info))
, m_settings(std::move(settings))
, m_updater(m_info)
, m_projectors(MatrixXd::Identity(m_info->nchan, m_info->nchan))
, m_last(m_updater.getSensors())
, m_initial(m_info->dev_head_t)
{
    m_initial.from = FIFFV_COORD_DEVICE;
    m_initial.to = FIFFV_COORD_HEAD;
    set_window(m_settings.window, m_settings.hop);
    // The first fit starts from the head position of the measurement info
    m_last.devHeadTrans = m_initial;
    m_last.errorDistances.assign(m_settings.coil_frequencies.size(), 0.0);
}

//=============================================================================================================

std::optional<HPIFit> HeadPositionStream::update(const MatrixXd& data)
{
    if (data.rows() != m_ring.rows()) {
        Log::warning("[HeadPositionStream::update] Ignoring a block of {} channels; the measurement info has {}.", data.rows(), m_ring.rows());
        return std::nullopt;
    }
    const Index window = m_ring.cols();
    const Index n = data.cols();
    const Index kept = std::min(n, window);
    for (Index done = 0; done < kept;) {
        const Index chunk = std::min(kept - done, window - m_next);
        m_ring.middleCols(m_next, chunk) = data.middleCols(n - kept + done, chunk);
        m_next = (m_next + chunk) % window;
        done += chunk;
    }
    m_filled = std::min(window, m_filled + n);
    m_sinceFit += n;
    if (m_filled < window || m_sinceFit < m_settings.hop) {
        return std::nullopt;
    }
    if (m_settings.coil_frequencies.size() < 3) {
        Log::warning("[HeadPositionStream::update] At least three coil frequencies are needed to fit the head position.");
        return std::nullopt;
    }
    m_sinceFit = 0;
    if (std::exchange(m_fitReset, false)) {
        m_last = HPIFit(m_updater.getSensors());
    }

    // The oldest sample sits at m_next
    MatrixXd samples(m_ring.rows(), window);
    samples.leftCols(window - m_next) = m_ring.rightCols(window - m_next);
    samples.rightCols(m_next) = m_ring.leftCols(m_next);
    m_updater.prepareDataAndProjectors(samples, m_projectors);

    const HPIModelParameters model(m_settings.coil_frequencies, m_info->sfreq, m_info->linefreq, false);
    // The last accepted fit is the start of this one
    HPIFit result = m_last;
    result.fit(m_updater.getProjectedData(), m_updater.getProjectors(), model, m_updater.getHpiDigitizer(), std::exchange(m_order, false));
    if (!result.hpiFreqs.empty()) {
        m_settings.coil_frequencies = result.hpiFreqs;
    }
    if (accepted(result)) {
        m_last = result;
    }
    return result;
}

//=============================================================================================================

bool HeadPositionStream::accepted(const HPIFit& fit) const
{
    if (fit.errorDistances.empty()) {
        return false;
    }
    const double mean = std::accumulate(fit.errorDistances.begin(), fit.errorDistances.end(), 0.0) / static_cast<double>(fit.errorDistances.size());
    return mean < m_settings.max_error;
}

//=============================================================================================================

void HeadPositionStream::set_max_error(double maxError)
{
    m_settings.max_error = maxError;
}

//=============================================================================================================

const mne::Transform& HeadPositionStream::head_transform() const
{
    return m_fitReset || m_last.errorDistances.empty() ? m_initial : m_last.devHeadTrans;
}

//=============================================================================================================

void HeadPositionStream::set_projectors(MatrixXd projectors)
{
    m_projectors = std::move(projectors);
}

//=============================================================================================================

void HeadPositionStream::set_coil_frequencies(std::vector<int> frequencies)
{
    m_settings.coil_frequencies = std::move(frequencies);
}

//=============================================================================================================

const std::vector<int>& HeadPositionStream::coil_frequencies() const
{
    return m_settings.coil_frequencies;
}

//=============================================================================================================

void HeadPositionStream::order_coil_frequencies()
{
    m_order = true;
}

//=============================================================================================================

void HeadPositionStream::set_info(std::shared_ptr<Info> info)
{
    m_info = std::move(info);
    m_updater.checkForUpdate(m_info);
    m_last.checkForUpdate(m_updater.getSensors());
}

//=============================================================================================================

void HeadPositionStream::set_window(int window, int hop)
{
    m_settings.window = std::max(1, window);
    m_settings.hop = std::clamp(hop, 1, m_settings.window);
    m_ring = MatrixXd::Zero(m_info->nchan, m_settings.window);
    m_next = 0;
    m_filled = 0;
    m_sinceFit = 0;
}

//=============================================================================================================

void HeadPositionStream::reset() noexcept
{
    // Allocates nothing: the ring keeps its size, the next fit starts from the sensors alone
    m_ring.setZero();
    m_next = 0;
    m_filled = 0;
    m_sinceFit = 0;
    m_fitReset = true;
}

//=============================================================================================================

NodeSpec HeadPositionStream::spec() const
{
    // The fit allocates; see add_block()
    return {.type = "head_position_stream", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = false};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> HeadPositionStream::prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/)
{
    if (inputs.size() != 1 || inputs.front().channels != m_ring.rows()) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("head positions need one input of {} channels", m_ring.rows()));
    }
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult HeadPositionStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (inputs.size() != 1 || inputs.front().channels() != m_ring.rows()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    return add_block(inputs.front());
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
BlockResult HeadPositionStream::add_block(const BlockView& block) noexcept MNE_NONBLOCKING
{
    // Known to allocate (NodeSpec::allocation_free is false): a fit projects the window and runs the iterative
    // coil dipole fit of HPIFit, whose solver allocates its matrices on every iteration. It moves to an
    // asynchronous side branch of the engine (T14.4b); the ring buffer itself allocates nothing.
    const RealtimeExemption exemption;
    try {
        static_cast<void>(update(block.data()));
    } catch (const std::exception&) {
        return std::unexpected(EngineErrorCode::Failed);
    }
    return {};
}
MNE_NONBLOCKING_UNCHECKED_END
