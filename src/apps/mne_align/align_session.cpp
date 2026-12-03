//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     align_session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The processing of an MNE Align session: transforms, ICP and FIFF I/O.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "align_session.h"

#include <mne/base/string_utils.h>
#include <mne/core/dig_point.h>
#include <mne/core/dig_point_set.h>
#include <mne/core/transform.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/fwd/surface/coregistration.h>
#include <mne/fwd/surface/surface_projector.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_trans_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <format>
#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEALIGN;
using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

constexpr std::array<FiducialId, 3> kFiducialOrder{FiducialId::NAS, FiducialId::LPA, FiducialId::RPA};

Eigen::Vector3f toVector(const std::array<float, 3>& p)
{
    return {p[0], p[1], p[2]};
}

// An affine map of a point, summed in the order of QMatrix4x4::map(), which the view used before
Eigen::Vector3f mapPoint(const Eigen::Matrix4f& m, const Eigen::Vector3f& v)
{
    Eigen::Vector3f out;
    for (int r = 0; r < 3; ++r) {
        out(r) = v.x() * m(r, 0) + v.y() * m(r, 1) + v.z() * m(r, 2) + m(r, 3);
    }
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

AlignTransforms MNEALIGN::computeAlignment(const DigitizedPointSet& points)
{
    AlignTransforms transforms;

    // Device -> head (runtime, not stored in trans.fif): the Neuromag head frame of the three captured fiducials
    if (points.has_fiducial(FiducialId::NAS) && points.has_fiducial(FiducialId::LPA) && points.has_fiducial(FiducialId::RPA)) {
        const std::array<float, 3> rN = points.fiducial(FiducialId::NAS);
        const std::array<float, 3> rL = points.fiducial(FiducialId::LPA);
        const std::array<float, 3> rR = points.fiducial(FiducialId::RPA);
        const Transform fromCardinal = Transform::from_cardinal_points(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, rL.data(), rN.data(), rR.data());
        // from_cardinal_points stores the axes in trans; its invtrans maps device to head
        transforms.deviceToHead = fromCardinal.invtrans;
    }

    // Head -> MRI (stored in trans.fif): the captured fiducials in head space matched with the twin fiducials
    std::vector<Eigen::Vector3f> headPts;
    std::vector<Eigen::Vector3f> mriPts;
    headPts.reserve(kFiducialOrder.size());
    mriPts.reserve(kFiducialOrder.size());
    for (FiducialId id : kFiducialOrder) {
        if (points.has_fiducial(id) && points.has_twin_fiducial(id)) {
            headPts.push_back(mapPoint(transforms.deviceToHead, toVector(points.fiducial(id))));
            mriPts.push_back(toVector(points.twin_fiducial(id)));
        }
    }

    if (headPts.size() == 1) {
        transforms.headToMri.topRightCorner<3, 1>() = mriPts[0] - headPts[0];
    } else if (headPts.size() >= 2) {
        const auto n = static_cast<Eigen::Index>(headPts.size());
        Eigen::MatrixXf src(n, 3);
        Eigen::MatrixXf dst(n, 3);
        for (Eigen::Index i = 0; i < n; ++i) {
            src.row(i) = headPts[static_cast<std::size_t>(i)].transpose();
            dst.row(i) = mriPts[static_cast<std::size_t>(i)].transpose();
        }
        Eigen::Matrix4f fit;
        if (Coregistration::fitMatchedPoints(src, dst, fit)) {
            transforms.headToMri = fit;
        }
    }
    return transforms;
}

//=============================================================================================================

std::expected<IcpResult, std::string> MNEALIGN::refineByIcp(const BEMSurface& head,
                                                            const DigitizedPointSet& points,
                                                            const Eigen::Matrix4f& trackerToMri,
                                                            const Eigen::Matrix4f& deviceToHead,
                                                            int maxIterations)
{
    if (!points.has_all_twin_fiducials()) {
        return std::unexpected("Twin fiducials incomplete. Click NAS, LPA, RPA on the BEM surface in Step 1.");
    }
    if (!points.has_all_fiducials()) {
        return std::unexpected("Captured fiducials incomplete. Capture NAS, LPA, RPA with the pen in Step 2.");
    }

    // All captured points in raw tracker space, fitted from the progressive alignment
    const std::vector<DigitizedPoint>& pts = points.points();
    Eigen::MatrixXf cloud(static_cast<Eigen::Index>(pts.size()), 3);
    for (Eigen::Index i = 0; i < cloud.rows(); ++i) {
        cloud.row(i) = toVector(pts[static_cast<std::size_t>(i)].position).transpose();
    }
    const auto surface = std::make_shared<SurfaceProjector>(head);
    Transform trans(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, trackerToMri);
    Transform::add_inverse(trans);
    IcpResult result;
    if (!Coregistration::performIcp(surface, cloud, trans, result.rmse, false, maxIterations, 0.001f)) {
        return std::unexpected("ICP convergence failed.");
    }

    // The refined transform maps device to MRI; strip the device to head part of the captured fiducials
    const Eigen::Matrix4f refined = trans.trans;
    Eigen::Matrix4f headToDevice;
    bool invertible = false;
    deviceToHead.computeInverseWithCheck(headToDevice, invertible);
    result.headToMri = invertible ? Eigen::Matrix4f(refined * headToDevice) : refined;

    // Fiducial residuals after the refined transform
    const Eigen::Matrix4f deviceToMri = result.headToMri * deviceToHead;
    for (const auto& [id, label] : {std::pair{FiducialId::NAS, "NAS"}, std::pair{FiducialId::LPA, "LPA"}, std::pair{FiducialId::RPA, "RPA"}}) {
        const Eigen::Vector3f predicted = mapPoint(deviceToMri, toVector(points.fiducial(id)));
        result.residuals.emplace_back(label, (predicted - toVector(points.twin_fiducial(id))).norm());
    }
    return result;
}

//=============================================================================================================

std::expected<void, std::string> MNEALIGN::saveDigitisation(const std::filesystem::path& path, const std::vector<DigitizedPoint>& points)
{
    DigPointSet set;
    int eegIdent = 1;
    int hspIdent = 1;
    for (const DigitizedPoint& p : points) {
        DigPoint dig;
        dig.coord_frame = FIFFV_COORD_HEAD;
        dig.r[0] = p.position[0];
        dig.r[1] = p.position[1];
        dig.r[2] = p.position[2];
        switch (p.kind) {
            case DigitizedPointKind::Fiducial:
                dig.kind = FIFFV_POINT_CARDINAL;
                dig.ident = p.ident_number;
                break;
            case DigitizedPointKind::Eeg:
                dig.kind = FIFFV_POINT_EEG;
                dig.ident = eegIdent++;
                break;
            case DigitizedPointKind::HeadShape:
                dig.kind = FIFFV_POINT_EXTRA;
                dig.ident = hspIdent++;
                break;
        }
        set.push_back(dig);
    }
    if (auto written = write_dig(path, set); !written) {
        return std::unexpected(std::string(written.error().what()));
    }
    return {};
}

//=============================================================================================================

std::expected<std::vector<DigitizedPoint>, std::string> MNEALIGN::loadDigitisation(const std::filesystem::path& path)
{
    auto set = read_dig_fif(path);
    if (!set) {
        return std::unexpected(std::format("Failed to read {}:\n{}", utf8_from_path(path), set.error().what()));
    }
    if (set->empty()) {
        return std::unexpected(std::format("No digitisation points found in:\n{}", utf8_from_path(path)));
    }

    std::vector<DigitizedPoint> points;
    points.reserve(set->size());
    int hspIdent = 1;
    int eegIdent = 1;
    for (const DigPoint& dp : *set) {
        DigitizedPoint p;
        p.position = {dp.r[0], dp.r[1], dp.r[2]};
        switch (dp.kind) {
            case FIFFV_POINT_CARDINAL: {
                // FIFF cardinal idents: 1 = LPA, 2 = nasion, 3 = RPA (MNE-Python convention)
                if (dp.ident < 1 || dp.ident > 3) {
                    continue;
                }
                const auto id = static_cast<FiducialId>(dp.ident);
                p.kind = DigitizedPointKind::Fiducial;
                p.ident_number = static_cast<int>(id);
                p.label = (id == FiducialId::LPA) ? "LPA"
                    : (id == FiducialId::NAS)     ? "NAS"
                                                  : "RPA";
                break;
            }
            case FIFFV_POINT_EEG:
                p.kind = DigitizedPointKind::Eeg;
                p.ident_number = eegIdent++;
                p.label = std::format("EEG-{}", p.ident_number);
                break;
            case FIFFV_POINT_EXTRA:
                p.kind = DigitizedPointKind::HeadShape;
                p.ident_number = hspIdent++;
                p.label = std::format("HSP-{}", p.ident_number);
                break;
            default:
                // HPI, ECG and unknown points are skipped
                continue;
        }
        points.push_back(p);
    }
    return points;
}

//=============================================================================================================

std::expected<void, std::string> MNEALIGN::saveTrans(const std::filesystem::path& path, const Eigen::Matrix4f& headToMri)
{
    Transform trans(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, headToMri);
    Transform::add_inverse(trans);
    if (auto written = write_trans(path, trans); !written) {
        return std::unexpected(std::string(written.error().what()));
    }
    return {};
}
