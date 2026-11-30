//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     projection.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     September 2012
 * @brief    SSP projection item: a named projection vector set with active/desired flags, parsed from FIFFB_PROJ_ITEM.
 *
 * Signal-Space Projection (SSP) removes a low-rank subspace from MEG/EEG
 * data; the projector itself is stored under @c FIFFB_PROJ /
 * @c FIFFB_PROJ_ITEM tags. @ref mne::Projection is the C++ wrapper for one such
 * item: a description, the kind (@c FIFFV_PROJ_ITEM_FIELD,
 * @c FIFFV_PROJ_ITEM_EEG_AVREF, ...), the active flag, the desired flag
 * and the named matrix carrying the projection vectors keyed by channel
 * name. The list of @ref mne::Projection inside @ref mne::FiffInfo::projs "FiffInfo::projs" is what
 * @ref mne::FiffRawData and @ref mne::FiffEvoked apply (or de-apply) via
 * @c make_projector during raw / evoked processing, with field-for-field
 * parity to @c mne.Projection / @c mne.compute_proj_* in MNE-Python.
 */

#ifndef CORE_PROJECTION_H
#define CORE_PROJECTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include "named_matrix.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <string>
#include <map>
#include <vector>
#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Single SSP projection item: kind, active flag, desired flag and the named projection vector matrix.
 *
 * Maps one @c FIFFB_PROJ_ITEM block to a C++ value: description, kind,
 * @c nvec, @c active, plus a @ref NamedMatrix whose row names are the
 * channels the projector acts on. Multiple @ref Projection instances form
 * the @c info['projs'] list and are combined into one projection
 * operator by @c make_projector when raw / evoked data is loaded.
 *
 * @snippet ex_fiff_api/main.cpp fiff_proj_usage
 */
class CORESHARED_EXPORT Projection
{
public:
    //=========================================================================================================
    /**
     * Default constructor.
     */
    Projection();

    //=========================================================================================================
    /**
     * Copy constructor.
     *
     * @param[in] p_Projection  SSP projector data which should be copied.
     */
    Projection(const Projection& p_Projection);

    //=========================================================================================================
    /**
     * Copy assignment. Every member has value semantics, so the
     * compiler-generated member-wise assignment is correct. It is declared
     * explicitly because declaring a copy constructor and/or a destructor
     * deprecates the implicitly generated one.
     *
     * @param[in] other   Object to assign from.
     *
     * @return reference to this object.
     */
    Projection& operator=(const Projection& other) = default;

    //=========================================================================================================
    /**
     * Constructor
     *
     * @param[in] p_kind     Projection kind (FIFFV_PROJ_ITEM_* constant).
     * @param[in] p_active   Whether the projector is already applied to the data.
     * @param[in] p_desc     Human-readable description of the projector.
     * @param[in] p_data     Projection vectors with channel names; a deep copy is stored.
     */
    explicit Projection(std::int32_t p_kind,
                        bool p_active,
                        std::string p_desc,
                        NamedMatrix& p_data);

    //=========================================================================================================
    /**
     * Destroys the Projection.
     */
    ~Projection();

    //=========================================================================================================
    /**
     * Set all projections to active
     *
     * @param[in, out] p_qListProjection  activates projectors in place.
     */
    static void activate_projs(std::vector<Projection>& p_qListProjection);

    //=========================================================================================================
    /**
     * mne_make_projector
     *
     * ToDo move this to fiff_proj; Before: check if info is needed and if make_projector_info should be also moved.
     *
     * Make an SSP operator
     *
     * @param[in] projs      A set of projection vectors.
     * @param[in] ch_names   A cell array of channel names.
     * @param[out] proj      The projection operator to apply to the data.
     * @param[in] bads       Bad channels to exclude.
     * @param[out] U         The orthogonal basis of the projection vectors.
     *
     * @return nproj - How many items in the projector.
     */
    static std::int32_t make_projector(const std::vector<Projection>& projs,
                                       const StringList& ch_names,
                                       Eigen::MatrixXd& proj,
                                       const StringList& bads,
                                       Eigen::MatrixXd& U);

    //=========================================================================================================
    /**
     * Makes an SSP operator, as make_projector() with the basis of the projection vectors, without returning it.
     *
     * @param[in] projs      A set of projection vectors.
     * @param[in] ch_names   A cell array of channel names.
     * @param[out] proj      The projection operator to apply to the data.
     * @param[in] bads       Bad channels to exclude.
     *
     * @return nproj - How many items in the projector.
     *
     * @since 3.0.0
     */
    static std::int32_t make_projector(const std::vector<Projection>& projs,
                                       const StringList& ch_names,
                                       Eigen::MatrixXd& proj,
                                       const StringList& bads = {});

    //=========================================================================================================
    /**
     * overloading the stream out operator<<
     *
     * @param[in] out           The stream to which the fiff projector should be assigned to.
     * @param[in] p_Projection    Fiff projector which should be assigned to the stream.
     *
     * @return the stream with the attached fiff projector.
     */
    friend std::ostream& operator<<(std::ostream& out, const mne::Projection& p_Projection);

public:
    std::int32_t kind; /**< Fiff kind. */
    bool active;       /**< If fiff projector active. */
    std::string desc;  /**< Projector description. */

    NamedMatrix data; /**< Projector data, rows are equal to the length of channels. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline std::ostream& operator<<(std::ostream& out, const mne::Projection& p_Projection)
{
    out << "#### Fiff Projector ####\n";
    out << "\tKind: " << p_Projection.kind << std::endl;
    out << "\tactive: " << p_Projection.active << std::endl;
    out << "\tdesc: " << p_Projection.desc.c_str() << std::endl;
    out << "\tdata:\n\t" << p_Projection.data << std::endl;
    return out;
}
} // NAMESPACE

#endif // CORE_PROJECTION_H
