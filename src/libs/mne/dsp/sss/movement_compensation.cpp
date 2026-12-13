//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     movement_compensation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Maxwell movement compensation implementation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "movement_compensation.h"

#include <mne/base/byte_stream.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/annotations.h>
#include <mne/core/constants.h>
#include <mne/core/transform.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The scalar part of a unit quaternion from its vector part, as mne.transforms._quat_real. */
double quat_real(const Vector3d& q)
{
    return std::sqrt(std::max(1.0 - q.squaredNorm(), 0.0));
}

/** The vector part (q1, q2, q3) of the rotation of a head position, its scalar part made non-negative. */
Vector3d quat_vector(const Quaterniond& rotation)
{
    const Vector3d v = rotation.vec();
    return rotation.w() < 0.0 ? Vector3d(-v) : v;
}

/** mne.transforms.quat_to_rot of the vector part of a unit quaternion. */
Matrix3d quat_to_rot(const Vector3d& q)
{
    const double b = q.x();
    const double c = q.y();
    const double d = q.z();
    const double aa = std::max(1.0 - b * b - c * c - d * d, 0.0);
    const double a = std::sqrt(aa);
    Matrix3d rotation;
    rotation << aa + b * b - c * c - d * d, 2 * b * c - 2 * a * d, 2 * b * d + 2 * a * c, 2 * b * c + 2 * a * d, aa + c * c - b * b - d * d,
        2 * c * d - 2 * a * b, 2 * b * d - 2 * a * c, 2 * c * d + 2 * a * b, aa + d * d - b * b - c * c;
    return rotation;
}

/** The rotation angle from @p one to @p two, as mne.transforms._angle_between_quats. */
double angle_between_quats(const Vector3d& one, const Vector3d& two)
{
    const Vector3d x = -one;
    const double w1 = quat_real(x);
    const double w2 = quat_real(two);
    Vector3d z(w1 * two.x() + x.x() * w2 + x.y() * two.z() - x.z() * two.y(),
               w1 * two.y() - x.x() * two.z() + x.y() * w2 + x.z() * two.x(),
               w1 * two.z() + x.x() * two.y() - x.y() * two.x() + x.z() * w2);
    if (w1 * w2 - x.dot(two) < 0.0) {
        z = -z;
    }
    return 2.0 * std::atan2(z.norm(), quat_real(z));
}

/** The annotations of the runs of @p mask, from times[first] to times[last + 1], as mne's _annotations_from_mask. */
void annotate_runs(const std::vector<bool>& mask,
                   const std::vector<double>& times,
                   const std::string& description,
                   std::vector<std::tuple<double, double, std::string>>& out)
{
    for (std::size_t i = 0; i < mask.size();) {
        if (!mask[i]) {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < mask.size() && mask[end]) {
            ++end;
        }
        out.emplace_back(times[i], times[end] - times[i], description);
        i = end;
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MatrixXd MovementCompensation::apply(const MatrixXd& matData,
                                     const Info& fiffInfo,
                                     const std::vector<HeadPosition>& headPos,
                                     double dSFreq,
                                     const MovementCompensationParams& params)
{
    if (headPos.empty()) {
        Log::warning("[MovementCompensation::apply] No head positions provided.");
        return matData;
    }

    const int nSamples = static_cast<int>(matData.cols());

    // Determine reference head position
    HeadPosition refPos;
    if (params.iRefIdx >= 0 && params.iRefIdx < std::ssize(headPos)) {
        refPos = headPos[params.iRefIdx];
    } else {
        // Mean position
        Vector3d meanTrans = Vector3d::Zero();
        for (const auto& hp : headPos) {
            meanTrans += hp.translation;
        }
        meanTrans /= static_cast<double>(headPos.size());
        refPos.translation = meanTrans;
        refPos.rotation = headPos[0].rotation; // Use first rotation as reference
    }

    // The device to head transform of a head position
    const auto at = [](const HeadPosition& position) {
        Eigen::Matrix4d trans = Eigen::Matrix4d::Identity();
        trans.topLeftCorner<3, 3>() = position.rotation.normalized().toRotationMatrix();
        trans.topRightCorner<3, 1>() = position.translation;
        return trans;
    };

    // The reconstruction at the reference position, as maxwell_filter(destination=...) with head_pos
    Info referenceInfo = fiffInfo;
    referenceInfo.dev_head_t = Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Eigen::Matrix4f(at(refPos).cast<float>()));
    Expected<MaxwellFilter::Basis> reference = MaxwellFilter::computeBasis(referenceInfo, params.maxwell, at(refPos));
    if (!reference) {
        Log::warning("[MovementCompensation::apply] {}", reference.error().what());
        return matData;
    }

    MatrixXd result = matData;
    for (int iSeg = 0; iSeg < std::ssize(headPos); ++iSeg) {
        int iStart = static_cast<int>(headPos[iSeg].dTime * dSFreq);
        int iEnd = iSeg + 1 < std::ssize(headPos) ? static_cast<int>(headPos[iSeg + 1].dTime * dSFreq) : nSamples;
        iStart = std::clamp(iStart, 0, nSamples);
        iEnd = std::clamp(iEnd, iStart, nSamples);
        if (iStart >= iEnd) {
            continue;
        }
        // The decomposition at the current position, reconstructed at the reference one
        Expected<MaxwellFilter::Basis> current = MaxwellFilter::computeBasis(fiffInfo, params.maxwell, at(headPos[iSeg]));
        if (!current) {
            Log::warning("[MovementCompensation::apply] {}", current.error().what());
            continue;
        }
        MaxwellFilter::Basis moved = *current;
        moved.S_recon = reference->S_recon;
        const MatrixXd segment = MaxwellFilter::apply(matData.middleCols(iStart, iEnd - iStart), moved);
        for (const int pick : moved.meg_picks) {
            result.row(pick).segment(iStart, iEnd - iStart) = segment.row(pick);
        }
    }

    return result;
}

//=============================================================================================================

Expected<std::vector<HeadPosition>> MovementCompensation::read_head_pos(const std::filesystem::path& path)
{
    const Expected<std::string> text = read_text_file(path);
    if (!text) {
        return std::unexpected(text.error());
    }
    std::vector<HeadPosition> positions;
    std::string_view rest = *text;
    for (bool header = true; !rest.empty(); header = false) {
        const std::size_t end = rest.find('\n');
        const std::string_view line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
        const std::vector<std::string_view> fields = split_whitespace(line);
        if (header || fields.empty() || fields.front().starts_with('#')) {
            continue;
        }
        std::array<double, 10> values{};
        bool ok = fields.size() == values.size();
        for (std::size_t k = 0; ok && k < values.size(); ++k) {
            const std::optional<double> value = to_double(fields[k]);
            ok = value.has_value();
            values[k] = value.value_or(0.0);
        }
        if (!ok) {
            return fail(ErrorCode::Format, "{} has no 10 head position values in line \"{}\"", utf8_from_path(path),
                        line);
        }
        HeadPosition& entry = positions.emplace_back();
        entry.dTime = values[0];
        const Vector3d q(values[1], values[2], values[3]);
        entry.rotation = Quaterniond(std::sqrt(std::max(0.0, 1.0 - q.squaredNorm())), q.x(), q.y(), q.z());
        entry.translation = Vector3d(values[4], values[5], values[6]);
        entry.dGof = values[7];
        entry.dError = values[8];
        entry.dVelocity = values[9];
    }
    return positions;
}

//=============================================================================================================

Expected<void> MovementCompensation::write_head_pos(const std::filesystem::path& path,
                                                    std::span<const HeadPosition> headPos)
{
    std::string text = " Time       q1       q2       q3       q4       q5       q6       g-value  error    velocity\n";
    for (const HeadPosition& entry : headPos) {
        // The file holds the quaternion with a non-negative scalar part: q and -q are the same rotation
        const Quaterniond q = entry.rotation.w() < 0.0 ? Quaterniond(-entry.rotation.coeffs()) : entry.rotation;
        std::format_to(std::back_inserter(text), " {: 9.3f}", entry.dTime);
        for (const double value : {q.x(), q.y(), q.z(), entry.translation.x(), entry.translation.y(),
                                   entry.translation.z(), entry.dGof, entry.dError, entry.dVelocity}) {
            std::format_to(std::back_inserter(text), " {: 8.5f}", value);
        }
        text += '\n';
    }
    return write_text_file(path, text);
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

HeadPositionTransforms mne::head_pos_to_trans_rot_t(std::span<const HeadPosition> head_pos)
{
    HeadPositionTransforms transforms;
    for (const HeadPosition& position : head_pos) {
        // quat_to_rot of (q1, q2, q3) with q0 = sqrt(1 - q1^2 - q2^2 - q3^2), the sign of q0 made non-negative
        transforms.translation.push_back(position.translation);
        transforms.rotation.push_back(quat_to_rot(quat_vector(position.rotation)));
        transforms.time.push_back(position.dTime);
    }
    return transforms;
}

//=============================================================================================================

Expected<Matrix4d> mne::compute_average_dev_head_t(std::span<const HeadPosition> head_pos,
                                                   double sfreq,
                                                   int first_samp,
                                                   Index n_times,
                                                   const Annotations* annotations)
{
    // Adapted from mne.preprocessing.compute_average_dev_head_t and _raw_hp_weights (MNE-Python, BSD-3-Clause).
    const auto fail = [](const std::string& why) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "compute_average_dev_head_t: " + why));
    };
    if (head_pos.empty() || sfreq <= 0.0 || n_times < 1) {
        return fail("no head positions or no samples");
    }
    const double firstTime = first_samp / sfreq;
    const double lastTime = static_cast<double>(n_times - 1) / sfreq;
    std::vector<const HeadPosition*> used;
    for (std::size_t k = 0; k < head_pos.size(); ++k) {
        // The first position may lie a rounding error before the first sample
        const double t = k == 0 ? std::max(head_pos[k].dTime - firstTime, 0.0) : head_pos[k].dTime - firstTime;
        if (t <= lastTime) {
            used.push_back(&head_pos[k]);
        }
    }
    if (used.empty()) {
        return fail("no head position inside the recording");
    }

    // The sample index of every position and of the end, then the good samples between them
    std::vector<Index> idx;
    for (const HeadPosition* position : used) {
        idx.push_back(static_cast<Index>(std::nearbyint((position->dTime - firstTime) * sfreq)));
    }
    idx.push_back(static_cast<Index>(std::nearbyint(((first_samp + n_times) / sfreq - firstTime) * sfreq)));
    if (idx.front() == -1) {
        idx.front() = 0;
    }
    for (std::size_t k = 0; k + 1 < idx.size(); ++k) {
        if (idx[k] < 0 || idx[k + 1] <= idx[k]) {
            return fail("the head positions do not increase in time");
        }
    }
    std::vector<int> good(static_cast<std::size_t>(n_times), 1);
    if (annotations) {
        for (std::size_t a = 0; a < annotations->size(); ++a) {
            const Annotation& annotation = (*annotations)[a];
            std::string upper = annotation.description;
            std::ranges::transform(upper, upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            if (!upper.starts_with("BAD")) {
                continue;
            }
            const Index onset = std::clamp<Index>(static_cast<Index>(std::nearbyint(annotation.onset * sfreq)), 0, n_times);
            const Index stop = std::clamp<Index>(static_cast<Index>(std::nearbyint((annotation.onset + annotation.duration) * sfreq)), 0, n_times);
            std::fill(good.begin() + onset, good.begin() + stop, 0);
        }
    }
    std::vector<Index> cumulative(good.size() + 1, 0);
    for (std::size_t i = 0; i < good.size(); ++i) {
        cumulative[i + 1] = cumulative[i] + good[i];
    }
    VectorXd weights(static_cast<Index>(used.size()));
    for (std::size_t k = 0; k < used.size(); ++k) {
        weights(static_cast<Index>(k)) = static_cast<double>(cumulative[static_cast<std::size_t>(idx[k + 1])] - cumulative[static_cast<std::size_t>(idx[k])]);
    }
    if (weights.sum() <= 0.0) {
        return fail("no good sample");
    }
    weights /= weights.sum();

    // The largest eigenvector of the sum of the weighted outer products of the quaternions (mne's _average_quats)
    Matrix4d outer = Matrix4d::Zero();
    Vector3d translation = Vector3d::Zero();
    for (std::size_t k = 0; k < used.size(); ++k) {
        const double w = weights(static_cast<Index>(k));
        const Vector3d q = quat_vector(used[k]->rotation);
        const Vector4d quat = w * Vector4d(quat_real(q), q.x(), q.y(), q.z());
        outer += quat * quat.transpose();
        translation += w * used[k]->translation;
    }
    const Eigen::SelfAdjointEigenSolver<Matrix4d> eigen(outer);
    Vector4d average = eigen.eigenvectors().col(3);
    for (Index i = 0; i < 4; ++i) {
        if (average(i) != 0.0) {
            average *= average(i) > 0.0 ? 1.0 : -1.0;
            break;
        }
    }
    Matrix4d transform = Matrix4d::Identity();
    transform.topLeftCorner<3, 3>() = quat_to_rot(average.tail<3>());
    transform.topRightCorner<3, 1>() = translation;
    if (translation.norm() > 1.0) {
        Log::warning("compute_average_dev_head_t: implausible head position {} m from the device origin", translation.norm());
    }
    return transform;
}

//=============================================================================================================

Expected<Annotations> mne::annotate_movement(std::span<const HeadPosition> head_pos,
                                             double sfreq,
                                             int first_samp,
                                             Index n_times,
                                             const Matrix4d& dev_head_t,
                                             const MatrixX3d& coils,
                                             const AnnotateMovementParams& params,
                                             const Annotations* annotations,
                                             MatrixXd* displacement)
{
    // Adapted from mne.preprocessing.annotate_movement (MNE-Python, BSD-3-Clause).
    const auto fail = [](const std::string& why) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "annotate_movement: " + why));
    };
    if (head_pos.size() < 2 || sfreq <= 0.0) {
        return fail("fewer than two head positions");
    }
    const std::size_t n = head_pos.size();
    const double firstTime = first_samp / sfreq;
    std::vector<double> times;
    for (const HeadPosition& position : head_pos) {
        times.push_back(position.dTime - firstTime);
    }
    times.push_back(times.back() + 1.0 / sfreq);
    std::vector<std::tuple<double, double, std::string>> found;

    if (params.rotation_velocity_limit) {
        std::vector<bool> bad(n - 1);
        const double limit = *params.rotation_velocity_limit * EIGEN_PI / 180.0;
        for (std::size_t k = 0; k + 1 < n; ++k) {
            const double angle = angle_between_quats(quat_vector(head_pos[k].rotation), quat_vector(head_pos[k + 1].rotation));
            bad[k] = angle / (times[k + 1] - times[k]) >= limit;
        }
        annotate_runs(bad, times, "BAD_mov_rotat_vel", found);
    }
    if (params.translation_velocity_limit) {
        std::vector<bool> bad(n - 1);
        for (std::size_t k = 0; k + 1 < n; ++k) {
            const double velocity = (head_pos[k + 1].translation - head_pos[k].translation).norm() / (times[k + 1] - times[k]);
            bad[k] = velocity >= *params.translation_velocity_limit;
        }
        annotate_runs(bad, times, "BAD_mov_trans_vel", found);
    }
    if (displacement) {
        displacement->resize(0, 0);
    }
    if (params.mean_distance_limit) {
        if (coils.rows() == 0) {
            return fail("no HPI coil positions for the distance");
        }
        Matrix4d fixed = dev_head_t;
        if (params.use_average_dev_head_t) {
            Expected<Matrix4d> average = compute_average_dev_head_t(head_pos, sfreq, first_samp, n_times, annotations);
            if (!average) {
                return std::unexpected(average.error());
            }
            fixed = *average;
        }
        const MatrixX3d fixedCoils = (coils * fixed.topLeftCorner<3, 3>().transpose()).rowwise() + fixed.topRightCorner<3, 1>().transpose();
        MatrixXd distances(static_cast<Index>(n), coils.rows());
        std::vector<bool> bad(n);
        for (std::size_t k = 0; k < n; ++k) {
            const Matrix3d rotation = quat_to_rot(quat_vector(head_pos[k].rotation));
            const MatrixX3d moved = (coils * rotation.transpose()).rowwise() + head_pos[k].translation.transpose();
            distances.row(static_cast<Index>(k)) = (moved - fixedCoils).rowwise().norm().transpose();
            bad[k] = (distances.row(static_cast<Index>(k)).array() > *params.mean_distance_limit).any();
        }
        annotate_runs(bad, times, "BAD_mov_dist", found);
        if (displacement) {
            *displacement = distances;
        }
    }

    std::ranges::stable_sort(found, {}, [](const auto& entry) { return std::get<0>(entry); });
    Annotations movement;
    for (const auto& [onset, duration, description] : found) {
        movement.append(onset, duration, description);
    }
    return movement;
}
