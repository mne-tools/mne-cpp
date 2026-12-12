//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     simulated_digitizer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SimulatedDigitizer: a digitizer stylus and head reference sensor around a head of known points, for tests,
 *           documentation and headless runs of a HeadDigitization (T25.1).
 */

#ifndef ACQ_FIFF_SIMULATED_DIGITIZER_H
#define ACQ_FIFF_SIMULATED_DIGITIZER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_fiff_global.h"
#include "head_digitization.h"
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

#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * A digitizer without hardware: a head whose points are known in head coordinates (e.g. the digitization of a
 * recording) sits in the frame of the transmitter at a place drawn from a seed, with a head reference sensor fixed on
 * it; the stylus touches the head's points exactly. What it reports is what a Polhemus Fastrak would: the stylus tip
 * and the reference sensor's pose in the transmitter frame, so a HeadDigitization fed with it must give the head's
 * points back. The head can move (the sensor moves with it) and the sensor can slip on the head, which the
 * digitization's reference check must notice.
 *
 * The place of the head is drawn with SplitMix64 and Shoemake's uniform rotation, so it is the same on every
 * platform.
 *
 * @code
 * mne::SimulatedDigitizer digitizer(*mne::read_dig_fif("sample_audvis_raw.fif"), 7);
 * mne::HeadDigitization digitization;
 * const mne::DigitizationTarget next = digitization.next_target();
 * digitization.take(*digitizer.touch(next.kind, next.ident));
 * @endcode
 *
 * @since 3.0.0
 */
class ACQIOSHARED_EXPORT SimulatedDigitizer
{
public:
    //=========================================================================================================
    /**
     * @param[in] head   The points of the head in head coordinates, m; points in other frames are left out.
     * @param[in] seed   Seed of the head's place in the transmitter frame and of the sensor's orientation.
     */
    explicit SimulatedDigitizer(DigPointSet head, std::uint64_t seed = 1);

    /** @return The points of the head, head coordinates. */
    [[nodiscard]] const DigPointSet& head() const
    {
        return m_head;
    }

    /** @return The seed. */
    [[nodiscard]] std::uint64_t seed() const
    {
        return m_seed;
    }

    /** @return The head frame in the transmitter frame: transmitter coordinates of head coordinates. */
    [[nodiscard]] const Eigen::Isometry3d& head_to_device() const
    {
        return m_headToDevice;
    }

    /** @return The head reference sensor's pose on the head: head coordinates of sensor coordinates. */
    [[nodiscard]] const Eigen::Isometry3d& reference_to_head() const
    {
        return m_referenceToHead;
    }

    //=========================================================================================================
    /**
     * @param[in] position   A position on the head, head coordinates, m.
     *
     * @return The digitizer's update with the stylus tip there.
     */
    [[nodiscard]] StylusSample at(const Eigen::Vector3d& position) const;

    //=========================================================================================================
    /**
     * @param[in] kind    FIFFV_POINT_CARDINAL, _HPI, _EEG or _EXTRA.
     * @param[in] ident   The point's ident.
     *
     * @return The digitizer's update with the stylus on that point of the head, or NotFound.
     */
    [[nodiscard]] Expected<StylusSample> touch(int kind, int ident) const;

    //=========================================================================================================
    /**
     * @param[in] kind       FIFFV_POINT_CARDINAL, _HPI, _EEG or _EXTRA.
     * @param[in] ident      The point's ident.
     * @param[in] distance   How far off the head, m, on the line from the centre of the head's points.
     *
     * @return The digitizer's update with the stylus moving towards that point, or NotFound.
     */
    [[nodiscard]] Expected<StylusSample> hover(int kind, int ident, double distance) const;

    //=========================================================================================================
    /**
     * Moves the head in the transmitter frame; the reference sensor moves with it.
     *
     * @param[in] motion   The motion, transmitter coordinates.
     */
    void move_head(const Eigen::Isometry3d& motion);

    //=========================================================================================================
    /**
     * Lets the head reference sensor slip on the head.
     *
     * @param[in] offset   The slip, head coordinates, m.
     */
    void slip_reference(const Eigen::Vector3d& offset);

private:
    [[nodiscard]] const DigPoint* point(int kind, int ident) const;

    DigPointSet m_head;
    std::uint64_t m_seed = 1;
    Eigen::Vector3d m_centre = Eigen::Vector3d::Zero();
    Eigen::Isometry3d m_headToDevice = Eigen::Isometry3d::Identity();
    Eigen::Isometry3d m_referenceToHead = Eigen::Isometry3d::Identity();
};

} // namespace mne

#endif // ACQ_FIFF_SIMULATED_DIGITIZER_H
