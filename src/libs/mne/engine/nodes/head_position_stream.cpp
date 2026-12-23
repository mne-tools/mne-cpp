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
#include <mne/core/compensation.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/inv/hpi/hpi_model_parameters.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <deque>
#include <exception>
#include <format>
#include <limits>
#include <mutex>
#include <numeric>
#include <thread>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/**
 * The fit thread of asynchronous fitting and the lock of the fitting state. The real-time thread and the fit thread
 * hand the window over through the mailbox: Idle (the real-time thread may write the window), Posted (the fit thread
 * may take it), Running (the fit thread fits it). The fit thread polls, so posting is one atomic store and wakes
 * nobody: no system call on the real-time thread.
 */
struct HeadPositionStream::FitThread
{
    static constexpr std::uint32_t kIdle = 0;
    static constexpr std::uint32_t kPosted = 1;
    static constexpr std::uint32_t kRunning = 2;
    static constexpr std::size_t kKeptFits = 256;
    static constexpr std::chrono::microseconds kPoll{500};

    mutable std::mutex lock; /**< Fitting state of the node (updater, projectors, last fit, coil frequencies) and the results. */
    std::thread thread;      /**< Runs while the node fits asynchronously, from prepare() to the destructor. */
    std::atomic<std::uint32_t> mailbox{kIdle};
    std::atomic<bool> stop{false};
    std::atomic<bool> started{false};    /**< The thread runs; read by process(). */
    Eigen::MatrixXd window;              /**< The posted window, oldest sample first. */
    std::uint64_t windowEnd = 0;         /**< First sample after the posted window. */
    std::deque<HeadPositionFit> results; /**< Fits not yet taken, oldest first. */
    std::atomic<std::uint64_t> completed{0};
    std::atomic<std::uint64_t> skipped{0};
    bool measured = false; /**< Reassign the measured tones if the digitization changes. */
};

//=============================================================================================================

HeadPositionStream::HeadPositionStream(std::shared_ptr<Info> info, Settings settings)
: m_info(std::move(info))
, m_settings(std::move(settings))
, m_fitThread(std::make_unique<FitThread>())
{
    m_mode.continuous = m_settings.continuous;
    m_continuous = m_settings.continuous;
    initialize();
    m_hop = m_settings.hop;
}

//=============================================================================================================

HeadPositionStream::HeadPositionStream(Settings settings)
: m_settings(std::move(settings))
, m_fitThread(std::make_unique<FitThread>())
{
    m_mode.continuous = m_settings.continuous;
    m_continuous = m_settings.continuous;
    set_window(m_settings.window, m_settings.hop);
    m_hop = m_settings.hop;
}

//=============================================================================================================

void HeadPositionStream::initialize()
{
    if (m_digitizers) {
        m_info->dig = *m_digitizers;
    }
    if (m_fitThread->measured) {
        m_settings.coil_frequencies.clear();
    }
    resolve_frequencies();
    m_updater.emplace(m_info);
    m_projectors = make_projectors();
    m_initial = m_info->dev_head_t;
    m_initial.from = FIFFV_COORD_DEVICE;
    m_initial.to = FIFFV_COORD_HEAD;
    set_window(m_settings.window, m_settings.hop);
    // The first fit starts from the head position of the measurement info
    m_last = HPIFit(m_updater->getSensors());
    m_last.devHeadTrans = m_initial;
    m_last.errorDistances.assign(m_settings.coil_frequencies.size(), 0.0);
}

//=============================================================================================================

MatrixXd HeadPositionStream::make_projectors() const
{
    // As the 2.x hpi plugin: every SSP projector on, the columns of bad channels zeroed, times the compensator
    const Index n = m_info->nchan;
    MatrixXd projectors = MatrixXd::Identity(n, n);
    if (m_ssp) {
        Info all = *m_info;
        for (Projection& projection : all.projs) {
            projection.active = true;
        }
        MatrixXd ssp;
        all.make_projector(ssp);
        if (ssp.rows() == n && ssp.cols() == n) {
            for (const std::string& bad : all.bads) {
                if (const int index = index_of(all.ch_names, bad); index >= 0) {
                    ssp.col(index).setZero();
                }
            }
            projectors = ssp;
        }
    }
    if (m_compensator != 0) {
        Compensation compensation;
        if (m_info->make_compensator(0, m_compensator, compensation) && compensation.data.data.rows() == n) {
            projectors = projectors * compensation.data.data;
        }
    }
    return projectors;
}

//=============================================================================================================

void HeadPositionStream::set_digitizers(DigPointSet points)
{
    const std::scoped_lock lock(m_fitThread->lock);
    m_digitizers = std::move(points);
    if (m_info) {
        // The info may be shared with the caller: the node changes its own copy
        m_info = std::make_shared<Info>(*m_info);
        initialize();
    }
}

//=============================================================================================================

HeadPositionStream::~HeadPositionStream()
{
    m_fitThread->stop.store(true, std::memory_order_release);
    if (m_fitThread->thread.joinable()) {
        m_fitThread->thread.join();
    }
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
bool HeadPositionStream::add_samples(const Ref<const MatrixXd>& data) noexcept MNE_NONBLOCKING
{
    // Only the newest window of the block matters; the ring keeps its size, so nothing is allocated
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
    m_received += static_cast<std::uint64_t>(n);
    return m_filled >= window && m_sinceFit >= m_settings.hop && (m_mode.continuous || !m_mode.fitted);
}

//=============================================================================================================

bool HeadPositionStream::add_samples(const BlockView& block) noexcept MNE_NONBLOCKING
{
    // The view becomes an Eigen::Ref, whose constructor the effect analysis cannot see through; it allocates nothing
    return add_samples(block.data());
}

//=============================================================================================================

void HeadPositionStream::copy_window(Ref<MatrixXd> window) const noexcept MNE_NONBLOCKING
{
    // The oldest sample sits at m_next
    const Index size = m_ring.cols();
    window.leftCols(size - m_next) = m_ring.rightCols(size - m_next);
    window.rightCols(m_next) = m_ring.leftCols(m_next);
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

std::optional<HPIFit> HeadPositionStream::fit_window(const MatrixXd& window, std::uint64_t end)
{
    if (m_settings.coil_frequencies.size() < 3) {
        Log::warning("[HeadPositionStream::update] At least three coil frequencies are needed to fit the head position.");
        return std::nullopt;
    }
    if (m_fitReset.exchange(false)) {
        m_last = HPIFit(m_updater->getSensors());
    }
    m_updater->prepareDataAndProjectors(window, m_projectors);

    const auto& coils = m_updater->getHpiDigitizer();
    if (coils.rows() != std::ssize(m_settings.coil_frequencies) || m_updater->getProjectedData().rows() == 0 ||
        std::ranges::any_of(m_info->dig, [](const DigPoint& point) { return point.kind == FIFFV_POINT_HPI && point.coord_frame != FIFFV_COORD_HEAD; })) {
        return std::nullopt;
    }
    if (m_order) {
        // Do not seed unknown coil identities with the previous pose. Only commit an assignment that fits, then
        // refit in digitized order so the coil errors and goodness values refer to the same points.
        const HPIModelParameters unordered(m_settings.coil_frequencies, m_info->sfreq, m_info->linefreq, false);
        HPIFit assignment(m_updater->getSensors());
        assignment.fit(m_updater->getProjectedData(), m_updater->getProjectors(), unordered, coils, true);
        if (!accepted(assignment) || assignment.hpiFreqs.empty()) {
            return std::nullopt;
        }
        m_settings.coil_frequencies = assignment.hpiFreqs;
        m_order = false;
    }
    const HPIModelParameters model(m_settings.coil_frequencies, m_info->sfreq, m_info->linefreq, false);
    HPIFit result = m_last;
    result.fit(m_updater->getProjectedData(), m_updater->getProjectors(), model, coils, false);
    if (accepted(result)) {
        track_movement(result);
        m_last = result;
        publish_fit(result, end);
    }
    return result;
}

//=============================================================================================================

void HeadPositionStream::track_movement(HPIFit& fit) const
{
    // Movement in m and rotation in degrees, each against its threshold in the same unit (2.x compared the movement in
    // m with a threshold given in mm, so 3 mm acted as 3 m)
    const double movement = m_initial.translation_to(fit.devHeadTrans.trans);
    const double rotation = m_initial.angle_to(fit.devHeadTrans.trans);
    fit.fHeadMovementDistance = static_cast<float>(movement);
    fit.fHeadMovementAngle = static_cast<float>(rotation);
    fit.bIsLargeHeadMovement = movement > m_settings.movement_threshold || rotation > m_settings.rotation_threshold;
}

//=============================================================================================================

void HeadPositionStream::publish_fit(const HPIFit& fit, std::uint64_t end)
{
    if (!m_published) {
        return;
    }
    Published& back = m_published->back();
    back.dev_head_t = fit.devHeadTrans.trans.cast<double>();
    back.errors = fit.errorDistances;
    back.gof = fit.GoF;
    back.coil_frequencies = m_settings.coil_frequencies;
    back.movement = fit.fHeadMovementDistance;
    back.rotation = fit.fHeadMovementAngle;
    back.movement_threshold_mm = 1000.0 * m_settings.movement_threshold;
    back.rotation_threshold_deg = m_settings.rotation_threshold;
    back.large_movement = fit.bIsLargeHeadMovement;
    back.end_sample = end;
    m_published->publish(end);
}

//=============================================================================================================

std::optional<HPIFit> HeadPositionStream::update(const MatrixXd& data)
{
    if (!m_info || data.rows() != m_ring.rows()) {
        Log::warning("[HeadPositionStream::update] Ignoring a block of {} channels; the measurement info has {}.", data.rows(), m_ring.rows());
        return std::nullopt;
    }
    if (!add_samples(data)) {
        return std::nullopt;
    }
    const std::scoped_lock lock(m_fitThread->lock);
    m_sinceFit = 0;
    if (m_settings.coil_frequencies.size() < 3) {
        Log::warning("[HeadPositionStream::update] At least three coil frequencies are needed to fit the head position.");
        return std::nullopt;
    }
    m_mode.fitted = !m_mode.continuous;
    MatrixXd samples(m_ring.rows(), m_ring.cols());
    copy_window(samples);
    return fit_window(samples, m_received);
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
    const std::scoped_lock lock(m_fitThread->lock);
    m_settings.max_error = maxError;
}

//=============================================================================================================

mne::Transform HeadPositionStream::head_transform() const
{
    const std::scoped_lock lock(m_fitThread->lock);
    return m_fitReset.load() || m_last.errorDistances.empty() ? m_initial : m_last.devHeadTrans;
}

//=============================================================================================================

void HeadPositionStream::set_projectors(MatrixXd projectors)
{
    const std::scoped_lock lock(m_fitThread->lock);
    m_projectors = std::move(projectors);
}

//=============================================================================================================

void HeadPositionStream::resolve_frequencies()
{
    m_order = false;
    m_fitThread->measured = false;
    if (!m_info || !m_settings.coil_frequencies.empty()) {
        return;
    }
    const auto& tones = m_info->hpi_coil_freqs;
    if (tones.empty()) {
        m_settings.coil_frequencies = {293, 307, 314, 321};
        return;
    }
    m_fitThread->measured = true;
    // Ordering is a permutation search. Larger arrays need an explicit assignment, not factorial work on the fit thread.
    if (tones.size() > 6) {
        Log::warning("[HeadPositionStream] Supply frequencies in digitized order for more than six HPI coils.");
        return;
    }
    for (const float hz : tones) {
        if (!(hz > 0 && hz < m_info->sfreq / 2 && hz == std::round(hz) && static_cast<double>(hz) <= std::numeric_limits<int>::max()) || std::ranges::find(m_settings.coil_frequencies, hz) != m_settings.coil_frequencies.end()) {
            Log::warning("[HeadPositionStream] Measured HPI tones must be distinct whole Hz below Nyquist.");
            m_settings.coil_frequencies.clear();
            return;
        }
        m_settings.coil_frequencies.push_back(static_cast<int>(hz));
    }
    m_order = true;
}

//=============================================================================================================

void HeadPositionStream::set_coil_frequencies(std::vector<int> frequencies)
{
    const std::scoped_lock lock(m_fitThread->lock);
    m_settings.coil_frequencies = std::move(frequencies);
    resolve_frequencies();
}

//=============================================================================================================

const std::vector<int>& HeadPositionStream::coil_frequencies() const
{
    return m_settings.coil_frequencies;
}

//=============================================================================================================

void HeadPositionStream::order_coil_frequencies()
{
    const std::scoped_lock lock(m_fitThread->lock);
    m_order = true;
}

//=============================================================================================================

void HeadPositionStream::set_info(std::shared_ptr<Info> info)
{
    const std::scoped_lock lock(m_fitThread->lock);
    m_info = std::move(info);
    if (!m_updater) {
        initialize();
        return;
    }
    m_updater->checkForUpdate(m_info);
    m_last.checkForUpdate(m_updater->getSensors());
}

//=============================================================================================================

void HeadPositionStream::set_window(int window, int hop)
{
    m_settings.window = std::max(1, window);
    m_settings.hop = std::clamp(hop, 1, m_settings.window);
    if (!m_info) {
        return;
    }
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
    m_received = 0;
    m_mode.fitted = false;
    m_fitReset.store(true);
}

//=============================================================================================================

NodeSpec HeadPositionStream::spec() const
{
    // Synchronous fitting allocates; see fit_synchronously()
    return {.type = "head_position_stream", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = m_settings.asynchronous};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> HeadPositionStream::prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("head positions need one input, not {}", inputs.size()));
    }
    FitThread& worker = *m_fitThread;
    if (!wait_for_fits(std::chrono::seconds(10))) {
        return engine_error(EngineErrorCode::Failed, "the fit thread of the head position is still fitting");
    }
    if (!m_info) {
        if (!inputs.front().info) {
            return engine_error(EngineErrorCode::ShapeMismatch, "head positions need the measurement info of their input");
        }
        const std::scoped_lock lock(worker.lock);
        m_info = std::make_shared<Info>(*inputs.front().info);
        initialize();
    }
    if (inputs.front().channels != m_ring.rows()) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("head positions need one input of {} channels", m_ring.rows()));
    }
    {
        // The slot of the accepted fits; the fit thread is idle, the real-time thread not yet running
        const std::scoped_lock lock(worker.lock);
        const std::size_t coils = m_last.errorDistances.size();
        m_published = std::make_unique<LatestValue<Published>>(Published{.dev_head_t = Matrix4d::Identity(),
                                                                         .errors = std::vector<double>(coils, 0.0),
                                                                         .gof = VectorXd::Zero(static_cast<Index>(coils)),
                                                                         .coil_frequencies = {},
                                                                         .movement = 0.0,
                                                                         .rotation = 0.0,
                                                                         .movement_threshold_mm = 0.0,
                                                                         .rotation_threshold_deg = 0.0,
                                                                         .large_movement = false,
                                                                         .end_sample = 0});
    }
    if (!m_settings.asynchronous) {
        return std::vector<SignalInfo>{};
    }
    worker.window.resize(m_ring.rows(), m_ring.cols());
    if (!worker.thread.joinable()) {
        worker.thread = std::thread([this, &worker] {
            while (!worker.stop.load(std::memory_order_acquire)) {
                std::uint32_t posted = FitThread::kPosted;
                if (!worker.mailbox.compare_exchange_strong(posted, FitThread::kRunning, std::memory_order_acq_rel)) {
                    std::this_thread::sleep_for(FitThread::kPoll);
                    continue;
                }
                {
                    const std::scoped_lock lock(worker.lock);
                    try {
                        if (std::optional<HPIFit> fit = fit_window(worker.window, worker.windowEnd)) {
                            const bool kept = accepted(*fit);
                            if (worker.results.size() == FitThread::kKeptFits) {
                                worker.results.pop_front();
                            }
                            worker.results.push_back({worker.windowEnd, std::move(*fit), kept});
                        }
                    } catch (const std::exception& e) {
                        Log::warning("[HeadPositionStream] The head position fit failed: {}", e.what());
                    }
                }
                worker.completed.fetch_add(1, std::memory_order_relaxed);
                worker.mailbox.store(FitThread::kIdle, std::memory_order_release);
            }
        });
        worker.started.store(true, std::memory_order_release);
    }
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult HeadPositionStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (!m_published) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || inputs.front().channels() != m_ring.rows()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    if (m_settings.asynchronous && !m_fitThread->started.load(std::memory_order_acquire)) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    // Split at the exact window boundaries, even when the input block is longer than a hop.
    const BlockView& block = inputs.front();
    for (Index offset = 0; offset < block.samples();) {
        const Index remaining = block.samples() - offset;
        const Index untilFit = std::max<Index>(m_settings.window - m_filled, m_settings.hop - m_sinceFit);
        const Index length = m_mode.fitted ? remaining : std::min(remaining, std::max<Index>(1, untilFit));
        const BlockView part(block.data().data() + offset * block.channels(), block.channels(), length, block.first_sample() + static_cast<std::uint64_t>(offset), block.sfreq());
        if (add_samples(part)) {
            m_sinceFit = 0;
            if (m_settings.asynchronous) {
                post_fit();
            } else if (const BlockResult result = fit_synchronously(); !result) {
                return result;
            }
        }
        offset += length;
    }
    return {};
}

//=============================================================================================================

void HeadPositionStream::post_fit() noexcept MNE_NONBLOCKING
{
    FitThread& worker = *m_fitThread;
    if (worker.mailbox.load(std::memory_order_acquire) != FitThread::kIdle) {
        worker.skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    m_mode.fitted = !m_mode.continuous;
    copy_window(worker.window);
    worker.windowEnd = m_received;
    worker.mailbox.store(FitThread::kPosted, std::memory_order_release);
}

//=============================================================================================================

std::vector<HeadPositionFit> HeadPositionStream::take_fits()
{
    const std::scoped_lock lock(m_fitThread->lock);
    std::vector<HeadPositionFit> fits(std::make_move_iterator(m_fitThread->results.begin()), std::make_move_iterator(m_fitThread->results.end()));
    m_fitThread->results.clear();
    return fits;
}

//=============================================================================================================

bool HeadPositionStream::wait_for_fits(std::chrono::nanoseconds timeout) const
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (m_fitThread->mailbox.load(std::memory_order_acquire) != FitThread::kIdle) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(FitThread::kPoll);
    }
    return true;
}

//=============================================================================================================

std::uint64_t HeadPositionStream::completed_fits() const noexcept
{
    return m_fitThread->completed.load(std::memory_order_relaxed);
}

//=============================================================================================================

std::uint64_t HeadPositionStream::skipped_fits() const noexcept
{
    return m_fitThread->skipped.load(std::memory_order_relaxed);
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
BlockResult HeadPositionStream::fit_synchronously() noexcept MNE_NONBLOCKING
{
    // Known to allocate (Settings::asynchronous false, NodeSpec::allocation_free false): a due fit projects the
    // window and runs the iterative coil dipole fit of HPIFit, whose solver allocates its matrices on every
    // iteration. The ring itself allocates nothing.
    const RealtimeExemption exemption;
    try {
        const std::scoped_lock lock(m_fitThread->lock);
        m_mode.fitted = !m_mode.continuous;
        MatrixXd window(m_ring.rows(), m_ring.cols());
        copy_window(window);
        if (std::optional<HPIFit> fit = fit_window(window, m_received)) {
            const bool kept = accepted(*fit);
            if (m_fitThread->results.size() == FitThread::kKeptFits) {
                m_fitThread->results.pop_front();
            }
            m_fitThread->results.push_back({m_received, std::move(*fit), kept});
        }
        m_fitThread->completed.fetch_add(1, std::memory_order_relaxed);
    } catch (const std::exception&) {
        return std::unexpected(EngineErrorCode::Failed);
    }
    return {};
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

std::vector<NodeParameterInfo> HeadPositionStream::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(9);
    infos.push_back({.id = "coil_frequencies",
                     .label = "Coil frequencies",
                     .group = "HPI",
                     .description = "Frequencies in digitized coil order. Leave empty for measured tones or, if absent, the VectorView defaults.",
                     .type = NodeParameterType::List,
                     .unit = "Hz",
                     .minimum = 1.0,
                     .default_value = std::vector<double>{},
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "window",
                     .label = "Fitting window",
                     .group = "HPI",
                     .description = "Samples per fit.",
                     .type = NodeParameterType::Int,
                     .unit = "samples",
                     .minimum = 10.0,
                     .maximum = 100000.0,
                     .step = 50.0,
                     .default_value = std::int64_t{300},
                     .apply = ParameterApply::Restart});
    infos.push_back({.id = "hop",
                     .label = "Hop",
                     .group = "HPI",
                     .description = "New samples between fits, at most the window; 2.x fitted every half window.",
                     .type = NodeParameterType::Int,
                     .unit = "samples",
                     .minimum = 1.0,
                     .maximum = 100000.0,
                     .step = 50.0,
                     .default_value = std::int64_t{150},
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "continuous",
                     .label = "Continuous",
                     .group = "HPI",
                     .description = "Fit every hop; off fits one window and keeps that head position.",
                     .type = NodeParameterType::Bool,
                     .default_value = true,
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "max_error",
                     .label = "Maximum error",
                     .group = "HPI",
                     .description = "Mean coil error up to which a fit is accepted.",
                     .type = NodeParameterType::Double,
                     .unit = "mm",
                     .minimum = 0.0,
                     .step = 1.0,
                     .default_value = 10.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "movement_threshold",
                     .label = "Movement threshold",
                     .group = "Head movement",
                     .description = "Movement since the reference position above which a fit is a large head movement.",
                     .type = NodeParameterType::Double,
                     .unit = "mm",
                     .minimum = 0.0,
                     .step = 0.5,
                     .default_value = 3.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "rotation_threshold",
                     .label = "Rotation threshold",
                     .group = "Head movement",
                     .description = "Rotation since the reference position above which a fit is a large head movement.",
                     .type = NodeParameterType::Double,
                     .unit = "deg",
                     .minimum = 0.0,
                     .maximum = 180.0,
                     .step = 1.0,
                     .default_value = 5.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "ssp",
                     .label = "SSP",
                     .group = "HPI",
                     .description = "Fit after every SSP projector of the measurement info.",
                     .type = NodeParameterType::Bool,
                     .default_value = false,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "compensator",
                     .label = "Compensator",
                     .group = "HPI",
                     .description = "Compensation grade the fit applies (CTF 1-3, BabyMEG 101); 0 for none.",
                     .type = NodeParameterType::Int,
                     .minimum = 0.0,
                     .maximum = 1000.0,
                     .default_value = std::int64_t{0},
                     .apply = ParameterApply::Immediate});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> HeadPositionStream::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> HeadPositionStream::parameter(std::string_view id) const
{
    const std::scoped_lock lock(m_fitThread->lock);
    if (id == "coil_frequencies") {
        return NodeParameterValue(std::vector<double>(m_settings.coil_frequencies.begin(), m_settings.coil_frequencies.end()));
    }
    if (id == "window") {
        return NodeParameterValue(std::int64_t{m_settings.window});
    }
    if (id == "hop") {
        return NodeParameterValue(std::int64_t{m_hop});
    }
    if (id == "continuous") {
        return NodeParameterValue(m_continuous);
    }
    if (id == "max_error") {
        return NodeParameterValue(m_settings.max_error * 1000.0);
    }
    if (id == "movement_threshold") {
        return NodeParameterValue(m_settings.movement_threshold * 1000.0);
    }
    if (id == "rotation_threshold") {
        return NodeParameterValue(m_settings.rotation_threshold);
    }
    if (id == "ssp") {
        return NodeParameterValue(m_ssp);
    }
    if (id == "compensator") {
        return NodeParameterValue(std::int64_t{m_compensator});
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a head position has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> HeadPositionStream::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    const bool running = m_published != nullptr;
    if (id == "hop") {
        const int hop = static_cast<int>(std::get<std::int64_t>(value));
        if (hop > m_settings.window) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("the hop {} is longer than the window {}", hop, m_settings.window));
        }
        m_hop = hop;
        if (!running) {
            m_settings.hop = hop;
            return std::unique_ptr<ParameterChange>();
        }
        return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<int>>(m_settings.hop, hop));
    }
    if (id == "continuous") {
        m_continuous = std::get<bool>(value);
        if (!running) {
            m_mode = FitMode{.continuous = m_continuous, .fitted = false};
            return std::unique_ptr<ParameterChange>();
        }
        return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<FitMode>>(m_mode, FitMode{.continuous = m_continuous, .fitted = false}));
    }
    // The others are read by the fit only: set under the fit lock, they apply from the next fit on
    const std::scoped_lock lock(m_fitThread->lock);
    if (id == "coil_frequencies") {
        const auto& frequencies = std::get<std::vector<double>>(value);
        m_settings.coil_frequencies.assign(frequencies.size(), 0);
        std::ranges::transform(frequencies, m_settings.coil_frequencies.begin(), [](double hz) { return static_cast<int>(std::lround(hz)); });
        resolve_frequencies();
    } else if (id == "max_error") {
        m_settings.max_error = std::get<double>(value) / 1000.0;
    } else if (id == "movement_threshold") {
        m_settings.movement_threshold = std::get<double>(value) / 1000.0;
    } else if (id == "rotation_threshold") {
        m_settings.rotation_threshold = std::get<double>(value);
    } else if (id == "ssp" || id == "compensator") {
        if (id == "ssp") {
            m_ssp = std::get<bool>(value);
        } else {
            m_compensator = static_cast<int>(std::get<std::int64_t>(value));
        }
        if (m_info) {
            m_projectors = make_projectors();
        }
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a head position has no parameter '{}' that changes while it runs", id));
    }
    return std::unique_ptr<ParameterChange>();
}

//=============================================================================================================

EngineExpected<std::shared_ptr<Node>> HeadPositionStream::replacement(std::string_view id, const NodeParameterValue& value) const
{
    if (id != "window") {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a head position has no parameter '{}' that needs a restart", id));
    }
    const std::scoped_lock lock(m_fitThread->lock);
    Settings settings = m_settings;
    if (m_fitThread->measured) {
        settings.coil_frequencies.clear();
    }
    settings.window = static_cast<int>(std::get<std::int64_t>(value));
    settings.hop = std::min(m_hop, settings.window);
    settings.continuous = m_continuous;
    auto node = std::make_shared<HeadPositionStream>(settings);
    node->m_digitizers = m_digitizers;
    node->m_ssp = m_ssp;
    node->m_compensator = m_compensator;
    node->m_hop = settings.hop;
    node->m_continuous = m_continuous;
    if (m_info) {
        node->m_info = std::make_shared<Info>(*m_info);
        node->initialize();
    }
    return std::shared_ptr<Node>(std::move(node));
}

//=============================================================================================================

std::vector<PublishedResultInfo> HeadPositionStream::published_results() const
{
    return {{.name = "head_position",
             .kind = ResultKind::HeadPosition,
             .description = "The newest accepted fit: device to head transformation, coil errors, movement and rotation since the reference position."}};
}

//=============================================================================================================

EngineExpected<JSONObject> HeadPositionStream::result_summary(std::string_view name) const
{
    if (name != "head_position") {
        return engine_error(EngineErrorCode::UnknownData, std::format("a head position publishes no result '{}'", name));
    }
    JSONObject summary{{"name", "head_position"}, {"kind", std::string(to_string(ResultKind::HeadPosition))}, {"version", 0}, {"sample", 0}, {"completed_fits", static_cast<std::int64_t>(completed_fits())}, {"skipped_fits", static_cast<std::int64_t>(skipped_fits())}};
    if (!m_published) {
        return summary;
    }
    m_published->visit([&summary](const Published& published, std::uint64_t version, std::uint64_t sample) {
        summary.insert("version", static_cast<std::int64_t>(version));
        summary.insert("sample", static_cast<std::int64_t>(sample));
        JSONArray transform;
        transform.reserve(16);
        for (Index row = 0; row < 4; ++row) {
            for (Index col = 0; col < 4; ++col) {
                const JSONValue value(published.dev_head_t(row, col));
                transform.append(value);
            }
        }
        summary.insert("dev_head_t", transform);
        const double mean = published.errors.empty() ? 0.0 : std::accumulate(published.errors.begin(), published.errors.end(), 0.0) / static_cast<double>(published.errors.size());
        summary.insert("mean_error", 1000.0 * mean);
        summary.insert("movement", 1000.0 * published.movement);
        summary.insert("rotation", published.rotation);
        summary.insert("movement_threshold_mm", published.movement_threshold_mm);
        summary.insert("rotation_threshold_deg", published.rotation_threshold_deg);
        summary.insert("large_movement", published.large_movement);
        summary.insert("coils", static_cast<std::int64_t>(published.errors.size()));
        JSONArray frequencies;
        frequencies.reserve(published.coil_frequencies.size());
        for (const int hz : published.coil_frequencies) {
            const JSONValue frequency(hz);
            frequencies.append(frequency);
        }
        summary.insert("coil_frequencies", frequencies);
    });
    return summary;
}

//=============================================================================================================

std::uint64_t HeadPositionStream::latest(Published& position) const
{
    return m_published ? m_published->read(position) : 0;
}
