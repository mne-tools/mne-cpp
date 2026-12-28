//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     source_estimate_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Definition of the SourceEstimateStream Class.
 *
 * With the whitener W, the scaled source prior R = s·R₀ and the whitened weighted gain G̃ = W·G·R^½ = U·S·Vᵀ,
 * the batch kernel R^½·V·S(S² + λ²)⁻¹·Uᵀ·W·P equals s·R₀·Gᵀ·Wᵀ·C⁻¹·W·P with C = s·W·(G·R₀·Gᵀ)·Wᵀ + λ²·I, so
 * only C, channels by channels, has to be decomposed per covariance. The row norms of R^½·V·f(S)·Uᵀ that
 * normalize dSPM and sLORETA are those of s·R₀·Gᵀ·Wᵀ·E·f(D) with C = E·D·Eᵀ.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_estimate_stream.h"

#include "covariance_stream.h"
#include "evoked_stream.h"
#include "forward_stream.h"
#include <mne/base/log.h>
#include <mne/base/realtime.h>
#include <mne/core/channel_name.h>
#include <mne/core/evoked_set.h>
#include <mne/core/projection.h>
#include <mne/core/constants.h>
#include <mne/dsp/eeg_reference.h>
#include <mne/fwd/forward.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/math/linalg.h>
#include <mne/math/linalg_kernels.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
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

constexpr std::array<std::pair<const char*, InverseMethod>, 3> kMethods{{{"MNE", InverseMethod::MNE}, {"dSPM", InverseMethod::dSPM}, {"sLORETA", InverseMethod::sLORETA}}};

std::string method_name(InverseMethod method)
{
    const auto it = std::ranges::find(kMethods, method, &std::pair<const char*, InverseMethod>::second);
    return it == kMethods.end() ? std::string("dSPM") : std::string(it->first);
}

constexpr const char* kEegReference = "an EEG source estimate needs the EEG average reference projector, as MNE-Python's apply_inverse(): switch on "
                                      "'EEG average reference' of the noise reduction before it (noise_reduction_stream eeg_reference), or estimate from "
                                      "the MEG channels only (channel_types meg)";

/** The value of an integer field of a result summary, 0 if there is none. */
std::int64_t summary_value(const Node& node, std::string_view result, const char* field)
{
    const auto summary = node.result_summary(result);
    return summary ? (*summary)[field].to_integer() : 0;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** @brief Everything that depends on the channel set and the priors only; shared by the operators built from it. */
struct SourceEstimateStream::Leads
{
    std::uint64_t revision = 0;      /**< Forward solution and input row layout used for this gain. */
    StringList names;                /**< Channels of the operator. */
    std::vector<int> picks;          /**< Their rows in the data. */
    Eigen::MatrixXd gain;            /**< Gain G of these channels, channels by source components. */
    Eigen::VectorXd sourcePrior;     /**< Depth times orientation prior R₀ of each source component. */
    Eigen::MatrixXd gainCov;         /**< G·R₀·Gᵀ. */
    mne::Matrix<double> outputLeads; /**< R₀·Gᵀ of the estimated components, components by channels. */
};

/** @brief Everything that depends on the channel set and the noise covariance; immutable once built. */
struct SourceEstimateStream::Operator
{
    std::shared_ptr<const Leads> leads; /**< The channel set and the lead fields, shared with operators of other covariances. */
    Covariance noiseCov;                /**< Prepared noise covariance. */
    double scale = 0.0;                 /**< Scale s of the source prior. */
    Eigen::MatrixXd kernel;             /**< Channels by channels part of the factored kernel. */
    Eigen::VectorXd noiseNorm;          /**< Inverse noise normalization of each source; empty for MNE. */
    bool magnitude = false;             /**< Magnitude of free-orientation sources instead of a component. */
    InverseMethod method = InverseMethod::dSPM;
    float lambda2 = 0.0f;
    float loose = 0.0f;
    float depth = 0.0f;

    /** @return Rows of an estimate: one per source. */
    [[nodiscard]] Index sources() const
    {
        const auto components = static_cast<Index>(leads->outputLeads.extent(0));
        return magnitude ? components / 3 : components;
    }
};

/** @brief What the control side and the side thread share, behind one lock. */
struct SourceEstimateStream::Shared
{
    static constexpr std::chrono::milliseconds kPoll{2};

    mutable std::mutex lock;
    Forward forward;                                /**< Selected channels, surface-oriented for a loose constraint. */
    std::shared_ptr<const Operator> live;           /**< The operator process() applies (or applied last before taking next). */
    std::shared_ptr<const Operator> next;           /**< Handed to process(), not yet taken. */
    std::atomic<const Operator*> incoming{nullptr}; /**< next, for process() to take. */
    std::optional<Covariance> covariance;           /**< The newest noise covariance. */
    bool rebuild = false;                           /**< A setting, the covariance or the forward solution changed. */
    std::shared_ptr<CovarianceStream> covarianceSource;
    std::shared_ptr<ForwardStream> forwardSource;
    std::shared_ptr<EvokedStream> evokedSource;
    std::int64_t covarianceVersion = 0;
    std::uint64_t forwardVersion = 0;
    std::uint64_t leadRevision = 0;
    std::int64_t evokedVersion = 0;
    Eigen::MatrixXd lastEvoked;                              /**< The newest average of event_code. */
    int lastNave = 1;                                        /**< Its number of averages. */
    int lastFirst = 0;                                       /**< Its first sample after the stimulus (Evoked::first). */
    std::uint64_t lastSample = 0;                            /**< The sample of its publication. */
    bool republish = false;                                  /**< The average, the operator or the time point changed. */
    std::unique_ptr<LatestValue<Published>> evokedPublished; /**< "evoked_estimate"; written by the side thread. */
    std::thread thread;
    std::atomic<bool> stop{false};
};

//=============================================================================================================

SourceEstimateStream::SourceEstimateStream(const Info& info, Forward forward)
: SourceEstimateStream(info, std::move(forward), Settings{})
{
}

//=============================================================================================================

SourceEstimateStream::SourceEstimateStream(const Info& info, Forward forward, Settings settings)
: m_info(info)
, m_settings(std::move(settings))
, m_regularization{m_settings.lambda2, m_settings.loose, m_settings.depth}
, m_shared(std::make_unique<Shared>())
{
    // The forward solution as given; channel_types picks from it only when it is changed
    m_given = std::make_shared<const Forward>(std::move(forward));
    adopt_forward(false);
}

//=============================================================================================================

SourceEstimateStream::SourceEstimateStream(Settings settings)
: m_infoFromInput(true)
, m_settings(std::move(settings))
, m_regularization{m_settings.lambda2, m_settings.loose, m_settings.depth}
, m_shared(std::make_unique<Shared>())
{
}

//=============================================================================================================

SourceEstimateStream::~SourceEstimateStream()
{
    m_shared->stop.store(true, std::memory_order_release);
    if (m_shared->thread.joinable()) {
        m_shared->thread.join();
    }
}

//=============================================================================================================

void SourceEstimateStream::adopt_forward(bool pick)
{
    const std::string& types = m_settings.channel_types;
    auto& forward = m_shared->forward;
    forward = !pick || types == "meeg" ? *m_given : m_given->pick_types(types == "meg", types == "eeg");
    m_fixed = forward.isFixedOrient();
    // Loose constraints are relative to the cortical normal, as in InverseOperator::make_inverse_operator
    if (!m_fixed && m_settings.loose < 1.0f) {
        forward.convert_to_surf_ori();
    }
    m_orient.resize(0);
    if (!m_fixed) {
        m_orient = forward.compute_orient_prior(m_settings.loose).data.col(0);
    }
    // A head-position update can change the gain without changing any channel or source index.
    ++m_shared->leadRevision;
    // The source spaces stay with m_given; the operators need the gain and the orientation prior only
    forward.src = SourceSpaces();
}

//=============================================================================================================

void SourceEstimateStream::set_forward(std::shared_ptr<const Forward> forward)
{
    const std::scoped_lock lock(m_shared->lock);
    m_given = std::move(forward);
    adopt_forward(true);
    m_shared->rebuild = true;
}

//=============================================================================================================

void SourceEstimateStream::set_covariance(const Covariance& noiseCov)
{
    const std::scoped_lock lock(m_shared->lock);
    m_shared->covariance = noiseCov;
    m_shared->rebuild = true;
}

//=============================================================================================================

bool SourceEstimateStream::update(const Covariance& noiseCov)
{
    if (m_maxSamples > 0) {
        // Running: the side thread builds it and hands it to process()
        set_covariance(noiseCov);
        return true;
    }
    std::shared_ptr<const Operator> built;
    {
        const std::scoped_lock lock(m_shared->lock);
        built = build(noiseCov, m_shared->live.get());
        if (!built) {
            return false;
        }
        m_shared->covariance = noiseCov;
    }
    install(std::move(built));
    return true;
}

//=============================================================================================================

std::shared_ptr<const SourceEstimateStream::Operator> SourceEstimateStream::build(const Covariance& noiseCov, const Operator* previous) const
{
    const InverseMethod method = m_settings.method;
    if (method != InverseMethod::MNE && method != InverseMethod::dSPM && method != InverseMethod::sLORETA) {
        Log::warning("[SourceEstimateStream::update] Only MNE, dSPM and sLORETA are supported.");
        return nullptr;
    }
    const auto& forward = m_shared->forward;
    if (forward.nsource <= 0 || m_info.chs.empty()) {
        Log::warning("[SourceEstimateStream::update] An operator needs the measurement info and a forward solution.");
        return nullptr;
    }

    // The channels Forward::prepare_forward selects
    StringList names;
    for (const ChannelInfo& ch : m_info.chs) {
        if (!has_channel(m_info.bads, ch.ch_name) && !has_channel(noiseCov.bads, ch.ch_name) && has_channel(noiseCov.names, ch.ch_name) && has_channel(forward.info.ch_names, ch.ch_name)) {
            names.push_back(ch.ch_name);
        }
    }
    if (names.empty()) {
        Log::warning("[SourceEstimateStream::update] No channel is in the measurement info, the covariance and the forward solution.");
        return nullptr;
    }
    if (const std::string refused = refusal(); !refused.empty()) {
        Log::warning("[SourceEstimateStream::update] No operator: {}.", refused);
        return nullptr;
    }
    auto op = std::make_shared<Operator>();
    op->method = method;
    op->lambda2 = m_settings.lambda2;
    op->loose = m_settings.loose;
    op->depth = m_settings.depth;
    op->magnitude = !m_fixed && !m_settings.pick_normal;

    // Covariance-only updates can reuse the lead fields and channel picks.
    if (previous && previous->leads->revision == m_shared->leadRevision && previous->leads->names == names &&
        previous->loose == op->loose && previous->depth == op->depth && previous->magnitude == op->magnitude) {
        op->leads = previous->leads;
    } else {
        auto leads = std::make_shared<Leads>();
        leads->revision = m_shared->leadRevision;
        leads->names = names;
        const auto n = std::ssize(names);
        leads->picks.resize(static_cast<std::size_t>(n));
        VectorXi infoIdx(n);
        std::vector<int> fwdIdx(static_cast<std::size_t>(n));
        for (Index i = 0; i < n; ++i) {
            const std::string& name = names[static_cast<std::size_t>(i)];
            leads->picks[static_cast<std::size_t>(i)] = infoIdx[i] = channel_index(m_info.ch_names, name);
            fwdIdx[static_cast<std::size_t>(i)] = channel_index(forward.info.ch_names, name);
        }
        leads->gain = forward.sol.data(fwdIdx, placeholders::all);
        if (m_settings.depth > 0) {
            leads->sourcePrior = Forward::compute_depth_prior(leads->gain, m_info.pick_info(infoIdx.transpose()), m_fixed, m_settings.depth, 10.0, MatrixXd(), true).data.col(0);
        } else {
            leads->sourcePrior = VectorXd::Ones(leads->gain.cols());
        }
        if (!m_fixed) {
            leads->sourcePrior = leads->sourcePrior.cwiseProduct(m_orient);
        }
        const MatrixXd weighted = leads->gain * leads->sourcePrior.cwiseSqrt().asDiagonal();
        leads->gainCov = MatrixXd::Zero(n, n);
        leads->gainCov.selfadjointView<Lower>().rankUpdate(weighted);
        leads->gainCov = leads->gainCov.selfadjointView<Lower>();
        // Only the normal component of each free-orientation source if that is all that is estimated
        const Index step = !m_fixed && m_settings.pick_normal ? 3 : 1;
        const Index components = leads->gain.cols() / step;
        leads->outputLeads = mne::Matrix<double>(static_cast<std::size_t>(components), names.size());
        for (Index channel = 0; channel < n; ++channel) {
            for (Index k = 0; k < components; ++k) {
                const Index component = k * step + step - 1;
                leads->outputLeads[k, channel] = leads->gain(channel, component) * leads->sourcePrior[component];
            }
        }
        op->leads = std::move(leads);
    }

    Covariance cov = noiseCov.prepare_noise_cov(m_info, op->leads->names);
    VectorXd scale = VectorXd::Zero(cov.eig.size());
    int rank = 0;
    for (Index i = 0; i < scale.size(); ++i) {
        if (cov.eig[i] > 0) {
            scale[i] = 1.0 / std::sqrt(cov.eig[i]);
            ++rank;
        }
    }
    if (rank == 0) {
        Log::warning("[SourceEstimateStream::update] The noise covariance has no positive eigenvalue.");
        return nullptr;
    }
    // Rows of eigvec are the eigenvectors
    const MatrixXd whitener = scale.asDiagonal() * cov.eigvec;
    MatrixXd proj;
    Projection::make_projector(m_info.projs, cov.names, proj);
    if (proj.rows() != whitener.cols()) {
        proj = MatrixXd::Identity(whitener.cols(), whitener.cols());
    }

    // Source prior scaled so that the trace of the whitened G·R·Gᵀ is the rank
    const MatrixXd whitenedGainCov = whitener * op->leads->gainCov * whitener.transpose();
    const double s = rank / whitenedGainCov.trace();
    MatrixXd c = s * whitenedGainCov;
    c.diagonal().array() += m_settings.lambda2;
    const SelfAdjointEigenSolver<MatrixXd> eig(c);
    const MatrixXd& e = eig.eigenvectors();
    const VectorXd& d = eig.eigenvalues();

    const MatrixXd ew = e.transpose() * whitener;
    op->kernel = s * ew.transpose() * d.cwiseInverse().asDiagonal() * ew * proj;

    if (method != InverseMethod::MNE) {
        const VectorXd f = method == InverseMethod::dSPM ? VectorXd(d.cwiseInverse()) : VectorXd(d.cwiseSqrt().cwiseInverse() / std::sqrt(m_settings.lambda2));
        VectorXd norms = ((f.asDiagonal() * ew) * op->leads->gain).colwise().norm().transpose();
        norms = s * norms.cwiseProduct(op->leads->sourcePrior);
        if (!m_fixed) {
            const auto squared = Linalg::combine_xyz({norms.data(), static_cast<std::size_t>(norms.size())});
            norms = Map<const VectorXd>(squared.data_handle(), static_cast<Index>(squared.size())).cwiseSqrt();
        }
        op->noiseNorm = norms.cwiseInverse();
    }
    op->scale = s;
    op->noiseCov = std::move(cov);
    return op;
}

//=============================================================================================================

std::string SourceEstimateStream::missing_eeg_reference() const
{
    // The good channels of the measurement info the forward solution has, as MNE-Python checks the info of the operator
    std::vector<int> rows;
    for (int row = 0; row < std::ssize(m_info.chs); ++row) {
        const std::string& name = m_info.chs[static_cast<std::size_t>(row)].ch_name;
        if (!has_channel(m_info.bads, name) && has_channel(m_shared->forward.info.ch_names, name)) {
            rows.push_back(row);
        }
    }
    if (rows.empty()) {
        return {};
    }
    const Info picked = m_info.pick_info(Map<const RowVectorXi>(rows.data(), std::ssize(rows)));
    return needs_eeg_average_ref_proj(picked) ? std::string(kEegReference) : std::string();
}

//=============================================================================================================

std::string SourceEstimateStream::unfit_orientation() const
{
    if (!m_given) {
        return {};
    }
    for (std::int32_t h = 0; h < m_given->src.size(); ++h) {
        if (m_given->src[h].type == FIFFV_MNE_SPACE_VOLUME && !m_fixed && (m_settings.loose < 1.0f || m_settings.pick_normal)) {
            return "a volume source space has no cortical normal: set loose 1 (free orientations) and pick_normal off, as MNE-Python's "
                   "make_inverse_operator() requires for a volume";
        }
    }
    return {};
}

//=============================================================================================================

std::string SourceEstimateStream::refusal() const
{
    std::string missing = missing_eeg_reference();
    return missing.empty() ? unfit_orientation() : missing;
}

//=============================================================================================================

void SourceEstimateStream::publish_average(const Operator& op)
{
    Shared& shared = *m_shared;
    const MatrixXd& data = shared.lastEvoked;
    Workspace workspace;
    allocate_workspace(op, workspace, data.cols());
    MatrixXd sources(op.sources(), data.cols());
    estimate(op, data, shared.lastNave, workspace, sources);
    // The time after the stimulus as MNE-Python's stc.time_as_index(): the nearest sample of the epoch
    const double sfreq = m_info.sfreq;
    const Index column = std::clamp<Index>(std::lround(m_settings.time_point * sfreq) - shared.lastFirst, 0, sources.cols() - 1);
    Published& back = shared.evokedPublished->back();
    back.values = sources.col(column);
    back.values.cwiseAbs().maxCoeff(&back.source);
    back.course = sources.row(back.source).transpose();
    back.largest = sources.cwiseAbs().colwise().maxCoeff().transpose();
    back.time = static_cast<double>(column + shared.lastFirst) / sfreq;
    back.tmin = static_cast<double>(shared.lastFirst) / sfreq;
    back.sfreq = sfreq;
    back.sample = shared.lastSample;
    back.nave = shared.lastNave;
    shared.evokedPublished->publish(back.sample);
}

//=============================================================================================================

void SourceEstimateStream::install(std::shared_ptr<const Operator> op)
{
    // Not running: process() starts with it after prepare()
    const std::scoped_lock lock(m_shared->lock);
    m_shared->live = std::move(op);
    m_operator = m_shared->live.get();
}

//=============================================================================================================

bool SourceEstimateStream::ready() const
{
    const std::scoped_lock lock(m_shared->lock);
    return m_shared->live != nullptr || m_shared->next != nullptr;
}

//=============================================================================================================

MatrixXd SourceEstimateStream::apply(const MatrixXd& data, int nave) const
{
    std::shared_ptr<const Operator> op;
    {
        const std::scoped_lock lock(m_shared->lock);
        op = m_shared->next ? m_shared->next : m_shared->live;
    }
    if (!op || data.rows() != std::ssize(m_info.chs)) {
        return {};
    }
    Workspace workspace;
    allocate_workspace(*op, workspace, data.cols());
    MatrixXd sources(op->sources(), data.cols());
    estimate(*op, data, nave, workspace, sources);
    return sources;
}

//=============================================================================================================

Index SourceEstimateStream::source_count() const
{
    // One row per source: the normal component or the magnitude of a free-orientation source
    return m_shared->forward.nsource;
}

//=============================================================================================================

void SourceEstimateStream::allocate_workspace(const Operator& op, Workspace& workspace, Index samples)
{
    workspace.picked.resize(std::ssize(op.leads->picks), samples);
    workspace.whitened.resize(op.kernel.rows(), 1);
    workspace.components.resize(op.magnitude ? static_cast<Index>(op.leads->outputLeads.extent(0)) : 0, 1);
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void SourceEstimateStream::estimate(const Operator& op, const Ref<const MatrixXd>& data, int nave, Workspace& workspace, Ref<MatrixXd> sources) noexcept MNE_NONBLOCKING
{
    // The workspace may be larger than the operator: its top rows are used
    const Index samples = data.cols();
    auto picked = workspace.picked.topLeftCorner(std::ssize(op.leads->picks), samples);
    for (Index row = 0; row < picked.rows(); ++row) {
        picked.row(row) = data.row(op.leads->picks[static_cast<std::size_t>(row)]);
    }
    // Only individual columns are contiguous when the workspace has spare rows or the output is strided.
    static_assert(!MatrixXd::IsRowMajor);
    const MatrixView<const double> kernel(op.kernel.data(), op.kernel.rows(), op.kernel.cols());
    const auto leads = op.leads->outputLeads.view();
    const VectorView<double> whitened(workspace.whitened.data(), kernel.extent(0));
    const bool normalized = op.noiseNorm.size() > 0;
    // Averaging divides the noise variance by nave
    const double scale = std::sqrt(static_cast<double>(nave));
    for (Index t = 0; t < samples; ++t) {
        const VectorView<const double> sample(picked.col(t).data(), op.leads->picks.size());
        double* out = sources.col(t).data();
        const VectorView<double> components(op.magnitude ? workspace.components.data() : out, leads.extent(0));
        if (!linalg::matrix_vector_product(kernel, sample, whitened) || !linalg::matrix_vector_product(leads, whitened, components)) {
            sources.setZero();
            return;
        }
        if (op.magnitude) {
            const double* xyz = components.data();
            for (Index source = 0; source < sources.rows(); ++source, xyz += 3) {
                const double magnitude = std::sqrt(xyz[0] * xyz[0] + xyz[1] * xyz[1] + xyz[2] * xyz[2]);
                out[source] = normalized ? magnitude * (scale * op.noiseNorm[source]) : magnitude;
            }
        } else if (normalized) {
            sources.col(t).array() *= scale * op.noiseNorm.array();
        }
    }
}

//=============================================================================================================

void SourceEstimateStream::estimate_block(const BlockView& block, const BlockWriteView& sources) noexcept MNE_NONBLOCKING
{
    auto estimates = sources.data();
    const Index samples = block.samples();
    const std::uint64_t first = m_received;
    m_received += static_cast<std::uint64_t>(samples);
    if (m_operator == nullptr || m_operator->sources() != estimates.rows()) {
        estimates.setZero();
        return;
    }
    // Every sample into the output if anything reads it; else only the sample published below
    const bool written = m_outputRead.load(std::memory_order_relaxed);
    if (written) {
        estimate(*m_operator, block.data(), 1, m_workspace, estimates);
    }
    // The EOG check of 2.x: a block whose EOG exceeds the limit is estimated but not published
    if (m_rejectEog > 0.0) {
        const auto data = block.data();
        for (const Index row : m_eogRows) {
            if (std::fabs(data.row(row).maxCoeff() - data.row(row).minCoeff()) > m_rejectEog) {
                m_rejected.fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }
    }
    const Index column = std::clamp<Index>(std::lround(m_timePoint * block.sfreq()), 0, samples - 1);
    Published& back = m_published->back();
    if (written) {
        back.values = estimates.col(column);
    } else {
        estimate(*m_operator, block.data().middleCols(column, 1), 1, m_workspace, Map<MatrixXd>(back.values.data(), back.values.size(), 1));
    }
    back.values.cwiseAbs().maxCoeff(&back.source);
    back.sample = first + static_cast<std::uint64_t>(column);
    back.nave = 1;
    back.time = static_cast<double>(back.sample) / block.sfreq();
    back.sfreq = block.sfreq();
    m_published->publish(back.sample);
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void SourceEstimateStream::set_outputs_read(const std::vector<bool>& read) noexcept
{
    m_outputRead.store(read.empty() || read.front(), std::memory_order_relaxed);
}

//=============================================================================================================

const Covariance& SourceEstimateStream::noise_covariance() const
{
    static const Covariance empty;
    const std::scoped_lock lock(m_shared->lock);
    const Operator* op = m_shared->next ? m_shared->next.get() : m_shared->live.get();
    return op ? op->noiseCov : empty;
}

//=============================================================================================================

const MatrixXd& SourceEstimateStream::gain() const
{
    static const MatrixXd empty;
    const std::scoped_lock lock(m_shared->lock);
    const Operator* op = m_shared->next ? m_shared->next.get() : m_shared->live.get();
    return op ? op->leads->gain : empty;
}

//=============================================================================================================

VectorXd SourceEstimateStream::source_covariance() const
{
    const std::scoped_lock lock(m_shared->lock);
    const Operator* op = m_shared->next ? m_shared->next.get() : m_shared->live.get();
    return op ? VectorXd(op->scale * op->leads->sourcePrior) : VectorXd();
}

//=============================================================================================================

void SourceEstimateStream::reset() noexcept
{
    m_received = 0;
}

//=============================================================================================================

NodeSpec SourceEstimateStream::spec() const
{
    return {.type = "source_estimate_stream", .inputs = {"in"}, .outputs = {"out"}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> SourceEstimateStream::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a source estimate has one input, not {}", inputs.size()));
    }
    Shared& shared = *m_shared;
    std::shared_ptr<ForwardStream> forwardSource;
    {
        const std::scoped_lock lock(shared.lock);
        if (m_info.chs.empty() || m_infoFromInput) {
            if (!inputs.front().info) {
                return engine_error(EngineErrorCode::ShapeMismatch, "a source estimate needs the measurement info of its input");
            }
            if (inputs.front().channels != std::ssize(inputs.front().info->chs)) {
                return engine_error(EngineErrorCode::ShapeMismatch, "the input channel count must match its measurement info");
            }
            // Taken again at every prepare(): a node before it may have changed it, e.g. added a projector
            m_info = *inputs.front().info;
            ++shared.leadRevision;
            shared.rebuild = true;
        } else if (inputs.front().info && inputs.front().info->ch_names != m_info.ch_names) {
            return engine_error(EngineErrorCode::ShapeMismatch, "the input channel order must match the source estimate's measurement info");
        }
        forwardSource = shared.forwardSource;
    }
    if (inputs.front().channels != std::ssize(m_info.chs)) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a source estimate needs one input of {} channels", m_info.chs.size()));
    }
    if (forwardSource && !forwardSource->forward()) {
        // The observed forward solution of the same measurement, computed now if its node was not prepared yet
        if (auto computed = forwardSource->compute(inputs.front().info); !computed) {
            return std::unexpected(computed.error());
        }
    }
    const std::scoped_lock lock(shared.lock);
    if (forwardSource && forwardSource == shared.forwardSource) {
        ForwardStream::Published published;
        if (const std::uint64_t version = forwardSource->latest(published); version != 0 && published.forward) {
            if (version != shared.forwardVersion || published.forward != m_given) {
                m_given = published.forward;
                adopt_forward(true);
                shared.rebuild = true;
            }
            shared.forwardVersion = version;
        }
    }
    if (m_shared->forward.nsource <= 0) {
        return engine_error(EngineErrorCode::NotReady, "a source estimate needs a forward solution");
    }
    if (const std::string refused = refusal(); !refused.empty()) {
        return engine_error(EngineErrorCode::InvalidParameter, refused);
    }
    if (shared.covarianceSource) {
        // A publisher can restart its version counter on prepare. Consume its snapshot and invalidate the
        // fitted whitening together: the side thread will not revisit a version recorded here.
        Covariance cov;
        if (const std::uint64_t version = shared.covarianceSource->latest(cov); version != 0) {
            shared.covariance = std::move(cov);
            shared.covarianceVersion = static_cast<std::int64_t>(version);
            shared.rebuild = true;
        }
    }
    // An operator for the newest forward solution and covariance, the side thread's from now on
    std::shared_ptr<const Operator> op = shared.next ? shared.next : shared.live;
    if (shared.covariance && (!op || shared.rebuild || op->sources() != source_count())) {
        op = build(*shared.covariance, op.get());
    }
    shared.rebuild = false;
    shared.next.reset();
    shared.incoming.store(nullptr, std::memory_order_release);
    shared.live = op;
    m_operator = op.get();

    // The largest operator: every channel, every component
    m_outputRows = source_count();
    m_maxSamples = std::max<Index>(1, max_samples);
    m_workspace.picked.resize(std::ssize(m_info.chs), m_maxSamples);
    m_workspace.whitened.resize(std::ssize(m_info.chs), 1);
    m_workspace.components.resize(m_fixed ? 0 : m_shared->forward.sol.data.cols(), 1);
    m_timePoint = m_settings.time_point;
    m_rejectEog = m_settings.reject_eog;
    m_eogRows.clear();
    for (Index row = 0; row < std::ssize(m_info.chs); ++row) {
        const ChannelInfo& ch = m_info.chs[static_cast<std::size_t>(row)];
        if (ch.kind == FIFFV_EOG_CH && !has_channel(m_info.bads, ch.ch_name)) {
            m_eogRows.push_back(row);
        }
    }
    m_received = 0;
    const Published initial{.values = VectorXd::Zero(source_count()), .sample = 0, .nave = 1, .time = 0.0, .source = 0, .tmin = 0.0, .sfreq = m_info.sfreq, .course = {}, .largest = {}};
    m_published = std::make_unique<LatestValue<Published>>(initial);
    if (!shared.evokedPublished) {
        shared.evokedPublished = std::make_unique<LatestValue<Published>>(initial);
    }
    if (!shared.thread.joinable()) {
        shared.thread = std::thread([this] { run(); });
    }
    return std::vector<SignalInfo>{{.channels = source_count(), .sfreq = inputs.front().sfreq, .info = nullptr, .geometry = {}}};
}

//=============================================================================================================

BlockResult SourceEstimateStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING
{
    if (m_maxSamples == 0) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || outputs.size() != 1 || inputs.front().channels() != std::ssize(m_info.chs)) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    if (outputs.front().channels() != m_outputRows || outputs.front().samples() != inputs.front().samples() || inputs.front().samples() > m_maxSamples) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    // A new operator from the side thread, which keeps it alive and releases the old one once it sees it taken
    if (const Operator* next = m_shared->incoming.exchange(nullptr, std::memory_order_acq_rel)) {
        m_operator = next;
    }
    estimate_block(inputs.front(), outputs.front());
    return {};
}

//=============================================================================================================

void SourceEstimateStream::run()
{
    Shared& shared = *m_shared;
    while (!shared.stop.load(std::memory_order_acquire)) {
        {
            const std::scoped_lock lock(shared.lock);
            try {
                // The handed operator: taken by process(), it becomes the live one and the previous one is released
                // here; not taken yet, it is withdrawn before a newer one is handed (only one of the two exchanges
                // finds it)
                if (shared.next && (shared.rebuild || shared.incoming.load(std::memory_order_acquire) == nullptr)) {
                    if (shared.incoming.exchange(nullptr, std::memory_order_acq_rel) == nullptr) {
                        shared.live = std::move(shared.next);
                    }
                    shared.next.reset();
                }
                if (shared.forwardSource) {
                    ForwardStream::Published published;
                    if (const std::uint64_t version = shared.forwardSource->latest(published); version != shared.forwardVersion && published.forward) {
                        shared.forwardVersion = version;
                        if (published.forward->nsource == m_outputRows) {
                            m_given = published.forward;
                            adopt_forward(true);
                            shared.rebuild = true;
                        } else {
                            Log::warning("[SourceEstimateStream] A forward solution of {} sources does not fit the {} of the output; restart the node.", published.forward->nsource, m_outputRows);
                        }
                    }
                }
                if (shared.covarianceSource) {
                    if (const std::int64_t version = summary_value(*shared.covarianceSource, "covariance", "version"); version != shared.covarianceVersion) {
                        Covariance cov;
                        shared.covarianceVersion = static_cast<std::int64_t>(shared.covarianceSource->latest(cov));
                        shared.covariance = std::move(cov);
                        shared.rebuild = true;
                    }
                }
                if (shared.rebuild && shared.covariance && !shared.next) {
                    shared.rebuild = false;
                    if (auto op = build(*shared.covariance, shared.live.get())) {
                        shared.incoming.store(op.get(), std::memory_order_release);
                        shared.next = std::move(op);
                        // The newest average with the new operator
                        shared.republish = true;
                    }
                }
                if (shared.evokedSource) {
                    if (const std::int64_t version = summary_value(*shared.evokedSource, "evoked", "version"); version != shared.evokedVersion) {
                        shared.evokedVersion = version;
                        EvokedSet averages;
                        shared.evokedSource->latest(averages);
                        const std::string code = std::to_string(m_settings.event_code);
                        const auto evoked = std::ranges::find(averages.evoked, code, &Evoked::comment);
                        if (evoked != averages.evoked.end() && evoked->data != shared.lastEvoked && evoked->data.rows() == std::ssize(m_info.chs)) {
                            shared.lastEvoked = evoked->data;
                            shared.lastNave = evoked->nave;
                            shared.lastFirst = evoked->first;
                            shared.lastSample = static_cast<std::uint64_t>(summary_value(*shared.evokedSource, "evoked", "sample"));
                            shared.republish = true;
                        }
                    }
                }
                const std::shared_ptr<const Operator> op = shared.next ? shared.next : shared.live;
                if (shared.republish && op && shared.lastEvoked.cols() > 0) {
                    shared.republish = false;
                    publish_average(*op);
                }
            } catch (const std::exception& e) {
                Log::warning("[SourceEstimateStream] The operator could not be built: {}", e.what());
            }
        }
        std::this_thread::sleep_for(Shared::kPoll);
    }
}

//=============================================================================================================

bool SourceEstimateStream::wait_until_idle(std::chrono::nanoseconds timeout) const
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
        {
            const Shared& shared = *m_shared;
            const std::scoped_lock lock(shared.lock);
            const bool covariance = shared.covarianceSource && summary_value(*shared.covarianceSource, "covariance", "version") != shared.covarianceVersion;
            const bool evoked = shared.evokedSource && summary_value(*shared.evokedSource, "evoked", "version") != shared.evokedVersion;
            ForwardStream::Published published;
            const bool forward = shared.forwardSource && shared.forwardSource->latest(published) != shared.forwardVersion;
            const bool average = shared.republish && (shared.next || shared.live) && shared.lastEvoked.cols() > 0;
            if (!(shared.rebuild && shared.covariance) && !covariance && !evoked && !forward && !average) {
                return true;
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(Shared::kPoll);
    }
}

//=============================================================================================================

EngineExpected<void> SourceEstimateStream::observe(std::string_view data, const std::shared_ptr<Node>& publisher)
{
    Shared& shared = *m_shared;
    const std::scoped_lock lock(shared.lock);
    if (data == "covariance") {
        if (auto covariance = std::dynamic_pointer_cast<CovarianceStream>(publisher)) {
            shared.covarianceSource = std::move(covariance);
            shared.covarianceVersion = 0;
            return {};
        }
    } else if (data == "forward") {
        if (auto forward = std::dynamic_pointer_cast<ForwardStream>(publisher)) {
            shared.forwardSource = std::move(forward);
            shared.forwardVersion = 0;
            return {};
        }
    } else if (data == "evoked") {
        if (auto evoked = std::dynamic_pointer_cast<EvokedStream>(publisher)) {
            shared.evokedSource = std::move(evoked);
            shared.evokedVersion = 0;
            return {};
        }
    }
    return engine_error(EngineErrorCode::InvalidParameter,
                        std::format("a source estimate observes the covariance of a covariance_stream, the forward of a forward_stream or the evoked of an evoked_stream, not '{}'", data));
}

//=============================================================================================================

std::vector<NodeParameterInfo> SourceEstimateStream::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(9);
    infos.push_back({.id = "method",
                     .label = "Method",
                     .group = "Inverse",
                     .description = "Minimum-norm method; 2.x showed MNE but computed dSPM.",
                     .type = NodeParameterType::Choice,
                     .options = {"MNE", "dSPM", "sLORETA"},
                     .default_value = std::string("dSPM"),
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "lambda2",
                     .label = "Regularization",
                     .group = "Inverse",
                     .description = "lambda2 = 1 / SNR^2; 1/9 for averages, 1 for single blocks as 2.x used them.",
                     .type = NodeParameterType::Double,
                     .minimum = 0.0,
                     .step = 0.01,
                     .default_value = 1.0 / 9.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "loose",
                     .label = "Loose",
                     .group = "Inverse",
                     .description = "Weight of the tangential source components; 1 for free orientations.",
                     .type = NodeParameterType::Double,
                     .minimum = 0.0,
                     .maximum = 1.0,
                     .step = 0.05,
                     .default_value = 0.2,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "depth",
                     .label = "Depth weighting",
                     .group = "Inverse",
                     .description = "Depth weighting exponent; 0 disables it.",
                     .type = NodeParameterType::Double,
                     .minimum = 0.0,
                     .maximum = 1.0,
                     .step = 0.05,
                     .default_value = 0.8,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "pick_normal",
                     .label = "Normal component",
                     .group = "Inverse",
                     .description = "The component normal to the cortex instead of the magnitude of free-orientation sources.",
                     .type = NodeParameterType::Bool,
                     .default_value = true,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "channel_types",
                     .label = "Channels",
                     .group = "Inverse",
                     .description = "Channels of the forward solution the operator uses.",
                     .type = NodeParameterType::Choice,
                     .options = {"meg", "eeg", "meeg"},
                     .default_value = std::string("meg"),
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "time_point",
                     .label = "Time point",
                     .group = "Publication",
                     .description = "Time of the published estimate: of an average after the stimulus, as MNE-Python's evoked.times (negative in the baseline); of a block after its start.",
                     .type = NodeParameterType::Double,
                     .unit = "s",
                     .minimum = -10.0,
                     .step = 0.001,
                     .default_value = 0.0,
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "reject_eog",
                     .label = "EOG rejection",
                     .group = "Publication",
                     .description = "EOG peak-to-peak above which a block is not published; 0 for none.",
                     .type = NodeParameterType::Double,
                     .unit = "V",
                     .minimum = 0.0,
                     .step = 10e-6,
                     .default_value = 150e-6,
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "event_code",
                     .label = "Event code",
                     .group = "Publication",
                     .description = "Event code whose averages an observed evoked_stream gives.",
                     .type = NodeParameterType::Int,
                     .minimum = 0.0,
                     .maximum = 1e9,
                     .default_value = std::int64_t{1},
                     .apply = ParameterApply::Immediate});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> SourceEstimateStream::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> SourceEstimateStream::parameter(std::string_view id) const
{
    const std::scoped_lock lock(m_shared->lock);
    const Settings& s = m_settings;
    if (id == "method") {
        return NodeParameterValue(method_name(s.method));
    }
    if (id == "lambda2" || id == "loose" || id == "depth") {
        return NodeParameterValue(m_regularization[id == "lambda2" ? 0 : (id == "loose" ? 1 : 2)]);
    }
    if (id == "pick_normal") {
        return NodeParameterValue(s.pick_normal);
    }
    if (id == "channel_types") {
        return NodeParameterValue(s.channel_types);
    }
    if (id == "time_point" || id == "reject_eog") {
        return NodeParameterValue(id == "time_point" ? s.time_point : s.reject_eog);
    }
    if (id == "event_code") {
        return NodeParameterValue(std::int64_t{s.event_code});
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a source estimate has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> SourceEstimateStream::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    const bool running = m_maxSamples > 0;
    if (id == "time_point" || id == "reject_eog") {
        double& setting = id == "time_point" ? m_settings.time_point : m_settings.reject_eog;
        {
            const std::scoped_lock lock(m_shared->lock);
            setting = std::get<double>(value);
            // The newest average at the new time
            m_shared->republish = m_shared->republish || id == "time_point";
        }
        if (!running) {
            return std::unique_ptr<ParameterChange>();
        }
        return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<double>>(id == "time_point" ? m_timePoint : m_rejectEog, setting));
    }
    // The others change the operator, which the side thread builds
    const std::scoped_lock lock(m_shared->lock);
    Settings& s = m_settings;
    if (id == "method") {
        const auto method = std::ranges::find(kMethods, std::get<std::string>(value), [](const auto& entry) { return std::string(entry.first); });
        s.method = method->second;
    } else if (id == "lambda2" || id == "loose" || id == "depth") {
        // The settings in float, as the batch inverse has them; the value as set for the registry
        const std::size_t index = id == "lambda2" ? 0 : (id == "loose" ? 1 : 2);
        const double before = m_regularization[index];
        m_regularization[index] = std::get<double>(value);
        (index == 0 ? s.lambda2 : (index == 1 ? s.loose : s.depth)) = static_cast<float>(m_regularization[index]);
        if (std::string unfit = running && index == 1 ? unfit_orientation() : std::string(); !unfit.empty()) {
            m_regularization[index] = before;
            s.loose = static_cast<float>(before);
            return engine_error(EngineErrorCode::InvalidParameter, std::move(unfit));
        }
        if (index == 1 && m_given) {
            // The orientation prior and the surface orientation follow loose
            adopt_forward(true);
        }
    } else if (id == "pick_normal") {
        s.pick_normal = std::get<bool>(value);
        if (std::string unfit = running ? unfit_orientation() : std::string(); !unfit.empty()) {
            s.pick_normal = !s.pick_normal;
            return engine_error(EngineErrorCode::InvalidParameter, std::move(unfit));
        }
    } else if (id == "channel_types") {
        const std::string before = s.channel_types;
        s.channel_types = std::get<std::string>(value);
        if (m_given) {
            adopt_forward(true);
            if (std::string missing = missing_eeg_reference(); !missing.empty() && !m_info.chs.empty()) {
                s.channel_types = before;
                adopt_forward(true);
                return engine_error(EngineErrorCode::InvalidParameter, std::move(missing));
            }
        }
    } else if (id == "event_code") {
        s.event_code = static_cast<int>(std::get<std::int64_t>(value));
        // The newest average of the new code, at once
        m_shared->evokedVersion = -1;
        m_shared->lastEvoked.resize(0, 0);
        return std::unique_ptr<ParameterChange>();
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a source estimate has no parameter '{}'", id));
    }
    m_shared->rebuild = true;
    if (!running && m_shared->covariance && m_shared->forward.nsource > 0) {
        // Not running: the operator is built at once
        if (auto op = build(*m_shared->covariance, m_shared->live.get())) {
            m_shared->rebuild = false;
            m_shared->live = std::move(op);
            m_operator = m_shared->live.get();
        }
    }
    return std::unique_ptr<ParameterChange>();
}

//=============================================================================================================

std::vector<PublishedResultInfo> SourceEstimateStream::published_results() const
{
    return {{.name = "estimate", .kind = ResultKind::SourceEstimate, .description = "Source estimate at the time point of the newest block that passed the EOG check."},
            {.name = "evoked_estimate", .kind = ResultKind::SourceEstimate, .description = "Source estimate at the time point of the newest average of the event code."}};
}

//=============================================================================================================

EngineExpected<JSONObject> SourceEstimateStream::result_summary(std::string_view name) const
{
    if (name != "estimate" && name != "evoked_estimate") {
        return engine_error(EngineErrorCode::UnknownData, std::format("a source estimate publishes no result '{}'", name));
    }
    JSONObject summary{{"name", std::string(name)}, {"kind", std::string(to_string(ResultKind::SourceEstimate))}, {"version", 0}, {"sample", 0}};
    const LatestValue<Published>* slot = nullptr;
    {
        const std::scoped_lock lock(m_shared->lock);
        summary.insert("method", method_name(m_settings.method));
        slot = name == "estimate" ? m_published.get() : m_shared->evokedPublished.get();
    }
    summary.insert("rejected", static_cast<std::int64_t>(m_rejected.load(std::memory_order_relaxed)));
    if (slot == nullptr) {
        return summary;
    }
    slot->visit([&summary](const Published& published, std::uint64_t version, std::uint64_t sample) {
        summary.insert("version", static_cast<std::int64_t>(version));
        summary.insert("sample", static_cast<std::int64_t>(sample));
        summary.insert("sources", static_cast<std::int64_t>(published.values.size()));
        summary.insert("nave", published.nave);
        Index peak = 0;
        const double largest = published.values.size() > 0 ? published.values.cwiseAbs().maxCoeff(&peak) : 0.0;
        summary.insert("max", largest);
        summary.insert("max_source", static_cast<std::int64_t>(peak));
        summary.insert("time", published.time);
        if (published.course.size() > 0) {
            summary.insert("tmin", published.tmin);
            summary.insert("samples", static_cast<std::int64_t>(published.course.size()));
        }
    });
    return summary;
}

//=============================================================================================================

std::uint64_t SourceEstimateStream::latest(Published& estimate, std::string_view name) const
{
    const LatestValue<Published>* slot = nullptr;
    {
        const std::scoped_lock lock(m_shared->lock);
        slot = name == "evoked_estimate" ? m_shared->evokedPublished.get() : m_published.get();
    }
    return slot ? slot->read(estimate) : 0;
}

//=============================================================================================================

std::uint64_t SourceEstimateStream::rejected_blocks() const noexcept
{
    return m_rejected.load(std::memory_order_relaxed);
}
