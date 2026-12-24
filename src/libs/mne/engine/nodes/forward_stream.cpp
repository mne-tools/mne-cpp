//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     forward_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <ruben.doerfel@tu-ilmenau.de>;
 *           Johannes Vorwerk <j.vorw01@gmail.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ForwardStream definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "forward_stream.h"

#include "head_position_stream.h"
#include <mne/base/log.h>
#include <mne/core/covariance.h>
#include <mne/core/transform.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/fwd/forward.h>
#include <mne/fwd/compute/forward_solver.h>
#include <mne/fwd/compute/forward_solver_settings.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_info_io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <exception>
#include <filesystem>
#include <format>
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
// DEFINE MEMBER METHODS
//=============================================================================================================

/** @brief Everything the control side and the side thread share, behind one lock. */
struct ForwardStream::State
{
    static constexpr std::chrono::milliseconds kPoll{2};

    mutable std::mutex lock;
    Settings settings;
    std::shared_ptr<const Info> info;                  /**< Measurement info of the sensors. */
    std::unique_ptr<ForwardSolver> solver;             /**< Keeps the BEM, the coils and the source spaces between computations. */
    std::shared_ptr<const Forward> full;               /**< The newest solution, not clustered. */
    std::shared_ptr<const Forward> current;            /**< The newest published solution. */
    Matrix4d head = Matrix4d::Identity();              /**< Device to head transformation of full. */
    std::shared_ptr<HeadPositionStream> source;        /**< The observed head position. */
    std::uint64_t sourceVersion = 0;                   /**< Its publication handled last. */
    std::optional<Matrix4d> pending;                   /**< A head position to handle. */
    bool republish = false;                            /**< Clustering changed: publish again. */
    bool recomputeAll = false;                         /**< The model changed: compute anew. */
    std::uint64_t computations = 0;                    /**< Solutions computed. */
    std::unique_ptr<FreeSurferAnnotationSet> atlas;    /**< The parcellation clustering uses; loaded on first use. */
    std::unique_ptr<LatestValue<Published>> published; /**< The slot of "forward". */
    std::thread thread;                                /**< The side thread, from prepare() on. */
    std::atomic<bool> stop{false};
    std::atomic<bool> busy{false};         /**< The side thread handles a change. */
    std::atomic<std::uint64_t> samples{0}; /**< Samples process() was given. */
};

namespace
{

/** The solver settings of the node's settings, the sensors of @p info (or of the measurement file). */
std::shared_ptr<ForwardSolverSettings> solver_settings(const ForwardStream::Settings& settings, const std::shared_ptr<const Info>& info)
{
    auto solver = std::make_shared<ForwardSolverSettings>();
    solver->bemname = settings.bem;
    solver->srcname = settings.src;
    solver->mriname = settings.mri_head;
    solver->measname = settings.meas;
    solver->transname.clear();
    solver->eeg_model_name = settings.eeg_model;
    solver->include_meg = settings.include_meg;
    solver->include_eeg = settings.include_eeg;
    solver->accurate = settings.accurate;
    solver->mindist = static_cast<float>(settings.mindist / 1000.0);
    if (info) {
        solver->pInfo = std::make_shared<Info>(*info);
    }
    return solver;
}

/** Movement in mm and rotation in degrees from @p from to @p to. */
std::pair<double, double> moved(const Matrix4d& from, const Matrix4d& to)
{
    const mne::Transform reference(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Matrix4f(from.cast<float>()));
    const Matrix4f target = to.cast<float>();
    return {1000.0 * reference.translation_to(target), reference.angle_to(target)};
}

/**
 * A copy of a solution for a new head position. The head position changes the gain and the device-to-head transform
 * only, so the copy shares the source spaces, which hold the complete cortical surfaces, with the solution it is
 * copied from instead of duplicating them.
 */
std::shared_ptr<Forward> copy_sharing_sources(const Forward& forward)
{
    auto copy = std::make_shared<Forward>();
    copy->info = forward.info;
    copy->source_ori = forward.source_ori;
    copy->surf_ori = forward.surf_ori;
    copy->coord_frame = forward.coord_frame;
    copy->nsource = forward.nsource;
    copy->nchan = forward.nchan;
    copy->sol = forward.sol;
    copy->sol_grad = forward.sol_grad;
    copy->mri_head_t = forward.mri_head_t;
    copy->mri_filename = forward.mri_filename;
    copy->mri_id = forward.mri_id;
    copy->source_rr = forward.source_rr;
    copy->source_nn = forward.source_nn;
    for (std::int32_t space = 0; space < forward.src.size(); ++space) {
        copy->src.append(SourceSpaceHemisphere());
        copy->src.at(space) = forward.src.at(space);
    }
    return copy;
}

} // namespace

//=============================================================================================================

ForwardStream::ForwardStream(Settings settings)
: m_state(std::make_unique<State>())
{
    m_state->settings = std::move(settings);
    m_state->published = std::make_unique<LatestValue<Published>>(Published{});
}

//=============================================================================================================

ForwardStream::~ForwardStream()
{
    m_state->stop.store(true, std::memory_order_release);
    if (m_state->thread.joinable()) {
        m_state->thread.join();
    }
}

//=============================================================================================================

EngineExpected<void> ForwardStream::compute(std::shared_ptr<const Info> info)
{
    State& state = *m_state;
    const std::scoped_lock lock(state.lock);
    if (state.full) {
        return {};
    }
    const Settings& settings = state.settings;
    if (!info && settings.meas.empty()) {
        return engine_error(EngineErrorCode::InvalidParameter, "a forward solution needs the measurement info of its input or a meas file");
    }
    for (const auto& [file, what] : {std::pair{settings.bem, "bem"}, std::pair{settings.src, "src"}, std::pair{settings.mri_head, "mri_head"}}) {
        if (std::error_code ec; file.empty() || !std::filesystem::exists(file, ec)) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("the {} file '{}' cannot be read", what, file));
        }
    }
    if (!info) {
        auto read = read_info(settings.meas);
        if (!read) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("the meas file '{}' cannot be read: {}", settings.meas, read.error().what()));
        }
        info = std::make_shared<const Info>(std::move(*read));
    }
    try {
        state.solver = std::make_unique<ForwardSolver>(solver_settings(settings, info));
        std::unique_ptr<Forward> computed = state.solver->calculateFwd();
        if (!computed) {
            state.solver.reset();
            return engine_error(EngineErrorCode::Failed, "the forward solution could not be computed");
        }
        state.info = info;
        state.head = info->dev_head_t.trans.cast<double>();
        state.full = std::shared_ptr<const Forward>(std::move(computed));
    } catch (const std::exception& e) {
        state.solver.reset();
        return engine_error(EngineErrorCode::Failed, std::format("the forward solution could not be computed: {}", e.what()));
    }
    ++state.computations;
    publish(state.full, state.head);
    return {};
}

//=============================================================================================================

void ForwardStream::publish(const std::shared_ptr<const Forward>& full, const Matrix4d& dev_head_t)
{
    State& state = *m_state;
    std::shared_ptr<const Forward> solution = full;
    bool clustered = false;
    if (state.settings.clustering) {
        if (!state.atlas) {
            const std::filesystem::path atlas(state.settings.atlas);
            auto loaded = std::make_unique<FreeSurferAnnotationSet>(atlas / "lh.aparc.a2009s.annot", atlas / "rh.aparc.a2009s.annot");
            if (loaded->size() == 2) {
                state.atlas = std::move(loaded);
            } else {
                Log::warning("[ForwardStream] No parcellation in '{}'; the solution is published without clustering.", state.settings.atlas);
            }
        }
        if (state.atlas) {
            MatrixXd operatorD;
            solution = std::make_shared<const Forward>(full->cluster_forward_solution(*state.atlas, state.settings.cluster_size, operatorD, Covariance(), Info(), "cityblock",
                                                                                      static_cast<std::uint32_t>(state.settings.seed)));
            clustered = operatorD.cols() > 0;
        }
    }
    state.current = solution;
    Published& back = state.published->back();
    back.forward = solution;
    back.dev_head_t = dev_head_t;
    back.clustered = clustered;
    back.computation = state.computations;
    state.published->publish(state.samples.load(std::memory_order_relaxed));
    // The slot filled next would keep an older solution alive until then
    state.published->back().forward.reset();
}

//=============================================================================================================

std::shared_ptr<const Forward> ForwardStream::forward() const
{
    const std::scoped_lock lock(m_state->lock);
    return m_state->current;
}

//=============================================================================================================

void ForwardStream::set_head_position(const Matrix4d& dev_head_t)
{
    const std::scoped_lock lock(m_state->lock);
    m_state->pending = dev_head_t;
}

//=============================================================================================================

void ForwardStream::run()
{
    State& state = *m_state;
    while (!state.stop.load(std::memory_order_acquire)) {
        {
            const std::scoped_lock lock(state.lock);
            state.busy.store(true, std::memory_order_release);
            if (state.source) {
                HeadPositionStream::Published position;
                if (const std::uint64_t version = state.source->latest(position); version != state.sourceVersion) {
                    state.sourceVersion = version;
                    state.pending = position.dev_head_t;
                }
            }
            try {
                if (state.recomputeAll && state.full) {
                    // Another model: a new solver for the current head position
                    state.recomputeAll = false;
                    auto info = std::make_shared<Info>(*state.info);
                    info->dev_head_t = mne::Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Matrix4f(state.head.cast<float>()));
                    state.solver = std::make_unique<ForwardSolver>(solver_settings(state.settings, info));
                    if (std::unique_ptr<Forward> computed = state.solver->calculateFwd()) {
                        state.full = std::shared_ptr<const Forward>(std::move(computed));
                        ++state.computations;
                        publish(state.full, state.head);
                    }
                }
                if (state.pending && state.full && state.solver) {
                    const Matrix4d position = *state.pending;
                    state.pending.reset();
                    const auto [movement, rotation] = moved(state.head, position);
                    if (state.settings.recompute && (movement > state.settings.movement_threshold || rotation > state.settings.rotation_threshold)) {
                        // A new solution; consumers keep the one they hold
                        std::shared_ptr<Forward> next = copy_sharing_sources(*state.full);
                        if (state.solver->updateHeadPos(mne::Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Matrix4f(position.cast<float>())), *next)) {
                            state.full = std::move(next);
                            state.head = position;
                            ++state.computations;
                            state.republish = false;
                            publish(state.full, state.head);
                        }
                    }
                }
                if (state.republish && state.full) {
                    state.republish = false;
                    publish(state.full, state.head);
                }
            } catch (const std::exception& e) {
                Log::warning("[ForwardStream] The forward solution could not be computed: {}", e.what());
            }
            state.busy.store(false, std::memory_order_release);
        }
        std::this_thread::sleep_for(State::kPoll);
    }
}

//=============================================================================================================

bool ForwardStream::wait_until_idle(std::chrono::nanoseconds timeout) const
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
        {
            const std::scoped_lock lock(m_state->lock);
            const State& state = *m_state;
            HeadPositionStream::Published position;
            const bool unseen = state.source && state.source->latest(position) != state.sourceVersion;
            if (!state.pending && !state.republish && !state.recomputeAll && !unseen && (state.thread.joinable() || !state.source)) {
                return true;
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(State::kPoll);
    }
}

//=============================================================================================================

NodeSpec ForwardStream::spec() const
{
    return {.type = "forward_stream", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> ForwardStream::prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a forward solution has one input, not {}", inputs.size()));
    }
    if (auto computed = compute(m_state->settings.meas.empty() ? inputs.front().info : nullptr); !computed) {
        return std::unexpected(computed.error());
    }
    if (!m_state->thread.joinable()) {
        m_state->thread = std::thread([this] { run(); });
    }
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult ForwardStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (!m_state->thread.joinable()) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    m_state->samples.fetch_add(static_cast<std::uint64_t>(inputs.front().samples()), std::memory_order_relaxed);
    return {};
}

//=============================================================================================================

void ForwardStream::reset() noexcept
{
    m_state->samples.store(0, std::memory_order_relaxed);
}

//=============================================================================================================

EngineExpected<void> ForwardStream::observe(std::string_view data, const std::shared_ptr<Node>& publisher)
{
    auto position = std::dynamic_pointer_cast<HeadPositionStream>(publisher);
    if (data != "head_position" || !position) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a forward solution observes the head_position of a head_position_stream, not '{}'", data));
    }
    const std::scoped_lock lock(m_state->lock);
    m_state->source = std::move(position);
    m_state->sourceVersion = 0;
    return {};
}

//=============================================================================================================

std::vector<NodeParameterInfo> ForwardStream::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(10);
    const auto flag = [](const char* id, const char* label, const char* group, const char* description, bool value) {
        return NodeParameterInfo{.id = id, .label = label, .group = group, .description = description, .type = NodeParameterType::Bool, .default_value = value, .apply = ParameterApply::Immediate};
    };
    infos.push_back(flag("recompute", "Recompute", "Head movement", "Compute the solution again when the head moved more than the thresholds.", true));
    infos.push_back({.id = "movement_threshold",
                     .label = "Movement threshold",
                     .group = "Head movement",
                     .description = "Movement since the solution's head position that computes it again.",
                     .type = NodeParameterType::Double,
                     .unit = "mm",
                     .minimum = 0.0,
                     .step = 0.5,
                     .default_value = 3.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "rotation_threshold",
                     .label = "Rotation threshold",
                     .group = "Head movement",
                     .description = "Rotation since the solution's head position that computes it again.",
                     .type = NodeParameterType::Double,
                     .unit = "deg",
                     .minimum = 0.0,
                     .maximum = 180.0,
                     .step = 1.0,
                     .default_value = 5.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back(flag("clustering", "Clustering", "Clustering", "Publish the solution clustered by the cortical parcellation.", false));
    infos.push_back({.id = "cluster_size",
                     .label = "Cluster size",
                     .group = "Clustering",
                     .description = "Most sources per cluster of a region.",
                     .type = NodeParameterType::Int,
                     .minimum = 1.0,
                     .maximum = 100000.0,
                     .step = 10.0,
                     .default_value = std::int64_t{200},
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "seed",
                     .label = "Seed",
                     .group = "Clustering",
                     .description = "Seed of the clustering's k-means; equal seeds give equal clusters.",
                     .type = NodeParameterType::Int,
                     .minimum = 0.0,
                     .maximum = 4294967295.0,
                     .default_value = std::int64_t{0},
                     .apply = ParameterApply::Immediate});
    infos.push_back(flag("include_meg", "MEG", "Model", "Compute the MEG part.", true));
    infos.push_back(flag("include_eeg", "EEG", "Model", "Compute the EEG part.", true));
    infos.push_back(flag("accurate", "Accurate coils", "Model", "Use the accurate coil definitions.", true));
    infos.push_back({.id = "mindist",
                     .label = "Minimum distance",
                     .group = "Model",
                     .description = "Minimum distance of the sources from the inner skull.",
                     .type = NodeParameterType::Double,
                     .unit = "mm",
                     .minimum = 0.0,
                     .step = 0.5,
                     .default_value = 5.0,
                     .apply = ParameterApply::Immediate});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> ForwardStream::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> ForwardStream::parameter(std::string_view id) const
{
    const std::scoped_lock lock(m_state->lock);
    const Settings& s = m_state->settings;
    if (id == "recompute" || id == "clustering" || id == "include_meg" || id == "include_eeg" || id == "accurate") {
        return NodeParameterValue(id == "recompute" ? s.recompute : (id == "clustering" ? s.clustering : (id == "include_meg" ? s.include_meg : (id == "include_eeg" ? s.include_eeg : s.accurate))));
    }
    if (id == "movement_threshold" || id == "rotation_threshold" || id == "mindist") {
        return NodeParameterValue(id == "movement_threshold" ? s.movement_threshold : (id == "rotation_threshold" ? s.rotation_threshold : s.mindist));
    }
    if (id == "cluster_size") {
        return NodeParameterValue(std::int64_t{s.cluster_size});
    }
    if (id == "seed") {
        return NodeParameterValue(s.seed);
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a forward solution has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> ForwardStream::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    // Read by the side thread only: set under its lock, applied by it
    const std::scoped_lock lock(m_state->lock);
    State& state = *m_state;
    Settings& s = state.settings;
    if (id == "recompute") {
        s.recompute = std::get<bool>(value);
    } else if (id == "movement_threshold") {
        s.movement_threshold = std::get<double>(value);
    } else if (id == "rotation_threshold") {
        s.rotation_threshold = std::get<double>(value);
    } else if (id == "clustering" || id == "cluster_size" || id == "seed") {
        if (id == "clustering") {
            s.clustering = std::get<bool>(value);
        } else if (id == "cluster_size") {
            s.cluster_size = static_cast<int>(std::get<std::int64_t>(value));
        } else {
            s.seed = std::get<std::int64_t>(value);
        }
        // Before the first solution the setting is only stored
        state.republish = state.full != nullptr;
    } else if (id == "include_meg" || id == "include_eeg" || id == "accurate" || id == "mindist") {
        const Settings before = s;
        if (id == "mindist") {
            s.mindist = std::get<double>(value);
        } else {
            (id == "include_meg" ? s.include_meg : (id == "include_eeg" ? s.include_eeg : s.accurate)) = std::get<bool>(value);
        }
        const bool changed = before.mindist != s.mindist || before.include_meg != s.include_meg || before.include_eeg != s.include_eeg || before.accurate != s.accurate;
        state.recomputeAll = state.recomputeAll || (changed && state.full != nullptr);
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a forward solution has no parameter '{}'", id));
    }
    return std::unique_ptr<ParameterChange>();
}

//=============================================================================================================

std::vector<PublishedResultInfo> ForwardStream::published_results() const
{
    return {{.name = "forward", .kind = ResultKind::Other, .description = "The newest forward solution, for the head position it was computed for."}};
}

//=============================================================================================================

EngineExpected<JSONObject> ForwardStream::result_summary(std::string_view name) const
{
    if (name != "forward") {
        return engine_error(EngineErrorCode::UnknownData, std::format("a forward solution publishes no result '{}'", name));
    }
    JSONObject summary{{"name", "forward"}, {"kind", std::string(to_string(ResultKind::Other))}, {"version", 0}, {"sample", 0}};
    m_state->published->visit([&summary](const Published& published, std::uint64_t version, std::uint64_t sample) {
        summary.insert("version", static_cast<std::int64_t>(version));
        summary.insert("sample", static_cast<std::int64_t>(sample));
        if (published.forward) {
            summary.insert("nchan", published.forward->nchan);
            summary.insert("nsource", published.forward->nsource);
        }
        summary.insert("clustered", published.clustered);
        summary.insert("computation", static_cast<std::int64_t>(published.computation));
        JSONArray transform;
        transform.reserve(16);
        for (Index row = 0; row < 4; ++row) {
            for (Index col = 0; col < 4; ++col) {
                const JSONValue value(published.dev_head_t(row, col));
                transform.append(value);
            }
        }
        summary.insert("dev_head_t", transform);
    });
    return summary;
}

//=============================================================================================================

std::uint64_t ForwardStream::latest(Published& published) const
{
    return m_state->published->read(published);
}
