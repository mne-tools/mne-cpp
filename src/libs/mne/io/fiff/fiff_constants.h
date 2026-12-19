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
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Ruben Doerfel <doerfelruben@aol.com>
 * @since    0.1.0
 * @date     August 2012
 * @brief    FIFF tag kinds, block kinds, type codes and enumerated values, including the MNE extensions.
 *
 * Mirrors the @c fiff_file.h and @c fiff_constants.h headers shipped with the original MNE-C
 * toolchain and the matching tables in @c mne.io.constants in MNE-Python,
 * so a kind / block number written by either implementation is
 * recognized verbatim here. The values these tags carry (channel kinds,
 * coil types, units, coordinate frames, covariance kinds) are the
 * measurement vocabulary of the data model in @c <mne/core/constants.h>. The naming convention is:
 *
 * - @c FIFF_   - tag kind (e.g. @c FIFF_NCHAN, @c FIFF_SFREQ).
 * - @c FIFFB_  - block type (e.g. @c FIFFB_MEAS, @c FIFFB_RAW_DATA).
 * - @c FIFFV_  - enumerated value with semantic meaning in some context
 *   (e.g. @c FIFFV_COIL_VV_PLANAR_T1, @c FIFFV_COORD_HEAD).
 * - @c FIFFC_  - implementation constant, never appears in a file.
 * - @c FIFFT_  - tag data type (scalar / matrix descriptor).
 *
 * The upper byte of a type code encodes the @e fundamental @e structure
 * (scalar vs.\ multidimensional matrix), the lower bytes encode the
 * element type, and matrices additionally carry a dense / CCS / RCS
 * sparse-coding indicator multiplexed into the same word (see
 * @ref fiff_tag.h for the bit masks).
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

/*
 * Tag numbers < 100 are only used during the acquisition
 * they will never appear in a fif file.
 */

/*
 *  Conventions with FIFF_ C macros (mjk 14.01.2000).
 *===========================================================================
 * In order to get some order into the FIFF_ macros, 
 * following macro types are proposed:
 *
 * FIFF_      Fiff tag object identification label.
 * FIFFB_     Fiff block tag value (block type indentification label).
 * FIFFV_     Enumerated value of data having definite meaning in some context.
 *            Would be nice if the context is also present like: 
 *            FIFFV_HPI_ACCEPT_PROGRAM and FIFFV_HPI_ACCEPT_USER.
 * FIFFC_     Independent constant value like FIFFC_MATRIX_MAX_DIM used in
 *            code (having meaning in 'programming context' but not as data).
 * FIFFT_     Fiff type descriptor.
 * FIFFTS_    Fiff type decriptor (FIFFT_) structure definition (see below).
 *
 *
 *
 *  Conventions on type codes: (mjk 14.01.2000)
 *===========================================================================
 * Fiff types are saved using 32 bit numeric indentifiers.
 * The fiff type codes are structured so that they contain two main parts:
 * the 'fundamental structure' and 'type details'. The fundamental structure
 * is coded in the MSB of the 4 byte code. Depending on this code the 
 * interpretation of 'type details' may vary.
 *
 * Current Fundamental structures:
 *----------------------------------------------------------------------
 * Only the MSB is significant. See FIFFTS_FS_MASK
 *
 *    FIFFFS_SCALAR  0x00000000   Scalar type / basic fixed size FIFF record.
 *    FIFFFS_RECORD  0x10000000   <reserved>
 *    FIFFFS_......  0x20000000   <reserved>
 *    FIFFFS_......  0x30000000   <reserved>
 *    FIFFFS_MATRIX  0x40000000   Multidimensional matrix.
 *
 * The lower four bits are reserved for future extensions.
 *
 * Scalar types (FS==0x00):
 *----------------------------------------------------------------------
 * These include the basic scalar types and 'standard' fixed size records
 * used in fiff files. 
 *
 * * It is required that the code is less than 0x0FFF (< 4096). !!!
 * * Fourth byte is currently reserved for future extensions.
 *
 * Current types in this class are:
 *
 *   FIFFT_VOID                  0       Nothing
 *   FIFFT_BYTE                  1       Unsigned? 8 bits
 *   FIFFT_SHORT                 2       Signed 16 bit integer.
 *   FIFFT_INT                   3       Signed 32 bit integer.
 *   FIFFT_FLOAT                 4       Single precision IEEE float (32 bits)
 *   FIFFT_DOUBLE                5       Double precision IEEE float (64 bits)
 *   FIFFT_JULIAN                6	 Julian day. (32 bits)
 *   FIFFT_USHORT                7       Unsigned short (16 bits)
 *   FIFFT_UINT                  8       Unsigned int (32 bits)
 *   FIFFT_ULONG                 9       Unsigned long (64 bits)
 *   FIFFT_STRING               10       Octet, ASCII coding.
 *   FIFFT_ASCII                10
 *   FIFFT_LONG                 11       Long integer (64 bit)
 *   FIFFT_DAU_PACK13           13       13 bit packed format used in HP DAUs.
 *   FIFFT_DAU_PACK14           14       14 bit packed format used in HP DAUs
 *   FIFFT_DAU_PACK16           16       Signed 16 bit integer. (?)
 *   FIFFT_COMPLEX_FLOAT        20       Complex number encoded with floats
 *   FIFFT_COMPLEX_DOUBLE       21       Complex number encoded with doubles
 *   FIFFT_OLD_PACK             23       Neuromag proprietary 16 bit packing.
 *
 * Following are structure types defined in fiff_types.h
 *
 *   FIFFT_CH_INFO_STRUCT        30      Basic info about a measurement chnnel.
 *   FIFFT_ID_STRUCT             31      Unique identifier.
 *   FIFFT_DIR_ENTRY_STRUCT      32      FIFF file directory entry.
 *   FIFFT_DIG_POINT_STRUCT      33      Digitization point.
 *   FIFFT_CH_POS_STRUCT         34      Channel position.
 *   FIFFT_COORD_TRANS_STRUCT    35      Coordinate transformation.
 *   FIFFT_DIG_STRING_STRUCT     36      Digitization string.
 *   FIFFT_STREAM_SEGMENT_STRUCT 37      Data stream segment.
 *   FIFFT_DATA_REF_STRUCT       38      Reference to external data.
 * 
 * Simple vector of any scalar type can be formed by simply 
 * concatenating into file. The number of of elements is deduced
 * from the size of the data block which should be a multiple of the
 * object size.
 *
 * Futher more, for each scalar type fiff_types.h defines a corresponding
 * C language type. Naming convention is fiff_xxx_t which correspons to 
 * type id FIFFT_xxx.
 * 
 *
 *
 * Matrix types (FS=0x40)
 *----------------------------------------------------------------------
 * 
 * FIFF Matrix type is in principle an arbitrary dimensional rectangular 
 * collection of fixed size elements. However for practical reasons the
 * maximum dimension is currenly restricted arbitrarily to 9
 * (see FIFFC_MATRIX_MAX_DIM) but this restriction may be relaxed in the future.
 *
 * Matrix type codes use following structure:
 *
 *  * Matrix type structure:   0xFFCCyyyy
 *  * Where                     
 *
 *      0xFF......    decribes the 'fundamental structure'.
 *                       FF = 40 denotes a multidimensional matrix.
 *      0x..XX....    describes to basic coding: dense, triangular, sparse etc.
 *      0x....yyyy    describes the element type.
 *
 * Current codings available are:
 *
 *  FIFFTS_MC_DENSE  0x00000000    Dense column oriented matrix
 *  FIFFTS_MC_CCS    0x00100000    Column compressed sparse matrix
 *  FIFFTS_MC_RCS    0x00200000    Row compressed sparse matrix
 * 
 *
 * Dense matrix structure 
 * ----------------------
 * 
 * A(1,1,...),A(2,1...) ... A(1,2,..) ... A(N,M,K...),K,M,N, ...,DIM
 *
 * where DIM is the dimensionality.
 *       N,M,K... are the dimensions.
 *       A(i,j,k...) are the elements.
 * 
 * Note: the 2-dimensional meg_matrix format (routines in fiff_matrix.c) 
 * read and write the matrix in  transposed form, i.e, the storing order 
 * in the FIFF-file is
 * A(1,1),A(1,2) ... A(1,M) ... A(M,M),N,M,DIM
 *
 *
 * Column compressed sparse matrix structure
 *------------------------------------------
 *
 * A(x0,y0,z0...),A(x1,y0,z0),...
 *   ...,x0,x2...,x{NZ-1}, y0,y1,...,y{M-1}, z0,z1...,z{K-1},...,NZ,K,M,N,...,DIM
 *
 * where DIM is the dimensionality.
 *       N,M,K... are the dimensions.
 *       NZ is the number of non zero elements.
 *       A(i,j,k...) are the elements.
 *       x0..x(NZ-1) is row index array (concatenated for all vectors)
 *       y0..y(M-1)  is column start index array for the second dimension.
 *       z1..z(K-1) is slice start index array for the third dimension.
 *         etc.
 * Index arrays are 0 based.
 *
 * Row compressed sparse matrix structure
 *---------------------------------------
 *
 * Similar to column compresses version except that dimensions 1 and 2 are
 * interchanged. Structurally exactly same as ccs_matrix of the transpose.
 *
 */

/* Following definitions are needed only in programs that need to do
 * some 'intelligent' operations depending on arbitrary types.
 * They are rarely needed in user level code.
 *
 *  FIFFTS_FS_MASK     'fundamental structure' bit mask.
 *  FIFFTS_BASE_MASK   'Scalar value' (base value) bit mask.
 *  FIFFTS_MC_MASK     'Basic matrix coding' bit mask.
 *
 * Using type code structure constants directly is depreciated. Use 
 * functions to test type properties.
 */

inline constexpr auto FIFFC_MAJOR_VERSION = 1L;
inline constexpr auto FIFFC_MINOR_VERSION = 3L;

#define FIFFC_VERSION (FIFFC_MAJOR_VERSION << 16 | FIFFC_MINOR_VERSION)

/*
 * Constants for types
 */

inline constexpr auto FIFFT_VOID = 0;
inline constexpr auto FIFFT_BYTE = 1;
inline constexpr auto FIFFT_SHORT = 2;
inline constexpr auto FIFFT_INT = 3;
inline constexpr auto FIFFT_FLOAT = 4;
inline constexpr auto FIFFT_DOUBLE = 5;
inline constexpr auto FIFFT_JULIAN = 6; /**< Julian day. */
inline constexpr auto FIFFT_USHORT = 7;
inline constexpr auto FIFFT_UINT = 8;
inline constexpr auto FIFFT_ULONG = 9;
inline constexpr auto FIFFT_STRING = 10;
inline constexpr auto FIFFT_ASCII = 10;
inline constexpr auto FIFFT_LONG = 11;
inline constexpr auto FIFFT_DAU_PACK13 = 13;
inline constexpr auto FIFFT_DAU_PACK14 = 14;
inline constexpr auto FIFFT_DAU_PACK16 = 16;
inline constexpr auto FIFFT_COMPLEX_FLOAT = 20;
inline constexpr auto FIFFT_COMPLEX_DOUBLE = 21;
inline constexpr auto FIFFT_OLD_PACK = 23;
inline constexpr auto FIFFT_CH_INFO_STRUCT = 30;
inline constexpr auto FIFFT_ID_STRUCT = 31;
inline constexpr auto FIFFT_DIR_ENTRY_STRUCT = 32;
inline constexpr auto FIFFT_DIG_POINT_STRUCT = 33;
inline constexpr auto FIFFT_CH_POS_STRUCT = 34;
inline constexpr auto FIFFT_COORD_TRANS_STRUCT = 35;
inline constexpr auto FIFFT_DIG_STRING_STRUCT = 36;
inline constexpr auto FIFFT_STREAM_SEGMENT_STRUCT = 37;
inline constexpr auto FIFFT_DATA_REF_STRUCT = 38;
/*
 * These are for matrices of any of the above 
 */
inline constexpr auto FIFFC_MATRIX_MAX_DIM = 9;

inline constexpr auto FIFFTS_FS_MASK = 0xFF000000;
inline constexpr auto FIFFTS_BASE_MASK = 0x00000FFF;
inline constexpr auto FIFFTS_MC_MASK = 0x00FF0000;

inline constexpr auto FIFFTS_FS_SCALAR = 0x00000000;
inline constexpr auto FIFFTS_FS_MATRIX = 0x40000000;

inline constexpr auto FIFFTS_MC_DENSE = 0x00000000;
inline constexpr auto FIFFTS_MC_CCS = 0x00100000;
inline constexpr auto FIFFTS_MC_RCS = 0x00200000;

#define FIFFT_MATRIX (FIFFTS_FS_MATRIX | FIFFTS_MC_DENSE)
#define FIFFT_CCS_MATRIX (FIFFTS_FS_MATRIX | FIFFTS_MC_CCS)
#define FIFFT_RCS_MATRIX (FIFFTS_FS_MATRIX | FIFFTS_MC_RCS)

#define FIFFT_MATRIX_INT (FIFFT_MATRIX | FIFFT_INT)
#define FIFFT_MATRIX_FLOAT (FIFFT_MATRIX | FIFFT_FLOAT)
#define FIFFT_MATRIX_DOUBLE (FIFFT_MATRIX | FIFFT_DOUBLE)
#define FIFFT_CCS_MATRIX_FLOAT (FIFFT_CCS_MATRIX | FIFFT_FLOAT)
#define FIFFT_RCS_MATRIX_FLOAT (FIFFT_RCS_MATRIX | FIFFT_FLOAT)

#define FIFFM_MESSAGE_GROUP(x) ((x) / 100 == 0)

/*
 * Real-time shmem
 */
inline constexpr auto FIFF_NEW_FILE = 1;
inline constexpr auto FIFF_CLOSE_FILE = 2;
inline constexpr auto FIFF_DISCARD_FILE = 3;
inline constexpr auto FIFF_ERROR_MESSAGE = 4;
inline constexpr auto FIFF_SUSPEND_READING = 5;
inline constexpr auto FIFF_FATAL_ERROR_MESSAGE = 6;
inline constexpr auto FIFF_CONNECTION_CHECK = 7;
inline constexpr auto FIFF_SUSPEND_FILING = 8;
inline constexpr auto FIFF_RESUME_FILING = 9;
inline constexpr auto FIFF_RAW_PREBASE = 10;
inline constexpr auto FIFF_RAW_PICK_LIST = 11;
inline constexpr auto FIFF_ECHO = 12;
inline constexpr auto FIFF_RESUME_READING = 13;
inline constexpr auto FIFF_DACQ_SYSTEM_TYPE = 14;
inline constexpr auto FIFF_SELECT_RAW_CH = 15;  /**< Instruct rawdisp to select this channel. */
inline constexpr auto FIFF_PLAYBACK_MODE = 16;  /**< Tell that we are playing data back from the hard disks in the data acquisition front end. */
inline constexpr auto FIFF_CONTINUE_FILE = 17;  /**< Used to inform that data is saved into a continuation file. */
inline constexpr auto FIFF_JITTER_MAX = 18;     /**< Used to tell the jitter in the timing of data packets. */
inline constexpr auto FIFF_STREAM_SEGMENT = 19; /**< A segment of data stream. */
/*
define FIFF_DECIMATION_FACTOR  19  * Collector; not used anywhere? 
 */

inline constexpr auto FIFFV_DACQ_SYSTEM_DAU = 0;
inline constexpr auto FIFFV_DACQ_SYSTEM_VXI = 1;
inline constexpr auto FIFFV_DACQ_SYSTEM_RPU = 2;
inline constexpr auto FIFFV_DACQ_SYSTEM_ORION = 3;

#ifdef _DATA_SERVER
inline constexpr auto FIFF_MEM_DATA_BUFFER = 10300; /**< This is only used by cm_sender to indicate a data buffer which is not logged into the file. */
#endif

/*
 * Standard tags used in all blocks
 */

inline constexpr auto FIFF_FILE_ID = 100;
inline constexpr auto FIFF_DIR_POINTER = 101;
inline constexpr auto FIFF_DIR = 102;
inline constexpr auto FIFF_BLOCK_ID = 103;
inline constexpr auto FIFF_BLOCK_START = 104;
inline constexpr auto FIFF_BLOCK_END = 105;
inline constexpr auto FIFF_FREE_LIST = 106;
inline constexpr auto FIFF_FREE_BLOCK = 107;
inline constexpr auto FIFF_NOP = 108;
inline constexpr auto FIFF_PARENT_FILE_ID = 109;
inline constexpr auto FIFF_PARENT_BLOCK_ID = 110;
inline constexpr auto FIFF_BLOCK_NAME = 111;
inline constexpr auto FIFF_BLOCK_VERSION = 112;
inline constexpr auto FIFF_CREATOR = 113;  /**< Program that created the file (string) . */
inline constexpr auto FIFF_MODIFIER = 114; /**< Program that modified the file (string). */

inline constexpr auto FIFF_REF_ROLE = 115;
inline constexpr auto FIFF_REF_FILE_ID = 116;
inline constexpr auto FIFF_REF_FILE_NUM = 117;
inline constexpr auto FIFF_REF_FILE_NAME = 118;
/* reserverd                 119 */
inline constexpr auto FIFF_REF_BLOCK_ID = 120;

/*
 * Megacq saves the parameters in these tags
 */

inline constexpr auto FIFF_DACQ_PARS = 150;
inline constexpr auto FIFF_DACQ_STIM = 151;

/*
 * Structured objects (blocks)
 */

/*
 * MEG/EEG
 */

inline constexpr auto FIFFB_ROOT = 999;
inline constexpr auto FIFFB_MEAS = 100;
inline constexpr auto FIFFB_MEAS_INFO = 101;
inline constexpr auto FIFFB_RAW_DATA = 102;
inline constexpr auto FIFFB_PROCESSED_DATA = 103;
inline constexpr auto FIFFB_EVOKED = 104;
#define FIFFB_MCG_AVE FIFFB_EVOKED
inline constexpr auto FIFFB_ASPECT = 105;
inline constexpr auto FIFFB_SUBJECT = 106;
inline constexpr auto FIFFB_ISOTRAK = 107;
inline constexpr auto FIFFB_HPI_MEAS = 108;
inline constexpr auto FIFFB_HPI_RESULT = 109;
inline constexpr auto FIFFB_HPI_COIL = 110;
inline constexpr auto FIFFB_PROJECT = 111;
inline constexpr auto FIFFB_CONTINUOUS_DATA = 112;
inline constexpr auto FIFFB_VOID = 114;
inline constexpr auto FIFFB_EVENTS = 115;
inline constexpr auto FIFFB_INDEX = 116;
inline constexpr auto FIFFB_DACQ_PARS = 117;
inline constexpr auto FIFFB_REF = 118; /**< Fiff referencing mechanism. */

inline constexpr auto FIFFB_SMSH_RAW_DATA = 119; /**< SmartShield raw data. */
inline constexpr auto FIFFB_SMSH_ASPECT = 120;   /**< SmartShield averaged data. */
inline constexpr auto FIFFB_HPI_SUBSYSTEM = 121; /**< HPI subsystem. */
inline constexpr auto FIFFB_DEVICE = 124;        /**< Acquisition device: type, model, serial, site. */

/*
 * MRI
 */

inline constexpr auto FIFFB_MRI = 200;            /**< MRI/CT data. */
inline constexpr auto FIFFB_MRI_SET = 201;        /**< MRI/CT volume. */
inline constexpr auto FIFFB_MRI_SLICE = 202;      /**< MRI/CT slice (image). */
inline constexpr auto FIFFB_MRI_SCENERY = 203;    /**< These are for writing unrelated 'slices'. */
inline constexpr auto FIFFB_MRI_SCENE = 204;      /**< Which are actually 3D scenes... */
inline constexpr auto FIFFB_MRI_SEG = 205;        /**< MRI segmentation data. */
inline constexpr auto FIFFB_MRI_SEG_REGION = 206; /**< One MRI segmentation region. */

/*
 * Forward and inverse modelling
 */

inline constexpr auto FIFFB_SPHERE = 300;          /**< Concentric sphere model related. */
inline constexpr auto FIFFB_BEM = 310;             /**< Boundary-element method. */
inline constexpr auto FIFFB_BEM_SURF = 311;        /**< Boundary-element method surfaces. */
inline constexpr auto FIFFB_CONDUCTOR_MODEL = 312; /**< One conductor model definition. */
inline constexpr auto FIFFB_XFIT_PROJ = 313;       /**< xfit saves the linear projection information here. */
inline constexpr auto FIFFB_XFIT_PROJ_ITEM = 314;  /**< Each projection item goes here. */
inline constexpr auto FIFFB_XFIT_AUX = 315;        /**< xfit saves its auxliary data into this block. */
#define FIFFB_PROJ FIFFB_XFIT_PROJ
#define FIFFB_PROJ_ITEM FIFFB_XFIT_PROJ_ITEM
/*                            350...
 *                            370          Reserved for MNE estimates (MHa) 
 */

inline constexpr auto FIFFB_BAD_CHANNELS = 359; /**< Alias of FIFFB_MNE_BAD_CHANNELS. */

/*
 * Volume info
 */
inline constexpr auto FIFFB_VOL_INFO = 400;

/*
 * Sparse matrix, cross-talk correction, and SSS blocks
 */
inline constexpr auto FIFFB_DATA_CORRECTION = 500;   /**< Correction to data. */
inline constexpr auto FIFFB_CHANNEL_DECOUPLER = 501; /**< Cross-talk correction . */
inline constexpr auto FIFFB_SSS_INFO = 502;          /**< SSS processing info. */
inline constexpr auto FIFFB_SSS_CAL_ADJUST = 503;    /**< Fine-calibration adjustment data. */
inline constexpr auto FIFFB_SSS_ST_INFO = 504;       /**< TSSS info. */
inline constexpr auto FIFFB_SSS_BASES = 505;         /**< SSS bases. */

inline constexpr auto FIFFB_SMARTSHIELD = 510; /**< SmartShield data. */

/*
 * Tags used in data files
 */

inline constexpr auto FIFF_DEVICE_TYPE = 152;   /**< Device type in FIFFB_DEVICE. */
inline constexpr auto FIFF_DEVICE_MODEL = 153;  /**< Device model in FIFFB_DEVICE. */
inline constexpr auto FIFF_DEVICE_SERIAL = 154; /**< Device serial number in FIFFB_DEVICE. */
inline constexpr auto FIFF_DEVICE_SITE = 155;   /**< Device site in FIFFB_DEVICE. */
inline constexpr auto FIFF_UTC_OFFSET = 159;    /**< UTC offset of related meas_date (sHH:MM). */

inline constexpr auto FIFF_NCHAN = 200;          /**< Number of channels. */
inline constexpr auto FIFF_SFREQ = 201;          /**< Sampling frequency (Hz). */
inline constexpr auto FIFF_DATA_PACK = 202;      /**< How the raw data is packed. */
inline constexpr auto FIFF_CH_INFO = 203;        /**< Channel descriptor. */
inline constexpr auto FIFF_MEAS_DATE = 204;      /**< Measurement date. */
inline constexpr auto FIFF_SUBJECT = 205;        /**< This might be deleted later. */
inline constexpr auto FIFF_COMMENT = 206;        /**< This is used in a questionable way... */
inline constexpr auto FIFF_NAVE = 207;           /**< Number of averages. */
inline constexpr auto FIFF_FIRST_SAMPLE = 208;   /**< The first sample of an epoch. */
inline constexpr auto FIFF_LAST_SAMPLE = 209;    /**< The last sample of an epoch. */
inline constexpr auto FIFF_ASPECT_KIND = 210;    /**< Aspect label. */
inline constexpr auto FIFF_REF_EVENT = 211;      /**< Reference event. */
inline constexpr auto FIFF_EXPERIMENTER = 212;   /**< Experimenter name. */
inline constexpr auto FIFF_DIG_POINT = 213;      /**< Digitization point. */
inline constexpr auto FIFF_CH_POS_VEC = 214;     /**< Channel positions. */
inline constexpr auto FIFF_HPI_SLOPES = 215;     /**< HPI data. */
inline constexpr auto FIFF_HPI_NCOIL = 216;      /**< Number of HPI coils. */
inline constexpr auto FIFF_REQ_EVENT = 217;      /**< Required event. */
inline constexpr auto FIFF_REQ_LIMIT = 218;      /**< Window for required event. */
inline constexpr auto FIFF_LOWPASS = 219;        /**< Analog lowpass. */
inline constexpr auto FIFF_BAD_CHS = 220;        /**< List of bad channels. */
inline constexpr auto FIFF_ARTEF_REMOVAL = 221;  /**< Artifact removal. */
inline constexpr auto FIFF_COORD_TRANS = 222;    /**< Coordinate transformation. */
inline constexpr auto FIFF_HIGHPASS = 223;       /**< Analog highpass. */
inline constexpr auto FIFF_CH_CALS_VEC = 224;    /**< This will not occur in new files. */
inline constexpr auto FIFF_HPI_BAD_CHS = 225;    /**< List of channels considered to be bad in hpi. */
inline constexpr auto FIFF_HPI_CORR_COEFF = 226; /**< Hpi curve fit correlations. */
inline constexpr auto FIFF_EVENT_COMMENT = 227;  /**< Comment about the events used in averaging. */
inline constexpr auto FIFF_NO_SAMPLES = 228;     /**< Number of samples in an epoch. */
inline constexpr auto FIFF_FIRST_TIME = 229;     /**< Time scale minimum. */
inline constexpr auto FIFF_SUBAVE_SIZE = 230;    /**< Size of a subaverage. */
inline constexpr auto FIFF_SUBAVE_FIRST = 231;   /**< The first epoch # contained in the subaverage. */
inline constexpr auto FIFF_NAME = 233;           /**< Intended to be a short name. */
#define FIFF_DESCRIPTION FIFF_COMMENT            /**< (Textual) Description of an object. */
inline constexpr auto FIFF_DIG_STRING = 234;     /**< String of digitized points. */

inline constexpr auto FIFF_LINE_FREQ = 235;      /**< Line interference frequency. */
inline constexpr auto FIFF_HPI_COIL_FREQ = 236;  /**< HPI coil excitation frequency. */
inline constexpr auto FIFF_SIGNAL_CHANNEL = 237; /**< Signal channel name. */

inline constexpr auto FIFFC_HPI_MAX_NCOIL = 1000; /**< Max value for FIFF_HPI_NCOIL. */

/*
 *
 * HPI fitting program tags
 *
 */
inline constexpr auto FIFF_HPI_COIL_MOMENTS = 240;       /**< Estimated moment vectors for the HPI coil magnetic dipoles. */
inline constexpr auto FIFF_HPI_FIT_GOODNESS = 241;       /**< Three floats indicating the goodness of fit. */
inline constexpr auto FIFF_HPI_FIT_ACCEPT = 242;         /**< Bitmask indicating acceptance (see below). */
inline constexpr auto FIFF_HPI_FIT_GOOD_LIMIT = 243;     /**< Limit for the goodness-of-fit. */
inline constexpr auto FIFF_HPI_FIT_DIST_LIMIT = 244;     /**< Limit for the coil distance difference. */
inline constexpr auto FIFF_HPI_COIL_NO = 245;            /**< Coil number listed by HPI measurement. */
inline constexpr auto FIFF_HPI_COILS_USED = 246;         /**< List of coils finally used when the transformation
					   * was computed */
inline constexpr auto FIFF_HPI_DIGITIZATION_ORDER = 247; /**< Which Isotrak digitization point corresponds to
					   * each of the coils energized */

inline constexpr auto FIFFV_HPI_ACCEPT_PROGRAM = (1 << 0); /**< The fit was accepted by the software. */
inline constexpr auto FIFFV_HPI_ACCEPT_USER = (1 << 1);    /**< The fit was accepted by user action. */
inline constexpr auto FIFFV_HPI_ACCEPT_NONE = 0;

/**< Following corresponsds to fields in channel info record. */

inline constexpr auto FIFF_CH_SCAN_NO = 250;    /**< int32 "Channel scan number. Corresponds to fiffChInfoRec.scanNo field". */
inline constexpr auto FIFF_CH_LOGICAL_NO = 251; /**< int32 "Channel logical number. Corresponds to fiffChInfoRec.logNo field". */
inline constexpr auto FIFF_CH_KIND = 252;       /**< enum(ch_kind)  "Channel type. Corresponds to fiffChInfoRec.kind field". */
inline constexpr auto FIFF_CH_RANGE = 253;      /**< float          "Conversion from recorded number to (possibly virtual) voltage at the output". */
inline constexpr auto FIFF_CH_CAL = 254;        /**< float          "Calibration coefficients from output voltage to some real units". */
inline constexpr auto FIFF_CH_POS = 255;        /**< ch_pos_rec     "Channel position". */
inline constexpr auto FIFF_CH_UNIT = 256;       /**< enum(unit)     "Unit of the data". */
inline constexpr auto FIFF_CH_UNIT_MUL = 257;   /**< int            "Unit multiplier exponent. */
inline constexpr auto FIFF_CH_DACQ_NAME = 258;  /**< string "Name of the channel in the data acquisition system. Same as fiffChInfoRec.name.". */

inline constexpr auto FIFF_SSS_FRAME = 263;      /**< SSS coordinate frame. */
inline constexpr auto FIFF_SSS_JOB = 264;        /**< SSS job. */
inline constexpr auto FIFF_SSS_ORIGIN = 265;     /**< Origin of the SSS inside expansion. */
inline constexpr auto FIFF_SSS_ORD_IN = 266;     /**< Order of the SSS inside expansion. */
inline constexpr auto FIFF_SSS_ORD_OUT = 267;    /**< Order of the SSS outside expansion. */
inline constexpr auto FIFF_SSS_NMAG = 268;       /**< Number of MEG channels. */
inline constexpr auto FIFF_SSS_COMPONENTS = 269; /**< Number of SSS moments. */
inline constexpr auto FIFF_SSS_CAL_CHANS = 270;  /**< INT matrix (nmag x 2) for fine-calibrated channel numbers and types. */
inline constexpr auto FIFF_SSS_CAL_CORRS = 271;  /**< FLOAT matrix (nmag x 14) for fine-calibration coefficients. */
inline constexpr auto FIFF_SSS_ST_CORR = 272;    /**< TSSS subspace correlation. */

inline constexpr auto FIFFV_SSS_JOB_NOTHING = 0;   /**< Just copy input to output. */
inline constexpr auto FIFFV_SSS_JOB_CTC = 1;       /**< Only cross-talk correction. */
inline constexpr auto FIFFV_SSS_JOB_FILTER = 2;    /**< Spatial filtering (default). */
inline constexpr auto FIFFV_SSS_JOB_VIRT = 3;      /**< Reconstruct virtual data. */
inline constexpr auto FIFFV_SSS_JOB_HEAD_POS = 4;  /**< Estimate head positions, no movecomp. */
inline constexpr auto FIFFV_SSS_JOB_MOVEC_FIT = 5; /**< Estimate head positions, do movecomp. */
inline constexpr auto FIFFV_SSS_JOB_MOVEC_QUA = 6; /**< Do movecomp from prev estimated positions. */
inline constexpr auto FIFFV_SSS_JOB_REC_ALL = 7;   /**< Reconstruct fields from inside and outside moments. */
inline constexpr auto FIFFV_SSS_JOB_REC_IN = 8;    /**< Reconstruct fields from inside moments. */
inline constexpr auto FIFFV_SSS_JOB_REC_OUT = 9;   /**< Reconstruct fields from outside moments. */
inline constexpr auto FIFFV_SSS_JOB_ST = 10;       /**< TSSS. */

inline constexpr auto FIFF_SSS_BASE_IN = 273;    /**< DOUBLE matrix for SSS inside basis. */
inline constexpr auto FIFF_SSS_BASE_OUT = 274;   /**< DOUBLE matrix for SSS outside basis. */
inline constexpr auto FIFF_SSS_BASE_VIRT = 275;  /**< DOUBLE matrix for SSS virtual basis. */
inline constexpr auto FIFF_SSS_NORM = 276;       /**< Froebius norm of the inside basis. */
inline constexpr auto FIFF_SSS_ITERATE = 277;    /**< Nr of iterations in iterative SSS pseudo-inverse. */
inline constexpr auto FIFF_GANTRY_ANGLE = 282;   /**< Tilt angle of the dewar in degrees. */
inline constexpr auto FIFF_DATA_BUFFER = 300;    /**< Buffer containing measurement data. */
inline constexpr auto FIFF_DATA_SKIP = 301;      /**< Data skip in buffers. */
inline constexpr auto FIFF_EPOCH = 302;          /**< Buffer containing one epoch and channel. */
inline constexpr auto FIFF_DATA_SKIP_SAMP = 303; /**< Data skip in samples. */
inline constexpr auto FIFF_DATA_BUFFER2 = 304;   /**< Int_32 data buffer in dacq outgen. */
inline constexpr auto FIFF_TIME_STAMP = 305;     /**< Int_32[3] meas time stamp (sec,usec,sampleno). */

inline constexpr auto FIFF_SUBJ_ID = 400;          /**< Subject ID. */
inline constexpr auto FIFF_SUBJ_FIRST_NAME = 401;  /**< First name of the subject. */
inline constexpr auto FIFF_SUBJ_MIDDLE_NAME = 402; /**< Middle name of the subject. */
inline constexpr auto FIFF_SUBJ_LAST_NAME = 403;   /**< Last name of the subject. */
inline constexpr auto FIFF_SUBJ_BIRTH_DAY = 404;   /**< Birthday of the subject. */
inline constexpr auto FIFF_SUBJ_SEX = 405;         /**< Sex of the subject. */
inline constexpr auto FIFF_SUBJ_HAND = 406;        /**< Handedness of the subject. */
inline constexpr auto FIFF_SUBJ_WEIGHT = 407;      /**< Weight of the subject. */
inline constexpr auto FIFF_SUBJ_HEIGHT = 408;      /**< Height of the subject. */
inline constexpr auto FIFF_SUBJ_COMMENT = 409;     /**< Comment about the subject. */
inline constexpr auto FIFF_SUBJ_HIS_ID = 410;      /**< ID used in the Hospital Information System. */

inline constexpr auto FIFF_PROJ_ID = 500;      /**< Project ID. */
inline constexpr auto FIFF_PROJ_NAME = 501;    /**< Project name. */
inline constexpr auto FIFF_PROJ_AIM = 502;     /**< Projct description. */
inline constexpr auto FIFF_PROJ_PERSONS = 503; /**< Persons participating in the project. */
inline constexpr auto FIFF_PROJ_COMMENT = 504; /**< Comment about the project. */

/*
 * Event list saving...
 */
inline constexpr auto FIFF_EVENT_CHANNELS = 600; /**< Event channel numbers. */
inline constexpr auto FIFF_EVENT_LIST = 601;     /**< List of events (integers:
					 * (sample, before, after) triplets). */
/*
 * Event spec tags
 */
inline constexpr auto FIFF_EVENT_CHANNEL = 602; /**< Event channel name. */
inline constexpr auto FIFF_EVENT_BITS = 603;    /**< Event bits array. */

/*
 * Event bitmask constants
 */
inline constexpr auto FIFFC_EVENT_FROMMASK = 0;
inline constexpr auto FIFFC_EVENT_FROMBITS = 1;
inline constexpr auto FIFFC_EVENT_TOMASK = 2;
inline constexpr auto FIFFC_EVENT_TOBITS = 3;

/*
 * Tags used in saving SQUID characteristics etc.
 */
inline constexpr auto FIFF_SQUID_BIAS = 701;
inline constexpr auto FIFF_SQUID_OFFSET = 702;
inline constexpr auto FIFF_SQUID_GATE = 703;

/*
 * Tags for sparse matrices
 */
inline constexpr auto FIFF_DECOUPLER_MATRIX = 800;
#define FIFF_SPARSE_CH_NAME_LIST FIFF_PROJ_ITEM_CH_NAME_LIST

/*
 * Processing history tags
 */
inline constexpr auto FIFFB_PROCESSING_HISTORY = 900; /**< Processing history block. */
inline constexpr auto FIFFB_PROCESSING_RECORD = 901;  /**< Can contain several processing records. */

/*
 * References
 */
inline constexpr auto FIFF_REF_PATH = 1101;
/*
 * MRI...
 */
#define FIFF_MRI_SOURCE_PATH FIFF_REF_PATH
inline constexpr auto FIFF_MRI_SOURCE_FORMAT = 2002;
inline constexpr auto FIFF_MRI_PIXEL_ENCODING = 2003;
inline constexpr auto FIFF_MRI_PIXEL_DATA_OFFSET = 2004;
inline constexpr auto FIFF_MRI_PIXEL_SCALE = 2005;
inline constexpr auto FIFF_MRI_PIXEL_DATA = 2006;
inline constexpr auto FIFF_MRI_PIXEL_OVERLAY_ENCODING = 2007;
inline constexpr auto FIFF_MRI_PIXEL_OVERLAY_DATA = 2008;

inline constexpr auto FIFF_MRI_BOUNDING_BOX = 2009;
inline constexpr auto FIFF_MRI_WIDTH = 2010;
inline constexpr auto FIFF_MRI_WIDTH_M = 2011;
inline constexpr auto FIFF_MRI_HEIGHT = 2012;
inline constexpr auto FIFF_MRI_HEIGHT_M = 2013;
inline constexpr auto FIFF_MRI_DEPTH = 2014;
inline constexpr auto FIFF_MRI_DEPTH_M = 2015;
inline constexpr auto FIFF_MRI_THICKNESS = 2016;
inline constexpr auto FIFF_MRI_SCENE_AIM = 2017;

inline constexpr auto FIFF_MRI_ORIG_SOURCE_PATH = 2020;
inline constexpr auto FIFF_MRI_ORIG_SOURCE_FORMAT = 2021;
inline constexpr auto FIFF_MRI_ORIG_PIXEL_ENCODING = 2022;
inline constexpr auto FIFF_MRI_ORIG_PIXEL_DATA_OFFSET = 2023;

inline constexpr auto FIFF_MRI_VOXEL_DATA = 2030;
inline constexpr auto FIFF_MRI_VOXEL_ENCODING = 2031;

inline constexpr auto FIFF_MRI_MRILAB_SETUP = 2100;

inline constexpr auto FIFF_MRI_SEG_REGION_ID = 2200;

/*
 * FIFF_MRI_SOURCE_FORMAT can be one of the following
 *                        A missing FIFF_MRI_SOURCE_FORMAT tag
 *                        indicates that the data is actually in the 
 *                        fiff itself (= FIFF_MRI_FORMAT_FIFF)
 * 
 * If the source format is FIFF_MRI_FORMAT_FIFF 
 * the tags FIFF_MRI_PIXEL_ENCODING and FIFF_MRI_PIXEL_DATA_OFFSET 
 * are missing and should be found by the software loading the data
 * from the FIFF_MRI_PIXEL_DATA tag.
 * 
 */
inline constexpr auto FIFFV_MRI_FORMAT_UNKNOWN = 0;
inline constexpr auto FIFFV_MRI_FORMAT_MAGNETOM_SHORT = 1;
inline constexpr auto FIFFV_MRI_FORMAT_MAGNETOM_LONG = 2;
inline constexpr auto FIFFV_MRI_FORMAT_MERIT = 3;
inline constexpr auto FIFFV_MRI_FORMAT_SIGNA = 4;
inline constexpr auto FIFFV_MRI_FORMAT_PIXEL_RAW = 5;
inline constexpr auto FIFFV_MRI_FORMAT_PIXEL_RAW_PACKED = 6;
inline constexpr auto FIFFV_MRI_FORMAT_MAGNETOM_NEW = 7;
inline constexpr auto FIFFV_MRI_FORMAT_FIFF = 8;
inline constexpr auto FIFFV_MRI_FORMAT_ACR_NEMA = 9;
inline constexpr auto FIFFV_MRI_FORMAT_DICOM_3 = 10;
inline constexpr auto FIFFV_MRI_FORMAT_VISTA = 11;
/*
 * FIFF_MRI_PIXEL_ENCODING is one of the following
 */
inline constexpr auto FIFFV_MRI_PIXEL_UNKNOWN = 0;
inline constexpr auto FIFFV_MRI_PIXEL_BYTE = 1;
inline constexpr auto FIFFV_MRI_PIXEL_WORD = 2;
inline constexpr auto FIFFV_MRI_PIXEL_SWAP_WORD = 3;
inline constexpr auto FIFFV_MRI_PIXEL_FLOAT = 4;
inline constexpr auto FIFFV_MRI_PIXEL_BYTE_INDEXED_COLOR = 5;
inline constexpr auto FIFFV_MRI_PIXEL_BYTE_RGB_COLOR = 6;
inline constexpr auto FIFFV_MRI_PIXEL_BYTE_RLE_RGB_COLOR = 7;
inline constexpr auto FIFFV_MRI_PIXEL_BIT_RLE = 8;
/*
 * Forward and inverse modelling...
 */
/*
 * Sphere model     (3000...)
 */
inline constexpr auto FIFF_CONDUCTOR_MODEL_KIND = 3000; /**< What kind of conductor model. */
/*
 * These are the models we support
 */
inline constexpr auto FIFFV_COND_MODEL_UNKNOWN = 0;   /**< Not known. */
inline constexpr auto FIFFV_COND_MODEL_SPHERE = 1;    /**< Spherically symmetric. */
inline constexpr auto FIFFV_COND_MODEL_BEM_HOMOG = 2; /**< Homogeneous BEM model. */
inline constexpr auto FIFFV_COND_MODEL_BEM = 3;       /**< Multilayer BEM model. */

inline constexpr auto FIFF_SPHERE_ORIGIN = 3001;
inline constexpr auto FIFF_SPHERE_COORD_FRAME = 3002; /**< Which coordinate frame are we using? */
inline constexpr auto FIFF_SPHERE_LAYERS = 3003;      /**< Array of layer structures. */
/*
 * Surfaces for BEM (3100...)
 */
inline constexpr auto FIFF_BEM_SURF_ID = 3101;          /**< int    surface number. */
inline constexpr auto FIFF_BEM_SURF_NAME = 3102;        /**< string surface name. */
inline constexpr auto FIFF_BEM_SURF_NNODE = 3103;       /**< int    # of nodes on a surface. */
inline constexpr auto FIFF_BEM_SURF_NTRI = 3104;        /**< int    # number of triangles on a surface. */
inline constexpr auto FIFF_BEM_SURF_NODES = 3105;       /**< float  surface nodes (nnode,3). */
inline constexpr auto FIFF_BEM_SURF_TRIANGLES = 3106;   /**< int    surface triangles (ntri,3). */
inline constexpr auto FIFF_BEM_SURF_NORMALS = 3107;     /**< float  surface node normal unit vectors (nnode,3). */
inline constexpr auto FIFF_BEM_SURF_CURVS = 3108;       /**< float  surface node first principal curvature unit vectors (nnode,3). */
inline constexpr auto FIFF_BEM_SURF_CURV_VALUES = 3109; /**< float  the two curvature values (nnode,2). */

inline constexpr auto FIFF_BEM_POT_SOLUTION = 3110; /**< float ** The solution matrix. */
inline constexpr auto FIFF_BEM_APPROX = 3111;       /**< int    approximation method, see below. */
inline constexpr auto FIFF_BEM_COORD_FRAME = 3112;  /**< The coordinate frame of the model. */
inline constexpr auto FIFF_BEM_SIGMA = 3113;        /**< Conductivity of a compartment. */
/*
 * FIFF_BEM_SURF_ID can be one of the following
 */
inline constexpr auto FIFFV_BEM_SURF_ID_UNKNOWN = -1;
inline constexpr auto FIFFV_BEM_SURF_ID_BRAIN = 1;
inline constexpr auto FIFFV_BEM_SURF_ID_CSF = 2;
inline constexpr auto FIFFV_BEM_SURF_ID_SKULL = 3;
inline constexpr auto FIFFV_BEM_SURF_ID_HEAD = 4;

inline constexpr auto FIFFV_BEM_SURF_ID_BLOOD = 11;
inline constexpr auto FIFFV_BEM_SURF_ID_HEART = 12;
inline constexpr auto FIFFV_BEM_SURF_ID_LUNGS = 13;
inline constexpr auto FIFFV_BEM_SURF_ID_TORSO = 14;

inline constexpr auto FIFFV_BEM_SURF_ID_NM122 = 21;
inline constexpr auto FIFFV_BEM_SURF_UNIT_SPHERE = 22;
inline constexpr auto FIFFV_BEM_SURF_ID_VV = 23;
/*
 * FIFF_MRI_SEG_REGION_ID can be one of the following
 */
#define FIFFV_SEG_REGION_ID_UNKNOWN FIFF_BEM_SURF_ID_UNKNOWN
#define FIFFV_SEG_REGION_ID_BRAIN FIFF_BEM_SURF_ID_BRAIN
#define FIFFV_SEG_REGION_ID_CSF FIFF_BEM_SURF_ID_CSF
#define FIFFV_SEG_REGION_ID_SKULL FIFF_BEM_SURF_ID_SKULL
#define FIFFV_SEG_REGION_ID_HEAD FIFF_BEM_SURF_ID_HEAD

#define FIFFV_SEG_REGION_ID_BLOOD FIFF_BEM_SURF_ID_BLOOD
#define FIFFV_SEG_REGION_ID_HEART FIFF_BEM_SURF_ID_HEART
#define FIFFV_SEG_REGION_ID_LUNGS FIFF_BEM_SURF_ID_LUNGS
#define FIFFV_SEG_REGION_ID_TORSO FIFF_BEM_SURF_ID_TORSO
/*
 * FIFF_BEM_APPROX		     
 */
inline constexpr auto FIFFV_BEM_APPROX_CONST = 1;  /**< The constant potential approach. */
inline constexpr auto FIFFV_BEM_APPROX_LINEAR = 2; /**< The linear potential approach. */
/*
 * Source descriptions (3200...)
 * The dipole is six floats (position and dipole moment)
 */
inline constexpr auto FIFF_SOURCE_DIPOLE = 3201;
/*
 * These tags are used by xfit
 */
inline constexpr auto FIFF_XFIT_LEAD_PRODUCTS = 3401;
inline constexpr auto FIFF_XFIT_MAP_PRODUCTS = 3402;
inline constexpr auto FIFF_XFIT_GRAD_MAP_PRODUCTS = 3403;
inline constexpr auto FIFF_XFIT_VOL_INTEGRATION = 3404;
inline constexpr auto FIFF_XFIT_INTEGRATION_RADIUS = 3405;
inline constexpr auto FIFF_XFIT_CONDUCTOR_MODEL_NAME = 3406;
inline constexpr auto FIFF_XFIT_CONDUCTOR_MODEL_TRANS_NAME = 3407;
inline constexpr auto FIFF_XFIT_CONT_SURF_TYPE = 3408; /**< Xfit contour surface type. */

/*
 * These relate to linear projection
 */
inline constexpr auto FIFF_PROJ_ITEM_KIND = 3411;
inline constexpr auto FIFF_PROJ_ITEM_TIME = 3412;
#define FIFF_PROJ_ITEM_DIPOLE FIFF_SOURCE_DIPOLE
inline constexpr auto FIFF_PROJ_ITEM_IGN_CHS = 3413;
inline constexpr auto FIFF_PROJ_ITEM_NVEC = 3414;
inline constexpr auto FIFF_PROJ_ITEM_VECTORS = 3415;
#define FIFF_PROJ_ITEM_COMMENT FIFF_COMMENT
#define FIFF_PROJ_ITEM_DESCRIPTION FIFF_DESCRIPTION
inline constexpr auto FIFF_PROJ_ITEM_DEFINITION = 3416;
inline constexpr auto FIFF_PROJ_ITEM_CH_NAME_LIST = 3417;

#define FIFF_XFIT_PROJ_ITEM_KIND FIFF_PROJ_ITEM_KIND
#define FIFF_XFIT_PROJ_ITEM_TIME FIFF_PROJ_ITEM_TIME
#define FIFF_XFIT_PROJ_ITEM_DIPOLE FIFF_PROJ_ITEM_DIPOLE
#define FIFF_XFIT_PROJ_ITEM_IGN_CHS FIFF_PROJ_ITEM_IGN_CHS
#define FIFF_XFIT_PROJ_ITEM_NVEC FIFF_PROJ_ITEM_NVEC
#define FIFF_XFIT_PROJ_ITEM_VECTORS FIFF_PROJ_ITEM_VECTORS
#define FIFF_XFIT_PROJ_ITEM_COMMENT FIFF_PROJ_ITEM_COMMENT

inline constexpr auto FIFF_XPLOTTER_LAYOUT = 3501; /**< xplotter layout tag. */

/*  FIFF_MNE_xxxx                     3502
 *                                     ...
 *  Reserved for MNE data             3799 
 */
inline constexpr auto FIFF_CH_NAME_LIST = 3507; /**< Alias of FIFF_MNE_CH_NAME_LIST. */

/*
 * These occur in the volume info files
 */
inline constexpr auto FIFF_VOL_ID = 4001;
inline constexpr auto FIFF_VOL_NAME = 4002;
inline constexpr auto FIFF_VOL_OWNER_ID = 4003;        /**< User id of the owner. */
inline constexpr auto FIFF_VOL_OWNER_NAME = 4004;      /**< User name of the owner. */
inline constexpr auto FIFF_VOL_OWNER_REAL_NAME = 4005; /**< User name of the owner. */
inline constexpr auto FIFF_VOL_TYPE = 4006;            /**< See below... */
inline constexpr auto FIFF_VOL_HOST = 4007;            /**< Where does the volume reside. */
inline constexpr auto FIFF_VOL_REAL_ROOT = 4008;       /**< The root of the volume in in the machine where the file system is mounted. */
inline constexpr auto FIFF_VOL_SYMBOLIC_ROOT = 4009;   /**< Symbolic link to the root of the volume (if any) system is mounted. */
inline constexpr auto FIFF_VOL_MOUNT_POINT = 4010;     /**< Last mount point of the volume. */
inline constexpr auto FIFF_VOL_BLOCKS = 4011;          /**< Total # of blocks. */
inline constexpr auto FIFF_VOL_FREE_BLOCKS = 4012;     /**< # of free blocks. */
inline constexpr auto FIFF_VOL_AVAIL_BLOCKS = 4013;    /**< # of free blocks available to non-superuser. */
inline constexpr auto FIFF_VOL_BLOCK_SIZE = 4014;      /**< Block size in bytes. */
inline constexpr auto FIFF_VOL_DIRECTORY = 4015;       /**< Contents of the volume in a special format the data type will be FIFF_VOID. */
/*
 * Index
 */
inline constexpr auto FIFF_INDEX_KIND = 5001;
inline constexpr auto FIFF_INDEX = 5002;

/*======================================================================
 * Enumerated types used as tag values.
 *
 *=====================================================================*/

/*
 * Values for FIFF_REF_ROLE. The role of a reference
 */
inline constexpr auto FIFFV_ROLE_PREV_FILE = 1;
inline constexpr auto FIFFV_ROLE_NEXT_FILE = 2;

/*
 * Method by which a projection is defined (FIFF_PROJ_ITEM_DEFINITION).
 * If tag is not present, FIFF_PROJ_BY_COMPLEMENT should be assumed.
 */
inline constexpr auto FIFFV_PROJ_BY_COMPLEMENT = 0;
inline constexpr auto FIFFV_PROJ_BY_SPACE = 1;

/*
 * Volume types used in FIFF_VOL_TYPE
 */

inline constexpr auto FIFFV_VOL_TYPE_HD = 1;  /**< Hard disk. */
inline constexpr auto FIFFV_VOL_TYPE_MOD = 2; /**< Magneto-optical disk. */

/*
 * Byte order
 */
inline constexpr auto FIFFV_NATIVE_ENDIAN = 0; /**< This refers to the byte order in the current system. */
inline constexpr auto FIFFV_LITTLE_ENDIAN = 1; /**< The little-endian (Intel) byte order. */
inline constexpr auto FIFFV_BIG_ENDIAN = 2;    /**< The big-endian (Motorola) byte order. */

//=============================================================================================================
// Status codes and MNE extensions of the FIFF format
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
inline constexpr auto FIFFB_MNE_EPOCHS = 373; /**< Epochs of MNE-Python (-epo.fif). @since 3.0.0 */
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
inline constexpr auto FIFF_MNE_SOURCE_SPACE_TYPE = 3518;         /**< Surface or volume*/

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
inline constexpr auto FIFF_MNE_CUSTOM_REF = 3567;         /**< Whether a custom EEG reference was applied to the data (FIFFV_MNE_CUSTOM_REF_...)*/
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
inline constexpr auto FIFF_MNE_EPOCHS_SELECTION = 3800;   /**< The row of each epoch in the events it was cut from. @since 3.0.0 */
inline constexpr auto FIFF_MNE_EPOCHS_DROP_LOG = 3801;    /**< Drop log; per-annotation channel names (JSON) in FIFFB_MNE_ANNOTATIONS*/
inline constexpr auto FIFF_MNE_EPOCHS_REJECT_FLAT = 3802; /**< Rejection and flat limits (JSON). @since 3.0.0 */
inline constexpr auto FIFF_MNE_EPOCHS_RAW_SFREQ = 3803;   /**< Sampling frequency of the raw data the epochs were cut from. @since 3.0.0 */
inline constexpr auto FIFFB_MNE_METADATA = 3811;          /**< Metadata of epochs (the records of a DataFrame as JSON). @since 3.0.0 */
inline constexpr auto FIFFB_MNE_ANNOTATIONS = 3810;       /**< MNE-Python annotations block*/

#endif // IO_FIFF_CONSTANTS_H
