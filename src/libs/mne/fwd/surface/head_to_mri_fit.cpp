//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     head_to_mri_fit.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of HeadToMriFit and of the head surface and MRI fiducial helpers of the coregistration.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "head_to_mri_fit.h"
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/dig_point.h>
#include <mne/core/dig_point_set.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/math/linalg_kernels.h>
#include <mne/math/math_global.h>
#include <mne/mri/mri_volume.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Eigenvalues>
#include <Eigen/Geometry>
#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER CLASSES
//=============================================================================================================

/**
 * The scalp with a k-d tree of its vertices: the nearest vertex of a point, exactly, as scipy's cKDTree finds it for
 * MNE-Python's _DistanceQuery.
 */
class HeadToMriFit::Scalp
{
public:
    explicit Scalp(Eigen::MatrixX3d vertices)
    : m_rr(std::move(vertices))
    , m_order(static_cast<std::size_t>(m_rr.rows()))
    , m_axis(static_cast<std::size_t>(m_rr.rows()), 0)
    {
        std::iota(m_order.begin(), m_order.end(), 0);
        build(0, m_order.size());
    }

    const Eigen::MatrixX3d& vertices() const
    {
        return m_rr;
    }

    /** @return The nearest vertex of @p point and its squared distance. */
    std::pair<int, double> nearest(const Eigen::Vector3d& point) const
    {
        std::pair<int, double> best{-1, std::numeric_limits<double>::max()};
        search(point, 0, m_order.size(), best);
        return best;
    }

private:
    void build(std::size_t begin, std::size_t end)
    {
        if (end - begin <= 1) {
            return;
        }
        // Split at the median of the widest axis
        Eigen::Vector3d low = Eigen::Vector3d::Constant(std::numeric_limits<double>::max());
        Eigen::Vector3d high = Eigen::Vector3d::Constant(std::numeric_limits<double>::lowest());
        for (std::size_t i = begin; i < end; ++i) {
            const Eigen::Vector3d p = m_rr.row(m_order[i]).transpose();
            low = low.cwiseMin(p);
            high = high.cwiseMax(p);
        }
        int axis = 0;
        (high - low).maxCoeff(&axis);
        const std::size_t middle = begin + (end - begin) / 2;
        std::nth_element(m_order.begin() + static_cast<std::ptrdiff_t>(begin), m_order.begin() + static_cast<std::ptrdiff_t>(middle),
                         m_order.begin() + static_cast<std::ptrdiff_t>(end), [this, axis](int a, int b) { return m_rr(a, axis) < m_rr(b, axis); });
        m_axis[middle] = axis;
        build(begin, middle);
        build(middle + 1, end);
    }

    void search(const Eigen::Vector3d& point, std::size_t begin, std::size_t end, std::pair<int, double>& best) const
    {
        if (begin >= end) {
            return;
        }
        const std::size_t middle = begin + (end - begin) / 2;
        const int vertex = m_order[middle];
        const double d2 = (m_rr.row(vertex).transpose() - point).squaredNorm();
        if (d2 < best.second || (d2 == best.second && vertex < best.first)) {
            best = {vertex, d2};
        }
        if (end - begin == 1) {
            return;
        }
        const int axis = m_axis[middle];
        const double diff = point(axis) - m_rr(vertex, axis);
        const bool left = diff < 0.0;
        search(point, left ? begin : middle + 1, left ? middle : end, best);
        if (diff * diff <= best.second) {
            search(point, left ? middle + 1 : begin, left ? end : middle, best);
        }
    }

    Eigen::MatrixX3d m_rr;
    std::vector<int> m_order;
    std::vector<int> m_axis;
};

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

/** The rotation of MNE-Python's rotation3d(x, y, z): Rz(z) Ry(y) Rx(x). */
Eigen::Matrix3d rotation3d(const Eigen::Vector3d& angles)
{
    const double cx = std::cos(angles.x());
    const double cy = std::cos(angles.y());
    const double cz = std::cos(angles.z());
    const double sx = std::sin(angles.x());
    const double sy = std::sin(angles.y());
    const double sz = std::sin(angles.z());
    Eigen::Matrix3d r;
    r << cy * cz, -cx * sz + sx * sy * cz, sx * sz + cx * sy * cz, //
        cy * sz, cx * cz + sx * sy * sz, -sx * cz + cx * sy * sz,  //
        -sy, sx * cy, cx * cy;
    return r;
}

/** The Euler angles of a unit quaternion (w, x, y, z), as MNE-Python's _quat_to_euler. */
Eigen::Vector3d euler_of(double w, double x, double y, double z)
{
    return {std::atan2(2.0 * (w * x + y * z), 1.0 - 2.0 * (x * x + y * y)), std::asin(std::clamp(2.0 * (w * y - x * z), -1.0, 1.0)),
            std::atan2(2.0 * (w * z + x * y), 1.0 - 2.0 * (y * y + z * z))};
}

/** The unit quaternion of a rotation with a real part of at least 0, as MNE-Python's rot_to_quat. */
Eigen::Quaterniond quaternion_of(const Eigen::Matrix3d& rotation)
{
    Eigen::Quaterniond q(rotation);
    q.normalize();
    if (q.w() < 0.0) {
        q.coeffs() = -q.coeffs();
    }
    return q;
}

/** The angle between two rotations in degrees, as MNE-Python's _angle_between_quats. */
double angle_between(const Eigen::Matrix3d& a, const Eigen::Matrix3d& b)
{
    const Eigen::Quaterniond z = quaternion_of(a).conjugate() * quaternion_of(b);
    return 2.0 * std::atan2(z.vec().norm(), std::abs(z.w())) * 180.0 / std::numbers::pi;
}

/** The rigid transform from @p p to @p x that minimises the weighted squared distances, as MNE-Python's
 *  _fit_matched_points (Horn 1987, in the notation of Besl and McKay 1992): Euler angles and translation. */
std::pair<Eigen::Vector3d, Eigen::Vector3d> fit_matched_points(const Eigen::MatrixX3d& p, const Eigen::MatrixX3d& x, const Eigen::VectorXd& weights)
{
    const Eigen::VectorXd w = weights / weights.sum();
    const Eigen::Vector3d muP = (w.transpose() * p).transpose();
    const Eigen::Vector3d muX = (w.transpose() * x).transpose();
    const Eigen::Matrix3d sigma = p.transpose() * (x.array().colwise() * w.array()).matrix() - muP * muX.transpose();
    const Eigen::Matrix3d a = sigma - sigma.transpose();
    const Eigen::Vector3d delta(a(1, 2), a(2, 0), a(0, 1));
    const double trace = sigma.trace();
    Eigen::Matrix4d q;
    q(0, 0) = trace;
    q.block<1, 3>(0, 1) = delta.transpose();
    q.block<3, 1>(1, 0) = delta;
    q.block<3, 3>(1, 1) = sigma + sigma.transpose() - trace * Eigen::Matrix3d::Identity();
    const Eigen::SelfAdjointEigenSolver<Eigen::Matrix4d> solver(q);
    Eigen::Vector4d v = solver.eigenvectors().col(3);
    if (v(0) < 0.0) {
        v = -v;
    }
    // The real part as MNE-Python recovers it from the vector part
    const double real = std::sqrt(std::max(1.0 - v.tail<3>().squaredNorm(), 0.0));
    const Eigen::Quaterniond quat(real, v(1), v(2), v(3));
    const Eigen::Matrix3d rot = quat.toRotationMatrix();
    return {euler_of(real, v(1), v(2), v(3)), muX - rot * muP};
}

Eigen::MatrixX3d rows_of(const std::vector<Eigen::Vector3d>& points)
{
    Eigen::MatrixX3d m(static_cast<Eigen::Index>(points.size()), 3);
    for (std::size_t i = 0; i < points.size(); ++i) {
        m.row(static_cast<Eigen::Index>(i)) = points[i].transpose();
    }
    return m;
}

Eigen::MatrixX3d transformed(const Eigen::Matrix4d& t, const Eigen::MatrixX3d& points)
{
    return ((points * t.block<3, 3>(0, 0).transpose()).rowwise() + t.block<3, 1>(0, 3).transpose()).eval();
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Expected<HeadToMriFit> HeadToMriFit::create(const Eigen::MatrixX3d& scalp, const DigPointSet& digitization, const Eigen::Matrix3d& mri_fiducials)
{
    if (scalp.rows() == 0) {
        return fail(ErrorCode::InvalidArgument, "the scalp has no vertices");
    }
    HeadToMriFit fit;
    std::array<bool, 3> cardinal{false, false, false};
    std::vector<Eigen::Vector3d> headShape;
    std::vector<Eigen::Vector3d> eeg;
    std::vector<Eigen::Vector3d> hpi;
    for (const DigPoint& point : digitization) {
        const Eigen::Vector3d r(point.r[0], point.r[1], point.r[2]);
        const bool used = point.kind == FIFFV_POINT_CARDINAL || point.kind == FIFFV_POINT_EXTRA || point.kind == FIFFV_POINT_EEG || point.kind == FIFFV_POINT_HPI;
        if (used && point.coord_frame != FIFFV_COORD_HEAD) {
            return fail(ErrorCode::InvalidArgument, "the digitized points must be in head coordinates; one is in frame {}", point.coord_frame);
        }
        switch (point.kind) {
            case FIFFV_POINT_CARDINAL:
                // Idents 1, 2, 3: LPA, nasion, RPA; the last of each counts, as in MNE-Python
                if (point.ident >= FIFFV_POINT_LPA && point.ident <= FIFFV_POINT_RPA) {
                    fit.m_headFiducials.row(point.ident - FIFFV_POINT_LPA) = r.transpose();
                    cardinal[static_cast<std::size_t>(point.ident - FIFFV_POINT_LPA)] = true;
                }
                break;
            case FIFFV_POINT_EXTRA:
                headShape.push_back(r);
                break;
            case FIFFV_POINT_EEG:
                eeg.push_back(r);
                break;
            case FIFFV_POINT_HPI:
                hpi.push_back(r);
                break;
            default:
                break;
        }
    }
    if (!std::ranges::all_of(cardinal, std::identity())) {
        return fail(ErrorCode::InvalidArgument, "the digitization lacks a cardinal point: LPA, nasion and RPA are needed");
    }
    fit.m_scalp = std::make_shared<const Scalp>(scalp);
    fit.m_headShape = rows_of(headShape);
    fit.m_eeg = rows_of(eeg);
    fit.m_hpi = rows_of(hpi);
    fit.m_kept.assign(headShape.size(), true);
    fit.m_mriFiducials = mri_fiducials;
    return fit;
}

//=============================================================================================================

const Eigen::MatrixX3d& HeadToMriFit::scalp() const
{
    return m_scalp->vertices();
}

//=============================================================================================================

void HeadToMriFit::setParameters(const Eigen::Vector3d& rotation, const Eigen::Vector3d& translation)
{
    setParametersTracked(rotation, translation);
}

//=============================================================================================================

void HeadToMriFit::setParametersTracked(const Eigen::Vector3d& rotation, const Eigen::Vector3d& translation)
{
    m_lastRotation = m_rotation;
    m_lastTranslation = m_translation;
    m_rotation = rotation;
    m_translation = translation;
}

//=============================================================================================================

void HeadToMriFit::setHeadToMri(const Eigen::Matrix4d& head_to_mri)
{
    // MRI to head is the inverse: R = (head to MRI rotation)^T, t = -R (head to MRI translation)
    const Eigen::Matrix3d rot = head_to_mri.block<3, 3>(0, 0).transpose();
    const Eigen::Quaterniond q = quaternion_of(rot);
    setParametersTracked(euler_of(q.w(), q.x(), q.y(), q.z()), -rot * head_to_mri.block<3, 1>(0, 3));
}

//=============================================================================================================

Eigen::Matrix4d HeadToMriFit::headToMri() const
{
    const Eigen::Matrix3d rot = rotation3d(m_rotation);
    Eigen::Matrix4d t = Eigen::Matrix4d::Identity();
    t.block<3, 3>(0, 0) = rot.transpose();
    t.block<3, 1>(0, 3) = -rot.transpose() * m_translation;
    return t;
}

//=============================================================================================================

Transform HeadToMriFit::headToMriTransform() const
{
    Transform trans(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, Eigen::Matrix4f(headToMri().cast<float>()), true);
    Transform::add_inverse(trans);
    return trans;
}

//=============================================================================================================

void HeadToMriFit::fitFiducials(double lpa, double nasion, double rpa)
{
    m_weights.lpa = lpa;
    m_weights.nasion = nasion;
    m_weights.rpa = rpa;
    const auto [rotation, translation] = fit_matched_points(m_mriFiducials, m_headFiducials, Eigen::Vector3d(lpa, nasion, rpa));
    setParametersTracked(rotation, translation);
}

//=============================================================================================================

int HeadToMriFit::fitIcp(int iterations, const HeadToMriWeights& weights, const std::function<bool(int, int)>& progress)
{
    m_weights = weights;
    int done = 0;
    for (int iteration = 0; iteration < iterations; ++iteration) {
        const Pairs matched = pairs();
        if (matched.weights.size() == 0 || matched.weights.sum() <= 0.0) {
            break;
        }
        const auto [rotation, translation] = fit_matched_points(matched.mri, matched.head, matched.weights);
        setParametersTracked(rotation, translation);
        ++done;
        const double move = (m_lastTranslation - m_translation).norm() * 1000.0;
        const double angle = angle_between(rotation3d(m_rotation), rotation3d(m_lastRotation));
        if (progress && !progress(iteration + 1, iterations)) {
            break;
        }
        if (angle <= 0.2 && move <= 0.2) {
            break;
        }
    }
    return done;
}

//=============================================================================================================

int HeadToMriFit::omitHeadShapePoints(double distance)
{
    if (distance <= 0.0) {
        return omittedCount();
    }
    const Eigen::MatrixX3d inMri = transformed(headToMri(), m_headShape);
    for (Eigen::Index i = 0; i < inMri.rows(); ++i) {
        m_kept[static_cast<std::size_t>(i)] = std::sqrt(m_scalp->nearest(inMri.row(i).transpose()).second) <= distance;
    }
    return omittedCount();
}

//=============================================================================================================

void HeadToMriFit::includeAllHeadShapePoints()
{
    std::ranges::fill(m_kept, true);
}

//=============================================================================================================

std::vector<int> HeadToMriFit::omittedHeadShapePoints() const
{
    std::vector<int> omitted;
    for (std::size_t i = 0; i < m_kept.size(); ++i) {
        if (!m_kept[i]) {
            omitted.push_back(static_cast<int>(i));
        }
    }
    return omitted;
}

//=============================================================================================================

void HeadToMriFit::setOmittedHeadShapePoints(const std::vector<int>& indices)
{
    includeAllHeadShapePoints();
    for (const int index : indices) {
        if (index >= 0 && static_cast<std::size_t>(index) < m_kept.size()) {
            m_kept[static_cast<std::size_t>(index)] = false;
        }
    }
}

//=============================================================================================================

void HeadToMriFit::reset()
{
    setParametersTracked(Eigen::Vector3d::Zero(), Eigen::Vector3d::Zero());
    includeAllHeadShapePoints();
}

//=============================================================================================================

int HeadToMriFit::omittedCount() const
{
    return static_cast<int>(std::ranges::count(m_kept, false));
}

//=============================================================================================================

Eigen::MatrixX3d HeadToMriFit::keptHeadShape() const
{
    Eigen::MatrixX3d kept(omittedCount() == 0 ? m_headShape.rows() : m_headShape.rows() - omittedCount(), 3);
    Eigen::Index row = 0;
    for (Eigen::Index i = 0; i < m_headShape.rows(); ++i) {
        if (m_kept[static_cast<std::size_t>(i)]) {
            kept.row(row++) = m_headShape.row(i);
        }
    }
    return kept;
}

//=============================================================================================================

HeadToMriFit::Pairs HeadToMriFit::pairs() const
{
    // The points and their partners on the scalp as MNE-Python's Coregistration._setup_icp lists them
    const Eigen::Matrix4d toMri = headToMri();
    std::vector<Eigen::Vector3d> head;
    std::vector<Eigen::Vector3d> mri;
    std::vector<double> weights;
    const auto add_nearest = [&](const Eigen::MatrixX3d& points, double weight) {
        const Eigen::MatrixX3d inMri = transformed(toMri, points);
        for (Eigen::Index i = 0; i < points.rows(); ++i) {
            head.emplace_back(points.row(i).transpose());
            mri.emplace_back(m_scalp->vertices().row(m_scalp->nearest(inMri.row(i).transpose()).first).transpose());
            weights.push_back(weight);
        }
    };
    const Eigen::MatrixX3d kept = keptHeadShape();
    if (kept.rows() > 0 && m_weights.head_shape > 0.0) {
        add_nearest(kept, m_weights.head_shape);
    }
    const std::array<double, 3> fiducialWeights{m_weights.lpa, m_weights.nasion, m_weights.rpa};
    for (int f = 0; f < 3; ++f) {
        // A fiducial takes part when it is known in both frames
        if (m_mriFiducials.row(f).isZero(0.0) || m_headFiducials.row(f).isZero(0.0)) {
            continue;
        }
        if (m_match == FiducialMatch::Matched) {
            head.emplace_back(m_headFiducials.row(f).transpose());
            mri.emplace_back(m_mriFiducials.row(f).transpose());
            weights.push_back(fiducialWeights[static_cast<std::size_t>(f)]);
        } else {
            add_nearest(m_headFiducials.row(f), fiducialWeights[static_cast<std::size_t>(f)]);
        }
    }
    if (m_eeg.rows() > 0 && m_weights.eeg > 0.0) {
        add_nearest(m_eeg, m_weights.eeg);
    }
    if (m_hpi.rows() > 0 && m_weights.hpi > 0.0) {
        add_nearest(m_hpi, m_weights.hpi);
    }
    return Pairs{rows_of(head), rows_of(mri), Eigen::Map<const Eigen::VectorXd>(weights.data(), static_cast<Eigen::Index>(weights.size()))};
}

//=============================================================================================================

Eigen::VectorXd HeadToMriFit::distances() const
{
    const Pairs matched = pairs();
    return (transformed(headToMri(), matched.head) - matched.mri).rowwise().norm();
}

//=============================================================================================================

Eigen::Vector3d HeadToMriFit::fiducialDistances() const
{
    return (transformed(headToMri(), m_headFiducials) - m_mriFiducials).rowwise().norm();
}

//=============================================================================================================

Eigen::VectorXd HeadToMriFit::scalpDistances(const Eigen::MatrixX3d& points) const
{
    Eigen::VectorXd result(points.rows());
    for (Eigen::Index i = 0; i < points.rows(); ++i) {
        result(i) = std::sqrt(m_scalp->nearest(points.row(i).transpose()).second);
    }
    return result;
}

//=============================================================================================================

std::vector<HeadPoint> HeadToMriFit::points() const
{
    const Eigen::Matrix4d toMri = headToMri();
    std::vector<HeadPoint> list;
    const auto add = [&](const Eigen::MatrixX3d& points, HeadPointKind kind) {
        const Eigen::MatrixX3d inMri = transformed(toMri, points);
        for (Eigen::Index i = 0; i < points.rows(); ++i) {
            HeadPoint point;
            point.kind = kind;
            point.index = static_cast<int>(i);
            point.head = points.row(i).transpose();
            point.mri = inMri.row(i).transpose();
            const auto [vertex, d2] = m_scalp->nearest(point.mri);
            point.nearest = vertex;
            point.distance = std::sqrt(d2);
            point.omitted = kind == HeadPointKind::HeadShape && !m_kept[static_cast<std::size_t>(i)];
            list.push_back(point);
        }
    };
    add(m_headShape, HeadPointKind::HeadShape);
    add(m_headFiducials.row(0), HeadPointKind::Lpa);
    add(m_headFiducials.row(1), HeadPointKind::Nasion);
    add(m_headFiducials.row(2), HeadPointKind::Rpa);
    add(m_eeg, HeadPointKind::Eeg);
    add(m_hpi, HeadPointKind::Hpi);
    return list;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::filesystem::path mne::find_head_surface(const std::filesystem::path& subjects_dir, const std::string& subject, bool high_resolution)
{
    const std::filesystem::path dir = subjects_dir / path_from_utf8(subject);
    const std::vector<std::filesystem::path> candidates = high_resolution
        ? std::vector<std::filesystem::path>{dir / "bem" / path_from_utf8(subject + "-head-dense.fif"),
                                             dir / "surf" / "lh.seghead", dir / "surf" / "lh.smseghead"}
        : std::vector<std::filesystem::path>{dir / "bem" / "outer_skin.surf",
                                             dir / "bem" / path_from_utf8(subject + "-head-sparse.fif"),
                                             dir / "bem" / path_from_utf8(subject + "-head.fif")};
    std::error_code error;
    for (const std::filesystem::path& candidate : candidates) {
        if (std::filesystem::exists(candidate, error)) {
            return candidate;
        }
    }
    return {};
}

//=============================================================================================================

Expected<BEMSurface> mne::read_head_surface(const std::filesystem::path& path)
{
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        return fail(ErrorCode::NotFound, "cannot find the head surface {}", utf8_from_path(path));
    }
    if (path.extension() == ".fif") {
        Expected<BEMSurfaceSet> set = BEMSurfaceSet::read(path, false);
        if (!set) {
            return std::unexpected(set.error());
        }
        for (const BEMSurface& surface : *set) {
            if (surface.id == FIFFV_BEM_SURF_ID_HEAD || set->size() == 1) {
                if (surface.coord_frame != FIFFV_COORD_MRI) {
                    return fail(ErrorCode::InvalidArgument, "the head surface of {} is in frame {}, not in MRI coordinates", utf8_from_path(path), surface.coord_frame);
                }
                return surface;
            }
        }
        return fail(ErrorCode::Format, "{} holds no head surface", utf8_from_path(path));
    }
    Expected<FreeSurferSurface::Geometry> mesh = FreeSurferSurface::read_geometry(path);
    if (!mesh) {
        return std::unexpected(mesh.error());
    }
    BEMSurface surface;
    surface.id = FIFFV_BEM_SURF_ID_HEAD;
    surface.sigma = 1.0f;
    surface.coord_frame = FIFFV_COORD_MRI;
    surface.np = static_cast<int>(mesh->rr.rows());
    surface.ntri = static_cast<int>(mesh->tris.rows());
    surface.rr = mesh->rr;
    surface.itris = mesh->tris;
    surface.add_geometry_info();
    return surface;
}

//=============================================================================================================

Expected<Eigen::MatrixX3d> mne::read_scalp_vertices(const std::filesystem::path& path)
{
    if (path.extension() == ".fif") {
        Expected<BEMSurface> surface = read_head_surface(path);
        if (!surface) {
            return std::unexpected(surface.error());
        }
        return Eigen::MatrixX3d(surface->rr.cast<double>());
    }
    Expected<FreeSurferSurface::Geometry> mesh = FreeSurferSurface::read_geometry(path);
    if (!mesh) {
        return std::unexpected(mesh.error());
    }
    // MNE-Python reads the stored millimetres in double precision and scales them
    return Eigen::MatrixX3d(mesh->rr_mm * 1e-3);
}

//=============================================================================================================

std::filesystem::path mne::find_mri_fiducials(const std::filesystem::path& subjects_dir, const std::string& subject)
{
    const std::filesystem::path bem = subjects_dir / path_from_utf8(subject) / "bem";
    std::error_code error;
    if (const std::filesystem::path standard = bem / path_from_utf8(subject + "-fiducials.fif"); std::filesystem::exists(standard, error)) {
        return standard;
    }
    std::vector<std::filesystem::path> found;
    for (std::filesystem::directory_iterator it(bem, error), end; !error && it != end; it.increment(error)) {
        if (utf8_from_path(it->path().filename()).ends_with("-fiducials.fif")) {
            found.push_back(it->path());
        }
    }
    std::ranges::sort(found);
    return found.empty() ? std::filesystem::path() : found.front();
}

//=============================================================================================================

Expected<Eigen::Matrix3d> mne::read_mri_fiducials(const std::filesystem::path& path)
{
    Expected<DigPointSet> dig = read_dig_fif(path);
    if (!dig) {
        return std::unexpected(dig.error());
    }
    Eigen::Matrix3d fiducials = Eigen::Matrix3d::Zero();
    std::array<bool, 3> found{false, false, false};
    for (const DigPoint& point : *dig) {
        if (point.kind != FIFFV_POINT_CARDINAL || point.ident < FIFFV_POINT_LPA || point.ident > FIFFV_POINT_RPA) {
            continue;
        }
        if (point.coord_frame != FIFFV_COORD_MRI) {
            return fail(ErrorCode::InvalidArgument, "the fiducials of {} are in frame {}, not in MRI coordinates", utf8_from_path(path), point.coord_frame);
        }
        fiducials.row(point.ident - FIFFV_POINT_LPA) = Eigen::Vector3d(point.r[0], point.r[1], point.r[2]).transpose();
        found[static_cast<std::size_t>(point.ident - FIFFV_POINT_LPA)] = true;
    }
    if (!std::ranges::all_of(found, std::identity())) {
        return fail(ErrorCode::InvalidArgument, "{} lacks a fiducial: LPA, nasion and RPA are needed", utf8_from_path(path));
    }
    return fiducials;
}

//=============================================================================================================

Expected<void> mne::write_mri_fiducials(const std::filesystem::path& path, const Eigen::Matrix3d& fiducials)
{
    std::error_code error;
    const std::filesystem::path dir = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
    if (!std::filesystem::is_directory(dir, error)) {
        return fail(ErrorCode::NotFound, "the folder {} does not exist", utf8_from_path(dir));
    }
    std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(path);
    if (!stream) {
        return fail(ErrorCode::Io, "cannot open {} for writing", utf8_from_path(path));
    }
    // As mne.io.write_fiducials: the frame once for the block, then the points
    stream->start_block(FIFFB_ISOTRAK);
    const fiff_int_t frame = FIFFV_COORD_MRI;
    stream->write_int(FIFF_MNE_COORD_FRAME, &frame);
    for (int f = 0; f < 3; ++f) {
        DigPoint point;
        point.kind = FIFFV_POINT_CARDINAL;
        point.ident = FIFFV_POINT_LPA + f;
        point.coord_frame = FIFFV_COORD_MRI;
        for (int c = 0; c < 3; ++c) {
            point.r[c] = static_cast<float>(fiducials(f, c));
        }
        stream->write_dig_point(point);
    }
    stream->end_block(FIFFB_ISOTRAK);
    stream->end_file();
    stream->close();
    return {};
}

//=============================================================================================================

Expected<Eigen::Matrix3d> mne::estimate_mri_fiducials(const std::filesystem::path& subjects_dir, const std::string& subject)
{
    Expected<Eigen::Matrix3d> fsaverage = read_mri_fiducials(resource_path("general/hpiAlignment/fsaverage-fiducials.fif"));
    if (!fsaverage) {
        return std::unexpected(fsaverage.error());
    }
    if (subject == "fsaverage") {
        return fsaverage;
    }
    Expected<Eigen::Matrix4d> mriToMni = read_mri_to_mni(subjects_dir, subject);
    if (!mriToMni) {
        return std::unexpected(mriToMni.error());
    }
    return transformed(mriToMni->inverse(), *fsaverage);
}

//=============================================================================================================

Expected<Eigen::Matrix4d> mne::read_mri_to_mni(const std::filesystem::path& subjects_dir, const std::string& subject)
{
    const std::filesystem::path mriDir = subjects_dir / path_from_utf8(subject) / "mri";
    const std::filesystem::path xfm = mriDir / "transforms" / "talairach.xfm";
    std::error_code error;
    if (!std::filesystem::exists(xfm, error)) {
        return fail(ErrorCode::NotFound, "cannot find {}: recon-all writes the Talairach transform", utf8_from_path(xfm));
    }
    auto linear = read_xfm(xfm);
    if (!linear) {
        return std::unexpected(linear.error());
    }
    const MatrixView<double> rasToMni(linear->data(), 4, 4);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        rasToMni[axis, 3] /= 1000.0;
    }
    std::filesystem::path volumeFile = mriDir / "orig.mgz";
    if (!std::filesystem::exists(volumeFile, error)) {
        volumeFile = mriDir / "T1.mgz";
    }
    MRIVolume volume;
    if (!std::filesystem::exists(volumeFile, error) || !volume.read(utf8_from_path(volumeFile))) {
        return fail(ErrorCode::NotFound, "cannot read {}: its header gives the scanner RAS of the MRI", utf8_from_path(volumeFile));
    }
    // MRI surface RAS -> scanner RAS from the header as mne's _read_mri_info computes it (in mm, the translation then
    // in m), then -> MNI305 by talairach.xfm, as mne.read_talxfm; its inverse maps the fsaverage fiducials
    const Eigen::Vector3d delta(volume.xsize, volume.ysize, volume.zsize);
    const Eigen::Vector3d half = Eigen::Vector3d(volume.width, volume.height, volume.depth).cwiseProduct(delta) / 2.0;
    Eigen::Matrix4d voxToMri;
    voxToMri << -delta(0), 0.0, 0.0, half(0), //
        0.0, 0.0, delta(2), -half(2),         //
        0.0, -delta(1), 0.0, half(1),         //
        0.0, 0.0, 0.0, 1.0;
    // vox2ras_tkr is single precision in mne
    voxToMri = voxToMri.cast<float>().cast<double>();
    Eigen::Matrix3f mdcScaledF;
    mdcScaledF.col(0) = volume.x_ras * volume.xsize;
    mdcScaledF.col(1) = volume.y_ras * volume.ysize;
    mdcScaledF.col(2) = volume.z_ras * volume.zsize;
    Eigen::Matrix3d mdc;
    mdc.col(0) = volume.x_ras.cast<double>();
    mdc.col(1) = volume.y_ras.cast<double>();
    mdc.col(2) = volume.z_ras.cast<double>();
    const Eigen::Vector3d centre = Eigen::Vector3d(volume.width, volume.height, volume.depth) / 2.0;
    Eigen::Matrix4d voxToRas = Eigen::Matrix4d::Identity();
    voxToRas.block<3, 3>(0, 0) = mdcScaledF.cast<double>();
    voxToRas.block<3, 1>(0, 3) = volume.c_ras.cast<double>() - mdc * delta.cwiseProduct(centre);
    Eigen::Matrix4d mriToRas = voxToRas * voxToMri.inverse();
    mriToRas.block<3, 1>(0, 3) *= 1e-3;
    static_assert(!Eigen::Matrix4d::IsRowMajor);
    Eigen::Matrix4d mriToMni;
    if (!linalg::matrix_product(rasToMni, MatrixView<const double>(mriToRas.data(), 4, 4), MatrixView<double>(mriToMni.data(), 4, 4))) {
        return fail(ErrorCode::InvalidArgument, "cannot compose the MRI to scanner RAS and scanner RAS to MNI transforms");
    }
    return mriToMni;
}

//=============================================================================================================

Expected<Eigen::Matrix4d> mne::estimate_talairach_rigid(const std::filesystem::path& subjects_dir, const std::string& subject)
{
    Expected<Eigen::Matrix4d> mriToMni = read_mri_to_mni(subjects_dir, subject);
    if (!mriToMni) {
        return std::unexpected(mriToMni.error());
    }
    // The unit axes, the origin and the half unit axes of MNI, as MNE-Python takes them, and where they lie in the MRI
    Eigen::Matrix<double, 7, 3> mni;
    mni << 1.0, 0.0, 0.0, //
        0.0, 1.0, 0.0,    //
        0.0, 0.0, 1.0,    //
        0.0, 0.0, 0.0,    //
        0.5, 0.0, 0.0,    //
        0.0, 0.5, 0.0,    //
        0.0, 0.0, 0.5;
    const Eigen::Matrix4d mniToMri = mriToMni->inverse();
    const Eigen::Matrix<double, 7, 3> mri = ((mni * mniToMri.topLeftCorner<3, 3>().transpose()).rowwise() + mniToMri.topRightCorner<3, 1>().transpose()).eval();
    // MRI -> MNI fitted as translation * rotation * scaling, the rotation about z, y and x as mne.transforms.rotation,
    // by Levenberg-Marquardt from the identity, as mne.coreg.fit_matched_points(scale=3) with scipy's leastsq
    using Params = Eigen::Matrix<double, 9, 1>;
    const auto transform_of = [](const Params& p) {
        Eigen::Matrix4d t = Eigen::Matrix4d::Identity();
        const Eigen::Matrix3d rotation =
            (Eigen::AngleAxisd(p(2), Eigen::Vector3d::UnitZ()) * Eigen::AngleAxisd(p(1), Eigen::Vector3d::UnitY()) * Eigen::AngleAxisd(p(0), Eigen::Vector3d::UnitX()))
                .toRotationMatrix();
        t.topLeftCorner<3, 3>() = rotation * p.tail<3>().asDiagonal();
        t.topRightCorner<3, 1>() = p.segment<3>(3);
        return t;
    };
    const auto residuals = [&](const Params& p) {
        const Eigen::Matrix4d t = transform_of(p);
        Eigen::Matrix<double, 21, 1> r;
        for (Eigen::Index i = 0; i < 7; ++i) {
            r.segment<3>(3 * i) = mni.row(i).transpose() - (t.topLeftCorner<3, 3>() * mri.row(i).transpose() + t.topRightCorner<3, 1>());
        }
        return r;
    };
    Params p;
    p << 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0;
    Eigen::Matrix<double, 21, 1> r = residuals(p);
    double cost = r.squaredNorm();
    double damping = 1e-3;
    for (int iteration = 0; iteration < 200 && cost > 0.0; ++iteration) {
        Eigen::Matrix<double, 21, 9> jacobian;
        for (Eigen::Index j = 0; j < 9; ++j) {
            const double h = 1e-7 * std::max(1.0, std::abs(p(j)));
            Params up = p;
            Params down = p;
            up(j) += h;
            down(j) -= h;
            jacobian.col(j) = (residuals(up) - residuals(down)) / (2.0 * h);
        }
        const Eigen::Matrix<double, 9, 9> normal = jacobian.transpose() * jacobian;
        const Params gradient = jacobian.transpose() * r;
        bool improved = false;
        Params step = Params::Zero();
        while (!improved && damping < 1e12) {
            Eigen::Matrix<double, 9, 9> damped = normal;
            damped.diagonal() *= 1.0 + damping;
            step = damped.ldlt().solve(-gradient);
            const Eigen::Matrix<double, 21, 1> candidate = residuals(p + step);
            if (candidate.squaredNorm() < cost) {
                p += step;
                r = candidate;
                cost = candidate.squaredNorm();
                damping = std::max(damping / 10.0, 1e-12);
                improved = true;
            } else {
                damping *= 10.0;
            }
        }
        if (!improved || step.norm() < 1e-13) {
            break;
        }
    }
    Params rigid = p;
    rigid.tail<3>().setOnes();
    return transform_of(rigid);
}
