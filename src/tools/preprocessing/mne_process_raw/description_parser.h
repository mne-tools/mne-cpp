//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     description_parser.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February 2026
 * @brief    Parser for the legacy MNE-C @c .ave / @c .cov plain-text description files and the batch settings of
 *           mne_process_raw.
 *
 * @ref MNEPROCESSRAWAPP::DescriptionParser tokenises the @c "average { ... }"
 * / @c "cov { ... }" stanzas used by @c mne_process_raw and turns them
 * into @c mne::AverageDescription / @c mne::CovDescription records that the epoch /
 * covariance machinery downstream can act on.
 */

#ifndef MNE_PROCESS_RAW_DESCRIPTION_PARSER_H
#define MNE_PROCESS_RAW_DESCRIPTION_PARSER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/string_utils.h>
#include <mne/core/average_description.h>
#include <mne/core/covariance_description.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <istream>
#include <optional>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE MNEPROCESSRAWAPP
//=============================================================================================================

namespace MNEPROCESSRAWAPP
{

//=============================================================================================================
/**
 * Complete batch processing settings.
 * Combines all parameters for an MNE-C style batch processing pipeline.
 */
struct ProcessingSettings
{
    // Working directory
    std::string workingDir;

    // Input
    mne::StringList rawFiles;    /**< Raw data file(s). */
    mne::StringList eventFiles;  /**< Event file(s) to read. */
    int compensateTo = -1;       /**< Desired software gradient compensation (-1 = from file). */
    bool allowMaxShield = false; /**< Allow unprocessed MaxShield data. */

    // Events output
    mne::StringList eventsOutFiles;  /**< Save events to these files. */
    bool saveAllEvents = false;      /**< Save all transitions (not just leading edge). */
    std::string digTrigger;          /**< Digital trigger channel name. */
    unsigned int digTriggerMask = 0; /**< Mask for digital trigger channel. */

    // Projection
    mne::StringList projFiles;        /**< SSP data files. */
    int projOn = -1;                  /**< -1=unspecified, 0=off, 1=on. */
    bool makeProj = false;            /**< Create a new projection operator. */
    int projEvent = -1;               /**< Which event for projector creation. */
    float projTmin = -1.0f;           /**< Start time for projection calculation. */
    float projTmax = -1.0f;           /**< End time for projection calculation. */
    int projNGrad = 5;                /**< Number of grad components. */
    int projNMag = 8;                 /**< Number of mag components. */
    int projNEeg = 0;                 /**< Number of EEG components. */
    float projGradReject = 2000e-13f; /**< Gradiometer rejection for projection. */
    float projMagReject = 3e-12f;     /**< Magnetometer rejection for projection. */
    float projEegReject = 50e-6f;     /**< EEG rejection for projection. */
    std::string saveProjTag;          /**< Tag for projection output files. */
    bool saveProjAugmented = false;   /**< Output in augmented format for graph. */

    // Save
    mne::StringList saveFiles;    /**< Destination(s) for saving filtered raw data. */
    bool omitSubjectInfo = false; /**< Omit subject info from output. */
    int decimation = 1;           /**< Decimation factor. */
    long splitSize = -1;          /**< Split output into chunks of this many bytes (-1=no split). */

    // Averaging
    mne::StringList aveFiles; /**< Averaging description file(s). */
    std::string saveAveTag;   /**< Tag for average output files. */
    std::string grandAveFile; /**< Grand average output file. */

    // Covariance
    mne::StringList covFiles; /**< Covariance description file(s). */
    std::string saveCovTag;   /**< Tag for covariance output files. */
    std::string grandCovFile; /**< Grand covariance output file. */

    // Misc
    bool saveHere = false; /**< Save auto-generated files in CWD instead of raw data dir. */
};


//=============================================================================================================
/**
 * Parses MNE-C style averaging (.ave) and covariance (.cov) description files.
 *
 * File format is a keyword-value text format with nested blocks:
 *   average { ... category { ... } ... }
 *   cov { ... def { ... } ... }
 *
 * Lines starting with '#' are comments.

 */
class DescriptionParser
{
public:
    /**
     * Reads an averaging description file.
     *
     * @param[in] path   The .ave file.
     *
     * @return The description, or no value if the file cannot be read or is malformed.
     */
    static std::optional<mne::AverageDescription> read_average(const std::filesystem::path& path);

    /**
     * Reads a covariance description file.
     *
     * @param[in] path   The .cov file.
     *
     * @return The description, or no value if the file cannot be read or is malformed.
     */
    static std::optional<mne::CovDescription> read_covariance(const std::filesystem::path& path);

private:
    static bool parse_average(std::istream& in, const std::filesystem::path& path, mne::AverageDescription& desc);

    static bool parse_covariance(std::istream& in, const std::filesystem::path& path, mne::CovDescription& desc);

    /**
     * Skip comment lines (starting with '#') and whitespace.
     */
    static void skip_comments(std::istream& in);

    /**
     * Read the next whitespace-delimited word, handling quoted strings.
     * Returns empty string on EOF.
     */
    static std::string next_word(std::istream& in);

    /**
     * Read and parse an integer value.
     */
    static bool get_int(std::istream& in, int& val);

    /**
     * Read and parse a float value.
     */
    static bool get_float(std::istream& in, float& val);

    /**
     * Parse rejection parameters common to both .ave and .cov files.
     * Returns true if the keyword was handled, false otherwise (unrecognized keyword).
     */
    static bool parse_rejection_param(std::string_view keyword, std::istream& in,
                                      mne::RejectionParams& rej, bool& ok);
};

} // namespace MNEPROCESSRAWAPP

#endif // MNE_PROCESS_RAW_DESCRIPTION_PARSER_H
