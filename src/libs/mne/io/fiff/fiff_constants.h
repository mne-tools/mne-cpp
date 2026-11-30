//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fiff_constants.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Limin Sun <liminsun@nmr.mgh.harvard.edu>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     August 2012
 * @brief    Tag and block kinds of the MNE extensions of the FIFF format.
 *
 * Mirrors the @c fiff_constants.h header shipped with the original MNE-C
 * toolchain and the matching tables in @c mne.io.constants in MNE-Python,
 * so a kind / block number written by either implementation is
 * recognized verbatim here. The values these tags carry (channel kinds,
 * coil types, units, coordinate frames, covariance kinds) are the
 * measurement vocabulary of the data model in @c <mne/core/constants.h>. The naming convention (also documented in
 * @ref fiff_file.h) is:
 *
 * - @c FIFF_   - tag kind (e.g. @c FIFF_NCHAN, @c FIFF_SFREQ).
 * - @c FIFFB_  - block type (e.g. @c FIFFB_MEAS, @c FIFFB_RAW_DATA).
 * - @c FIFFV_  - enumerated value with semantic meaning in some context
 *   (e.g. @c FIFFV_COIL_VV_PLANAR_T1, @c FIFFV_COORD_HEAD).
 * - @c FIFFC_  - implementation constant, never appears in a file.
 * - @c FIFFT_  - tag data type (scalar / matrix descriptor).
 *
 * The numeric values must never drift from the Elekta FIFF specification;
 * any new constant added here must match the value already used by the
 * neuromag acquisition stack and by MNE-Python, otherwise FIFF files
 * become non-portable.
 */

#ifndef IO_FIFF_CONSTANTS_H
#define IO_FIFF_CONSTANTS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/constants.h>

//=============================================================================================================
// FIFF constants
//=============================================================================================================

inline constexpr auto FIFFC_FAIL = -1;
inline constexpr auto FIFFC_OK = 0;

/* Compatibility definitions */

inline constexpr auto FIFF_FAIL = -1;
inline constexpr auto FIFF_OK = 0;


/*
 * These are the MNE fiff definitions
 */
inline constexpr auto FIFFB_MNE = 350;
inline constexpr auto FIFFB_MNE_SOURCE_SPACE = 351;
inline constexpr auto FIFFB_MNE_FORWARD_SOLUTION = 352;
inline constexpr auto FIFFB_MNE_PARENT_MRI_FILE = 353;
inline constexpr auto FIFFB_MNE_PARENT_MEAS_FILE = 354;
inline constexpr auto FIFFB_MNE_COV = 355;
inline constexpr auto FIFFB_MNE_INVERSE_SOLUTION = 356;
inline constexpr auto FIFFB_MNE_NAMED_MATRIX = 357;
inline constexpr auto FIFFB_MNE_ENV = 358;
inline constexpr auto FIFFB_MNE_BAD_CHANNELS = 359;
inline constexpr auto FIFFB_MNE_VERTEX_MAP = 360;
inline constexpr auto FIFFB_MNE_EVENTS = 361;
inline constexpr auto FIFFB_MNE_MORPH_MAP = 362;

/*
 * CTF compensation data
 */
inline constexpr auto FIFFB_MNE_CTF_COMP = 370;
inline constexpr auto FIFFB_MNE_CTF_COMP_DATA = 371;
inline constexpr auto FIFFB_MNE_DERIVATIONS = 372;

/*
 * Fiff tags associated with MNE computations (3500...)
 * 3500... Bookkeeping
 */
inline constexpr auto FIFF_MNE_ROW_NAMES = 3502;
inline constexpr auto FIFF_MNE_COL_NAMES = 3503;
inline constexpr auto FIFF_MNE_NROW = 3504;
inline constexpr auto FIFF_MNE_NCOL = 3505;
inline constexpr auto FIFF_MNE_COORD_FRAME = 3506; /**< Coordinate frame employed. Defaults:*/
//FIFFB_MNE_SOURCE_SPACE   #define FIFFV_COORD_MRI
//FIFFB_MNE_FORWARD_SOLUTION   FIFFV_COORD_HEAD
//FIFFB_MNE_INVERSE_SOLUTION   FIFFV_COORD_HEAD
inline constexpr auto FIFF_MNE_CH_NAME_LIST = 3507;
inline constexpr auto FIFF_MNE_FILE_NAME = 3508; /**< This removes the collision with fiff_stream.h (used to be 3501)*/

/*
 * 3510... 3590... Source space or surface
 */
inline constexpr auto FIFF_MNE_SOURCE_SPACE_POINTS = 3510;       /**< The vertices*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_NORMALS = 3511;      /**< The vertex normals*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_NPOINTS = 3512;      /**< How many vertices*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_SELECTION = 3513;    /**< Which are selected to the source space*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_NUSE = 3514;         /**< How many are in use*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_NEAREST = 3515;      /**< Nearest source space vertex for all vertices*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_NEAREST_DIST = 3516; /**< Distance to the Nearest source space vertex for all vertices*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_ID = 3517;           /**< Identifier*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_TYPE = 3518;         /**< FsSurface or volume*/

inline constexpr auto FIFF_MNE_SOURCE_SPACE_NTRI = 3590;          /**< Number of triangles*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_TRIANGLES = 3591;     /**< The triangulation*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_NUSE_TRI = 3592;      /**< Number of triangles corresponding to the number of vertices in use*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_USE_TRIANGLES = 3593; /**< The triangulation of the used vertices in the source space*/

inline constexpr auto FIFF_MNE_SOURCE_SPACE_VOXEL_DIMS = 3596;   /**< Voxel space dimensions in a volume source space*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_INTERPOLATOR = 3597; /**< Matrix to interpolate a volume source space into a mri volume*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_MRI_FILE = 3598;     /**< MRI file used in the interpolation*/

inline constexpr auto FIFF_MNE_SOURCE_SPACE_DIST = 3599;       /**< Distances between vertices in use (along the surface)*/
inline constexpr auto FIFF_MNE_SOURCE_SPACE_DIST_LIMIT = 3600; /**< If distance is above this limit (in the volume) it has not been calculated*/

/*
 * 3520... Forward solution
 */
inline constexpr auto FIFF_MNE_FORWARD_SOLUTION = 3520;
inline constexpr auto FIFF_MNE_SOURCE_ORIENTATION = 3521; /**< Fixed or free*/
inline constexpr auto FIFF_MNE_INCLUDED_METHODS = 3522;
inline constexpr auto FIFF_MNE_FORWARD_SOLUTION_GRAD = 3523;

/*
 * 3530... Covariance matrix
 */
inline constexpr auto FIFF_MNE_COV_KIND = 3530;        /**< What kind of a covariance matrix*/
inline constexpr auto FIFF_MNE_COV_DIM = 3531;         /**< Matrix dimension*/
inline constexpr auto FIFF_MNE_COV = 3532;             /**< Full matrix in packed representation (lower triangle)*/
inline constexpr auto FIFF_MNE_COV_DIAG = 3533;        /**< Diagonal matrix*/
inline constexpr auto FIFF_MNE_COV_EIGENVALUES = 3534; /**< Eigenvalues and eigenvectors of the above*/
inline constexpr auto FIFF_MNE_COV_EIGENVECTORS = 3535;
inline constexpr auto FIFF_MNE_COV_NFREE = 3536; /**< Number of degrees of freedom*/

/*
 * 3540... Inverse operator
 * We store the inverse operator as the eigenleads  eigenfields and weights
 */
inline constexpr auto FIFF_MNE_INVERSE_LEADS = 3540;               /**< The eigenleads*/
inline constexpr auto FIFF_MNE_INVERSE_LEADS_WEIGHTED = 3546;      /**< The eigenleads (already weighted with R^0.5)*/
inline constexpr auto FIFF_MNE_INVERSE_FIELDS = 3541;              /**< The eigenfields*/
inline constexpr auto FIFF_MNE_INVERSE_SING = 3542;                /**< The singular values*/
inline constexpr auto FIFF_MNE_INVERSE_SOURCE_UNIT = 3547;         /**< Unit of the source estimates the operator produces, one of FIFF_UNIT_AM, FIFF_UNIT_AM_M2 or FIFF_UNIT_AM_M3*/
inline constexpr auto FIFF_MNE_PRIORS_USED = 3543;                 /**< Which kind of priors have been used for the source covariance matrix*/
inline constexpr auto FIFF_MNE_INVERSE_FULL = 3544;                /**< Inverse operator as one matrix*/
                                                                   // This matrix includes the whitening operator as well
                                                                   // The regularization is applied
inline constexpr auto FIFF_MNE_INVERSE_SOURCE_ORIENTATIONS = 3545; /**<  orientation of one source per row*/
                                                                   // The source orientations must be expressed in the coordinate system
                                                                   // given by FIFF_MNE_COORD_FRAME

/*
 * 3550... Saved environment info
 */
inline constexpr auto FIFF_MNE_ENV_WORKING_DIR = 3550;  /**< Working directory where the file was created*/
inline constexpr auto FIFF_MNE_ENV_COMMAND_LINE = 3551; /**< The command used to create the file*/

/*
 * 3560... Miscellaneous
 */
inline constexpr auto FIFF_MNE_PROJ_ITEM_ACTIVE = 3560;   /**< Is this projection item active?*/
inline constexpr auto FIFF_MNE_EVENT_LIST = 3561;         /**< An event list (for STI 014)*/
inline constexpr auto FIFF_MNE_EVENT_TRIGGER_MASK = 3565; /**< Mask applied to the trigger channel values*/
inline constexpr auto FIFF_MNE_EVENT_COMMENTS = 3566;     /**< Event comments, one NUL-terminated string per event*/
inline constexpr auto FIFF_MNE_HEMI = 3562;               /**< Hemisphere association for general purposes*/
inline constexpr auto FIFF_MNE_DATA_SKIP_NOP = 3563;      /**< A data skip turned off in the raw data*/
inline constexpr auto FIFF_MNE_BASELINE_MIN = 3568;       /**< Baseline start; annotation onsets in FIFFB_MNE_ANNOTATIONS*/
inline constexpr auto FIFF_MNE_BASELINE_MAX = 3569;       /**< Baseline end; annotation onset + duration in FIFFB_MNE_ANNOTATIONS*/

/*
 * 3570... Morphing maps
 */
inline constexpr auto FIFF_MNE_MORPH_MAP = 3570;      /**< Mapping of closest vertices on the sphere*/
inline constexpr auto FIFF_MNE_MORPH_MAP_FROM = 3571; /**< Which subject is this map from*/
inline constexpr auto FIFF_MNE_MORPH_MAP_TO = 3572;   /**< Which subject is this map to*/

/*
 * 3580... CTF compensation data
 */
inline constexpr auto FIFF_MNE_CTF_COMP_KIND = 3580;       /**< What kind of compensation*/
inline constexpr auto FIFF_MNE_CTF_COMP_DATA = 3581;       /**< The compensation data itself*/
inline constexpr auto FIFF_MNE_CTF_COMP_CALIBRATED = 3582; /**< Are the coefficients calibrated?*/
inline constexpr auto FIFF_MNE_DERIVATION_DATA = 3585;     /**< Channel derivations (EEG montages and other virtual channels)*/

/*
 * 3700... Real-Time Communication
 */
inline constexpr auto FIFF_MNE_RT_COMMAND = 3700;   /**< Fiff Real-Time Command. */
inline constexpr auto FIFF_MNE_RT_CLIENT_ID = 3701; /**< Fiff Real-Time mne_t_server client id. */

/*
 * 3710... Real-Time Blocks
 */
inline constexpr auto FIFFB_MNE_RT_MEAS_INFO = 3710; /**< Fiff Real-Time Measurement Info. */

/*
 * 3800... MNE-Python epochs and annotations
 */
inline constexpr auto FIFF_MNE_EPOCHS_DROP_LOG = 3801; /**< Drop log; per-annotation channel names (JSON) in FIFFB_MNE_ANNOTATIONS*/
inline constexpr auto FIFFB_MNE_ANNOTATIONS = 3810;    /**< MNE-Python annotations block*/

#endif // IO_FIFF_CONSTANTS_H
