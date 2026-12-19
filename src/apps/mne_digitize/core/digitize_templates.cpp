//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_templates.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Montages, the simulated head and the head surfaces of MNE Digitize.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "digitize_templates.h"

#include <mne/channels/channels.h>
#include <mne/fwd/fwd.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <optional>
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

Vector3d position_of(const DigPoint& point)
{
    return {point.r[0], point.r[1], point.r[2]};
}

Vector3d moved(const Matrix4d& transform, const Vector3d& position)
{
    return (transform * position.homogeneous()).head<3>();
}

/** The scale of each axis from a template head to another, by their fiducials (LPA, nasion, RPA, head frames). */
std::optional<Vector3d> fiducial_scale(const std::array<Vector3d, 3>& from, const std::array<Vector3d, 3>& to)
{
    const double width = from[2].x() - from[0].x();
    const double depth = from[1].y();
    if (!(std::abs(width) > 1e-6) || !(std::abs(depth) > 1e-6)) {
        return std::nullopt;
    }
    const double sx = (to[2].x() - to[0].x()) / width;
    const double sy = to[1].y() / depth;
    return Vector3d(sx, sy, 0.5 * (sx + sy));
}

/** The fiducials of a digitization in its head frame, once taken. */
std::optional<std::array<Vector3d, 3>> taken_fiducials(const HeadDigitization& digitization)
{
    std::array<Vector3d, 3> fiducials;
    int index = 0;
    for (const char* label : {"LPA", "Nasion", "RPA"}) {
        const std::optional<std::size_t> found = digitization.find(label);
        if (!found) {
            return std::nullopt;
        }
        const std::optional<Vector3d> position = digitization.head_position(digitization.points()[*found]);
        if (!position) {
            return std::nullopt;
        }
        fiducials.at(static_cast<std::size_t>(index++)) = *position;
    }
    return fiducials;
}

DigPoint dig_point(int kind, int ident, const Vector3d& r)
{
    DigPoint point;
    point.kind = kind;
    point.ident = ident;
    point.r[0] = static_cast<float>(r.x());
    point.r[1] = static_cast<float>(r.y());
    point.r[2] = static_cast<float>(r.z());
    point.coord_frame = FIFFV_COORD_HEAD;
    return point;
}

/** A BEM head surface read from a file, its vertices and triangles. */
Expected<DigitizeHeadSurface> read_scalp(const std::filesystem::path& path)
{
    Expected<BEMSurfaceSet> surfaces = BEMSurfaceSet::read(path, false);
    if (!surfaces) {
        return std::unexpected(surfaces.error());
    }
    for (const BEMSurface& surface : *surfaces) {
        if (surface.id != FIFFV_BEM_SURF_ID_HEAD) {
            continue;
        }
        if (surface.coord_frame != FIFFV_COORD_MRI) {
            return fail(ErrorCode::InvalidArgument, "the head surface of {} is not in MRI coordinates", utf8_from_path(path));
        }
        DigitizeHeadSurface head;
        head.vertices = surface.rr;
        head.triangles = surface.itris;
        return head;
    }
    return fail(ErrorCode::NotFound, "{} holds no head surface", utf8_from_path(path));
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

bool mne::is_standard_digitization_montage(std::string_view name)
{
    return name == "colin27_1020" || name == "colin27_1010" || name == "colin27_1005" || name == "none";
}

//=============================================================================================================

Expected<DigitizationMontage> mne::standard_digitization_montage(std::string_view kind)
{
    Expected<DigMontage> standard = make_standard_montage(kind);
    if (!standard) {
        return std::unexpected(standard.error());
    }
    std::array<std::optional<Vector3d>, 3> fiducials;
    std::vector<const DigPoint*> electrodes;
    for (const DigPoint& point : standard->dig) {
        if (point.kind == FIFFV_POINT_CARDINAL && point.ident >= 1 && point.ident <= 3) {
            fiducials.at(static_cast<std::size_t>(point.ident - 1)) = position_of(point);
        } else if (point.kind == FIFFV_POINT_EEG) {
            electrodes.push_back(&point);
        }
    }
    if (!fiducials[0] || !fiducials[1] || !fiducials[2] || electrodes.size() != standard->ch_names.size()) {
        return fail(ErrorCode::Format, "the standard montage {} lacks its fiducials", kind);
    }
    // mne.channels.montage.transform_to_head: into the frame of its own fiducials
    const Matrix4d toHead = ras_to_neuromag_transform(*fiducials[1], *fiducials[0], *fiducials[2]);
    DigitizationMontage montage;
    montage.name = std::string(kind);
    for (std::size_t i = 0; i < electrodes.size(); ++i) {
        DigitizationElectrode electrode;
        electrode.name = standard->ch_names[i];
        electrode.ident = electrodes[i]->ident;
        electrode.head_position = moved(toHead, position_of(*electrodes[i]));
        montage.electrodes.push_back(electrode);
    }
    montage.fiducials = std::array<Vector3d, 3>{moved(toHead, *fiducials[0]), moved(toHead, *fiducials[1]), moved(toHead, *fiducials[2])};
    return montage;
}

//=============================================================================================================

Expected<DigitizationMontage> mne::digitization_montage_from_fif(const std::filesystem::path& path)
{
    Expected<DigPointSet> dig = read_dig_fif(path);
    if (!dig) {
        return std::unexpected(dig.error());
    }
    DigitizationMontage montage;
    montage.name = utf8_from_path(path.filename());
    std::array<std::optional<Vector3d>, 3> fiducials;
    for (const DigPoint& point : *dig) {
        if (point.coord_frame != FIFFV_COORD_HEAD) {
            return fail(ErrorCode::InvalidArgument, "the digitization of {} is not in head coordinates", utf8_from_path(path));
        }
        if (point.kind == FIFFV_POINT_EEG) {
            DigitizationElectrode electrode;
            electrode.name = std::format("EEG{:03d}", point.ident);
            electrode.ident = point.ident;
            electrode.head_position = position_of(point);
            montage.electrodes.push_back(electrode);
        } else if (point.kind == FIFFV_POINT_CARDINAL && point.ident >= 1 && point.ident <= 3) {
            fiducials.at(static_cast<std::size_t>(point.ident - 1)) = position_of(point);
        }
    }
    if (montage.electrodes.empty()) {
        return fail(ErrorCode::NotFound, "{} holds no EEG electrodes", utf8_from_path(path));
    }
    if (!fiducials[0] || !fiducials[1] || !fiducials[2]) {
        return fail(ErrorCode::NotFound, "{} holds no LPA, nasion and RPA", utf8_from_path(path));
    }
    montage.fiducials = std::array<Vector3d, 3>{*fiducials[0], *fiducials[1], *fiducials[2]};
    return montage;
}

//=============================================================================================================

Expected<DigPointSet> mne::template_head_points(const DigitizationMontage& montage)
{
    if (!montage.fiducials) {
        return fail(ErrorCode::InvalidArgument, "the montage {} has no positions to make a head of", montage.name);
    }
    Expected<DigitizationMontage> all = standard_digitization_montage("colin27_1005");
    if (!all) {
        return std::unexpected(all.error());
    }
    const std::optional<Vector3d> scale = fiducial_scale(*all->fiducials, *montage.fiducials);
    if (!scale) {
        return fail(ErrorCode::InvalidArgument, "the fiducials of the montage {} define no head", montage.name);
    }
    DigPointSet head;
    for (int f = 0; f < 3; ++f) {
        head.push_back(dig_point(FIFFV_POINT_CARDINAL, f + 1, montage.fiducials->at(static_cast<std::size_t>(f))));
    }
    const auto place_of = [&](const std::string& name) -> std::optional<Vector3d> {
        const auto found = std::ranges::find(all->electrodes, name, &DigitizationElectrode::name);
        if (found == all->electrodes.end() || !found->head_position) {
            return std::nullopt;
        }
        return found->head_position->cwiseProduct(*scale);
    };
    int coil = 0;
    for (const char* name : {"AF7", "AF8", "CP5", "CP6"}) {
        if (const std::optional<Vector3d> r = place_of(name)) {
            head.push_back(dig_point(FIFFV_POINT_HPI, ++coil, *r));
        }
    }
    int extra = 0;
    for (std::size_t i = 0; i < all->electrodes.size(); i += 8) {
        const DigitizationElectrode& electrode = all->electrodes[i];
        const bool inMontage = std::ranges::find(montage.electrodes, electrode.name, &DigitizationElectrode::name) != montage.electrodes.end();
        if (!inMontage && electrode.head_position && electrode.head_position->z() > 0.0) {
            head.push_back(dig_point(FIFFV_POINT_EXTRA, ++extra, electrode.head_position->cwiseProduct(*scale)));
        }
    }
    for (const DigitizationElectrode& electrode : montage.electrodes) {
        if (electrode.head_position) {
            head.push_back(dig_point(FIFFV_POINT_EEG, electrode.ident, *electrode.head_position));
        }
    }
    return head;
}

//=============================================================================================================

Expected<DigitizeHeadSurface> mne::fsaverage_head_surface()
{
    Expected<DigitizeHeadSurface> head = read_scalp(resource_path("general/hpiAlignment/fsaverage-head.fif"));
    if (!head) {
        return head;
    }
    const Expected<Matrix3d> fiducials = read_mri_fiducials(resource_path("general/hpiAlignment/fsaverage-fiducials.fif"));
    if (!fiducials) {
        return std::unexpected(fiducials.error());
    }
    const Vector3d lpa = fiducials->row(0).transpose();
    const Vector3d nasion = fiducials->row(1).transpose();
    const Vector3d rpa = fiducials->row(2).transpose();
    head->source = "fsaverage";
    head->is_template = true;
    head->mri_to_head = ras_to_neuromag_transform(nasion, lpa, rpa);
    head->fiducials = {moved(head->mri_to_head, lpa), moved(head->mri_to_head, nasion), moved(head->mri_to_head, rpa)};
    return head;
}

//=============================================================================================================

Expected<DigitizeHeadSurface> mne::subject_head_surface(const std::filesystem::path& surface, const std::filesystem::path& trans)
{
    Expected<DigitizeHeadSurface> head = read_scalp(surface);
    if (!head) {
        return head;
    }
    const Expected<Transform> headToMri = read_trans(trans, FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    if (!headToMri) {
        return std::unexpected(headToMri.error());
    }
    head->source = utf8_from_path(surface);
    head->is_template = false;
    head->mri_to_head = headToMri->invtrans.cast<double>();
    for (Vector3d& fiducial : head->fiducials) {
        fiducial = Vector3d::Constant(std::nan(""));
    }
    return head;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Vector3d DigitizeHeadSurface::scale_to(const HeadDigitization& digitization) const
{
    const std::optional<std::array<Vector3d, 3>> taken = taken_fiducials(digitization);
    if (!is_template || !taken) {
        return Vector3d::Ones();
    }
    Vector3d scale = fiducial_scale(fiducials, *taken).value_or(Vector3d::Ones());
    std::vector<Vector3d> points;
    for (const DigitizationPoint& point : digitization.points()) {
        if (point.kind != FIFFV_POINT_CARDINAL) {
            if (const std::optional<Vector3d> position = digitization.head_position(point)) {
                points.push_back(*position);
            }
        }
    }
    if (points.size() < 8 || vertices.rows() == 0) {
        return scale;
    }
    // Iterative closest points with a scale of each axis alone: s_i = sum(p_i v_i) / sum(v_i^2) over the pairs
    MatrixX3d template_head(vertices.rows(), 3);
    for (Index i = 0; i < vertices.rows(); ++i) {
        template_head.row(i) = moved(mri_to_head, vertices.row(i).transpose().cast<double>()).transpose();
    }
    // The fiducials are pairs of known points: together they weigh half as much as the other points
    const double weight = static_cast<double>(points.size()) / 6.0;
    for (int iteration = 0; iteration < 8; ++iteration) {
        Vector3d numerator = Vector3d::Zero();
        Vector3d denominator = Vector3d::Zero();
        for (std::size_t f = 0; f < 3; ++f) {
            numerator += weight * taken->at(f).cwiseProduct(fiducials.at(f));
            denominator += weight * fiducials.at(f).cwiseProduct(fiducials.at(f));
        }
        for (const Vector3d& p : points) {
            Index nearest = 0;
            double best = std::numeric_limits<double>::max();
            for (Index i = 0; i < template_head.rows(); ++i) {
                const double distance = (template_head.row(i).transpose().cwiseProduct(scale) - p).squaredNorm();
                if (distance < best) {
                    best = distance;
                    nearest = i;
                }
            }
            const Vector3d v = template_head.row(nearest).transpose();
            numerator += p.cwiseProduct(v);
            denominator += v.cwiseProduct(v);
        }
        for (int axis = 0; axis < 3; ++axis) {
            if (denominator(axis) > 0.0) {
                scale(axis) = std::clamp(numerator(axis) / denominator(axis), 0.7, 1.4);
            }
        }
    }
    return scale;
}

//=============================================================================================================

MatrixX3f DigitizeHeadSurface::head_vertices(const HeadDigitization& digitization) const
{
    const Vector3d scale = scale_to(digitization);
    MatrixX3f placed(vertices.rows(), 3);
    for (Index i = 0; i < vertices.rows(); ++i) {
        const Vector3d r = moved(mri_to_head, vertices.row(i).transpose().cast<double>()).cwiseProduct(scale);
        placed.row(i) = r.cast<float>().transpose();
    }
    return placed;
}

//=============================================================================================================

Expected<DigitizeHelmet> mne::meg_helmet_surface(std::string_view system, const Matrix4d& dev_head_t)
{
    const std::filesystem::path file = resource_path(std::format("general/sensorSurfaces/{}.fif", system));
    Expected<BEMSurfaceSet> surfaces = BEMSurfaceSet::read(file, false);
    if (!surfaces) {
        return std::unexpected(surfaces.error());
    }
    if (surfaces->size() == 0) {
        return fail(ErrorCode::NotFound, "{} holds no helmet surface", utf8_from_path(file));
    }
    const BEMSurface& surface = (*surfaces)[0];
    if (surface.coord_frame != FIFFV_COORD_DEVICE) {
        return fail(ErrorCode::InvalidArgument, "the helmet of {} is not in device coordinates", utf8_from_path(file));
    }
    DigitizeHelmet helmet;
    helmet.system = std::string(system);
    const Matrix3d rotation = dev_head_t.topLeftCorner<3, 3>();
    const Vector3d move = dev_head_t.topRightCorner<3, 1>();
    helmet.vertices = ((surface.rr.cast<double>() * rotation.transpose()).rowwise() + move.transpose()).cast<float>();
    helmet.triangles = surface.itris;
    return helmet;
}

//=============================================================================================================

std::string mne::meg_helmet_system(const std::vector<int>& coil_types)
{
    for (const int type : coil_types) {
        // The higher bits of a CTF coil type hold its order of compensation
        const int coil = type & 0xFFFF;
        if (coil == FIFFV_COIL_NM_122) {
            return "122m";
        }
        if (coil / 1000 == 3) {
            return "306m";
        }
        if (coil == FIFFV_COIL_MAGNES_MAG || coil == FIFFV_COIL_MAGNES_GRAD) {
            return coil_types.size() > 150 ? "Magnes_3600wh" : "Magnes_2500wh";
        }
        if (coil == FIFFV_COIL_CTF_GRAD) {
            return "CTF_275";
        }
        if (coil == FIFFV_COIL_BABY_GRAD) {
            return "BabySQUID";
        }
        if (coil == FIFFV_COIL_KIT_GRAD || coil == FIFFV_COIL_ARTEMIS123_GRAD) {
            return {};
        }
    }
    return {};
}
