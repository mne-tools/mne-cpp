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

#include <algorithm>
#include <deque>
#include <exception>
#include <format>
#include <mutex>
#include <numeric>
#include <thread>
#include <utility>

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
};

//=============================================================================================================

HeadPositionStream::HeadPositionStream(std::shared_ptr<Info> info, Settings settings)
: m_info(std::move(info))
, m_settings(std::move(settings))
, m_updater(m_info)
, m_projectors(MatrixXd::Identity(m_info->nchan, m_info->nchan))
, m_last(m_updater.getSensors())
, m_initial(m_info->dev_head_t)
, m_fitThread(std::make_unique<FitThread>())
{
    m_initial.from = FIFFV_COORD_DEVICE;
    m_initial.to = FIFFV_COORD_HEAD;
    set_window(m_settings.window, m_settings.hop);
    // The first fit starts from the head position of the measurement info
    m_last.devHeadTrans = m_initial;
    m_last.errorDistances.assign(m_settings.coil_frequencies.size(), 0.0);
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
    return m_filled >= window && m_sinceFit >= m_settings.hop;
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

std::optional<HPIFit> HeadPositionStream::fit_window(const MatrixXd& window)
{
    if (m_settings.coil_frequencies.size() < 3) {
        Log::warning("[HeadPositionStream::update] At least three coil frequencies are needed to fit the head position.");
        return std::nullopt;
    }
    if (m_fitReset.exchange(false)) {
        m_last = HPIFit(m_updater.getSensors());
    }
    m_updater.prepareDataAndProjectors(window, m_projectors);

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

std::optional<HPIFit> HeadPositionStream::update(const MatrixXd& data)
{
    if (data.rows() != m_ring.rows()) {
        Log::warning("[HeadPositionStream::update] Ignoring a block of {} channels; the measurement info has {}.", data.rows(), m_ring.rows());
        return std::nullopt;
    }
    if (!add_samples(data)) {
        return std::nullopt;
    }
    const std::scoped_lock lock(m_fitThread->lock);
    if (m_settings.coil_frequencies.size() < 3) {
        Log::warning("[HeadPositionStream::update] At least three coil frequencies are needed to fit the head position.");
        return std::nullopt;
    }
    m_sinceFit = 0;
    MatrixXd samples(m_ring.rows(), m_ring.cols());
    copy_window(samples);
    return fit_window(samples);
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

void HeadPositionStream::set_coil_frequencies(std::vector<int> frequencies)
{
    const std::scoped_lock lock(m_fitThread->lock);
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
    const std::scoped_lock lock(m_fitThread->lock);
    m_order = true;
}

//=============================================================================================================

void HeadPositionStream::set_info(std::shared_ptr<Info> info)
{
    const std::scoped_lock lock(m_fitThread->lock);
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
    m_received = 0;
    m_waiting = false;
    m_fitReset.store(true);
}

//=============================================================================================================

NodeSpec HeadPositionStream::spec() const
{
    // Synchronous fitting allocates; see add_block()
    return {.type = "head_position_stream", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = m_settings.asynchronous};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> HeadPositionStream::prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/)
{
    if (inputs.size() != 1 || inputs.front().channels != m_ring.rows()) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("head positions need one input of {} channels", m_ring.rows()));
    }
    if (!m_settings.asynchronous) {
        return std::vector<SignalInfo>{};
    }
    FitThread& worker = *m_fitThread;
    if (!wait_for_fits(std::chrono::seconds(10))) {
        return engine_error(EngineErrorCode::Failed, "the fit thread of the head position is still fitting");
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
                        if (std::optional<HPIFit> fit = fit_window(worker.window)) {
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
    if (inputs.size() != 1 || inputs.front().channels() != m_ring.rows()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    if (!m_settings.asynchronous) {
        return add_block(inputs.front());
    }
    if (!m_fitThread->started.load(std::memory_order_acquire)) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (add_samples(inputs.front())) {
        post_fit();
    }
    return {};
}

//=============================================================================================================

void HeadPositionStream::post_fit() noexcept MNE_NONBLOCKING
{
    FitThread& worker = *m_fitThread;
    if (worker.mailbox.load(std::memory_order_acquire) != FitThread::kIdle) {
        // The fit thread is busy: try again with the next block, and count the wait once
        if (!m_waiting) {
            m_waiting = true;
            worker.skipped.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    }
    m_waiting = false;
    m_sinceFit = 0;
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
BlockResult HeadPositionStream::add_block(const BlockView& block) noexcept MNE_NONBLOCKING
{
    // Known to allocate (Settings::asynchronous false, NodeSpec::allocation_free false): a due fit projects the
    // window and runs the iterative coil dipole fit of HPIFit, whose solver allocates its matrices on every
    // iteration. The ring itself allocates nothing.
    const RealtimeExemption exemption;
    try {
        static_cast<void>(update(block.data()));
    } catch (const std::exception&) {
        return std::unexpected(EngineErrorCode::Failed);
    }
    return {};
}
MNE_NONBLOCKING_UNCHECKED_END
