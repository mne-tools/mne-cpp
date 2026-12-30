//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     sensor_coil_set.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     December 2016
 * @brief    Container of SensorCoil instances representing either a sensor-type *template database* or a concrete per-channel sensor array.
 *
 * SensorCoilSet serves two roles. As a *template database* it is the
 * in-memory image of @c coil_def.dat, the canonical CTF/Elekta file
 * mapping a numeric coil type (3022 = MEGIN VectorView magnetometer,
 * 3024 = planar gradiometer, 5001 = CTF axial gradiometer, ...) to a
 * normalised set of integration points and weights. As a *per-channel
 * array* it holds one SensorCoil per recorded MEG channel, with the
 * template's integration points already rotated and translated into the
 * device-, head- or MRI-coordinate frame via the supplied Transform.
 *
 * Mirrors @c fwdCoilSetRec from MNE-C; @c create_meg_coils() is the
 * counterpart of @c read_meg_coils()/@c make_meg_coils() and is the only
 * route by which raw @c ChannelInfo records become objects the forward
 * solver can integrate against.
 */

#ifndef FWD_SENSOR_COIL_SET_H
#define FWD_SENSOR_COIL_SET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>
#include "sensor_coil.h"
#include <mne/io/fiff/fiff_types.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>
#include <memory>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{
class BEMCoilSolution;
//=============================================================================================================
/**
 * Implements SensorCoilSet (replaces @c fwdCoilSet / @c fwdCoilSetRec from MNE-C @c fwd_types.h).
 *
 * @brief Container of SensorCoil instances acting both as the in-memory image of the @c coil_def.dat template database and as a per-channel sensor array in a chosen coordinate frame (device / head / MRI).
 *
 * @snippet ex_fwd_api/main.cpp fwd_coil_set_usage
 */
class FWDSHARED_EXPORT SensorCoilSet
{
public:
    //=========================================================================================================
    /**
     * Constructs the Forward Coil Set description
     */
    SensorCoilSet();

    //=========================================================================================================
    /**
     * Destroys the Forward Coil Set description
     */
    ~SensorCoilSet();

    //=========================================================================================================
    /**
     * Create a MEG coil definition using a database of templates
     * Change the coordinate frame if so desired
     *
     * @param[in] ch     Channel information to use.
     * @param[in] acc    Required accuracy.
     * @param[in] t      Transform the points using this.
     *
     * @return   The created meg coil.
     */
    std::unique_ptr<SensorCoil> create_meg_coil(const mne::ChannelInfo& ch, int acc, const mne::Transform& t = mne::Transform());

    //=========================================================================================================
    /**
     * Create a MEG coil set definition using a database of templates
     * Change the coordinate frame if so desired
     *
     * @param[in] chs     Channel information to use.
     * @param[in] nch    Number of channels.
     * @param[in] acc    Required accuracy.
     * @param[in] t      Transform the points using this.
     *
     * @return   The created meg coil set.
     */
    std::unique_ptr<SensorCoilSet> create_meg_coils(const std::vector<mne::ChannelInfo>& chs,
                                                    int nch,
                                                    int acc,
                                                    const mne::Transform& t = mne::Transform());

    //=========================================================================================================
    /**
     * Create an EEG electrode set from channel positions in head coordinates.
     *
     * @param[in] chs    Channel information to use.
     * @param[in] nch    Number of channels.
     * @param[in] t      Optional transform from head coordinates.
     *
     * @return   The electrodes in head coordinates or the target frame of @p t.
     */
    static std::unique_ptr<SensorCoilSet> create_eeg_els(const std::vector<mne::ChannelInfo>& chs,
                                                         int nch,
                                                         const mne::Transform& t = mne::Transform());

    //=========================================================================================================
    /**
     * Read a coil definitions from file
     *
     * @param[in] name   File name to read from.
     *
     * @return   The read meg coil set.
     */
    static std::unique_ptr<SensorCoilSet> read_coil_defs(const std::filesystem::path& name);

    //=========================================================================================================
    /**
     * Make a coil set duplicate
     *
     * @param[in] t      Transformation which should be applied to the duplicate.
     *
     * @return   The duplicated coil set.
     */
    std::unique_ptr<SensorCoilSet> dup_coil_set(const mne::Transform& t = mne::Transform()) const;

    //=========================================================================================================
    /**
     * Checks if a set of templates contains a planar coil of a specified type.
     *
     * @param[in] type   This is the coil type we are interested in.
     *
     * @return   True if set contains a planar coil of specified type, false otherwise.
     */
    bool is_planar_coil_type(int type) const;

    //=========================================================================================================
    /**
     * Checks if a set of templates contains an axial coil of a specified type.
     *
     * @param[in] type   This is the coil type we are interested in.
     *
     * @return   True if set contains an axial coil of specified type, false otherwise.
     */
    bool is_axial_coil_type(int type) const;

    //=========================================================================================================
    /**
     * Checks if a set of templates contains a magnetometer of a specified type.
     *
     * @param[in] type   This is the coil type we are interested in.
     *
     * @return   True if set contains a magnetometer of specified type, false otherwise.
     */
    bool is_magnetometer_coil_type(int type) const;

    //=========================================================================================================
    /**
     * Checks if a set of templates contains an EEG electrode of a specified type.
     *
     * @param[in] type   This is the coil type we are interested in.
     *
     * @return   True if set contains an EEG electrode of specified type, false otherwise.
     */
    bool is_eeg_electrode_type(int type) const;

private:
    //=========================================================================================================
    /**
     * Add a new coil template to this set.
     *
     * @param[in] type            Coil type identifier.
     * @param[in] coil_class      Coil class (MAG, AXIAL_GRAD, PLANAR_GRAD, etc.).
     * @param[in] acc             Accuracy level.
     * @param[in] np              Number of integration points.
     * @param[in] size            Coil size.
     * @param[in] base            Baseline.
     * @param[in] desc            Human-readable description.
     *
     * @return Non-owning pointer to the newly created coil, or nullptr on error.
     */
    SensorCoil* fwd_add_coil_to_set(int type, int coil_class, int acc, int np, float size, float base, const std::string& desc);

public:
    std::vector<std::unique_ptr<SensorCoil>> coils; /**< The coil or electrode positions. */
    int coord_frame;                                /**< Common coordinate frame. */
    std::unique_ptr<BEMCoilSolution> user_data;     /**< Coil-specific BEM solution. */

    /**
     * Number of coils (convenience accessor).
     *
     * @return Number of coils or electrodes in this set.
     */
    inline int ncoil() const
    {
        return static_cast<int>(coils.size());
    }
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_fwd

#endif // FWD_SENSOR_COIL_SET_H
