//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_source_surface_mapping.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests that map_source_values() places the values of sources, clustered or not, on the cortex.
 *
 * On the MEG+EEG forward solution of mne-cpp-test-data, unclustered and clustered within the aparc labels, and the
 * white surfaces of 'sample':
 *  - SourceSpaces::locate() and SourceSpaceHemisphere::sourceVertex()/sourceVertices() find the vertex of each source,
 *    the centroid and vertices of each cluster, and the sources of the right hemisphere after those of the left one;
 *  - without spreading, each source's value lands on its vertex, each cluster's on all vertices of its cluster, the
 *    rows of each hemisphere on its own surface;
 *  - the three spreadings reproduce, bit for bit, the helpers the examples had before (the reference copies below),
 *    so that the gallery figures stay the same;
 *  - input that does not fit together is an error: a vertex off the mesh, a cluster without vertices, a missing or
 *    swapped hemisphere, values of another length;
 *  - source_value_matrix() is map_source_values() as a matrix, and BrainSceneView::loadSourceEstimate() colours the
 *    cortex with it as map_source_values() places the values: a cluster's value on all vertices of the cluster;
 *  - GeometryInfo::channelPositionsInMri() and topomap_position() place sensors as a direct transformation and the
 *    closed form do;
 *  - positions carry their coordinate frame (T19.2): head-frame sensors are not projected onto a surface in MRI
 *    coordinates, MEG sensors in device coordinates and digitizer points of two frames are not added to the scene, a
 *    placement record does not take a position of another frame and the view does not draw a network of nodes in
 *    device coordinates; each is an error tagged [placement/frame-mismatch]. Moved into the frame of the surface
 *    with the head to MRI transform, the same sensors project onto the vertices they did before;
 *  - at compile time, the vertex, source and label indices of these interfaces cannot be passed for each other.
 * The inflated surfaces of the MNE sample data set, when installed, must give the same topological spreading as the
 * white ones: the surfaces of a hemisphere share their vertices.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/placement_issue.h>
#include <mne/base/strong_index.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/core/dig_point.h>
#include <mne/core/evoked.h>
#include <mne/core/info.h>
#include <mne/core/position_set.h>
#include <mne/core/transform.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/fwd/forward.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/inv/source_estimate.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/viz/brain/brain_scene_tree.h>
#include <mne/viz/brain/brain_scene_view.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/geometryinfo.h>
#include <mne/viz/brain/source_surface_mapping.h>
#include <mne/viz/figures/figure_placement.h>
#include <mne/viz/figures/topo_map_figure.h>
#include <mne/viz/host/dispatcher.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <functional>
#include <limits>
#include <mutex>
#include <numbers>
#include <optional>
#include <queue>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

/** The directory of the test data sets, as REQUIRES_DATA sees it. */
std::filesystem::path data_root()
{
    return std::filesystem::path(DATA_ROOT);
}

/** The subjects directory of the MNE sample data set, if it is installed. */
std::optional<std::filesystem::path> sample_subjects()
{
    std::vector<std::filesystem::path> candidates = {data_root() / "MNE-sample-data" / "subjects"};
    for (const char* variable : {"HOME", "USERPROFILE"}) {
        if (const char* home = std::getenv(variable)) {
            candidates.push_back(std::filesystem::path(home) / "mne_data" / "MNE-sample-data" / "subjects");
        }
    }
    for (const std::filesystem::path& candidate : candidates) {
        if (std::filesystem::exists(candidate / "sample" / "surf" / "lh.inflated")) {
            return candidate;
        }
    }
    return std::nullopt;
}

/** Values for the sources of a source space: random magnitudes, the same every run. */
Eigen::VectorXd source_values(Eigen::Index count, unsigned seed)
{
    std::mt19937 random(seed);
    std::uniform_real_distribution<double> uniform(0.0, 10.0);
    Eigen::VectorXd values(count);
    for (Eigen::Index k = 0; k < count; ++k) {
        values(k) = uniform(random);
    }
    return values;
}

//=============================================================================================================
// Compile-fail checks of the interfaces (T19.2): a label id or a source is not accepted where a vertex is expected,
// a vertex not where a source is expected, and an int not without naming its kind
//=============================================================================================================

template<class T>
concept Locatable = requires(const SourceSpaces& src, T source)
{
    src.locate(source);
};
template<class T>
concept SourceVertexArgument = requires(const SourceSpaceHemisphere& hemisphere, T source)
{
    hemisphere.sourceVertex(source);
};
template<class T>
concept PlaceableOnVertex = requires(PlacementPoint & point, T vertex)
{
    point.on_vertex(0, vertex);
};
template<class T>
concept SensorPositions = requires(const T& vertices, const T& sensors)
{
    GeometryInfo::projectSensors(vertices, sensors);
};
template<class T>
concept StcVertices = requires(SourceEstimate & stc, std::vector<T> vertices)
{
    stc.vertices = vertices;
};

static_assert(Locatable<SourceIndex> && !Locatable<VertexIndex> && !Locatable<LabelId> && !Locatable<int> && !Locatable<Eigen::Index>);
static_assert(SourceVertexArgument<SourceIndex> && !SourceVertexArgument<VertexIndex> && !SourceVertexArgument<LabelId> && !SourceVertexArgument<int>);
static_assert(PlaceableOnVertex<VertexIndex> && !PlaceableOnVertex<LabelId> && !PlaceableOnVertex<SourceIndex> && !PlaceableOnVertex<int>);
static_assert(SensorPositions<PositionSet> && !SensorPositions<Eigen::MatrixX3f>);
static_assert(StcVertices<VertexIndex> && !StcVertices<LabelId> && !StcVertices<SourceIndex> && !StcVertices<int>);
static_assert(!std::is_assignable_v<decltype(SourceLocation::vertex)&, LabelId> && !std::is_assignable_v<decltype(SourceLocation::label)&, VertexIndex>);
static_assert(!std::is_assignable_v<decltype(ForwardClusterInfo::centroidVertno)&, std::vector<LabelId>>);

//=============================================================================================================
// The helpers of the examples before map_source_values(), copied as they were, as the reference of the figures
//=============================================================================================================

/** The vertices of each group as ints, the form the reference helpers below take. */
std::vector<Eigen::VectorXi> as_ints(const std::vector<std::vector<VertexIndex>>& groups)
{
    std::vector<Eigen::VectorXi> vertices;
    vertices.reserve(groups.size());
    for (const std::vector<VertexIndex>& group : groups) {
        vertices.push_back(index_values<Eigen::VectorXi>(group));
    }
    return vertices;
}

/** sourceVertices of ex_clustered_inverse_mne and sourceVerticesOf of the RAP-MUSIC examples. */
std::vector<Eigen::VectorXi> reference_source_vertices(const SourceSpaces& src, int hemi)
{
    std::vector<Eigen::VectorXi> vertices;
    const SourceSpaceHemisphere* hemisphere = hemi < src.size() ? src.hemisphereAt(hemi) : nullptr;
    if (!hemisphere) {
        return vertices;
    }
    if (hemisphere->cluster_info.clusterVertnos.size() == hemisphere->vertno.size()) {
        return as_ints(hemisphere->cluster_info.clusterVertnos);
    }
    vertices.reserve(hemisphere->vertno.size());
    for (const VertexIndex vertex : hemisphere->vertno) {
        vertices.push_back(Eigen::VectorXi::Constant(1, vertex.value()));
    }
    return vertices;
}

/** spreadOverSurface of ex_clustered_inverse_mne, ex_clustered_inverse_mne_raw, ex_inverse_mne_raw and ex_plot_source_estimate. */
Eigen::VectorXf reference_fill_then_smooth(const FreeSurferSurface& surface, const std::vector<Eigen::VectorXi>& vertices, const Eigen::VectorXd& values)
{
    const auto count = static_cast<std::size_t>(surface.rr().rows());
    std::vector<std::vector<int>> neighbours(count);
    for (Eigen::Index t = 0; t < surface.tris().rows(); ++t) {
        for (int k = 0; k < 3; ++k) {
            const int a = surface.tris()(t, k);
            const int b = surface.tris()(t, (k + 1) % 3);
            neighbours[static_cast<std::size_t>(a)].push_back(b);
            neighbours[static_cast<std::size_t>(b)].push_back(a);
        }
    }
    Eigen::VectorXf value = Eigen::VectorXf::Zero(static_cast<Eigen::Index>(count));
    std::vector<bool> known(count, false);
    for (std::size_t source = 0; source < vertices.size() && std::cmp_less(source, values.size()); ++source) {
        for (const int vertex : vertices[source]) {
            if (vertex >= 0 && std::cmp_less(vertex, count)) {
                value[vertex] = static_cast<float>(values[static_cast<Eigen::Index>(source)]);
                known[static_cast<std::size_t>(vertex)] = true;
            }
        }
    }
    for (bool grown = true; grown;) {
        grown = false;
        Eigen::VectorXf next = value;
        std::vector<bool> nextKnown = known;
        for (std::size_t v = 0; v < count; ++v) {
            if (known[v]) {
                continue;
            }
            float sum = 0.f;
            int n = 0;
            for (const int w : neighbours[v]) {
                if (known[static_cast<std::size_t>(w)]) {
                    sum += value[w];
                    ++n;
                }
            }
            if (n > 0) {
                next[static_cast<Eigen::Index>(v)] = sum / static_cast<float>(n);
                nextKnown[v] = true;
                grown = true;
            }
        }
        value = std::move(next);
        known = std::move(nextKnown);
    }
    for (int step = 0; step < 5; ++step) {
        Eigen::VectorXf next = value;
        for (std::size_t v = 0; v < count; ++v) {
            float sum = value[static_cast<Eigen::Index>(v)];
            for (const int w : neighbours[v]) {
                sum += value[w];
            }
            next[static_cast<Eigen::Index>(v)] = sum / static_cast<float>(neighbours[v].size() + 1);
        }
        value = std::move(next);
    }
    return value;
}

/** spread_over_surface of ex_compute_forward, ex_inv_api, ex_inv_beamformer, ex_make_inverse_operator and ex_read_fwd. */
Eigen::VectorXf reference_nearest_within_reach(const BrainSurface& surface, const Eigen::VectorXi& vertices, const Eigen::VectorXd& values, float reach, int smoothing)
{
    const Eigen::MatrixX3f rr = surface.vertexPositions();
    const std::vector<Eigen::VectorXi> neighbors = surface.computeNeighbors();
    Eigen::VectorXf distance = Eigen::VectorXf::Constant(rr.rows(), std::numeric_limits<float>::max());
    Eigen::VectorXf spread = Eigen::VectorXf::Zero(rr.rows());
    using Item = std::pair<float, Eigen::Index>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    for (Eigen::Index s = 0; s < std::min(vertices.size(), values.size()); ++s) {
        const Eigen::Index v = vertices(s);
        if (v >= 0 && v < rr.rows()) {
            distance(v) = 0.0f;
            spread(v) = static_cast<float>(values(s));
            queue.emplace(0.0f, v);
        }
    }
    while (!queue.empty()) {
        const auto [d, v] = queue.top();
        queue.pop();
        if (d > distance(v)) {
            continue;
        }
        for (const int n : neighbors[static_cast<std::size_t>(v)]) {
            const float next = d + (rr.row(v) - rr.row(n)).norm();
            if (next < distance(n) && next <= reach) {
                distance(n) = next;
                spread(n) = spread(v);
                queue.emplace(next, n);
            }
        }
    }
    for (int step = 0; step < smoothing; ++step) {
        Eigen::VectorXf smoothed = spread;
        for (Eigen::Index v = 0; v < rr.rows(); ++v) {
            if (distance(v) <= reach) {
                const Eigen::VectorXi& around = neighbors[static_cast<std::size_t>(v)];
                float sum = spread(v);
                for (const int n : around) {
                    sum += spread(n);
                }
                smoothed(v) = sum / static_cast<float>(around.size() + 1);
            }
        }
        spread = smoothed;
    }
    return spread;
}

/** growRegions of the RAP-MUSIC examples. */
std::vector<int> reference_grow_regions(const FreeSurferSurface& surface, const std::vector<Eigen::VectorXi>& seeds, int steps)
{
    const auto count = static_cast<std::size_t>(surface.rr().rows());
    std::vector<std::vector<int>> neighbours(count);
    for (Eigen::Index t = 0; t < surface.tris().rows(); ++t) {
        for (int k = 0; k < 3; ++k) {
            const int a = surface.tris()(t, k);
            const int b = surface.tris()(t, (k + 1) % 3);
            neighbours[static_cast<std::size_t>(a)].push_back(b);
            neighbours[static_cast<std::size_t>(b)].push_back(a);
        }
    }
    std::vector<int> region(count, -1);
    for (std::size_t r = 0; r < seeds.size(); ++r) {
        for (const int vertex : seeds[r]) {
            if (vertex >= 0 && std::cmp_less(vertex, count)) {
                region[static_cast<std::size_t>(vertex)] = static_cast<int>(r);
            }
        }
    }
    for (int step = 0; step < steps; ++step) {
        std::vector<int> next = region;
        for (std::size_t v = 0; v < count; ++v) {
            if (region[v] >= 0) {
                continue;
            }
            for (const int w : neighbours[v]) {
                if (region[static_cast<std::size_t>(w)] >= 0) {
                    next[v] = region[static_cast<std::size_t>(w)];
                    break;
                }
            }
        }
        region = std::move(next);
    }
    return region;
}

//=============================================================================================================

/** Runs the tasks the view hands to its owner's thread. */
class TaskQueue
{
public:
    Dispatcher dispatcher()
    {
        return [this](std::function<void()> task) {
            const std::scoped_lock lock(m_mutex);
            m_tasks.push_back(std::move(task));
        };
    }

    /** Runs the queued tasks; returns whether there were any. */
    bool pump()
    {
        std::vector<std::function<void()>> tasks;
        {
            const std::scoped_lock lock(m_mutex);
            tasks.swap(m_tasks);
        }
        for (std::function<void()>& task : tasks) {
            task();
        }
        return !tasks.empty();
    }

private:
    std::mutex m_mutex;
    std::vector<std::function<void()>> m_tasks;
};

//=============================================================================================================

void test_locate(const Forward& fwd, const Forward& clustered)
{
    const auto nLh = static_cast<int>(fwd.src[0].vertno.size());
    for (const int source : {0, nLh - 1, nLh, fwd.nsource - 1}) {
        const auto located = fwd.src.locate(SourceIndex(source));
        CHECK(located.has_value());
        if (!located) {
            continue;
        }
        const int hemi = source < nLh ? 0 : 1;
        const int k = source - (hemi == 0 ? 0 : nLh);
        const VertexIndex vertex = fwd.src[hemi].vertno[static_cast<std::size_t>(k)];
        CHECK(located->hemi == hemi && located->space == hemi && located->index == SourceIndex(k) && located->vertex == vertex && !located->label.valid());
        CHECK(located->vertices == std::vector<VertexIndex>{vertex});
        // The position carries the frame of the source space: head coordinates in a forward solution, as in MNE-Python
        CHECK(located->position.r() == fwd.src[hemi].rr.row(vertex.value()).transpose() && located->position.frame() == fwd.src[hemi].coord_frame);
        CHECK(located->position.frame() == FIFFV_COORD_HEAD);
        CHECK(located->name == std::string(hemi == 0 ? "lh" : "rh") + " vertex " + std::to_string(vertex.value()));
    }
    CHECK(!fwd.src.locate(SourceIndex(fwd.nsource)).has_value());
    CHECK(!fwd.src.locate(SourceIndex(-1)).has_value());

    // A cluster stands on its centroid, one of its vertices, and is named after its label
    const auto nClustersLh = static_cast<int>(clustered.src[0].vertno.size());
    for (int hemi = 0; hemi < 2; ++hemi) {
        const SourceSpaceHemisphere* hemisphere = clustered.src.hemisphereAt(hemi);
        const ForwardClusterInfo& clusters = hemisphere->cluster_info;
        const auto vertices = hemisphere->sourceVertices();
        CHECK(vertices.has_value() && vertices->size() == hemisphere->vertno.size());
        for (int k = 0; k < std::ssize(hemisphere->vertno); ++k) {
            const auto located = clustered.src.locate(SourceIndex((hemi == 0 ? 0 : nClustersLh) + k));
            CHECK(located.has_value());
            if (!located) {
                continue;
            }
            const auto c = static_cast<std::size_t>(k);
            // The vertno of a cluster is its centroid, a vertex; the id of its label is kept apart
            CHECK(located->hemi == hemi && located->index == SourceIndex(k) && located->vertex == clusters.centroidVertno[c] && hemisphere->vertno[c] == clusters.centroidVertno[c]);
            CHECK(located->label == clusters.clusterLabelIds[c] && located->label.valid());
            CHECK(hemisphere->sourceVertex(SourceIndex(k)).value() == clusters.centroidVertno[c]);
            CHECK(located->vertices == clusters.clusterVertnos[c] && std::ranges::contains(located->vertices, located->vertex));
            CHECK(located->name == std::string(hemi == 0 ? "lh " : "rh ") + clusters.clusterLabelNames[c]);
            CHECK(vertices && (*vertices)[c] == clusters.clusterVertnos[c]);
        }
    }
    std::printf("  %lld sources and %lld clusters located\n", static_cast<long long>(fwd.nsource), static_cast<long long>(clustered.nsource));
}

//=============================================================================================================

void test_placement(const Forward& fwd, const Forward& clustered, const std::array<FreeSurferSurface, 2>& white)
{
    for (const Forward* forward : {&fwd, &clustered}) {
        const SourceSpaces& src = forward->src;
        const Eigen::VectorXd values = source_values(forward->nsource, 7);
        for (int hemi = 0; hemi < 2; ++hemi) {
            const FreeSurferSurface& surface = white[static_cast<std::size_t>(hemi)];
            const SourceSpaceHemisphere* hemisphere = src.hemisphereAt(hemi);
            const Eigen::Index first = hemi == 0 ? 0 : std::ssize(src[0].vertno);
            const std::vector<std::vector<VertexIndex>> groups = hemisphere->sourceVertices().value();
            const std::vector<Eigen::VectorXi> vertices = as_ints(groups);

            // Without spreading each source's value lands on its vertices, those of its cluster for a clustered space
            const auto placed = map_source_values(surface, src, values, SurfaceSpread::grow(0));
            const auto nearest = map_source_values(surface, src, values, SurfaceSpread::nearest_within(1e-6f, 0));
            CHECK(placed.has_value() && nearest.has_value());
            if (!placed || !nearest) {
                continue;
            }
            int wrong = 0;
            int covered = 0;
            for (std::size_t k = 0; k < vertices.size(); ++k) {
                const auto value = static_cast<float>(values(first + static_cast<Eigen::Index>(k)));
                for (const int vertex : vertices[k]) {
                    wrong += (*placed)(vertex) != value || (*nearest)(vertex) != value ? 1 : 0;
                    ++covered;
                }
            }
            CHECK(wrong == 0);
            CHECK((placed->array() != 0.0f).count() == covered);

            // Each hemisphere takes its own rows: the left ones 1, the right ones 2
            Eigen::VectorXd sides = Eigen::VectorXd::Ones(forward->nsource);
            sides.tail(forward->nsource - std::ssize(src[0].vertno)).setConstant(2.0);
            const auto side = map_source_values(surface, src, sides, SurfaceSpread::fill_then_smooth(0));
            CHECK(side.has_value() && side->minCoeff() == static_cast<float>(hemi + 1) && side->maxCoeff() == static_cast<float>(hemi + 1));

            // The spreadings reproduce the helpers the examples had
            const Eigen::VectorXd hemiValues = values.segment(first, std::ssize(vertices));
            CHECK(reference_source_vertices(src, hemi) == vertices);
            const auto filled = map_source_values(surface, src, values);
            CHECK(filled.has_value() && *filled == reference_fill_then_smooth(surface, vertices, hemiValues));
            BrainSurface brain;
            brain.fromSurface(surface);
            std::vector<int> flat;
            std::vector<double> flatValues;
            for (std::size_t k = 0; k < vertices.size(); ++k) {
                for (const int vertex : vertices[k]) {
                    flat.push_back(vertex);
                    flatValues.push_back(hemiValues(static_cast<Eigen::Index>(k)));
                }
            }
            const Eigen::VectorXi flatVertices = Eigen::Map<const Eigen::VectorXi>(flat.data(), std::ssize(flat));
            const Eigen::VectorXd flatValueVector = Eigen::Map<const Eigen::VectorXd>(flatValues.data(), std::ssize(flatValues));
            for (const auto& [reach, smoothing] : {std::pair{0.012f, 4}, std::pair{0.005f, 3}, std::pair{0.03f, 0}}) {
                const auto spread = map_source_values(surface, src, values, SurfaceSpread::nearest_within(reach, smoothing));
                CHECK(spread.has_value() && *spread == reference_nearest_within_reach(brain, flatVertices, flatValueVector, reach, smoothing));
            }
            const auto grown = map_source_values(surface, src, Eigen::VectorXd::Ones(forward->nsource), SurfaceSpread::grow(3));
            const std::vector<int> regions = reference_grow_regions(surface, vertices, 3);
            int mismatches = 0;
            for (std::size_t v = 0; v < regions.size() && grown; ++v) {
                mismatches += ((*grown)(static_cast<Eigen::Index>(v)) > 0.0f) != (regions[v] >= 0) ? 1 : 0;
            }
            CHECK(grown.has_value() && mismatches == 0);

            // A few dipole clusters grown as the RAP-MUSIC figures grow them, valued by their number
            const std::vector<std::vector<VertexIndex>> seeds{groups[3], groups[groups.size() / 2], groups.back()};
            const auto dipoles = spread_over_surface(surface, seeds, Eigen::Vector3d(1.0, 2.0, 3.0), SurfaceSpread::grow(3));
            const std::vector<int> dipoleRegions = reference_grow_regions(surface, as_ints(seeds), 3);
            mismatches = 0;
            for (std::size_t v = 0; v < dipoleRegions.size() && dipoles; ++v) {
                mismatches += std::lround((*dipoles)(static_cast<Eigen::Index>(v))) - 1 != dipoleRegions[v] ? 1 : 0;
            }
            CHECK(dipoles.has_value() && mismatches == 0);
        }
        std::printf("  %s: values on their vertices, the hemispheres apart, the example helpers reproduced\n", forward == &fwd ? "unclustered" : "clustered");
    }
}

//=============================================================================================================

void test_errors(const Forward& fwd, const Forward& clustered, const std::array<FreeSurferSurface, 2>& white)
{
    const Eigen::VectorXd values = source_values(fwd.nsource, 3);
    CHECK(map_source_values(white[0], fwd.src, values).has_value());

    // Values of another length
    const auto shorter = map_source_values(white[0], fwd.src, values.head(fwd.nsource - 1));
    CHECK(!shorter && shorter.error().code == ErrorCode::InvalidArgument);

    // A source vertex off the mesh
    SourceSpaces offMesh = fwd.src;
    offMesh.hemisphereAt(0)->vertno[5] = VertexIndex(offMesh.hemisphereAt(0)->np + 10);
    const auto off = map_source_values(white[0], offMesh, values);
    CHECK(!off && off.error().code == ErrorCode::InvalidArgument);
    CHECK(!offMesh.locate(SourceIndex(5)).has_value());
    CHECK(map_source_values(white[1], offMesh, values).has_value());

    // A cluster without vertices and cluster information that does not cover the sources
    const Eigen::VectorXd clusterValues = source_values(clustered.nsource, 3);
    SourceSpaces emptyCluster = clustered.src;
    emptyCluster.hemisphereAt(1)->cluster_info.clusterVertnos[2].clear();
    const auto empty = map_source_values(white[1], emptyCluster, clusterValues);
    CHECK(!empty && empty.error().code == ErrorCode::InvalidArgument);
    CHECK(!emptyCluster.locate(SourceIndex(static_cast<int>(clustered.src[0].vertno.size()) + 2)).has_value());
    SourceSpaces fewerClusters = clustered.src;
    fewerClusters.hemisphereAt(0)->cluster_info.clusterVertnos.pop_back();
    fewerClusters.hemisphereAt(0)->cluster_info.centroidVertno.pop_back();
    CHECK(!map_source_values(white[0], fewerClusters, clusterValues).has_value());
    CHECK(!fewerClusters.hemisphereAt(0)->sourceVertices().has_value());

    // Hemispheres swapped: the left surface has another number of vertices than the right source space
    SourceSpaces swapped = fwd.src;
    swapped.hemisphereAt(1)->id = FIFFV_MNE_SURF_LEFT_HEMI;
    swapped.hemisphereAt(0)->id = FIFFV_MNE_SURF_RIGHT_HEMI;
    const auto wrongSide = map_source_values(white[0], swapped, values);
    CHECK(!wrongSide && wrongSide.error().code == ErrorCode::InvalidArgument);

    // Source spaces without the surface's hemisphere
    SourceSpaces leftOnly;
    leftOnly.append(*fwd.src.hemisphereAt(0));
    const auto noRight = map_source_values(white[1], leftOnly, values.head(std::ssize(fwd.src[0].vertno)));
    CHECK(!noRight && noRight.error().code == ErrorCode::InvalidArgument);
    CHECK(map_source_values(white[0], leftOnly, values.head(std::ssize(fwd.src[0].vertno))).has_value());

    // Groups of vertices that do not fit the surface or the values, and spreadings without steps or reach
    const std::vector<std::vector<VertexIndex>> groups{{VertexIndex(0)}, {}};
    const std::vector<std::vector<VertexIndex>> first{{VertexIndex(0)}};
    CHECK(!spread_over_surface(white[0], groups, Eigen::Vector2d(1.0, 2.0)).has_value());
    CHECK(!spread_over_surface(white[0], {{VertexIndex(-1)}}, Eigen::VectorXd::Ones(1)).has_value());
    CHECK(!spread_over_surface(white[0], first, Eigen::VectorXd::Ones(2)).has_value());
    CHECK(!spread_over_surface(white[0], first, Eigen::VectorXd::Ones(1), SurfaceSpread::nearest_within(0.0f, 2)).has_value());
    CHECK(!spread_over_surface(white[0], first, Eigen::VectorXd::Ones(1), SurfaceSpread::grow(-1)).has_value());
    CHECK(!spread_over_surface(FreeSurferSurface(), {}, Eigen::VectorXd()).has_value());
    std::printf("  errors: off-mesh vertex, empty cluster, cluster count, swapped and missing hemisphere, value count\n");
}

//=============================================================================================================

void test_shared_vertices(const Forward& clustered, const std::array<FreeSurferSurface, 2>& white, const std::filesystem::path& subjects)
{
    const Eigen::VectorXd values = source_values(clustered.nsource, 11);
    for (int hemi = 0; hemi < 2; ++hemi) {
        const FreeSurferSurface inflated("sample", hemi, "inflated", subjects);
        const FreeSurferSurface& surface = white[static_cast<std::size_t>(hemi)];
        CHECK(inflated.rr().rows() == surface.rr().rows() && inflated.tris() == surface.tris());
        const auto onWhite = map_source_values(surface, clustered.src, values);
        const auto onInflated = map_source_values(inflated, clustered.src, values);
        CHECK(onWhite.has_value() && onInflated.has_value() && *onWhite == *onInflated);
    }
    std::printf("  inflated and white surfaces: the same values on the same vertices\n");
}

//=============================================================================================================

void test_value_matrix(const Forward& fwd, const Forward& clustered, const std::array<FreeSurferSurface, 2>& white)
{
    // The matrix of each spreading times the values of a hemisphere is map_source_values(), up to float rounding
    double largest = 0.0;
    for (const Forward* forward : {&fwd, &clustered}) {
        const Eigen::VectorXd values = source_values(forward->nsource, 13);
        for (int hemi = 0; hemi < 2; ++hemi) {
            const FreeSurferSurface& surface = white[static_cast<std::size_t>(hemi)];
            const Eigen::Index first = hemi == 0 ? 0 : std::ssize(forward->src[0].vertno);
            const Eigen::Index count = std::ssize(forward->src[hemi].vertno);
            for (const SurfaceSpread spread : {SurfaceSpread::fill_then_smooth(5), SurfaceSpread::nearest_within(0.012f, 4), SurfaceSpread::grow(3)}) {
                const auto matrix = source_value_matrix(surface, forward->src, spread);
                const auto mapped = map_source_values(surface, forward->src, values, spread);
                CHECK(matrix.has_value() && mapped.has_value());
                if (!matrix || !mapped) {
                    continue;
                }
                CHECK(matrix->rows() == surface.rr().rows() && matrix->cols() == count);
                const Eigen::VectorXf product = *matrix * values.segment(first, count).cast<float>();
                const double error = (product - *mapped).cwiseAbs().maxCoeff() / mapped->cwiseAbs().maxCoeff();
                largest = std::max(largest, error);
                CHECK(error < 1e-5);
                if (spread.method != SurfaceSpreadMethod::FillThenSmooth) {
                    // Without averaging the values are copied: exact
                    CHECK(spread.steps == 4 || product == *mapped);
                }
            }
        }
    }
    // The mesh form checks the triangles
    const Eigen::MatrixX3i badTriangles = Eigen::MatrixX3i::Constant(1, 3, static_cast<int>(white[0].rr().rows()));
    CHECK(!source_value_matrix(white[0].rr(), badTriangles, 0, fwd.src).has_value());
    CHECK(!source_value_matrix(white[0].rr(), white[0].tris(), 1, fwd.src).has_value());
    std::printf("  matrices: largest relative difference to map_source_values %.2g\n", largest);
}

//=============================================================================================================

/** The source spaces of every vertex of each hemisphere of @p src, without clusters. */
SourceSpaces every_vertex(const SourceSpaces& src)
{
    SourceSpaces vertices = src;
    for (int hemi = 0; hemi < vertices.size(); ++hemi) {
        SourceSpaceHemisphere* hemisphere = vertices.hemisphereAt(hemi);
        hemisphere->cluster_info.clear();
        hemisphere->vertno = index_range<VertexIndex>(hemisphere->np);
        hemisphere->inuse = Eigen::VectorXi::Ones(hemisphere->np);
        hemisphere->nuse = hemisphere->np;
    }
    return vertices;
}

//=============================================================================================================

/** The source colours a BrainSceneView draws on the white surfaces for an estimate of one sample. */
std::array<std::vector<std::uint32_t>, 2> view_colors(const SourceEstimate& stc, const SourceSpaces& src, const SurfaceSpread& spread, const std::array<FreeSurferSurface, 2>& white)
{
    std::array<std::vector<std::uint32_t>, 2> drawn;
    TaskQueue queue;
    BrainSceneTree tree;
    BrainSceneView view(queue.dispatcher());
    view.setTree(&tree);
    for (int hemi = 0; hemi < 2; ++hemi) {
        tree.addSurface("sample", hemi == 0 ? "lh" : "rh", "white", white[static_cast<std::size_t>(hemi)]);
    }
    view.setActiveSurface("white");
    int loaded = -1;
    view.callbacks().source_estimate_loaded = [&loaded](int numTimePoints) {
        loaded = numTimePoints;
    };
    CHECK(view.loadSourceEstimate(stc, src, spread).has_value());
    for (int wait = 0; wait < 6000 && loaded < 0; ++wait) {
        if (!queue.pump()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    CHECK(loaded == 1);
    view.setSourceColormap("hot");
    view.setSourceThresholds(1.0f, 5.0f, 10.0f);
    view.setTimePoint(0);
    for (int hemi = 0; hemi < 2; ++hemi) {
        const auto surface = view.surfaces().find(std::string(hemi == 0 ? "lh" : "rh") + "_white");
        CHECK(surface != view.surfaces().end());
        if (surface == view.surfaces().end()) {
            continue;
        }
        const GPUStream stream = surface->second->colorStream();
        const auto* colors = static_cast<const std::uint32_t*>(stream.data);
        drawn[static_cast<std::size_t>(hemi)].assign(colors, colors + surface->second->vertexCount());
    }

    // Wrong input is an error, not an empty cortex
    SourceEstimate fewer = stc;
    fewer.data = stc.data.topRows(stc.data.rows() - 1);
    const auto rejected = view.loadSourceEstimate(fewer, src);
    CHECK(!rejected && rejected.error().code == ErrorCode::InvalidArgument);
    return drawn;
}

//=============================================================================================================

void test_scene_view(const Forward& fwd, const Forward& clustered, const std::array<FreeSurferSurface, 2>& white)
{
    const SourceSpaces vertices = every_vertex(fwd.src);
    for (const Forward* forward : {&clustered, &fwd}) {
        // An estimate of one sample of random magnitudes
        SourceEstimate stc;
        stc.data = source_values(forward->nsource, 5);
        stc.vertices = forward->src.all_vertices();
        stc.tmin = 0.0f;
        stc.tstep = 0.001f;
        stc.times = Eigen::RowVectorXf::Zero(1);

        // The same values placed by map_source_values(), shown vertex by vertex without spreading
        SourceEstimate placed;
        placed.data = Eigen::MatrixXd(white[0].rr().rows() + white[1].rr().rows(), 1);
        for (int hemi = 0; hemi < 2; ++hemi) {
            const auto mapped = map_source_values(white[static_cast<std::size_t>(hemi)], forward->src, stc.data.col(0));
            CHECK(mapped.has_value());
            if (mapped) {
                placed.data.col(0).segment(hemi == 0 ? 0 : white[0].rr().rows(), mapped->size()) = mapped->cast<double>();
            }
        }
        placed.vertices = vertices.all_vertices();
        placed.tmin = stc.tmin;
        placed.tstep = stc.tstep;
        placed.times = stc.times;

        const auto drawn = view_colors(stc, forward->src, SurfaceSpread::fill_then_smooth(5), white);
        const auto expected = view_colors(placed, vertices, SurfaceSpread::grow(0), white);
        int different = 0;
        int largest = 0;
        std::size_t coloured = 0;
        for (std::size_t hemi = 0; hemi < 2; ++hemi) {
            CHECK(!drawn[hemi].empty() && drawn[hemi].size() == expected[hemi].size());
            for (std::size_t v = 0; v < std::min(drawn[hemi].size(), expected[hemi].size()); ++v) {
                const std::uint32_t a = drawn[hemi][v];
                const std::uint32_t b = expected[hemi][v];
                int channel = 0;
                for (int shift = 0; shift < 32; shift += 8) {
                    channel = std::max(channel, std::abs(static_cast<int>((a >> shift) & 0xFFu) - static_cast<int>((b >> shift) & 0xFFu)));
                }
                different += channel > 0 ? 1 : 0;
                largest = std::max(largest, channel);
                coloured += (a & 0xFFu) != ((a >> 16) & 0xFFu) ? 1 : 0;
            }
        }
        const std::size_t total = drawn[0].size() + drawn[1].size();
        std::printf("  %s: %zu of %zu vertices coloured; the view differs from map_source_values on %d vertices by at most %d of 255\n",
                    forward == &fwd ? "unclustered" : "clustered", coloured, total, different, largest);
        CHECK(coloured > total / 10);
        CHECK(largest <= 1 && different * 1000 < static_cast<int>(total));
    }
}

//=============================================================================================================

void test_sensors(const Info& info, const Transform& headMri)
{
    std::vector<int> channels;
    for (int ch = 0; ch < std::ssize(info.chs); ++ch) {
        const int kind = info.chs[static_cast<std::size_t>(ch)].kind;
        if (kind == FIFFV_MEG_CH || kind == FIFFV_EEG_CH) {
            channels.push_back(ch);
        }
    }
    const auto positions = GeometryInfo::channelPositionsInMri(info, channels, headMri);
    const auto inverse = GeometryInfo::channelPositionsInMri(info, channels, headMri.inverted());
    CHECK(positions.has_value() && inverse.has_value());
    if (!positions || !inverse) {
        return;
    }
    CHECK(positions->size() == std::ssize(channels) && positions->frame() == FIFFV_COORD_MRI && inverse->frame() == FIFFV_COORD_MRI);
    // MEG from device to head to MRI, EEG from head to MRI, one transformation after the other
    float largest = 0.0f;
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(channels[i])];
        Eigen::MatrixX3f r = ch.chpos.r0.transpose();
        if (ch.kind == FIFFV_MEG_CH) {
            r = info.dev_head_t.apply_trans(r);
        }
        r = headMri.apply_trans(r);
        largest = std::max(largest, (positions->rr().row(static_cast<Eigen::Index>(i)) - r.row(0)).norm());
    }
    CHECK(largest < 1e-6f);
    CHECK((positions->rr() - inverse->rr()).cwiseAbs().maxCoeff() < 1e-6f);

    // Wrong input
    CHECK(!GeometryInfo::channelPositionsInMri(info, {static_cast<int>(info.chs.size())}, headMri).has_value());
    CHECK(!GeometryInfo::channelPositionsInMri(info, channels, info.dev_head_t).has_value());
    for (int ch = 0; ch < std::ssize(info.chs); ++ch) {
        if (info.chs[static_cast<std::size_t>(ch)].kind == FIFFV_STIM_CH) {
            CHECK(!GeometryInfo::channelPositionsInMri(info, {ch}, headMri).has_value());
            break;
        }
    }
    Info noDevice = info;
    noDevice.dev_head_t = Transform();
    CHECK(!GeometryInfo::channelPositionsInMri(noDevice, {channels.front()}, headMri).has_value());

    // The topomap projection: the vertex at the centre, the equator at its distance, 45 degrees at half of it
    const Point center{0.3, -0.2};
    const Point top = topomap_position(Eigen::Vector3d(0.0, 0.0, 0.09), center);
    const Point front = topomap_position(Eigen::Vector3d(0.0, 0.08, 0.0), center);
    const Point leftUp = topomap_position(Eigen::Vector3d(-0.1 / std::numbers::sqrt2, 0.0, 0.1 / std::numbers::sqrt2), center);
    CHECK(std::abs(top.x - center.x) < 1e-12 && std::abs(top.y - center.y) < 1e-12);
    CHECK(std::abs(front.x - center.x) < 1e-12 && std::abs(front.y - (center.y + 0.08)) < 1e-12);
    CHECK(std::abs(leftUp.x - (center.x - 0.05)) < 1e-12 && std::abs(leftUp.y - center.y) < 1e-12);
    std::printf("  %zu channels in MRI coordinates within %.2g m of the step by step transformation\n", channels.size(), static_cast<double>(largest));
}

//=============================================================================================================

/** Whether @p result failed as a frame mismatch: ErrorCode::InvalidArgument tagged [placement/frame-mismatch]. */
template<class T>
bool is_frame_mismatch(const Expected<T>& result)
{
    return !result && result.error().code == ErrorCode::InvalidArgument && std::string_view(result.error().what()).starts_with(placement_issue_tag(PlacementIssue::FrameMismatch));
}

void test_frames(const Info& info, const Transform& headMri, const std::array<FreeSurferSurface, 2>& white)
{
    // The EEG electrodes in head coordinates, the left white surface in MRI coordinates
    PositionSet electrodes(FIFFV_COORD_HEAD);
    for (const ChannelInfo& ch : info.chs) {
        if (ch.kind == FIFFV_EEG_CH) {
            CHECK(electrodes.append(Position(ch.chpos.r0, ch.coord_frame)).has_value());
        }
    }
    const PositionSet surface(white[0].rr(), FIFFV_COORD_MRI);
    CHECK(electrodes.size() == 60);

    // Head-frame electrodes are not drawn on the MRI-frame surface, nor combined with its vertices
    CHECK(is_frame_mismatch(GeometryInfo::projectSensors(surface, electrodes)));
    PositionSet combined = surface;
    CHECK(is_frame_mismatch(combined.append(electrodes)) && combined.size() == surface.size());

    // Moved with the head to MRI transform they project onto the vertices the coordinates in MRI give
    const auto inMri = headMri.apply(electrodes);
    CHECK(inMri.has_value());
    if (inMri) {
        const auto projected = GeometryInfo::projectSensors(surface, *inMri);
        const auto direct = GeometryInfo::projectSensors(surface, PositionSet(headMri.apply_trans(electrodes.rr()), FIFFV_COORD_MRI));
        CHECK(projected.has_value() && direct.has_value() && *projected == *direct && projected->size() == 60);
        CHECK(combined.append(*inMri).has_value() && combined.size() == surface.size() + 60);
    }

    // The scene takes sensors in head (moved by the view) or MRI coordinates, not MEG sensors still in device ones
    BrainSceneTree tree;
    const std::vector<BrainSceneTree::Sensor> sensors{{"MEG 0111", {info.chs.front().chpos.r0, 0.01f, std::nullopt}, Color{100, 100, 100}}};
    CHECK(is_frame_mismatch(tree.addSensors("MEG/Grad", sensors, FIFFV_COORD_DEVICE)));
    CHECK(tree.addSensors("EEG", sensors, FIFFV_COORD_HEAD).has_value());

    // Digitizer points all in one frame: head points with MRI fiducials in one call are refused
    std::vector<DigPoint> points(2);
    points[0].kind = FIFFV_POINT_CARDINAL;
    points[0].ident = FIFFV_POINT_NASION;
    points[0].coord_frame = FIFFV_COORD_HEAD;
    points[1] = points[0];
    points[1].coord_frame = FIFFV_COORD_MRI;
    CHECK(is_frame_mismatch(tree.addDigitizerData(points)));
    points[1].coord_frame = FIFFV_COORD_HEAD;
    CHECK(tree.addDigitizerData(points).has_value());

    // A placement record states its positions in one frame and refuses a point of another
    FigurePlacement placement(FIFFV_COORD_MRI);
    placement.add("vertex").on_vertex(0, VertexIndex(10)).at(surface.at(10));
    CHECK(placement.to_json().has_value());
    placement.add("electrode").at(electrodes.at(0));
    CHECK(is_frame_mismatch(placement.to_json()));

    // A network of nodes in device coordinates is not drawn; one in head coordinates moves to MRI with the transform
    ConnectivityNetwork network;
    network.add_node(Eigen::Vector3f(0.0f, 0.0f, 0.05f));
    network.add_node(Eigen::Vector3f(0.0f, 0.05f, 0.05f));
    network.set_frame(FIFFV_COORD_DEVICE);
    CHECK(is_frame_mismatch(network.transformed(headMri)));
    BrainSceneView view;
    CHECK(!view.loadNetwork(network, "device"));
    network.set_frame(FIFFV_COORD_HEAD);
    const auto moved = network.transformed(headMri);
    CHECK(moved.has_value() && moved->frame() == FIFFV_COORD_MRI);
    if (moved) {
        CHECK((moved->nodes()[1].position() - headMri.apply_trans(Eigen::MatrixX3f(Eigen::RowVector3f(0.0f, 0.05f, 0.05f))).row(0).transpose()).norm() < 1e-7f);
    }
    std::printf("  frames: head-frame sensors refused on the MRI surface, accepted once transformed; device sensors, mixed digitizer frames, "
                "a record of two frames and a device-frame network refused\n");
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const std::filesystem::path data = data_root() / "mne-cpp-test-data";
    const std::filesystem::path subjects = data / "subjects";
    const Forward fwd(data / "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif");
    const FreeSurferAnnotationSet aparc("sample", 2, "aparc", subjects);
    const std::array<FreeSurferSurface, 2> white{FreeSurferSurface("sample", 0, "white", subjects), FreeSurferSurface("sample", 1, "white", subjects)};
    if (fwd.empty() || aparc.size() != 2 || white[0].rr().rows() == 0 || white[1].rr().rows() == 0) {
        std::fprintf(stderr, "the forward solution, white surfaces and aparc annotations of mne-cpp-test-data are missing in %s\n", data.string().c_str());
        return 1;
    }
    const Forward clustered = fwd.cluster_forward_solution(aparc, 20);
    std::printf("SourceSpaces::locate:\n");
    test_locate(fwd, clustered);
    std::printf("map_source_values:\n");
    test_placement(fwd, clustered, white);
    test_errors(fwd, clustered, white);
    if (const std::optional<std::filesystem::path> sample = sample_subjects()) {
        test_shared_vertices(clustered, white, *sample);
    } else {
        std::printf("SKIP inflated surfaces: the MNE sample data set is not installed\n");
    }
    std::printf("source_value_matrix:\n");
    test_value_matrix(fwd, clustered, white);
    std::printf("BrainSceneView::loadSourceEstimate:\n");
    test_scene_view(fwd, clustered, white);

    std::printf("Sensors:\n");
    const Evoked evoked = read_evoked(data / "MEG/sample/sample_audvis-ave.fif", 0).value();
    const auto headMri = read_trans(data / "MEG/sample/all-trans.fif", FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    CHECK(headMri.has_value());
    if (headMri) {
        test_sensors(evoked.info, *headMri);
        std::printf("Frames:\n");
        test_frames(evoked.info, *headMri, white);
    }

    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
