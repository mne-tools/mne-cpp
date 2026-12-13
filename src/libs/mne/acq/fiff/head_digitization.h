//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     head_digitization.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    HeadDigitization: the points of a head taken with a digitizer stylus relative to a head reference sensor,
 *           in the order fiducials, HPI coils, EEG electrodes of a montage and head shape points, in head
 *           coordinates from the fiducials, with checks, and saved as -dig.fif and BIDS (T25.1, D59).
 */

#ifndef ACQ_FIFF_HEAD_DIGITIZATION_H
#define ACQ_FIFF_HEAD_DIGITIZATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_fiff_global.h"
#include <mne/base/error.h>
#include <mne/core/dig_point_set.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The transform from an arbitrary RAS frame into the Neuromag head frame defined by three fiducials, as
 * mne.transforms.get_ras_to_neuromag_trans computes it: the x axis runs from the LPA through the RPA, the origin is
 * where the nasion projects onto that axis, the y axis points from the origin to the nasion and z = x cross y.
 *
 * @param[in] nasion   The nasion in the RAS frame, m.
 * @param[in] lpa      The left preauricular point, m.
 * @param[in] rpa      The right preauricular point, m.
 *
 * @return The 4x4 transform from the RAS frame to the head frame.
 *
 * @since 3.0.0
 */
[[nodiscard]] ACQIOSHARED_EXPORT Eigen::Matrix4d ras_to_neuromag_transform(const Eigen::Vector3d& nasion, const Eigen::Vector3d& lpa,
                                                                           const Eigen::Vector3d& rpa);

//=============================================================================================================
/**
 * @brief One update of a digitizer: the stylus tip and the pose of the head reference sensor, in the frame of the
 * transmitter. Positions are in metres; the orientation turns the sensor's axes into the transmitter's (a Polhemus
 * station's quaternion w, x, y, z).
 *
 * @since 3.0.0
 */
struct ACQIOSHARED_EXPORT StylusSample
{
    Eigen::Vector3d stylus = Eigen::Vector3d::Zero();                          /**< The stylus tip. */
    Eigen::Vector3d reference = Eigen::Vector3d::Zero();                       /**< The head reference sensor. */
    Eigen::Quaterniond reference_orientation = Eigen::Quaterniond::Identity(); /**< Its orientation. */

    /** @return The stylus tip in the frame of the head reference sensor, which moves with the head. */
    [[nodiscard]] Eigen::Vector3d stylus_in_reference() const;

    /** @return Whether every value is finite and the orientation a rotation. */
    [[nodiscard]] bool valid() const;
};

//=============================================================================================================
/**
 * @brief Where a digitization stands: what its next point belongs to.
 *
 * @since 3.0.0
 */
enum class DigitizationPhase
{
    Fiducials, /**< LPA, nasion, RPA. */
    HPI,       /**< The HPI coils. */
    EEG,       /**< The EEG electrodes of the montage. */
    HeadShape  /**< Extra head shape points, as many as wanted. */
};

//=============================================================================================================
/**
 * @param[in] phase   A phase.
 *
 * @return Its name: "fiducials", "hpi", "eeg" or "head_shape".
 *
 * @since 3.0.0
 */
[[nodiscard]] ACQIOSHARED_EXPORT std::string_view to_string(DigitizationPhase phase) noexcept;

//=============================================================================================================
/**
 * @brief A point to take: its FIFF kind and ident, its label and its phase.
 *
 * @since 3.0.0
 */
struct ACQIOSHARED_EXPORT DigitizationTarget
{
    int kind = 0;                                           /**< FIFFV_POINT_CARDINAL, _HPI, _EEG or _EXTRA. */
    int ident = 0;                                          /**< Its ident: 1 LPA, 2 nasion, 3 RPA; the coil's; the electrode's; the head shape point's from 1. */
    std::string label;                                      /**< "LPA", "Nasion", "RPA", "HPI 1", the electrode, "Extra 1". */
    DigitizationPhase phase = DigitizationPhase::Fiducials; /**< What it belongs to. */
    bool repeat = false;                                    /**< Whether it replaces a point taken before. */
};

//=============================================================================================================
/**
 * @brief A point taken: kind, ident and label, and where it is relative to the head reference sensor.
 *
 * @since 3.0.0
 */
struct ACQIOSHARED_EXPORT DigitizationPoint
{
    int kind = 0;                                        /**< FIFFV_POINT_CARDINAL, _HPI, _EEG or _EXTRA. */
    int ident = 0;                                       /**< Its ident. */
    std::string label;                                   /**< Its label. */
    Eigen::Vector3d reference = Eigen::Vector3d::Zero(); /**< Position in the frame of the head reference sensor, m. */
};

//=============================================================================================================
/**
 * @brief An EEG electrode of a montage: its name, ident and, if the montage has one, its position in the head frame of
 * the montage.
 *
 * @since 3.0.0
 */
struct ACQIOSHARED_EXPORT DigitizationElectrode
{
    std::string name;                             /**< Name, e.g. "Fp1" or "EEG001". */
    int ident = 0;                                /**< FIFF ident, as mne.channels.make_dig_montage numbers it. */
    std::optional<Eigen::Vector3d> head_position; /**< Template position in the montage's head frame, m. */
};

//=============================================================================================================
/**
 * @brief The EEG electrodes to take, in their order, with the fiducials of the montage's template head when it has
 * positions (they scale the template to the head being digitized).
 *
 * @since 3.0.0
 */
struct ACQIOSHARED_EXPORT DigitizationMontage
{
    std::string name;                                        /**< E.g. "standard_1020"; empty for none. */
    std::vector<DigitizationElectrode> electrodes;           /**< The electrodes in the order they are taken. */
    std::optional<std::array<Eigen::Vector3d, 3>> fiducials; /**< LPA, nasion, RPA of the template, head frame, m. */
};

//=============================================================================================================
/**
 * @brief A check that found something to look at: a stable code, a message and a hint for people and agents, the
 * point concerned and the distance against its threshold.
 *
 * Codes: "fiducial_asymmetry" (the LPA and RPA lie at different distances from the origin), "far_from_head_shape" (a
 * point lies away from the sphere fitted to the other points), "far_from_montage" (an electrode lies away from its
 * place in the montage, scaled to this head), "reference_moved" (a fiducial taken again lies away from where it was
 * taken: the head reference sensor moved on the head).
 *
 * @since 3.0.0
 */
struct ACQIOSHARED_EXPORT DigitizationWarning
{
    std::string code;          /**< The check. */
    std::string message;       /**< What it found. */
    std::string hint;          /**< What to do. */
    std::string label;         /**< The point concerned. */
    double distance_mm = 0.0;  /**< The distance found, mm. */
    double threshold_mm = 0.0; /**< The threshold of the check, mm. */
};

//=============================================================================================================
/**
 * @brief The thresholds of the checks, in millimetres.
 *
 * @since 3.0.0
 */
struct ACQIOSHARED_EXPORT DigitizationThresholds
{
    double fiducial_asymmetry_mm = 20.0; /**< Largest difference of the distances of LPA and RPA from the origin. */
    double head_shape_mm = 40.0;         /**< Largest distance of a point from the sphere fitted to the others. */
    int head_shape_min_points = 10;      /**< Points needed besides the one checked before the sphere is fitted. */
    double montage_mm = 30.0;            /**< Largest distance of an electrode from its scaled montage position. */
    double reference_moved_mm = 5.0;     /**< Largest distance of a fiducial taken again from its first position. */
};

//=============================================================================================================
/**
 * @brief How far a point lies from the head shape and from its place in the montage.
 *
 * @since 3.0.0
 */
struct ACQIOSHARED_EXPORT DigitizationDistances
{
    std::optional<double> head_shape_mm; /**< From the sphere fitted to the other points, once there are enough. */
    std::optional<double> montage_mm;    /**< From its montage position scaled to this head, for an electrode. */
};

//=============================================================================================================
/**
 * @brief A fiducial taken again to check that the head reference sensor stayed where it was on the head.
 *
 * @since 3.0.0
 */
struct ACQIOSHARED_EXPORT DigitizationVerification
{
    std::string label;                                   /**< "LPA", "Nasion" or "RPA". */
    Eigen::Vector3d reference = Eigen::Vector3d::Zero(); /**< Where it was taken again, frame of the reference sensor, m. */
    double distance_mm = 0.0;                            /**< Its distance from the fiducial, mm. */
};

//=============================================================================================================
/**
 * The points of a head taken with a digitizer stylus (a Polhemus Fastrak through polhemus://, or a simulated one),
 * each relative to a head reference sensor fixed on the head, so the head may move while it is digitized.
 *
 * The points come in a fixed order: the fiducials LPA, nasion and RPA, the HPI coils, the EEG electrodes of the
 * montage and then head shape points, as many as wanted. next_target() names the point the next take() records: the
 * first one missing in that order, or a point to take again after repeat(). Once the three fiducials are there,
 * every point has head coordinates (mne.transforms.get_ras_to_neuromag_trans of the fiducials). A point can be
 * taken again (repeat()), removed (remove()) or, for an electrode not on the head, skipped (skip()). warnings() runs
 * the checks on the points; verify() takes a fiducial again to check the head reference sensor.
 *
 * The digitization is a value: copy it to keep a state, e.g. for undo. dig() holds the points in head coordinates in
 * the order of mne.channels.make_dig_montage; save_fif() writes them as mne.io.write_dig does, save_bids() as
 * MNE-BIDS writes the electrodes and coordinate system of a recording.
 *
 * @code
 * mne::HeadDigitization digitization;
 * digitization.set_montage(montage);                       // e.g. from mne::make_standard_montage("standard_1020")
 * while (digitization.next_target().phase != mne::DigitizationPhase::HeadShape) {
 *     digitization.take(sample);                           // a StylusSample when the stylus button is pressed
 * }
 * digitization.save_fif("sub-01-dig.fif");
 * @endcode
 *
 * @since 3.0.0
 */
class ACQIOSHARED_EXPORT HeadDigitization
{
public:
    /** An empty digitization with four HPI coils and no montage. */
    HeadDigitization();

    //=========================================================================================================
    /**
     * Sets the EEG electrodes to take. Electrodes already taken stay if the montage has their name (with its ident),
     * the others go.
     *
     * @param[in] montage   The montage.
     */
    void set_montage(DigitizationMontage montage);

    /** @return The montage. */
    [[nodiscard]] const DigitizationMontage& montage() const
    {
        return m_montage;
    }

    //=========================================================================================================
    /**
     * Sets the number of HPI coils; coils beyond it go.
     *
     * @param[in] count   Coils, 0 to 32.
     *
     * @return Nothing, or InvalidArgument.
     */
    [[nodiscard]] Expected<void> set_hpi_count(int count);

    /** @return The number of HPI coils. */
    [[nodiscard]] int hpi_count() const
    {
        return m_hpiCount;
    }

    /** @param[in] thresholds   The thresholds of the checks. */
    void set_thresholds(const DigitizationThresholds& thresholds)
    {
        m_thresholds = thresholds;
    }

    /** @return The thresholds of the checks. */
    [[nodiscard]] const DigitizationThresholds& thresholds() const
    {
        return m_thresholds;
    }

    /** @return The point the next take() records. */
    [[nodiscard]] DigitizationTarget next_target() const;

    //=========================================================================================================
    /**
     * Records the stylus tip as the next point (next_target()), relative to the head reference sensor.
     *
     * @param[in] sample   The digitizer's update when the stylus button was pressed.
     *
     * @return The index of the point in points(), or InvalidArgument: the sample is not finite, the fiducials would
     *         not define a head frame (the LPA and RPA coincide, or the nasion lies on the line through them), or the
     *         points are head coordinates of a file (in_head_coordinates()).
     */
    [[nodiscard]] Expected<std::size_t> take(const StylusSample& sample);

    //=========================================================================================================
    /**
     * Marks a point to be taken again: the next take() replaces it.
     *
     * @param[in] label   Its label, e.g. "Nasion", "HPI 2", "Cz" or "Extra 7"; a target that is not taken yet is
     *                    taken next too.
     *
     * @return Nothing, or NotFound.
     */
    [[nodiscard]] Expected<void> repeat(std::string_view label);

    /** Takes the points in their order again: drops a pending repeat(). */
    void cancel_repeat()
    {
        m_repeat.reset();
    }

    //=========================================================================================================
    /**
     * Removes a point. A fiducial, coil or electrode removed is the next to take again (in its order); head shape
     * points after it move up and are renumbered.
     *
     * @param[in] label   Its label.
     *
     * @return Nothing, or NotFound.
     */
    [[nodiscard]] Expected<void> remove(std::string_view label);

    //=========================================================================================================
    /**
     * Skips an electrode of the montage that is not on the head (written as "n/a" in BIDS); taking it with repeat()
     * undoes that.
     *
     * @param[in] label   The electrode.
     *
     * @return Nothing, or NotFound.
     */
    [[nodiscard]] Expected<void> skip(std::string_view label);

    /** Removes every point, skip and verification; the montage and the number of coils stay, and the digitizer may take points again. */
    void clear();

    //=========================================================================================================
    /**
     * Replaces the points and skips, e.g. by those of a saved session; a pending repeat() and the verification go.
     *
     * @param[in] points               The points, positions in the frame of the head reference sensor.
     * @param[in] skipped              The electrodes skipped.
     * @param[in] in_head_coordinates  Whether the positions are head coordinates without a head reference sensor, as
     *                                 from_dig() gives them, so take() and verify() refuse (@since 3.0.0).
     *
     * @return Nothing, or InvalidArgument (a point of no FIFF kind of a digitization, a label twice, a position that
     *         is not finite, or fiducials without a head frame), which leaves the digitization as it was.
     */
    [[nodiscard]] Expected<void> restore(std::vector<DigitizationPoint> points, std::vector<std::string> skipped, bool in_head_coordinates = false);

    //=========================================================================================================
    /**
     * @return Whether the points are head coordinates of a file (from_dig(), read()) rather than taken relative to a
     *         head reference sensor: points of a digitizer cannot join them, so take() and verify() refuse until
     *         clear().
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool in_head_coordinates() const
    {
        return m_inHeadCoordinates;
    }

    //=========================================================================================================
    /**
     * Takes a fiducial again to check that the head reference sensor did not move on the head; the result stays
     * until the fiducial is taken again or removed, and warnings() reports "reference_moved" when it is too far.
     *
     * @param[in] label    "LPA", "Nasion" or "RPA".
     * @param[in] sample   The digitizer's update with the stylus on that fiducial.
     *
     * @return The verification, or NotFound (no such fiducial taken) or InvalidArgument (the sample is not finite).
     */
    [[nodiscard]] Expected<DigitizationVerification> verify(std::string_view label, const StylusSample& sample);

    /** @return The last verification, if any. */
    [[nodiscard]] const std::optional<DigitizationVerification>& verification() const
    {
        return m_verification;
    }

    /** @return The points taken, in the order they were taken. */
    [[nodiscard]] const std::vector<DigitizationPoint>& points() const
    {
        return m_points;
    }

    /** @return The electrodes skipped. */
    [[nodiscard]] const std::vector<std::string>& skipped() const
    {
        return m_skipped;
    }

    //=========================================================================================================
    /**
     * @param[in] label   A label, e.g. "Nasion".
     *
     * @return The index of the point with this label in points(), if taken.
     */
    [[nodiscard]] std::optional<std::size_t> find(std::string_view label) const;

    /** @return The transform from the frame of the head reference sensor to the head frame, once the fiducials are taken. */
    [[nodiscard]] std::optional<Eigen::Matrix4d> reference_to_head() const;

    //=========================================================================================================
    /**
     * @param[in] point   A point of points().
     *
     * @return Its position in the head frame, m, once the fiducials are taken.
     */
    [[nodiscard]] std::optional<Eigen::Vector3d> head_position(const DigitizationPoint& point) const;

    //=========================================================================================================
    /**
     * @param[in] electrode   An electrode of the montage.
     *
     * @return Its montage position scaled to this head (x by the distance of LPA and RPA, y by the distance of the
     *         nasion from the origin, z by their mean, each against the template), once the fiducials are taken and
     *         if the montage has positions.
     */
    [[nodiscard]] std::optional<Eigen::Vector3d> montage_position(const DigitizationElectrode& electrode) const;

    /** @return The distances of every point of points(), in its order; empty values until the fiducials are taken. */
    [[nodiscard]] std::vector<DigitizationDistances> distances() const;

    /** @return The checks that found something, in the order of the points. */
    [[nodiscard]] std::vector<DigitizationWarning> warnings() const;

    //=========================================================================================================
    /**
     * @param[in] kind   FIFFV_POINT_CARDINAL, _HPI, _EEG or _EXTRA.
     *
     * @return The number of points of that kind taken.
     */
    [[nodiscard]] int count(int kind) const;

    /** @return Whether the fiducials, coils and electrodes (taken or skipped) are all there. */
    [[nodiscard]] bool complete() const;

    //=========================================================================================================
    /**
     * @return The points in head coordinates (FIFFV_COORD_HEAD) in the order of mne.channels.make_dig_montage:
     *         LPA, nasion, RPA, the coils, the head shape points, the electrodes; empty until the fiducials are taken.
     */
    [[nodiscard]] DigPointSet dig() const;

    //=========================================================================================================
    /**
     * Writes dig() to a FIFF file, as mne.io.write_dig does; mne.channels.read_dig_fif reads it.
     *
     * @param[in] path   The file, e.g. "sub-01-dig.fif".
     *
     * @return Nothing, or InvalidArgument (no fiducials) or Io.
     */
    [[nodiscard]] Expected<void> save_fif(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * Writes the digitization into a BIDS dataset as MNE-BIDS writes it for a recording: for EEG the files
     * sub-SUBJECT[_ses-SESSION]_space-CapTrak_electrodes.tsv and _coordsystem.json; for MEG the _coordsystem.json in
     * ElektaNeuromag with the HPI coils and the fiducials, and the head shape points in _headshape.pos (the number of
     * points, then a line "ident x y z" in centimetres per point, as a CTF .pos file).
     *
     * @param[in] root       The root of the dataset.
     * @param[in] subject    The subject label, without "sub-".
     * @param[in] session    The session label, without "ses-"; empty for none.
     * @param[in] datatype   "eeg" or "meg".
     *
     * @return The files written, or InvalidArgument (no fiducials, an invalid label or datatype) or Io.
     */
    [[nodiscard]] Expected<std::vector<std::filesystem::path>> save_bids(const std::filesystem::path& root, const std::string& subject,
                                                                         const std::string& session, const std::string& datatype) const;

    //=========================================================================================================
    /**
     * Makes a digitization of points in head coordinates, e.g. one read from a file, to use instead of digitizing:
     * every point counts as taken at its head position, the montage is its EEG electrodes at their own positions with
     * its fiducials, and it takes as many HPI coils as the highest coil ident.
     *
     * @param[in] dig               The points, in head coordinates (FIFFV_COORD_HEAD), with the LPA, nasion and RPA.
     * @param[in] name              The name of the montage, e.g. the file the points came from.
     * @param[in] electrode_names   The names of the EEG electrodes in the order of @p dig; "EEG001", ... by their
     *                              idents (as mne.channels.read_dig_fif names them) when empty.
     * @param[in] skipped           Electrodes of the montage without a position, appended to it as skipped.
     *
     * @return The digitization, or InvalidArgument: a point not in head coordinates, no fiducials that define a head
     *         frame, a coil ident above 32, or names that do not match the electrodes.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<HeadDigitization> from_dig(const DigPointSet& dig, const std::string& name, const std::vector<std::string>& electrode_names = {},
                                                             const std::vector<std::string>& skipped = {});

    //=========================================================================================================
    /**
     * Reads a digitization written before (from_dig()): the digitizer points of a FIFF file (a -dig.fif or a
     * recording, as mne.channels.read_dig_fif), the electrodes and landmarks of a BIDS _electrodes.tsv with its
     * _coordsystem.json in CapTrak (as save_bids() and MNE-BIDS write them), or the landmarks, head coils and head
     * shape (_headshape.pos) of a BIDS MEG _coordsystem.json in ElektaNeuromag.
     *
     * @param[in] path   The file.
     *
     * @return The digitization, or NotFound, Io, Format or InvalidArgument (another coordinate system than one with
     *         the head frame, no fiducials).
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<HeadDigitization> read(const std::filesystem::path& path);

private:
    [[nodiscard]] std::vector<DigitizationTarget> ordered_targets() const;
    [[nodiscard]] std::optional<DigitizationTarget> target_of(std::string_view label) const;
    [[nodiscard]] std::optional<std::array<Eigen::Vector3d, 3>> head_fiducials() const;
    void renumber_head_shape();

    DigitizationMontage m_montage;
    int m_hpiCount = 4;
    DigitizationThresholds m_thresholds;
    std::vector<DigitizationPoint> m_points;
    std::vector<std::string> m_skipped;
    std::optional<DigitizationTarget> m_repeat;
    std::optional<DigitizationVerification> m_verification;
    bool m_inHeadCoordinates = false;
};

} // namespace mne

#endif // ACQ_FIFF_HEAD_DIGITIZATION_H
