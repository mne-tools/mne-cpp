//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     head_digitization.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of HeadDigitization.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "head_digitization.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/dig_point.h>
#include <mne/io/bids/bids_path.h>
#include <mne/io/bids/bids_tsv_file.h>
#include <mne/io/fiff/fiff_dig_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <utility>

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

constexpr std::array<const char*, 3> kFiducialLabels{"LPA", "Nasion", "RPA"};

/** The description MNE-BIDS gives the CapTrak frame (mne_bids.config.BIDS_COORD_FRAME_DESCRIPTIONS). */
constexpr const char* kCapTrakDescription =
    "The X-axis goes from the left preauricular point (LPA) through the right preauricular point (RPA). The Y-axis goes "
    "orthogonally to the X-axis through the nasion (NAS). The Z-axis goes orthogonally to the XY-plane through the vertex "
    "of the head. This corresponds to a \"RAS\" orientation with the origin of the coordinate system approximately between "
    "the ears. See Appendix VIII in the BIDS specification.";

/** The description MNE-BIDS gives the ElektaNeuromag frame. */
constexpr const char* kNeuromagDescription = "RAS orientation and the origin between the ears";

/** Shortest text that reads back as the same double, as Python's repr() writes a float. */
std::string number_text(double value)
{
    return std::format("{}", value);
}

/** @return A position as float32, as FIFF stores it, back in double: what MNE-Python reads of the -dig.fif. */
Vector3d as_stored(const Vector3d& r)
{
    return r.cast<float>().cast<double>();
}

JSONArray json_of(const Vector3d& r)
{
    const Vector3d stored = as_stored(r);
    return JSONArray{stored.x(), stored.y(), stored.z()};
}

/** Whether three fiducials define a head frame: the ears apart, the nasion off the line through them. */
bool defines_head_frame(const Vector3d& nasion, const Vector3d& lpa, const Vector3d& rpa)
{
    const Vector3d right = rpa - lpa;
    if (!(right.norm() > 1e-3)) {
        return false;
    }
    const Vector3d unit = right.normalized();
    const Vector3d origin = lpa + (nasion - lpa).dot(unit) * unit;
    return (nasion - origin).norm() > 1e-3;
}

/**
 * The sums of the algebraic sphere fit |p|^2 = 2 c.p + k over points: A^T A and A^T b with rows (2x, 2y, 2z, 1) and
 * b = |p|^2; one point's part can be taken out for a fit without it.
 */
struct SphereSums
{
    Matrix4d ata = Matrix4d::Zero();
    Vector4d atb = Vector4d::Zero();
    int count = 0;

    static std::pair<Matrix4d, Vector4d> part(const Vector3d& p)
    {
        const Vector4d row(2.0 * p.x(), 2.0 * p.y(), 2.0 * p.z(), 1.0);
        return {row * row.transpose(), row * p.squaredNorm()};
    }

    void add(const Vector3d& p)
    {
        const auto [a, b] = part(p);
        ata += a;
        atb += b;
        ++count;
    }

    /** @return The distance of @p p from the sphere fitted to every point but @p p, if the fit is defined. */
    [[nodiscard]] std::optional<double> distance_without(const Vector3d& p) const
    {
        const auto [a, b] = part(p);
        const Matrix4d m = ata - a;
        const Vector4d v = atb - b;
        const FullPivLU<Matrix4d> lu(m);
        if (!lu.isInvertible()) {
            return std::nullopt;
        }
        const Vector4d x = lu.solve(v);
        const Vector3d centre = x.head<3>();
        const double squared = x(3) + centre.squaredNorm();
        if (!(squared > 0.0)) {
            return std::nullopt;
        }
        return std::abs((p - centre).norm() - std::sqrt(squared));
    }
};

std::string mm(double metres)
{
    return std::format("{:.1f} mm", metres * 1000.0);
}

/** @return The factor from a BIDS coordinate unit to metres, if it is one. */
std::optional<double> unit_scale(std::string_view unit)
{
    if (unit == "m") {
        return 1.0;
    }
    if (unit == "cm") {
        return 0.01;
    }
    if (unit == "mm") {
        return 0.001;
    }
    return std::nullopt;
}

/** A point of a digitization read from a file, in head coordinates. */
DigPoint head_point(int kind, int ident, const Vector3d& r)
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

/** @return The coordinates of a BIDS coordinate system entry (three numbers) in metres. */
std::optional<Vector3d> coordinates_of(const JSONValue& value, double scale)
{
    const JSONArray& values = value.to_array();
    if (values.size() != 3 || !values.at(0).is_number() || !values.at(1).is_number() || !values.at(2).is_number()) {
        return std::nullopt;
    }
    return Vector3d(values.at(0).to_double(), values.at(1).to_double(), values.at(2).to_double()) * scale;
}

/** Appends the fiducials of a coordinate system's AnatomicalLandmarkCoordinates (NAS, LPA, RPA) to @p dig. */
Expected<void> read_landmarks(const JSONObject& system, const std::filesystem::path& path, DigPointSet& dig)
{
    const std::optional<double> scale = unit_scale(system["AnatomicalLandmarkCoordinateUnits"].to_string("m"));
    const JSONObject landmarks = system["AnatomicalLandmarkCoordinates"].to_object();
    constexpr std::array<std::pair<const char*, int>, 3> kLandmarks{std::pair{"LPA", 1}, std::pair{"NAS", 2}, std::pair{"RPA", 3}};
    for (const auto& [name, ident] : kLandmarks) {
        const std::optional<Vector3d> r = scale ? coordinates_of(landmarks[name], *scale) : std::nullopt;
        if (!r) {
            return fail(ErrorCode::Format, "{} has no anatomical landmark {} in m, cm or mm", utf8_from_path(path), name);
        }
        dig.push_back(head_point(FIFFV_POINT_CARDINAL, ident, *r));
    }
    return {};
}

/** @return The text of a JSON file as an object. */
Expected<JSONObject> read_json_object(const std::filesystem::path& path)
{
    Expected<std::string> text = read_text_file(path);
    if (!text) {
        return std::unexpected(text.error());
    }
    const JSONDocument document = JSONDocument::from_json(*text);
    if (!document.is_object()) {
        return fail(ErrorCode::Format, "{} is no JSON object", utf8_from_path(path));
    }
    return document.object();
}

/** The BIDS sidecar beside @p path with another suffix and extension, e.g. _coordsystem.json beside _electrodes.tsv. */
std::filesystem::path sibling(const std::filesystem::path& path, std::string_view suffix, std::string_view replacement)
{
    std::string name = utf8_from_path(path.filename());
    name.replace(name.size() - suffix.size(), suffix.size(), replacement);
    return path.parent_path() / path_from_utf8(name);
}

/** Reads a BIDS EEG digitization: the electrodes of @p electrodes and the landmarks of its _coordsystem.json. */
Expected<HeadDigitization> read_bids_electrodes(const std::filesystem::path& electrodes, const std::filesystem::path& coordsystem)
{
    Expected<JSONObject> system = read_json_object(coordsystem);
    if (!system) {
        return std::unexpected(system.error());
    }
    const std::string frame = (*system)["EEGCoordinateSystem"].to_std_string();
    if (frame != "CapTrak") {
        return fail(ErrorCode::InvalidArgument, "the electrodes of {} are in {}, not in CapTrak (the head frame of the fiducials)", utf8_from_path(electrodes), frame);
    }
    const std::optional<double> scale = unit_scale((*system)["EEGCoordinateUnits"].to_string("m"));
    if (!scale) {
        return fail(ErrorCode::Format, "{} gives the electrodes in no unit of m, cm or mm", utf8_from_path(coordsystem));
    }
    DigPointSet dig;
    if (Expected<void> landmarks = read_landmarks(*system, coordsystem, dig); !landmarks) {
        return std::unexpected(landmarks.error());
    }
    std::vector<std::string> headers;
    const std::vector<BIDSTSVRow> rows = BIDSTSVFile::read_tsv(electrodes, headers);
    if (rows.empty()) {
        return fail(ErrorCode::NotFound, "{} holds no electrodes", utf8_from_path(electrodes));
    }
    std::vector<std::string> names;
    std::vector<std::string> skipped;
    int ident = 0;
    for (const BIDSTSVRow& row : rows) {
        ++ident;
        const std::string name(BIDSTSVFile::value(row, "name"));
        const std::optional<double> x = to_double(BIDSTSVFile::value(row, "x"));
        const std::optional<double> y = to_double(BIDSTSVFile::value(row, "y"));
        const std::optional<double> z = to_double(BIDSTSVFile::value(row, "z"));
        if (!x || !y || !z) {
            skipped.push_back(name);
            continue;
        }
        dig.push_back(head_point(FIFFV_POINT_EEG, ident, Vector3d(*x, *y, *z) * *scale));
        names.push_back(name);
    }
    return HeadDigitization::from_dig(dig, utf8_from_path(electrodes.filename()), names, skipped);
}

/** Reads a BIDS MEG digitization: the landmarks and head coils of @p coordsystem and its head shape (.pos). */
Expected<HeadDigitization> read_bids_meg(const std::filesystem::path& coordsystem, const JSONObject& system)
{
    const std::string frame(system["HeadCoilCoordinateSystem"].to_string(system["MEGCoordinateSystem"].to_string()));
    if (frame != "ElektaNeuromag") {
        return fail(ErrorCode::InvalidArgument, "the head coils of {} are in {}, not in ElektaNeuromag (the head frame of the fiducials)", utf8_from_path(coordsystem), frame);
    }
    DigPointSet dig;
    if (Expected<void> landmarks = read_landmarks(system, coordsystem, dig); !landmarks) {
        return std::unexpected(landmarks.error());
    }
    const std::optional<double> coilScale = unit_scale(system["HeadCoilCoordinateUnits"].to_string("m"));
    const JSONObject coils = system["HeadCoilCoordinates"].to_object();
    for (const std::string& name : coils.keys()) {
        const std::optional<int> ident = name.starts_with("coil") ? to_int(std::string_view(name).substr(4)) : std::nullopt;
        const std::optional<Vector3d> r = coilScale ? coordinates_of(coils[name], *coilScale) : std::nullopt;
        if (!ident || !r) {
            return fail(ErrorCode::Format, "{} has a head coil {} without an ident or coordinates in m, cm or mm", utf8_from_path(coordsystem), name);
        }
        dig.push_back(head_point(FIFFV_POINT_HPI, *ident, *r));
    }
    const std::string shape = system["DigitizedHeadPoints"].to_std_string();
    if (!shape.empty()) {
        // The head shape as save_bids() writes it: the number of points, then "<ident> <x> <y> <z>" per point
        const std::optional<double> scale = unit_scale(system["DigitizedHeadPointsCoordinateUnits"].to_string("cm"));
        Expected<std::string> text = read_text_file(coordsystem.parent_path() / path_from_utf8(shape));
        if (!text || !scale) {
            return fail(ErrorCode::NotFound, "the head shape {} of {} cannot be read", shape, utf8_from_path(coordsystem));
        }
        const StringList lines = split(*text, '\n', true);
        for (std::size_t i = 1; i < lines.size(); ++i) {
            const std::vector<std::string_view> fields = split_whitespace(lines[i]);
            if (fields.empty()) {
                continue;
            }
            const std::optional<int> ident = to_int(fields[0]);
            const std::optional<double> x = fields.size() == 4 ? to_double(fields[1]) : std::nullopt;
            const std::optional<double> y = fields.size() == 4 ? to_double(fields[2]) : std::nullopt;
            const std::optional<double> z = fields.size() == 4 ? to_double(fields[3]) : std::nullopt;
            if (!ident || !x || !y || !z) {
                return fail(ErrorCode::Format, "line {} of the head shape {} is not \"<ident> <x> <y> <z>\"", i + 1, shape);
            }
            dig.push_back(head_point(FIFFV_POINT_EXTRA, *ident, Vector3d(*x, *y, *z) * *scale));
        }
    }
    return HeadDigitization::from_dig(dig, utf8_from_path(coordsystem.filename()));
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Matrix4d mne::ras_to_neuromag_transform(const Vector3d& nasion, const Vector3d& lpa, const Vector3d& rpa)
{
    // The steps of mne.transforms.get_ras_to_neuromag_trans, in its order
    const Vector3d right = rpa - lpa;
    const Vector3d right_unit = right / right.norm();
    const Vector3d origin = lpa + (nasion - lpa).dot(right_unit) * right_unit;
    const Vector3d anterior = nasion - origin;
    const Vector3d anterior_unit = anterior / anterior.norm();
    const Vector3d superior_unit = right_unit.cross(anterior_unit);
    Matrix4d rotation = Matrix4d::Identity();
    rotation.block<1, 3>(0, 0) = right_unit.transpose();
    rotation.block<1, 3>(1, 0) = anterior_unit.transpose();
    rotation.block<1, 3>(2, 0) = superior_unit.transpose();
    Matrix4d translation = Matrix4d::Identity();
    translation.block<3, 1>(0, 3) = -origin;
    return rotation * translation;
}

//=============================================================================================================

std::string_view mne::to_string(DigitizationPhase phase) noexcept
{
    switch (phase) {
        case DigitizationPhase::Fiducials:
            return "fiducials";
        case DigitizationPhase::HPI:
            return "hpi";
        case DigitizationPhase::EEG:
            return "eeg";
        case DigitizationPhase::HeadShape:
            break;
    }
    return "head_shape";
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Vector3d StylusSample::stylus_in_reference() const
{
    return reference_orientation.normalized().conjugate() * (stylus - reference);
}

//=============================================================================================================

bool StylusSample::valid() const
{
    const double norm = reference_orientation.norm();
    return stylus.allFinite() && reference.allFinite() && reference_orientation.coeffs().allFinite() && std::abs(norm - 1.0) < 1e-3;
}

//=============================================================================================================

HeadDigitization::HeadDigitization() = default;

//=============================================================================================================

void HeadDigitization::set_montage(DigitizationMontage montage)
{
    m_montage = std::move(montage);
    std::map<std::string, int, std::less<>> idents;
    for (const DigitizationElectrode& electrode : m_montage.electrodes) {
        idents.emplace(electrode.name, electrode.ident);
    }
    std::erase_if(m_points, [&](DigitizationPoint& point) {
        if (point.kind != FIFFV_POINT_EEG) {
            return false;
        }
        const auto found = idents.find(point.label);
        if (found == idents.end()) {
            return true;
        }
        point.ident = found->second;
        return false;
    });
    std::erase_if(m_skipped, [&](const std::string& name) { return !idents.contains(name); });
    if (m_repeat && m_repeat->kind == FIFFV_POINT_EEG) {
        m_repeat.reset();
    }
}

//=============================================================================================================

Expected<void> HeadDigitization::set_hpi_count(int count)
{
    if (count < 0 || count > 32) {
        return fail(ErrorCode::InvalidArgument, "{} HPI coils: a head carries 0 to 32", count);
    }
    m_hpiCount = count;
    std::erase_if(m_points, [count](const DigitizationPoint& point) { return point.kind == FIFFV_POINT_HPI && point.ident > count; });
    if (m_repeat && m_repeat->kind == FIFFV_POINT_HPI && m_repeat->ident > count) {
        m_repeat.reset();
    }
    return {};
}

//=============================================================================================================

std::vector<DigitizationTarget> HeadDigitization::ordered_targets() const
{
    std::vector<DigitizationTarget> targets;
    for (int f = 0; f < 3; ++f) {
        targets.push_back(DigitizationTarget{FIFFV_POINT_CARDINAL, f + 1, kFiducialLabels[static_cast<std::size_t>(f)], DigitizationPhase::Fiducials, false});
    }
    for (int coil = 1; coil <= m_hpiCount; ++coil) {
        targets.push_back(DigitizationTarget{FIFFV_POINT_HPI, coil, std::format("HPI {}", coil), DigitizationPhase::HPI, false});
    }
    for (const DigitizationElectrode& electrode : m_montage.electrodes) {
        targets.push_back(DigitizationTarget{FIFFV_POINT_EEG, electrode.ident, electrode.name, DigitizationPhase::EEG, false});
    }
    return targets;
}

//=============================================================================================================

std::optional<DigitizationTarget> HeadDigitization::target_of(std::string_view label) const
{
    for (const DigitizationTarget& target : ordered_targets()) {
        if (target.label == label) {
            return target;
        }
    }
    for (const DigitizationPoint& point : m_points) {
        if (point.kind == FIFFV_POINT_EXTRA && point.label == label) {
            return DigitizationTarget{point.kind, point.ident, point.label, DigitizationPhase::HeadShape, false};
        }
    }
    return std::nullopt;
}

//=============================================================================================================

std::optional<std::size_t> HeadDigitization::find(std::string_view label) const
{
    const auto found = std::ranges::find(m_points, label, &DigitizationPoint::label);
    if (found == m_points.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(found - m_points.begin());
}

//=============================================================================================================

DigitizationTarget HeadDigitization::next_target() const
{
    if (m_repeat) {
        return *m_repeat;
    }
    for (const DigitizationTarget& target : ordered_targets()) {
        if (!find(target.label) && std::ranges::find(m_skipped, target.label) == m_skipped.end()) {
            return target;
        }
    }
    const int ident = count(FIFFV_POINT_EXTRA) + 1;
    return DigitizationTarget{FIFFV_POINT_EXTRA, ident, std::format("Extra {}", ident), DigitizationPhase::HeadShape, false};
}

//=============================================================================================================

Expected<std::size_t> HeadDigitization::take(const StylusSample& sample)
{
    if (m_inHeadCoordinates) {
        return fail(ErrorCode::InvalidArgument, "the points of {} are head coordinates of a file; clear them to take points with the digitizer", m_montage.name);
    }
    if (!sample.valid()) {
        return fail(ErrorCode::InvalidArgument, "the digitizer reported no valid stylus or head reference position");
    }
    const DigitizationTarget target = next_target();
    const DigitizationPoint point{target.kind, target.ident, target.label, sample.stylus_in_reference()};
    if (target.kind == FIFFV_POINT_CARDINAL) {
        std::array<std::optional<Vector3d>, 3> fiducials;
        for (const DigitizationPoint& taken : m_points) {
            if (taken.kind == FIFFV_POINT_CARDINAL) {
                fiducials.at(static_cast<std::size_t>(taken.ident - 1)) = taken.reference;
            }
        }
        fiducials.at(static_cast<std::size_t>(target.ident - 1)) = point.reference;
        if (fiducials[0] && fiducials[1] && fiducials[2] && !defines_head_frame(*fiducials[1], *fiducials[0], *fiducials[2])) {
            return fail(ErrorCode::InvalidArgument, "the {} at {} leaves the fiducials without a head frame: the LPA and RPA coincide or the nasion lies on the line through them",
                        target.label, mm(point.reference.norm()));
        }
    }
    m_repeat.reset();
    std::erase(m_skipped, target.label);
    if (m_verification && m_verification->label == target.label) {
        m_verification.reset();
    }
    if (const std::optional<std::size_t> index = find(target.label)) {
        m_points[*index] = point;
        return *index;
    }
    m_points.push_back(point);
    return m_points.size() - 1;
}

//=============================================================================================================

Expected<void> HeadDigitization::repeat(std::string_view label)
{
    std::optional<DigitizationTarget> target = target_of(label);
    if (!target) {
        return fail(ErrorCode::NotFound, "there is no point {} to take again", label);
    }
    target->repeat = find(label).has_value();
    m_repeat = std::move(target);
    return {};
}

//=============================================================================================================

Expected<void> HeadDigitization::remove(std::string_view label)
{
    if (const auto skipped = std::ranges::find(m_skipped, label); skipped != m_skipped.end()) {
        m_skipped.erase(skipped);
        return {};
    }
    const std::optional<std::size_t> index = find(label);
    if (!index) {
        return fail(ErrorCode::NotFound, "no point {} is taken", label);
    }
    const int kind = m_points[*index].kind;
    m_points.erase(m_points.begin() + static_cast<std::ptrdiff_t>(*index));
    if (m_verification && m_verification->label == label) {
        m_verification.reset();
    }
    if (m_repeat && m_repeat->label == label) {
        m_repeat->repeat = false;
    }
    if (kind == FIFFV_POINT_EXTRA) {
        renumber_head_shape();
    }
    return {};
}

//=============================================================================================================

Expected<void> HeadDigitization::skip(std::string_view label)
{
    const auto electrode = std::ranges::find(m_montage.electrodes, label, &DigitizationElectrode::name);
    if (electrode == m_montage.electrodes.end()) {
        return fail(ErrorCode::NotFound, "the montage has no electrode {}", label);
    }
    if (const std::optional<std::size_t> index = find(label)) {
        m_points.erase(m_points.begin() + static_cast<std::ptrdiff_t>(*index));
    }
    if (std::ranges::find(m_skipped, label) == m_skipped.end()) {
        m_skipped.emplace_back(label);
    }
    if (m_repeat && m_repeat->label == label) {
        m_repeat.reset();
    }
    return {};
}

//=============================================================================================================

void HeadDigitization::clear()
{
    m_points.clear();
    m_skipped.clear();
    m_repeat.reset();
    m_verification.reset();
    m_inHeadCoordinates = false;
}

//=============================================================================================================

Expected<void> HeadDigitization::restore(std::vector<DigitizationPoint> points, std::vector<std::string> skipped, bool in_head_coordinates)
{
    std::map<std::string, int, std::less<>> labels;
    for (const DigitizationPoint& point : points) {
        if (point.kind != FIFFV_POINT_CARDINAL && point.kind != FIFFV_POINT_HPI && point.kind != FIFFV_POINT_EEG && point.kind != FIFFV_POINT_EXTRA) {
            return fail(ErrorCode::InvalidArgument, "the point {} is of no kind of a digitization ({})", point.label, point.kind);
        }
        if (point.kind == FIFFV_POINT_CARDINAL && (point.ident < 1 || point.ident > 3)) {
            return fail(ErrorCode::InvalidArgument, "the fiducial {} has the ident {}", point.label, point.ident);
        }
        if (!point.reference.allFinite() || ++labels[point.label] > 1) {
            return fail(ErrorCode::InvalidArgument, "the point {} is not finite or there twice", point.label);
        }
    }
    HeadDigitization restored = *this;
    restored.m_points = std::move(points);
    restored.m_skipped = std::move(skipped);
    restored.m_repeat.reset();
    restored.m_verification.reset();
    restored.m_inHeadCoordinates = in_head_coordinates;
    if (restored.count(FIFFV_POINT_CARDINAL) == 3 && !restored.reference_to_head()) {
        return fail(ErrorCode::InvalidArgument, "the fiducials define no head frame");
    }
    *this = std::move(restored);
    return {};
}

//=============================================================================================================

void HeadDigitization::renumber_head_shape()
{
    int ident = 0;
    for (DigitizationPoint& point : m_points) {
        if (point.kind == FIFFV_POINT_EXTRA) {
            point.ident = ++ident;
            point.label = std::format("Extra {}", ident);
        }
    }
    if (m_repeat && m_repeat->kind == FIFFV_POINT_EXTRA) {
        m_repeat.reset();
    }
}

//=============================================================================================================

Expected<DigitizationVerification> HeadDigitization::verify(std::string_view label, const StylusSample& sample)
{
    if (m_inHeadCoordinates) {
        return fail(ErrorCode::InvalidArgument, "the points of {} are head coordinates of a file without a head reference sensor to check", m_montage.name);
    }
    const std::optional<std::size_t> index = find(label);
    if (!index || m_points[*index].kind != FIFFV_POINT_CARDINAL) {
        return fail(ErrorCode::NotFound, "no fiducial {} is taken to check the head reference sensor against", label);
    }
    if (!sample.valid()) {
        return fail(ErrorCode::InvalidArgument, "the digitizer reported no valid stylus or head reference position");
    }
    DigitizationVerification verification;
    verification.label = std::string(label);
    verification.reference = sample.stylus_in_reference();
    verification.distance_mm = (verification.reference - m_points[*index].reference).norm() * 1000.0;
    m_verification = verification;
    return verification;
}

//=============================================================================================================

std::optional<Matrix4d> HeadDigitization::reference_to_head() const
{
    std::array<std::optional<Vector3d>, 3> fiducials;
    for (const DigitizationPoint& point : m_points) {
        if (point.kind == FIFFV_POINT_CARDINAL && point.ident >= 1 && point.ident <= 3) {
            fiducials.at(static_cast<std::size_t>(point.ident - 1)) = point.reference;
        }
    }
    if (!fiducials[0] || !fiducials[1] || !fiducials[2] || !defines_head_frame(*fiducials[1], *fiducials[0], *fiducials[2])) {
        return std::nullopt;
    }
    return ras_to_neuromag_transform(*fiducials[1], *fiducials[0], *fiducials[2]);
}

//=============================================================================================================

std::optional<Vector3d> HeadDigitization::head_position(const DigitizationPoint& point) const
{
    const std::optional<Matrix4d> transform = reference_to_head();
    if (!transform) {
        return std::nullopt;
    }
    return (*transform * point.reference.homogeneous()).head<3>();
}

//=============================================================================================================

std::optional<std::array<Vector3d, 3>> HeadDigitization::head_fiducials() const
{
    const std::optional<Matrix4d> transform = reference_to_head();
    if (!transform) {
        return std::nullopt;
    }
    std::array<Vector3d, 3> fiducials;
    for (const DigitizationPoint& point : m_points) {
        if (point.kind == FIFFV_POINT_CARDINAL) {
            fiducials.at(static_cast<std::size_t>(point.ident - 1)) = (*transform * point.reference.homogeneous()).head<3>();
        }
    }
    return fiducials;
}

//=============================================================================================================

std::optional<Vector3d> HeadDigitization::montage_position(const DigitizationElectrode& electrode) const
{
    if (!electrode.head_position || !m_montage.fiducials) {
        return std::nullopt;
    }
    const std::optional<std::array<Vector3d, 3>> head = head_fiducials();
    if (!head) {
        return std::nullopt;
    }
    const std::array<Vector3d, 3>& model = *m_montage.fiducials;
    const double modelWidth = model[2].x() - model[0].x();
    const double modelDepth = model[1].y();
    if (!(std::abs(modelWidth) > 1e-6) || !(std::abs(modelDepth) > 1e-6)) {
        return std::nullopt;
    }
    const double sx = ((*head)[2].x() - (*head)[0].x()) / modelWidth;
    const double sy = (*head)[1].y() / modelDepth;
    const double sz = 0.5 * (sx + sy);
    return electrode.head_position->cwiseProduct(Vector3d(sx, sy, sz));
}

//=============================================================================================================

std::vector<DigitizationDistances> HeadDigitization::distances() const
{
    std::vector<DigitizationDistances> found(m_points.size());
    const std::optional<Matrix4d> transform = reference_to_head();
    if (!transform) {
        return found;
    }
    const auto head = [&](const DigitizationPoint& point) -> Vector3d {
        return (*transform * point.reference.homogeneous()).head<3>();
    };
    SphereSums sums;
    for (const DigitizationPoint& point : m_points) {
        sums.add(head(point));
    }
    for (std::size_t i = 0; i < m_points.size(); ++i) {
        const DigitizationPoint& point = m_points[i];
        const Vector3d position = head(point);
        if (sums.count - 1 >= m_thresholds.head_shape_min_points) {
            if (const std::optional<double> distance = sums.distance_without(position)) {
                found[i].head_shape_mm = *distance * 1000.0;
            }
        }
        if (point.kind == FIFFV_POINT_EEG) {
            const auto electrode = std::ranges::find(m_montage.electrodes, point.label, &DigitizationElectrode::name);
            if (electrode != m_montage.electrodes.end()) {
                if (const std::optional<Vector3d> expected = montage_position(*electrode)) {
                    found[i].montage_mm = (position - *expected).norm() * 1000.0;
                }
            }
        }
    }
    return found;
}

//=============================================================================================================

std::vector<DigitizationWarning> HeadDigitization::warnings() const
{
    std::vector<DigitizationWarning> found;
    const std::optional<std::array<Vector3d, 3>> fiducials = head_fiducials();
    if (!fiducials) {
        return found;
    }

    // The LPA and RPA at about the same distance from the origin, as on a head
    const double left = -(*fiducials)[0].x();
    const double right = (*fiducials)[2].x();
    const double asymmetry = std::abs(left - right) * 1000.0;
    if (asymmetry > m_thresholds.fiducial_asymmetry_mm) {
        found.push_back(DigitizationWarning{"fiducial_asymmetry",
                                            std::format("The LPA lies {} and the RPA {} from the origin: {:.1f} mm apart", mm(left), mm(right), asymmetry),
                                            "Take the LPA and the RPA again at the preauricular points",
                                            "LPA/RPA",
                                            asymmetry,
                                            m_thresholds.fiducial_asymmetry_mm});
    }

    // Every point on the head (near the sphere fitted to the other points) and every electrode near its montage place
    const std::vector<DigitizationDistances> distances = this->distances();
    for (std::size_t i = 0; i < m_points.size(); ++i) {
        const DigitizationPoint& point = m_points[i];
        if (const std::optional<double> distance = distances[i].head_shape_mm; distance && *distance > m_thresholds.head_shape_mm) {
            found.push_back(DigitizationWarning{"far_from_head_shape",
                                                std::format("{} lies {:.1f} mm from the head shape of the other points", point.label, *distance),
                                                std::format("Take {} again with the stylus on the scalp", point.label),
                                                point.label,
                                                *distance,
                                                m_thresholds.head_shape_mm});
        }
        if (const std::optional<double> distance = distances[i].montage_mm; distance && *distance > m_thresholds.montage_mm) {
            found.push_back(DigitizationWarning{"far_from_montage",
                                                std::format("{} lies {:.1f} mm from its place in the montage {}", point.label, *distance, m_montage.name),
                                                std::format("Check that the stylus was on {} and take it again", point.label),
                                                point.label,
                                                *distance,
                                                m_thresholds.montage_mm});
        }
    }

    // A fiducial taken again where it was: the head reference sensor stayed on the head
    if (m_verification && find(m_verification->label) && m_verification->distance_mm > m_thresholds.reference_moved_mm) {
        found.push_back(DigitizationWarning{"reference_moved",
                                            std::format("The {} taken again lies {:.1f} mm from where it was taken: the head reference sensor moved", m_verification->label,
                                                        m_verification->distance_mm),
                                            "Fix the head reference sensor and digitize the head again",
                                            m_verification->label,
                                            m_verification->distance_mm,
                                            m_thresholds.reference_moved_mm});
    }
    return found;
}

//=============================================================================================================

int HeadDigitization::count(int kind) const
{
    return static_cast<int>(std::ranges::count(m_points, kind, &DigitizationPoint::kind));
}

//=============================================================================================================

bool HeadDigitization::complete() const
{
    return std::ranges::all_of(ordered_targets(), [this](const DigitizationTarget& target) {
        return find(target.label).has_value() || std::ranges::find(m_skipped, target.label) != m_skipped.end();
    });
}

//=============================================================================================================

DigPointSet HeadDigitization::dig() const
{
    DigPointSet dig;
    const std::optional<Matrix4d> transform = reference_to_head();
    if (!transform) {
        return dig;
    }
    const auto append = [&](const DigitizationPoint& point) {
        const Vector3f r = (*transform * point.reference.homogeneous()).head<3>().cast<float>();
        DigPoint digPoint;
        digPoint.kind = point.kind;
        digPoint.ident = point.ident;
        digPoint.r[0] = r.x();
        digPoint.r[1] = r.y();
        digPoint.r[2] = r.z();
        digPoint.coord_frame = FIFFV_COORD_HEAD;
        dig.push_back(digPoint);
    };
    // mne.channels.make_dig_montage's order: LPA, nasion, RPA, HPI coils, head shape, EEG in the montage's order
    for (const int kind : {FIFFV_POINT_CARDINAL, FIFFV_POINT_HPI, FIFFV_POINT_EXTRA}) {
        std::vector<const DigitizationPoint*> points;
        for (const DigitizationPoint& point : m_points) {
            if (point.kind == kind) {
                points.push_back(&point);
            }
        }
        std::ranges::sort(points, {}, &DigitizationPoint::ident);
        for (const DigitizationPoint* point : points) {
            append(*point);
        }
    }
    for (const DigitizationElectrode& electrode : m_montage.electrodes) {
        if (const std::optional<std::size_t> index = find(electrode.name)) {
            append(m_points[*index]);
        }
    }
    return dig;
}

//=============================================================================================================

Expected<HeadDigitization> HeadDigitization::from_dig(const DigPointSet& dig, const std::string& name, const std::vector<std::string>& electrode_names,
                                                      const std::vector<std::string>& skipped)
{
    DigitizationMontage montage;
    montage.name = name;
    std::array<std::optional<Vector3d>, 3> fiducials;
    std::vector<DigitizationPoint> points;
    int coils = 0;
    std::size_t electrode = 0;
    for (const DigPoint& point : dig) {
        if (point.coord_frame != FIFFV_COORD_HEAD) {
            return fail(ErrorCode::InvalidArgument, "the digitization {} is not in head coordinates", name);
        }
        const Vector3d r(point.r[0], point.r[1], point.r[2]);
        if (point.kind == FIFFV_POINT_CARDINAL && point.ident >= 1 && point.ident <= 3) {
            fiducials.at(static_cast<std::size_t>(point.ident - 1)) = r;
            points.push_back(DigitizationPoint{point.kind, point.ident, kFiducialLabels.at(static_cast<std::size_t>(point.ident - 1)), r});
        } else if (point.kind == FIFFV_POINT_HPI) {
            if (point.ident < 1 || point.ident > 32) {
                return fail(ErrorCode::InvalidArgument, "the digitization {} has an HPI coil {}: a head carries coils 1 to 32", name, point.ident);
            }
            coils = std::max(coils, point.ident);
            points.push_back(DigitizationPoint{point.kind, point.ident, std::format("HPI {}", point.ident), r});
        } else if (point.kind == FIFFV_POINT_EEG) {
            if (!electrode_names.empty() && electrode >= electrode_names.size()) {
                return fail(ErrorCode::InvalidArgument, "the digitization {} has more electrodes than names", name);
            }
            const std::string label = electrode_names.empty() ? std::format("EEG{:03d}", point.ident) : electrode_names[electrode];
            ++electrode;
            montage.electrodes.push_back(DigitizationElectrode{label, point.ident, r});
            points.push_back(DigitizationPoint{point.kind, point.ident, label, r});
        } else if (point.kind == FIFFV_POINT_EXTRA) {
            points.push_back(DigitizationPoint{point.kind, point.ident, std::format("Extra {}", point.ident), r});
        }
    }
    if (!fiducials[0] || !fiducials[1] || !fiducials[2]) {
        return fail(ErrorCode::InvalidArgument, "the digitization {} holds no LPA, nasion and RPA", name);
    }
    montage.fiducials = std::array<Vector3d, 3>{*fiducials[0], *fiducials[1], *fiducials[2]};
    int ident = static_cast<int>(montage.electrodes.size());
    for (const std::string& label : skipped) {
        montage.electrodes.push_back(DigitizationElectrode{label, ++ident, std::nullopt});
    }
    HeadDigitization digitization;
    digitization.set_montage(std::move(montage));
    if (Expected<void> set = digitization.set_hpi_count(coils); !set) {
        return std::unexpected(set.error());
    }
    if (Expected<void> restored = digitization.restore(std::move(points), skipped, true); !restored) {
        return std::unexpected(restored.error());
    }
    return digitization;
}

//=============================================================================================================

Expected<HeadDigitization> HeadDigitization::read(const std::filesystem::path& path)
{
    const std::string name = utf8_from_path(path.filename());
    if (name.ends_with(".fif") || name.ends_with(".fif.gz")) {
        Expected<DigPointSet> dig = read_dig_fif(path);
        if (!dig) {
            return std::unexpected(dig.error());
        }
        return from_dig(*dig, name);
    }
    if (name.ends_with("_electrodes.tsv")) {
        return read_bids_electrodes(path, sibling(path, "_electrodes.tsv", "_coordsystem.json"));
    }
    if (name.ends_with("_coordsystem.json")) {
        Expected<JSONObject> system = read_json_object(path);
        if (!system) {
            return std::unexpected(system.error());
        }
        if (system->contains("EEGCoordinateSystem")) {
            return read_bids_electrodes(sibling(path, "_coordsystem.json", "_electrodes.tsv"), path);
        }
        return read_bids_meg(path, *system);
    }
    return fail(ErrorCode::InvalidArgument, "{} is no digitization: a FIFF file, a BIDS _electrodes.tsv or a _coordsystem.json", name);
}

//=============================================================================================================

Expected<void> HeadDigitization::save_fif(const std::filesystem::path& path) const
{
    if (!reference_to_head()) {
        return fail(ErrorCode::InvalidArgument, "{} is not written: the LPA, nasion and RPA define the head frame and are not all taken", utf8_from_path(path));
    }
    return write_dig(path, dig());
}

//=============================================================================================================

Expected<std::vector<std::filesystem::path>> HeadDigitization::save_bids(const std::filesystem::path& root, const std::string& subject, const std::string& session,
                                                                         const std::string& datatype) const
{
    const std::optional<std::array<Vector3d, 3>> fiducials = head_fiducials();
    if (!fiducials) {
        return fail(ErrorCode::InvalidArgument, "the digitization is not written: the LPA, nasion and RPA define the head frame and are not all taken");
    }
    if (datatype != "eeg" && datatype != "meg") {
        return fail(ErrorCode::InvalidArgument, "the BIDS datatype {} holds no digitization (use eeg or meg)", datatype);
    }
    if (subject.empty() || !BIDSPath::is_valid_entity_value(subject) || (!session.empty() && !BIDSPath::is_valid_entity_value(session))) {
        return fail(ErrorCode::InvalidArgument, "the subject \"{}\" or session \"{}\" is no BIDS label (letters and digits)", subject, session);
    }
    const std::optional<Matrix4d> transform = reference_to_head();
    const auto head = [&](const DigitizationPoint& point) -> Vector3d {
        return (*transform * point.reference.homogeneous()).head<3>();
    };
    BIDSPath base(root, subject, session, {}, datatype);
    if (!base.mkdirs()) {
        return fail(ErrorCode::Io, "cannot create {}", utf8_from_path(base.directory()));
    }
    std::vector<std::filesystem::path> written;
    JSONObject landmarks{{"NAS", json_of((*fiducials)[1])}, {"LPA", json_of((*fiducials)[0])}, {"RPA", json_of((*fiducials)[2])}};
    JSONObject system;
    if (datatype == "eeg") {
        base.set_space("CapTrak");
        // The electrodes in the montage's order, "n/a" for those not taken, as MNE-BIDS writes a channel without position
        std::vector<BIDSTSVRow> rows;
        for (const DigitizationElectrode& electrode : m_montage.electrodes) {
            BIDSTSVRow row{{"name", electrode.name}, {"x", "n/a"}, {"y", "n/a"}, {"z", "n/a"}};
            if (const std::optional<std::size_t> index = find(electrode.name)) {
                const Vector3d r = as_stored(head(m_points[*index]));
                row["x"] = number_text(r.x());
                row["y"] = number_text(r.y());
                row["z"] = number_text(r.z());
            }
            rows.push_back(std::move(row));
        }
        const std::filesystem::path electrodes = base.with_suffix("electrodes", ".tsv").file_path();
        const std::vector<std::string> columns{"name", "x", "y", "z"};
        if (!BIDSTSVFile::write_tsv(electrodes, columns, rows)) {
            return fail(ErrorCode::Io, "cannot write {}", utf8_from_path(electrodes));
        }
        written.push_back(electrodes);
        system.insert("EEGCoordinateSystem", "CapTrak");
        system.insert("EEGCoordinateUnits", "m");
        system.insert("EEGCoordinateSystemDescription", kCapTrakDescription);
        system.insert("AnatomicalLandmarkCoordinates", landmarks);
        system.insert("AnatomicalLandmarkCoordinateSystem", "CapTrak");
        system.insert("AnatomicalLandmarkCoordinateUnits", "m");
    } else {
        std::vector<const DigitizationPoint*> coilPoints;
        std::vector<const DigitizationPoint*> shape;
        for (const DigitizationPoint& point : m_points) {
            if (point.kind == FIFFV_POINT_HPI) {
                coilPoints.push_back(&point);
            } else if (point.kind == FIFFV_POINT_EXTRA) {
                shape.push_back(&point);
            }
        }
        std::ranges::sort(coilPoints, {}, &DigitizationPoint::ident);
        JSONObject coils;
        for (const DigitizationPoint* point : coilPoints) {
            coils.insert(std::format("coil{}", point->ident), json_of(head(*point)));
        }
        system.insert("MEGCoordinateSystem", "ElektaNeuromag");
        system.insert("MEGCoordinateUnits", "m");
        system.insert("MEGCoordinateSystemDescription", kNeuromagDescription);
        system.insert("HeadCoilCoordinates", coils);
        system.insert("HeadCoilCoordinateSystem", "ElektaNeuromag");
        system.insert("HeadCoilCoordinateUnits", "m");
        system.insert("AnatomicalLandmarkCoordinates", landmarks);
        system.insert("AnatomicalLandmarkCoordinateSystem", "ElektaNeuromag");
        system.insert("AnatomicalLandmarkCoordinateUnits", "m");
        if (!shape.empty()) {
            // The head shape as a CTF .pos file: the number of points, then "<ident> <x> <y> <z>" in centimetres
            std::ranges::sort(shape, {}, &DigitizationPoint::ident);
            std::string text = std::format("{}\n", shape.size());
            for (const DigitizationPoint* point : shape) {
                const Vector3d r = as_stored(head(*point)) * 100.0;
                text += std::format("{} {} {} {}\n", point->ident, number_text(r.x()), number_text(r.y()), number_text(r.z()));
            }
            const BIDSPath pos = base.with_suffix("headshape", ".pos");
            if (Expected<void> saved = write_text_file(pos.file_path(), text); !saved) {
                return std::unexpected(saved.error());
            }
            written.push_back(pos.file_path());
            system.insert("DigitizedHeadPoints", pos.basename());
            system.insert("DigitizedHeadPointsCoordinateSystem", "ElektaNeuromag");
            system.insert("DigitizedHeadPointsCoordinateUnits", "cm");
        }
    }
    const std::filesystem::path json = base.with_suffix("coordsystem", ".json").file_path();
    if (Expected<void> saved = write_text_file(json, JSONDocument(system).to_json()); !saved) {
        return std::unexpected(saved.error());
    }
    written.push_back(json);
    return written;
}
