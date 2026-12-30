//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     conductor_model.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     March 2017
 * @brief    Boundary Element Method (BEM) volume-conductor model — layered triangulated surfaces, conductivities, IP-approach matrix and potential-solution matrix.
 *
 * The BEM reformulates the EEG/MEG forward problem from a 3-D PDE on the
 * head volume into a 2-D integral equation on the boundaries between
 * compartments of piecewise-constant conductivity (typically scalp, outer
 * skull, inner skull). Hamalainen & Sarvas (1989) discretise that
 * equation by linear collocation on a triangulated surface, giving a
 * dense linear system whose inverse — stored here as @c solution — maps
 * the infinite-medium potential at every node to the true bounded-medium
 * potential. From that node potential, electrode voltages follow by
 * linear interpolation and MEG fields follow from the Geselowitz
 * formula.
 *
 * Because the scalp/skull conductivity ratio (≈50–1) makes the system
 * ill-conditioned, the *Isolated Skull Approach* (IP) of Meijs et al.
 * pre-conditions the inner-skull block; @c FWD_BEM_IP_APPROACH_LIMIT and
 * @c ip_approach_limit guard that step. Constants @c FWD_BEM_LINEAR_COLL
 * and @c FWD_BEM_CONSTANT_COLL select the linear- or constant-potential
 * basis, and @c FWD_BEM_LIN_FIELD_* selects the analytic integral used
 * for the MEG primary-current term (Simple / Ferguson / Urankar).
 *
 * Refactored from the MNE-C @c fwdBemModelRec struct in
 * @c fwd_types.h and the solver routines in @c fwd_bem_linear_collocation.c.
 */

#ifndef FWD_CONDUCTOR_MODEL_H
#define FWD_CONDUCTOR_MODEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/core/transform.h>
#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/core/compensation.h>
#include <mne/core/named_matrix.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <memory>
#include <vector>

//=============================================================================================================
// BEM METHOD CONSTANTS
//=============================================================================================================

namespace mne
{

constexpr int FWD_BEM_UNKNOWN = -1;
constexpr int FWD_BEM_CONSTANT_COLL = 1;
constexpr int FWD_BEM_LINEAR_COLL = 2;

constexpr float FWD_BEM_IP_APPROACH_LIMIT = 0.1f;

constexpr int FWD_BEM_LIN_FIELD_SIMPLE = 1;
constexpr int FWD_BEM_LIN_FIELD_FERGUSON = 2;
constexpr int FWD_BEM_LIN_FIELD_URANKAR = 3;

} // namespace mne

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class MeshTriangle;
class MeshSurface;
class SourceSpace;
}

namespace mne
{
class NamedMatrix;
}
//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// mne FORWARD DECLARATIONS
//=============================================================================================================

class EEGSphereModel;

//=============================================================================================================
/**
 * @brief Layered triangulated volume-conductor model (scalp/skull/inner-skull surfaces, per-compartment conductivities, IP-approach data and dense potential-solution matrix) used by the linear-collocation BEM forward solver.
 *
 * Holds the BEM model surfaces, conductivity parameters and the
 * pre-inverted potential-solution matrix consumed by the dipole loop.
 * Surfaces are stored from outermost (scalp) to innermost (inner skull)
 * and owned by this object; the solution matrix is built once by
 * @ref fwd_bem_compute_solution and then re-used for every source.
 *
 * Refactored from the MNE-C @c fwdBemModel / @c fwdBemModelRec struct
 * (@c fwd_types.h). Raw C-style arrays were replaced with Eigen types;
 * surface ownership is managed through @c std::unique_ptr.
 *
 * @snippet ex_fwd_api/main.cpp fwd_bem_model_usage
 */
class FWDSHARED_EXPORT ConductorModel
{
public:
    //=========================================================================================================
    /**
     * @brief Constructs an empty BEM model.
     *
     * All Eigen containers are left at size zero; scalar members are
     * set to safe defaults (nsurf = 0, nsol = 0, bem_method = FWD_BEM_UNKNOWN).
     */
    explicit ConductorModel();

    //=========================================================================================================
    /**
     * @brief Destroys the BEM model.
     *
     * FreeSurferSurface ownership is released automatically via std::unique_ptr.
     * The solution matrix is freed by fwd_bem_free_solution().
     */
    virtual ~ConductorModel();

    //=========================================================================================================
    /**
     * @brief Release the potential solution matrix and associated workspace.
     *
     * Resets solution, v0, sol_name, nsol, and bem_method to their
     * default (empty / unknown) state.
     */
    void fwd_bem_free_solution();

    /**
     * @brief Build a standard BEM solution file name from a model name.
     *
     * @param[in] name  Base BEM file name.
     * @return The derived solution file name.
     */
    static std::filesystem::path fwd_bem_make_bem_sol_name(const std::filesystem::path& name);

    //============================= fwd_bem_model.c =============================

    /**
     * @brief Return a human-readable label for a BEM surface kind.
     *
     * @param[in] kind  FIFF surface ID (e.g. FIFFV_BEM_SURF_ID_BRAIN).
     * @return Reference to a static string label.
     */
    static const std::string& fwd_bem_explain_surface(int kind);

    /**
     * @brief Return a human-readable label for a BEM method.
     *
     * @param[in] method  BEM method constant (FWD_BEM_CONSTANT_COLL / FWD_BEM_LINEAR_COLL).
     * @return Reference to a static string label.
     */
    static const std::string& fwd_bem_explain_method(int method);

    /**
     * @brief Read an integer tag from a FIFF node.
     *
     * @param[in] stream  Open FIFF stream to read from.
     * @param[in] node    Directory node to search for the tag.
     * @param[in] what    FIFF tag kind to look up.
     * @param[out] res    Receives the integer value on success.
     * @return OK if the tag was found and is of type FIFFT_INT, FAIL otherwise.
     */
    static int get_int(mne::FIFFStream& stream, const std::shared_ptr<mne::FIFFDirNode>& node, int what, int* res);

    /**
     * @brief Find a surface of the given kind in this BEM model.
     *
     * @param[in] kind  FreeSurferSurface ID to look for.
     * @return Non-owning pointer to the surface, or nullptr if not found.
     */
    mne::MeshSurface* fwd_bem_find_surface(int kind);

    //=========================================================================================================
    /**
     * @brief Load BEM surfaces of specified kinds from a FIFF file.
     *
     * @param[in] name   Path to the BEM FIFF file.
     * @param[in] kinds  FreeSurferSurface IDs to load (e.g. FIFFV_BEM_SURF_ID_BRAIN).
     * @return BEM model containing the requested surfaces, or nullptr on failure.
     */
    static std::unique_ptr<ConductorModel> fwd_bem_load_surfaces(const std::filesystem::path& name,
                                                                 const std::vector<int>& kinds);

    //=========================================================================================================
    /**
     * @brief Load a single-layer (homogeneous) BEM model from a FIFF file.
     *
     * Convenience wrapper that loads only the inner skull surface.
     *
     * @param[in] name  Path to the BEM FIFF file.
     * @return BEM model, or nullptr on failure.
     */
    static std::unique_ptr<ConductorModel> fwd_bem_load_homog_surface(const std::filesystem::path& name);

    //=========================================================================================================
    /**
     * @brief Load a three-layer BEM model (scalp, outer skull, inner skull) from a FIFF file.
     *
     * @param[in] name  Path to the BEM FIFF file.
     * @return BEM model, or nullptr on failure.
     */
    static std::unique_ptr<ConductorModel> fwd_bem_load_three_layer_surfaces(const std::filesystem::path& name);

    //=========================================================================================================
    /**
     * @brief Load a pre-computed BEM solution from a FIFF file.
     *
     * Reads the solution matrix from disk and stores it in this model.
     * The solution must match the requested BEM method.
     *
     * @param[in] name        Path to the solution FIFF file.
     * @param[in] bemMethod  Required BEM method (FWD_BEM_CONSTANT_COLL or FWD_BEM_LINEAR_COLL).
     * @return true if loaded, false if not found, FAIL on error.
     */
    int fwd_bem_load_solution(const std::filesystem::path& name, int bemMethod);

    //=========================================================================================================
    /**
     * @brief Set the Head-to-MRI coordinate transform for this BEM model.
     *
     * @param[in] t  The head-to-MRI coordinate transformation.
     * @return OK on success, FAIL on error.
     */
    int fwd_bem_set_head_mri_t(const mne::Transform& t);

    //============================= dipole_fit_guesses.c =============================

    //=========================================================================================================
    /**
     * @brief Generate a set of dipole guess locations inside a boundary surface.
     *
     * Creates an evenly-spaced grid of candidate source locations, optionally
     * excluding points too close to the center of mass or outside the boundary.
     *
     * @param[in] guess_surf  Predefined boundary surface for the guesses (may be nullptr).
     * @param[in] guessrad    Radius for a spherical boundary if guess_surf is nullptr.
     * @param[in] guess_r0    Origin for the spherical boundary.
     * @param[in] grid        Spacing between guess points (meters).
     * @param[in] exclude     Exclude points closer than this to the CM of the boundary.
     * @param[in] mindist     Minimum distance from the boundary surface.
     * @return Source space holding the guess locations, or nullptr on failure.
     */
    static std::unique_ptr<mne::SourceSpace> make_guesses(mne::MeshSurface* guess_surf,
                                                          float guessrad,
                                                          const Eigen::Vector3f& guess_r0,
                                                          float grid,
                                                          float exclude,
                                                          float mindist);

    //============================= fwd_bem_linear_collocation.c =============================

    /*
     * The following approach is based on:
     *
     * de Munck JC: "A linear discretization of the volume conductor boundary integral equation
     * using analytically integrated elements",
     * IEEE Trans Biomed Eng. 1992 39(9) : 986 - 990
     */

    //=========================================================================================================
    /**
     * @brief Compute the beta angle used in the linear collocation integration.
     *
     * @param[in] rk   Position vector of vertex k.
     * @param[in] rk1  Position vector of vertex k+1.
     * @return The beta angle value.
     */
    static double calc_beta(const Eigen::Vector3d& rk, const Eigen::Vector3d& rk1);

    //=========================================================================================================
    /**
     * @brief Compute the linear potential coefficients for one source-destination pair.
     *
     * @param[in]  from   Source point.
     * @param[in]  to     Destination triangle.
     * @param[out] omega  Output coefficients for the three triangle vertices.
     */
    static void lin_pot_coeff(const Eigen::Vector3f& from,
                              mne::MeshTriangle& to,
                              Eigen::Vector3d& omega);

    //=========================================================================================================
    /**
     * @brief Correct the auto (self-coupling) elements of the linear collocation matrix.
     *
     * @param[in]     surf  The BEM surface.
     * @param[in,out] mat   The coefficient matrix to correct (modified in-place).
     */
    static void correct_auto_elements(mne::MeshSurface& surf,
                                      Eigen::MatrixXf& mat);

    //=========================================================================================================
    /**
     * @brief Assemble the full linear-collocation potential coefficient matrix.
     *
     * @param[in] surfs      Vector of BEM surfaces.
     * @param[in] progress   Told the fraction of the rows done between blocks of rows; false stops (since 3.0.0).
     * @return Coefficient matrix (rows = nodes, columns = nodes); empty if @p progress stopped it.
     */
    static Eigen::MatrixXf fwd_bem_lin_pot_coeff(const std::vector<mne::MeshSurface*>& surfs, const std::function<bool(double, std::string_view)>& progress = {});

    //=========================================================================================================
    /**
     * @brief Compute the linear-collocation BEM solution for this model.
     *
     * @param[in] progress   Told the fraction done and what is done; false stops the computation (since 3.0.0).
     * @return OK on success, FAIL on error or when @p progress stopped it.
     */
    int fwd_bem_linear_collocation_solution(const std::function<bool(double, std::string_view)>& progress = {});

    //============================= fwd_bem_solution.c =============================

    //=========================================================================================================
    /**
     * @brief Compute the multi-surface BEM solution from solid-angle coefficients.
     *
     * Applies the deflation technique and LU decomposition to produce
     * the final BEM solution matrix for a multi-compartment model.
     *
     * @param[in] solids  Solid-angle coefficient matrix.
     * @param[in] gamma   Conductivity-ratio coupling matrix (nullptr for homogeneous).
     * @param[in] nsurf   Number of surfaces.
     * @param[in] ntri    Triangle or node count per surface.
     * @return Solution matrix, or empty matrix on error.
     */
    static Eigen::MatrixXf fwd_bem_multi_solution(Eigen::MatrixXf& solids,
                                                  const Eigen::MatrixXf* gamma,
                                                  int nsurf,
                                                  const Eigen::VectorXi& ntri);

    //=========================================================================================================
    /**
     * @brief Compute the homogeneous (single-layer) BEM solution.
     *
     * @param[in] solids  Solid-angle coefficient matrix.
     * @param[in] ntri    Number of triangles.
     * @return Solution matrix, or empty matrix on error.
     */
    static Eigen::MatrixXf fwd_bem_homog_solution(Eigen::MatrixXf& solids, int ntri);

    //=========================================================================================================
    /**
     * @brief Modify the BEM solution with the isolated-problem (IP) approach.
     *
     * Applies the correction for the innermost surface conductivity jump
     * (the "isolated problem" approach of Hamalainen and Sarvas, 1989).
     *
     * @param[in,out] solution     The original solution matrix (modified in-place).
     * @param[in]     ip_solution  The isolated-problem solution matrix.
     * @param[in]     ip_mult      Conductivity ratio for the IP correction.
     * @param[in]     nsurf        Number of surfaces.
     * @param[in]     ntri         Triangle or node count per surface.
     */
    static void fwd_bem_ip_modify_solution(Eigen::MatrixXf& solution,
                                           Eigen::MatrixXf& ip_solution,
                                           float ip_mult,
                                           int nsurf,
                                           const Eigen::VectorXi& ntri);

    //============================= fwd_bem_constant_collocation.c =============================

    //=========================================================================================================
    /**
     * @brief Verify that solid-angle sums match the expected value.
     *
     * @param[in] angles   Solid-angle matrix.
     * @param[in] ntri1    Row count.
     * @param[in] ntri2    Column count.
     * @param[in] desired  Expected solid-angle sum per row.
     * @return OK if all rows match within tolerance, FAIL otherwise.
     */
    static int fwd_bem_check_solids(const Eigen::MatrixXf& angles, int ntri1, int ntri2, float desired);

    //=========================================================================================================
    /**
     * @brief Compute the solid-angle matrix for all BEM surfaces.
     *
     * @param[in] surfs  Vector of BEM surfaces.
     * @return Solid-angle matrix, or empty matrix on error.
     */
    static Eigen::MatrixXf fwd_bem_solid_angles(const std::vector<mne::MeshSurface*>& surfs);

    //=========================================================================================================
    /**
     * @brief Compute the constant-collocation BEM solution for this model.
     *
     * @return OK on success, FAIL on error.
     */
    int fwd_bem_constant_collocation_solution();

    //============================= fwd_bem_model.c =============================

    //=========================================================================================================
    /**
     * @brief Compute the BEM solution matrix using the specified method.
     *
     * @param[in] bemMethod  BEM method (FWD_BEM_CONSTANT_COLL or FWD_BEM_LINEAR_COLL).
     * @param[in] progress   Linear collocation: told the fraction done and what is done; false stops the computation, e.g.
     *                       when a job is cancelled (since 3.0.0).
     * @return OK on success, FAIL on error or when @p progress stopped it.
     */
    int fwd_bem_compute_solution(int bemMethod, const std::function<bool(double, std::string_view)>& progress = {});

    //=========================================================================================================
    /**
     * @brief Load a BEM solution from file, recomputing if necessary.
     *
     * Attempts to read the pre-computed solution; if it is missing or
     * force_recompute is set, computes a fresh solution.
     *
     * @param[in] name             Path to the BEM model file.
     * @param[in] bemMethod       Required BEM method.
     * @param[in] force_recompute  If non-zero, always recompute the solution.
     * @return OK on success, FAIL on error.
     */
    int fwd_bem_load_recompute_solution(const std::filesystem::path& name,
                                        int bemMethod,
                                        int force_recompute);

    //=========================================================================================================
    /**
     * @brief Save the surfaces, conductivities and potential solution (MNE-C fwd_bem_save_model).
     *
     * The file holds a FIFFB_BEM block that fwd_bem_load_surfaces / fwd_bem_load_recompute_solution and
     * mne.read_bem_solution read back.
     *
     * @param[in] name   Output file.
     * @return OK on success, FAIL if there is no model or the file cannot be written.
     */
    int fwd_bem_save_model(const std::filesystem::path& name) const;

    //============================= fwd_bem_pot.c =============================

    //=========================================================================================================
    /**
     * @brief Compute the infinite-medium magnetic field at a single point.
     *
     * Returns the component of the magnetic field along the given direction,
     * without the mu_0 / (4 pi) prefactor.
     *
     * @param[in] rd   Dipole position.
     * @param[in] Q    Dipole moment.
     * @param[in] rp   Field point.
     * @param[in] dir  Field direction of interest (unit vector).
     * @return The infinite-medium magnetic field component.
     */
    static float fwd_bem_inf_field(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, const Eigen::Vector3f& rp, const Eigen::Vector3f& dir);

    //=========================================================================================================
    /**
     * @brief Compute the infinite-medium electric potential at a single point.
     *
     * Returns the potential without the 1 / (4 pi sigma) prefactor.
     *
     * @param[in] rd  Dipole position.
     * @param[in] Q   Dipole moment.
     * @param[in] rp  Potential evaluation point.
     * @return The infinite-medium electric potential.
     */
    static float fwd_bem_inf_pot(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, const Eigen::Vector3f& rp);

    //=========================================================================================================
    /**
     * @brief Precompute the electrode-specific BEM solution.
     *
     * Projects the contacts onto the scalp in MRI coordinates. Electrodes may
     * be in MRI coordinates or, with a head-to-MRI transform, in head coordinates.
     * When the transform is set, dipoles and position gradients are in head
     * coordinates regardless of the electrode frame; otherwise they are in MRI coordinates.
     *
     * @param[in] els  Electrode (coil) set to prepare.
     * @return OK on success, FAIL on error.
     */
    int fwd_bem_specify_els(SensorCoilSet* els);

    //=========================================================================================================
    /**
     * @brief Compute the gradient of BEM potentials with respect to dipole position (constant collocation).
     *
     * @param[in]  rd        Dipole position.
     * @param[in]  Q         Dipole orientation.
     * @param[in]  els       Electrode set.
     * @param[in]  all_surfs If non-zero, compute on all surfaces.
     * @param[out] xgrad     Gradient with respect to x (one value per electrode).
     * @param[out] ygrad     Gradient with respect to y.
     * @param[out] zgrad     Gradient with respect to z.
     */
    void fwd_bem_pot_grad_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                               SensorCoilSet* els, int all_surfs,
                               Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad);

    //=========================================================================================================
    /**
     * @brief Compute BEM potentials at electrodes using linear collocation.
     *
     * @param[in]  rd        Dipole position.
     * @param[in]  Q         Dipole orientation.
     * @param[in]  els       Electrode set.
     * @param[in]  all_surfs If non-zero, compute on all surfaces.
     * @param[out] pot       Output potentials (one value per electrode).
     */
    void fwd_bem_lin_pot_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                              SensorCoilSet* els, int all_surfs,
                              Eigen::Ref<Eigen::VectorXf> pot);

    //=========================================================================================================
    /**
     * @brief Compute the gradient of BEM potentials with respect to dipole position (linear collocation).
     *
     * @param[in]  rd        Dipole position.
     * @param[in]  Q         Dipole orientation.
     * @param[in]  els       Electrode set.
     * @param[in]  all_surfs If non-zero, compute on all surfaces.
     * @param[out] xgrad     Gradient with respect to x (one value per electrode).
     * @param[out] ygrad     Gradient with respect to y.
     * @param[out] zgrad     Gradient with respect to z.
     */
    void fwd_bem_lin_pot_grad_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                                   SensorCoilSet* els, int all_surfs,
                                   Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad);

    //=========================================================================================================
    /**
     * @brief Compute BEM potentials at electrodes using constant collocation.
     *
     * @param[in]  rd        Dipole position.
     * @param[in]  Q         Dipole orientation.
     * @param[in]  els       Electrode set.
     * @param[in]  all_surfs If non-zero, compute on all surfaces.
     * @param[out] pot       Output potentials (one value per electrode).
     */
    void fwd_bem_pot_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                          SensorCoilSet* els, int all_surfs,
                          Eigen::Ref<Eigen::VectorXf> pot);

    //=========================================================================================================
    /**
     * @brief Callback: compute BEM potentials at electrodes for a dipole.
     *
     * Matches the fwdFieldFunc signature for use in forward computation threads.
     *
     * @param[in]  rd      Dipole position (3-element array).
     * @param[in]  Q       Dipole orientation (3-element array).
     * @param[in]  els     Electrode descriptors.
     * @param[out] pot     Output potentials.
     * @param[in]  client  Opaque pointer to the ConductorModel instance.
     * @return OK on success, FAIL on error.
     */
    static int fwd_bem_pot_els(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                               SensorCoilSet& els, Eigen::Ref<Eigen::VectorXf> pot,
                               void* client);

    //=========================================================================================================
    /**
     * @brief Callback: compute BEM potentials and position gradients at electrodes.
     *
     * Matches the fwdFieldGradFunc signature for use in forward computation threads.
     *
     * @param[in]  rd      Dipole position (3-element array).
     * @param[in]  Q       Dipole orientation (3-element array).
     * @param[in]  els     Electrode descriptors.
     * @param[out] pot     Output potentials.
     * @param[out] xgrad   Gradient with respect to x.
     * @param[out] ygrad   Gradient with respect to y.
     * @param[out] zgrad   Gradient with respect to z.
     * @param[in]  client  Opaque pointer to the ConductorModel instance.
     * @return OK on success, FAIL on error.
     */
    static int fwd_bem_pot_grad_els(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                                    SensorCoilSet& els, Eigen::Ref<Eigen::VectorXf> pot,
                                    Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad,
                                    void* client);

    //============================= fwd_bem_field.c =============================

    /*
     * Integration formulas from:
     * L. Urankar, "Common compact analytical formulas for computation of
     * geometry integrals on a basic Cartesian sub-domain in boundary and
     * volume integral methods", Engineering Analysis with Boundary Elements,
     * 7(3), 1990, 124-129.
     */

    //=========================================================================================================
    /**
     * @brief Compute the f0, fx, fy integration helper values from corner coordinates.
     *
     * @param[in]  xx  Corner x-coordinates.
     * @param[in]  yy  Corner y-coordinates.
     * @param[out] f0  Integral f0.
     * @param[out] fx  Integral fx.
     * @param[out] fy  Integral fy.
     */
    static void calc_f(const Eigen::Vector3d& xx, const Eigen::Vector3d& yy,
                       Eigen::Vector3d& f0, Eigen::Vector3d& fx, Eigen::Vector3d& fy);

    //=========================================================================================================
    /**
     * @brief Compute the "magic" beta and D factors for the Urankar field integration.
     *
     * @param[in]  u     Coordinate u.
     * @param[in]  z     Coordinate z.
     * @param[in]  A     Parameter A.
     * @param[in]  B     Parameter B.
     * @param[out] beta  Output beta factor.
     * @param[out] D     Output D factor.
     */
    static void calc_magic(double u, double z,
                           double A, double B,
                           Eigen::Vector3d& beta, double& D);

    //=========================================================================================================
    /**
     * @brief Compute the geometry integrals for the magnetic field from a triangle.
     *
     * @param[in]  from  Source point.
     * @param[in]  to    Destination triangle.
     * @param[out] I1p   Monopolar integral.
     * @param[out] T     Integral T.
     * @param[out] S1    Integral S1.
     * @param[out] S2    Integral S2.
     * @param[out] f0    Integral f0.
     * @param[out] fx    Integral fx.
     * @param[out] fy    Integral fy.
     */
    static void field_integrals(const Eigen::Vector3f& from,
                                mne::MeshTriangle& to,
                                double& I1p,
                                Eigen::Vector2d& T, Eigen::Vector2d& S1, Eigen::Vector2d& S2,
                                Eigen::Vector3d& f0, Eigen::Vector3d& fx, Eigen::Vector3d& fy);

    //=========================================================================================================
    /**
     * @brief Compute the constant-collocation magnetic field coefficient for one triangle.
     *
     * @param[in] dest    Destination field point.
     * @param[in] normal  Field direction of interest (unit vector).
     * @param[in] tri     Source triangle.
     * @return The field coefficient.
     */
    static double one_field_coeff(const Eigen::Vector3f& dest, const Eigen::Vector3f& normal,
                                  mne::MeshTriangle& tri);

    //=========================================================================================================
    /**
     * @brief Assemble the constant-collocation magnetic field coefficient matrix.
     *
     * @param[in] coils  MEG coil set.
     * @return Coefficient matrix, or empty matrix on error.
     */
    Eigen::MatrixXf fwd_bem_field_coeff(SensorCoilSet* coils);

    /*
     * Linear field formulas from:
     * Ferguson et al., "A Complete Linear Discretization for Calculating
     * the Magnetic Field Using the Boundary-Element Method",
     * IEEE Trans. Biomed. Eng., submitted.
     */

    //=========================================================================================================
    /**
     * @brief Compute the gamma angle for the linear field integration (Ferguson).
     *
     * @param[in] rk   Position vector of vertex k.
     * @param[in] rk1  Position vector of vertex k+1.
     * @return The gamma angle value.
     */
    static double calc_gamma(const Eigen::Vector3d& rk, const Eigen::Vector3d& rk1);

    //=========================================================================================================
    /**
     * @brief Compute linear field coefficients using the Ferguson method.
     *
     * @param[in]  dest  Field point.
     * @param[in]  dir   Field direction of interest (unit vector).
     * @param[in]  tri   Destination triangle.
     * @param[out] res   Output coefficients for the three triangle vertices.
     */
    static void fwd_bem_one_lin_field_coeff_ferg(const Eigen::Vector3f& dest, const Eigen::Vector3f& dir,
                                                 mne::MeshTriangle& tri,
                                                 Eigen::Vector3d& res);

    //=========================================================================================================
    /**
     * @brief Compute linear field coefficients using the Urankar method.
     *
     * @param[in]  dest  Field point.
     * @param[in]  dir   Field direction of interest (unit vector).
     * @param[in]  tri   Destination triangle.
     * @param[out] res   Output coefficients for the three triangle vertices.
     */
    static void fwd_bem_one_lin_field_coeff_uran(const Eigen::Vector3f& dest, const Eigen::Vector3f& dir,
                                                 mne::MeshTriangle& tri,
                                                 Eigen::Vector3d& res);

    //=========================================================================================================
    /**
     * @brief Compute linear field coefficients using the simple (direct) method.
     *
     * @param[in]  dest    Destination field point.
     * @param[in]  normal  Field direction of interest (unit vector).
     * @param[in]  source  Source triangle.
     * @param[out] res     Output coefficients for the three triangle vertices.
     */
    static void fwd_bem_one_lin_field_coeff_simple(const Eigen::Vector3f& dest, const Eigen::Vector3f& normal,
                                                   mne::MeshTriangle& source,
                                                   Eigen::Vector3d& res);

    //=========================================================================================================
    /**
     * @brief Function pointer type for linear field coefficient integration methods.
     */
    typedef void (*linFieldIntFunc)(const Eigen::Vector3f& dest, const Eigen::Vector3f& dir,
                                    mne::MeshTriangle& tri, Eigen::Vector3d& res);

    //=========================================================================================================
    /**
     * @brief Assemble the linear-collocation magnetic field coefficient matrix.
     *
     * @param[in] coils   MEG coil set.
     * @param[in] method  Integration method (FWD_BEM_LIN_FIELD_SIMPLE, _FERGUSON, or _URANKAR).
     * @return Coefficient matrix, or empty matrix on error.
     */
    Eigen::MatrixXf fwd_bem_lin_field_coeff(SensorCoilSet* coils, int method);

    //=========================================================================================================
    /**
     * @brief Precompute the coil-specific BEM solution for MEG.
     *
     * Builds the coil-specific solution matrix by multiplying the BEM
     * solution with the field coefficients. Coils may be in MRI coordinates
     * or, with a head-to-MRI transform, in head coordinates. When the transform
     * is set, supply dipole positions (m) and moments (A m) in head coordinates
     * for either coil frame; position gradients then refer to the head axes.
     * Otherwise the dipoles and gradients are in MRI coordinates.
     *
     * @param[in] coils  MEG coil set to prepare.
     * @return OK on success, FAIL on error.
     */
    int fwd_bem_specify_coils(SensorCoilSet* coils);

    static constexpr double MAG_FACTOR = 1e-7; /**< Magnetic constant mu_0 / (4 * pi). */

    //=========================================================================================================
    /**
     * @brief Compute BEM magnetic fields at coils using linear collocation.
     *
     * @param[in]  rd     Dipole position.
     * @param[in]  Q      Dipole orientation.
     * @param[in]  coils  MEG coil set.
     * @param[out] B      Output magnetic fields (one value per coil).
     */
    void fwd_bem_lin_field_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                                SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> B);

    //=========================================================================================================
    /**
     * @brief Compute BEM magnetic fields at coils using constant collocation.
     *
     * @param[in]  rd     Dipole position.
     * @param[in]  Q      Dipole orientation.
     * @param[in]  coils  MEG coil set.
     * @param[out] B      Output magnetic fields (one value per coil).
     */
    void fwd_bem_field_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                            SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> B);

    //=========================================================================================================
    /**
     * @brief Compute the gradient of BEM magnetic fields with respect to dipole position (constant collocation).
     *
     * @param[in]  rd     Dipole position.
     * @param[in]  Q      Dipole orientation.
     * @param[in]  coils  MEG coil set.
     * @param[out] xgrad  Gradient with respect to x (one value per coil).
     * @param[out] ygrad  Gradient with respect to y.
     * @param[out] zgrad  Gradient with respect to z.
     */
    void fwd_bem_field_grad_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                                 SensorCoilSet& coils,
                                 Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad);

    //=========================================================================================================
    /**
     * @brief Compute the derivative of the infinite-medium magnetic field with respect to dipole position.
     *
     * Returns the field derivative without the mu_0 / (4 pi) prefactor.
     *
     * @param[in] rd    Dipole position.
     * @param[in] Q     Dipole moment.
     * @param[in] rp    Field point.
     * @param[in] dir   Field direction of interest (unit vector).
     * @param[in] comp  Gradient component direction (unit vector).
     * @return The field derivative value.
     */
    static float fwd_bem_inf_field_der(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, const Eigen::Vector3f& rp,
                                       const Eigen::Vector3f& dir, const Eigen::Vector3f& comp);

    //=========================================================================================================
    /**
     * @brief Compute the derivative of the infinite-medium electric potential with respect to dipole position.
     *
     * @param[in] rd    Dipole position.
     * @param[in] Q     Dipole moment.
     * @param[in] rp    Potential evaluation point.
     * @param[in] comp  Gradient component direction (unit vector).
     * @return The potential derivative value.
     */
    static float fwd_bem_inf_pot_der(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q, const Eigen::Vector3f& rp,
                                     const Eigen::Vector3f& comp);

    //=========================================================================================================
    /**
     * @brief Compute the gradient of BEM magnetic fields with respect to dipole position (linear collocation).
     *
     * @param[in]  rd     Dipole position.
     * @param[in]  Q      Dipole orientation.
     * @param[in]  coils  MEG coil set.
     * @param[out] xgrad  Gradient with respect to x (one value per coil).
     * @param[out] ygrad  Gradient with respect to y.
     * @param[out] zgrad  Gradient with respect to z.
     */
    void fwd_bem_lin_field_grad_calc(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                                     SensorCoilSet& coils,
                                     Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad);

    //=========================================================================================================
    /**
     * @brief Callback: compute BEM magnetic fields at coils for a dipole.
     *
     * Dispatches to fwd_bem_field_calc or fwd_bem_lin_field_calc based on
     * the current BEM method. Matches the fwdFieldFunc signature.
     *
     * @param[in]  rd      Dipole position (3-element array).
     * @param[in]  Q       Dipole orientation (3-element array).
     * @param[in]  coils   MEG coil descriptors.
     * @param[out] B       Output magnetic fields.
     * @param[in]  client  Opaque pointer to the ConductorModel instance.
     * @return OK on success, FAIL on error.
     */
    static int fwd_bem_field(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                             SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> B,
                             void* client);

    //=========================================================================================================
    /**
     * @brief Callback: compute BEM magnetic fields and position gradients at coils.
     *
     * Matches the fwdFieldGradFunc signature for use in forward computation threads.
     *
     * @param[in]  rd      Dipole position (3-element array).
     * @param[in]  Q       Dipole orientation (3-element array).
     * @param[in]  coils   MEG coil definitions.
     * @param[out] Bval    Output magnetic fields.
     * @param[out] xgrad   Gradient with respect to x.
     * @param[out] ygrad   Gradient with respect to y.
     * @param[out] zgrad   Gradient with respect to z.
     * @param[in]  client  Opaque pointer to the ConductorModel instance.
     * @return OK on success, FAIL on error.
     */
    static int fwd_bem_field_grad(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                                  SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> Bval,
                                  Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad,
                                  void* client);

    //============================= compute_forward.c =============================

    //=========================================================================================================
    /**
     * @brief Compute the MEG forward solution for one or more source spaces.
     *
     * @param[in]     spaces      Source spaces.
     * @param[in]     coils       MEG coil set.
     * @param[in]     comp_coils  Compensator coil set (may be nullptr).
     * @param[in]     comps       The CTF compensation matrices of the measurement info (empty for none).
     * @param[in]     fixed_ori   If true, use fixed-orientation dipoles.
     * @param[in]     r0          Sphere model origin.
     * @param[in]     use_threads If true, parallelize across source spaces.
     * @param[out]    resp        Forward solution matrix.
     * @param[out]    resp_grad   Gradient forward solution matrix.
     * @param[in]     bDoGRad     If true, also compute the gradient solution.
     * @return OK on success, FAIL on error.
     */
    int compute_forward_meg(std::vector<std::unique_ptr<mne::SourceSpace>>& spaces,
                            SensorCoilSet* coils,
                            SensorCoilSet* comp_coils,
                            const std::vector<mne::Compensation>& comps,
                            bool fixed_ori,
                            const Eigen::Vector3f& r0,
                            bool use_threads,
                            mne::NamedMatrix& resp,
                            mne::NamedMatrix& resp_grad,
                            bool bDoGRad);

    //=========================================================================================================
    /**
     * @brief Compute the EEG forward solution for one or more source spaces.
     *
     * @param[in]     spaces      Source spaces.
     * @param[in]     els         Electrode locations.
     * @param[in]     fixed_ori   If true, use fixed-orientation dipoles.
     * @param[in]     eeg_model   Sphere model definition.
     * @param[in]     use_threads If true, parallelize across source spaces.
     * @param[out]    resp        Forward solution matrix.
     * @param[out]    resp_grad   Gradient forward solution matrix.
     * @param[in]     bDoGrad     If true, also compute the gradient solution.
     * @return OK on success, FAIL on error.
     */
    int compute_forward_eeg(std::vector<std::unique_ptr<mne::SourceSpace>>& spaces,
                            SensorCoilSet* els,
                            bool fixed_ori,
                            EEGSphereModel* eeg_model,
                            bool use_threads,
                            mne::NamedMatrix& resp,
                            mne::NamedMatrix& resp_grad,
                            bool bDoGrad);

    //============================= fwd_spherefield.c =============================

    //=========================================================================================================
    /**
     * @brief Callback: compute the spherical-model magnetic field at coils.
     *
     * Skips singular integration points at the sphere origin, at the dipole or
     * on the line segment between them.
     *
     * @param[in]  rd      Dipole position in the coil frame (m).
     * @param[in]  Q       Current dipole moment (A m).
     * @param[in]  coils   MEG coil definitions.
     * @param[out] Bval    Weighted magnetic fields (T for magnetometers).
     * @param[in]  client  Sphere origin in the coil frame (three floats in m).
     * @return OK on success, FAIL on error.
     */
    static int fwd_sphere_field(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                                SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> Bval,
                                void* client);

    //=========================================================================================================
    /**
     * @brief Callback: compute the spherical-model vector magnetic field at coils.
     *
     * Returns one row per cardinal dipole direction (x, y, z).
     * As in fwd_sphere_field(), singular integration points are skipped.
     *
     * @param[in]  rd      Dipole position in the coil frame (m).
     * @param[in]  coils   MEG coil definitions.
     * @param[out] Bval    Gains (3 x ncoil, T/(A m) for magnetometers).
     * @param[in]  client  Sphere origin in the coil frame (three floats in m).
     * @return OK on success, FAIL on error.
     */
    static int fwd_sphere_field_vec(const Eigen::Vector3f& rd,
                                    SensorCoilSet& coils, Eigen::Ref<Eigen::MatrixXf> Bval,
                                    void* client);

    //=========================================================================================================
    /**
     * @brief Callback: compute the spherical-model magnetic field and its position gradient at coils.
     *
     * At the sphere centre the field vanishes but its position gradient generally does not.
     * As in fwd_sphere_field(), singular integration points are skipped.
     *
     * @param[in]  rd      Dipole position in the coil frame (m).
     * @param[in]  Q       Current dipole moment (A m).
     * @param[in]  coils   MEG coil definitions.
     * @param[out] Bval    Weighted magnetic fields (T for magnetometers).
     * @param[out] xgrad   Derivative with respect to dipole x (T/m for magnetometers).
     * @param[out] ygrad   Derivative with respect to dipole y (T/m for magnetometers).
     * @param[out] zgrad   Derivative with respect to dipole z (T/m for magnetometers).
     * @param[in]  client  Sphere origin in the coil frame (three floats in m).
     * @return OK on success, FAIL on error.
     */
    static int fwd_sphere_field_grad(const Eigen::Vector3f& rd, const Eigen::Vector3f& Q,
                                     SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> Bval,
                                     Eigen::Ref<Eigen::VectorXf> xgrad, Eigen::Ref<Eigen::VectorXf> ygrad, Eigen::Ref<Eigen::VectorXf> zgrad,
                                     void* client);

    //============================= fwd_mag_dipole_field.c =============================

    //=========================================================================================================
    /**
     * @brief Callback: compute the magnetic field of a magnetic dipole at coils.
     *
     * @param[in]  rm      Dipole position (in the same coordinate system as the coils).
     * @param[in]  M       Dipole moment components (xyz).
     * @param[in]  coils   MEG coil definitions.
     * @param[out] Bval    Output magnetic fields.
     * @param[in]  client  Opaque pointer to client data (unused, may be nullptr).
     * @return OK on success, FAIL on error.
     */
    static int fwd_mag_dipole_field(const Eigen::Vector3f& rm, const Eigen::Vector3f& M,
                                    SensorCoilSet& coils, Eigen::Ref<Eigen::VectorXf> Bval,
                                    void* client);

    //=========================================================================================================
    /**
     * @brief Callback: compute the vector magnetic field of a magnetic dipole at coils.
     *
     * Returns one row per cardinal dipole direction (x, y, z).
     *
     * @param[in]  rm      Dipole position (3-element array).
     * @param[in]  coils   MEG coil definitions.
     * @param[out] Bval    Output fields (3 x ncoil matrix, row-major).
     * @param[in]  client  Opaque pointer to client data (unused, may be nullptr).
     * @return OK on success, FAIL on error.
     */
    static int fwd_mag_dipole_field_vec(const Eigen::Vector3f& rm,
                                        SensorCoilSet& coils, Eigen::Ref<Eigen::MatrixXf> Bval,
                                        void* client);

public:
    std::string surf_name; /**< File from which surfaces were loaded. */

    std::vector<std::shared_ptr<mne::MeshSurface>> surfs; /**< Interface surfaces, outermost first. */

    Eigen::VectorXi ntri; /**< Triangle count per surface (length nsurf). */
    Eigen::VectorXi np;   /**< Vertex count per surface (length nsurf). */
    int nsurf;            /**< Number of interface surfaces. */

    Eigen::VectorXf sigma;       /**< Conductivity of each layer (length nsurf). */
    Eigen::MatrixXf gamma;       /**< Conductivity-ratio coupling matrix (nsurf x nsurf). */
    Eigen::VectorXf source_mult; /**< Infinite-medium potential multipliers (length nsurf). */
    Eigen::VectorXf field_mult;  /**< Magnetic-field multipliers (length nsurf). */

    int bem_method;       /**< Approximation method (FWD_BEM_CONSTANT_COLL or FWD_BEM_LINEAR_COLL). */
    std::string sol_name; /**< File from which the solution was loaded. */

    Eigen::MatrixXf solution; /**< Potential solution matrix (nsol x nsol). */
    Eigen::VectorXf v0;       /**< Workspace for infinite-medium potentials (length nsol). */
    int nsol;                 /**< Dimension of the solution matrix. */

    mne::Transform head_mri_t; /**< Head-to-MRI coordinate transform. */

    float ip_approach_limit; /**< Threshold for isolated-problem approach. */
    bool use_ip_approach;    /**< Whether the isolated-problem approach is active. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_fwd

#endif // FWD_CONDUCTOR_MODEL_H
