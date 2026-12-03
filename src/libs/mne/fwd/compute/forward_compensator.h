//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     forward_compensator.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     March 2017
 * @brief    Software-gradiometer compensation wrapper that subtracts the reference-channel contribution from the primary forward field.
 *
 * CTF whole-head and 4D/BTi MEG systems acquire a bank of *reference
 * channels* located far from the head and form synthetic higher-order
 * gradiometers by subtracting linear combinations of those references
 * from each primary channel. The compensation coefficients @c k are
 * the @ref mne::Compensation matrices of the measurement info. To keep the forward
 * model consistent with the data, the same linear combination must be
 * applied to the predicted field: @c B_comp = B_primary − k·B_reference.
 *
 * ForwardCompensator wraps an underlying field/grad function pair (BEM or
 * sphere), evaluates it once for the primary coils and once for the
 * reference coils, and returns the compensated result. The class
 * mirrors @c fwdCompDataRec from MNE-C @c forward_compensator.h and preserves
 * the same callback signatures so it can be dropped into the source-space
 * loop without changes upstream.
 */

#ifndef FWD_FORWARD_COMPENSATOR_H
#define FWD_FORWARD_COMPENSATOR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>
#include <mne/fwd/fwd_types.h>
#include <mne/core/compensation.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/**
 * @name CTF compensation grades
 * Software gradient-compensation levels for CTF systems, as stored in the upper 16 bits of a MEG
 * channel's coil type.
 * @{
 */
inline constexpr auto MNE_CTFV_NOGRAD = 0; /**< No gradient compensation. */
inline constexpr auto MNE_CTFV_GRAD1 = 1;  /**< 1st-order gradient compensation. */
inline constexpr auto MNE_CTFV_GRAD2 = 2;  /**< 2nd-order gradient compensation. */
inline constexpr auto MNE_CTFV_GRAD3 = 3;  /**< 3rd-order gradient compensation. */
/** @} */

/**
 * @name CTF compensation grades as stored in CTF channel info (ASCII "G1BR", "G2OI", ...)
 * @{
 */
inline constexpr auto MNE_CTFV_COMP_UNKNOWN = -1;      /**< Grade not recognized. */
inline constexpr auto MNE_CTFV_COMP_NONE = 0;          /**< No compensation. */
inline constexpr auto MNE_CTFV_COMP_G1BR = 0x47314252; /**< 1st-order gradient, balanced reference. */
inline constexpr auto MNE_CTFV_COMP_G2BR = 0x47324252; /**< 2nd-order gradient, balanced reference. */
inline constexpr auto MNE_CTFV_COMP_G3BR = 0x47334252; /**< 3rd-order gradient, balanced reference. */
inline constexpr auto MNE_CTFV_COMP_G2OI = 0x47324f49; /**< 2nd-order gradient, off-diagonal. */
inline constexpr auto MNE_CTFV_COMP_G3OI = 0x47334f49; /**< 3rd-order gradient, off-diagonal. */
/** @} */

/**
 * @name 4D Neuroimaging compensation
 * @{
 */
inline constexpr auto MNE_4DV_COMP1 = 101; /**< 4D Neuroimaging 1st-order compensation. */
/** @} */

//=============================================================================================================
// mne FORWARD DECLARATIONS
//=============================================================================================================

class SensorCoilSet;

//=============================================================================================================
/**
 * Implements the Forward Compensation Data description (replaces @c fwdCompData / @c fwdCompDataRec from MNE-C @c forward_compensator.h).
 *
 * @brief CTF / 4D software-gradiometer wrapper that re-evaluates the primary field callback on a separate reference-coil set and subtracts the linear combination @c k·B_ref from the primary field to mirror the compensation already applied to the recorded data.
 */
class FWDSHARED_EXPORT ForwardCompensator
{
public:
    //=========================================================================================================
    /**
     * Constructs the Forward Compensation Data
     */
    ForwardCompensator();

    //=========================================================================================================
    /**
     * Destroys the Forward Compensation Data
     */
    ~ForwardCompensator();

    //=========================================================================================================
    /**
     * Calculate the compensated field for one dipole component.
     *
     * @param[in] rd       Dipole position.
     * @param[in] Q        Dipole moment direction.
     * @param[in] coils    Coil definitions.
     * @param[out] res     Result vector.
     * @param[in] client   Pointer to ForwardCompensator.
     *
     * @return OK on success, FAIL on error.
     */
    static int fwd_comp_field(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> res, void* client);

    //=========================================================================================================
    /**
     * Sets up the CTF compensation of the coils as MNE-C @c mne_make_ctf_comp: the compensation
     * matrix whose kind is the grade in the coil types of the MEG coils, restricted to those coils and
     * to the compensation coils. Coils without a grade stay uncompensated.
     *
     * @param[in] comps        The compensation matrices of the measurement info (calibrated); empty for none.
     * @param[in] coils        Main coil set.
     * @param[in] comp_coils   Compensation coils.
     *
     * @return OK on success (also when no compensation is needed), FAIL when the grade is not uniform,
     *         its matrix is missing or names a channel that is not among the coils.
     *
     * @since 3.0.0
     */
    int make_compensation(const std::vector<mne::Compensation>& comps,
                          SensorCoilSet* coils,
                          SensorCoilSet* comp_coils);

    //=========================================================================================================
    /**
     * Subtracts the compensation from fields of the main coils, as MNE-C @c mne_apply_ctf_comp.
     *
     * @param[in, out] res        Fields of the main coils.
     * @param[in]      comp_res   Fields of the compensation coils.
     *
     * @return OK on success, FAIL if the dimensions do not match the compensation.
     *
     * @since 3.0.0
     */
    int apply_compensation(Eigen::Ref<Eigen::VectorXf> res, const Eigen::Ref<const Eigen::VectorXf>& comp_res) const;

    //=========================================================================================================
    /**
     * Whether a compensation is set up.
     *
     * @return True if the fields are compensated.
     *
     * @since 3.0.0
     */
    bool is_compensated() const
    {
        return comp_matrix.size() > 0;
    }

    //=========================================================================================================
    /**
     * Compose a compensation data set.
     *
     * @param[in] comps        The compensation matrices of the measurement info (calibrated); empty for none.
     * @param[in] coils        Principal coil set.
     * @param[in] comp_coils   Compensation coils.
     * @param[in] field        Field computation function (single dipole component).
     * @param[in] vec_field    Vector field computation function (all components).
     * @param[in] field_grad   Field and gradient computation function.
     * @param[in] client       Client data passed to the computation functions.
     *
     * @return The created ForwardCompensator, or nullptr on error.
     */
    static std::unique_ptr<ForwardCompensator> fwd_make_comp_data(const std::vector<mne::Compensation>& comps,
                                                                  SensorCoilSet* coils,
                                                                  SensorCoilSet* comp_coils,
                                                                  fwdFieldFunc field,
                                                                  fwdVecFieldFunc vec_field,
                                                                  fwdFieldGradFunc field_grad,
                                                                  void* client);

    //=========================================================================================================
    /**
     * Calculate the compensated field for all three dipole components.
     *
     * @param[in] rd       Dipole position.
     * @param[in] coils    Coil definitions.
     * @param[out] res     Result matrix (3 x ncoil).
     * @param[in] client   Pointer to ForwardCompensator.
     *
     * @return OK on success, FAIL on error.
     */
    static int fwd_comp_field_vec(const Eigen::Vector3f& rd, SensorCoilSet& coils, Eigen::Ref<Eigen::MatrixXf> res, void* client);

    //=========================================================================================================
    /**
     * Calculate the compensated field and gradient for one dipole component.
     *
     * @param[in] rd       Dipole position.
     * @param[in] Q        Dipole moment direction.
     * @param[in] coils    Coil definitions.
     * @param[out] res     Result vector.
     * @param[out] xgrad   X-gradient result.
     * @param[out] ygrad   Y-gradient result.
     * @param[out] zgrad   Z-gradient result.
     * @param[in] client   Pointer to ForwardCompensator.
     *
     * @return OK on success, FAIL on error.
     */
    static int fwd_comp_field_grad(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, SensorCoilSet& coils,
                                   Eigen::Ref<Eigen::VectorXf> res, Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad,
                                   void* client);

public:
    Eigen::MatrixXf comp_matrix;               /**< Compensation coefficients: one row per main coil (zero without a grade), one column per entry of comp_sel. */
    Eigen::VectorXi comp_sel;                  /**< The compensation coils of the columns of comp_matrix. */
    int comp_kind = MNE_CTFV_COMP_NONE;        /**< The kind of the compensation applied (Compensation::kind), MNE_CTFV_COMP_NONE without. */
    std::shared_ptr<SensorCoilSet> comp_coils; /**< The compensation coil definitions, shared by per-thread copies. */
    fwdFieldFunc field;                        /**< Computes the field of given direction dipole. */
    fwdVecFieldFunc vec_field;                 /**< Computes the fields of all three dipole components. */
    fwdFieldGradFunc field_grad;               /**< Computes the field and gradient of one dipole direction. */
    void* client;                              /**< Client data to pass to the above functions. */
    Eigen::VectorXf work;                      /**< The work area. */
    Eigen::MatrixXf vec_work;                  /**< The vector work area (3 x ncoil). */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_fwd

#endif // FWD_FORWARD_COMPENSATOR_H
