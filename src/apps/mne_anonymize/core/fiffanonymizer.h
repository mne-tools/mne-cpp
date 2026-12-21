//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     fiffanonymizer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Wayne Mead <wayne.mead@uth.tmc.edu>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           John C. Mosher <John.C.Mosher@uth.tmc.edu>
 * @since    0.1.0
 * @date     August, 2019
 * @brief     FiffAnonymizer class declaration.
 */

#ifndef MNEANONYMIZE_FIFFANONYMIZER_H
#define MNEANONYMIZE_FIFFANONYMIZER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE
//=============================================================================================================

namespace MNEANONYMIZE
{

//=============================================================================================================
/**
 * Functions the FiffAnonymizer calls while it reads the input file. Any of them may be empty. The GUI uses them to
 * show the file's content.
 *
 * @brief Notifications of a FiffAnonymizer.
 *
 * @since 3.0.0
 */
struct FiffAnonymizerCallbacks
{
    std::function<void(double)> readingIdFileVersion; /**< FIFF standard version of the file ID tag. */
    std::function<void(bool)> mriDataFoundInFile;     /**< MRI data, from which a face can be reconstructed, is in the file. */
    std::function<void()> outFileReady;               /**< The anonymization finished and the output file is ready. */
    /**
     * A tag the FiffAnonymizer censors, with the type of the block it is in (-1 at the top), before and after;
     * after is nullptr for a tag that is not written, as the UTC offset. @since 3.0.0
     */
    std::function<void(std::int32_t block, const mne::FIFFTag& before, const mne::FIFFTag* after)> censoredTag;
};

//=============================================================================================================
/**
 * @brief A reference of a FIFF file to another file (FIFFB_REF), e.g. to the next part of a split recording.
 *
 * @since 3.0.0
 */
struct FiffReference
{
    std::int32_t role = 0;    /**< FIFFV_ROLE_PREV_FILE or FIFFV_ROLE_NEXT_FILE; 0 if not given. */
    std::string file;         /**< The file named (FIFF_REF_FILE_NAME), as written; empty if not given. */
    std::int32_t number = -1; /**< The number of the part (FIFF_REF_FILE_NUM); -1 if not given. */
};

//=============================================================================================================
/**
 * @brief What anonymizing a FIFF file depends on, read before a tag is written: the date every other date is shifted
 * with and the files it refers to.
 *
 * @since 3.0.0
 */
struct FiffOutline
{
    bool ok = false;                              /**< The tag list was read to its end. */
    bool measurement_info = false;                /**< The file has measurement info (FIFFB_MEAS_INFO). */
    bool mri = false;                             /**< The file holds MRI data (FIFF_MRI_PIXEL_DATA), from which a face can be reconstructed. */
    std::optional<std::int64_t> measurement_date; /**< The measurement date as MNE-Python reads it, microseconds since the epoch; none for none. */
    std::vector<FiffReference> references;        /**< The references to other files, in the order found. */
};

//=============================================================================================================
/**
 * Reads the outline of a FIFF stream: its tag list followed from the start, with only the payloads the outline
 * needs. The measurement date is MNE-Python's (mne.io.read_info): the FIFF_MEAS_DATE of the measurement info, else
 * the time of its measurement ID (the parent or own block ID of the measurement info or the measurement, or the
 * file ID); a placeholder date (0 s, 2147483647 us) is none.
 *
 * @param[in] stream    The FIFF bytes; read from position 0.
 *
 * @return The outline; ok is false if the stream is no FIFF file, ends within a tag or its tags form a loop.
 *
 * @since 3.0.0
 */
FiffOutline read_fiff_outline(mne::ByteStream& stream);

//=============================================================================================================
/**
 * This class opens an input fif file, reads sequentially  all its tags (linked list) and saves
 * an anonymized copy of each tag into an output file.
 *
 * @details The class is intentionally concieved as "not-smart" or restricted to the actual anonymization
 * process. It has several getters and setters, and a main anonymizer member method. Several member variable help
 * keep track of how the anonymization process should take place, but the anonymization flow is intended to be
 * taken care of by a controller.
 *
 * By default it removes what MNE-Python's mne.io.anonymize_info removes, with the same values: the measurement date
 * moves to 2000-01-01 00:00:00 UTC and every other date (file and block IDs, processing history, helium info,
 * annotations, the subject's birthday) by the same time span, so the subject's age at the measurement is kept;
 * names, experimenter, description, hospital ID, sex, handedness, weight, height, project, device serial and site
 * and the UTC offset are replaced or removed. Dates are UTC dates, so the file written does not depend on the time
 * zone of the computer. In addition, the MNE environment (working directory and command line of the MNE tools that
 * wrote the file, the files a forward or inverse solution was computed from) is replaced and the MAC address in
 * every ID is cleared.
 *
 * @brief FiffAnonymizer class declaration.
 *
 */
class FiffAnonymizer
{
public:
    using SPtr = std::shared_ptr<FiffAnonymizer>;            /**< Shared pointer type for FiffAnonymizer. */
    using ConstSPtr = std::shared_ptr<const FiffAnonymizer>; /**< Const shared pointer type for FiffAnonymizer. */

    /** The text written for the description of the measurement, MNE-Python's. @since 3.0.0 */
    static constexpr const char* kDescription = "Anonymized using a time shift to preserve age at acquisition";

    //=========================================================================================================
    /**
     * Constructs a FiffAnonymizer object.
     */
    FiffAnonymizer();

    //=========================================================================================================
    /**
     * Copy constructor for FiffAnonymizer object. The callbacks are not copied.
     *
     * @param[in] A FiffAnonyzer object.
     */
    FiffAnonymizer(const FiffAnonymizer& obj);

    //=========================================================================================================
    /**
     * Assignment operator for FiffAnonymizer object.
     *
     * @param[in] A FiffAnonyzer object.
     */
    FiffAnonymizer& operator=(const FiffAnonymizer& t) = delete;

    //=========================================================================================================
    /**
     * Move contructor. The callbacks are not moved.
     *
     * @param[in] a FiffAnonymizer object.
     */
    FiffAnonymizer(FiffAnonymizer&& obj) noexcept;

    //=========================================================================================================
    /**
     * @brief Anonymize the input file and save resutls in the output file.
     *
     * @details This method is the main method in the class. It reads the outline of the input (the measurement
     * date all dates are shifted with), then goes through the input file and tag by tag analyses if there might be
     * some relevant information to anonymize and eventually does so. Nothing is written if the input is no FIFF file
     * or a date would leave the range of FIFF dates.
     *
     * @return 0 on success, 1 if the files are not set, cannot be opened or the input cannot be anonymized.
     */
    int anonymizeFile();

    //=========================================================================================================
    /**
     * Sets the functions called while the input file is read.
     *
     * @param[in] callbacks   The functions; empty ones are not called.
     *
     * @since 3.0.0
     */
    void setCallbacks(FiffAnonymizerCallbacks callbacks);

    //=========================================================================================================
    /**
     * Configure the input file to anonymize.
     *
     * @param[in] sFilePathIn  UTF-8 path of the input file. Can be a relative or an absolute path.
     */
    int setInFile(const std::string& sFilePathIn);

    //=========================================================================================================
    /**
     * Configure the output file to anonymize.
     *
     * @param[in] sFilePathOut UTF-8 path of the output file. Can be a relative or an absolute path.
     *
     * @return 1 if it is the input file, 0 otherwise.
     */
    int setOutFile(const std::string& sFilePathOut);

    //=========================================================================================================
    /**
     * Reads the input from a stream instead of the input file, e.g. bytes a browser read into memory.
     *
     * @param[in] stream    The FIFF bytes, positioned at 0.
     * @param[in] name      Its name in messages.
     *
     * @since 3.0.0
     */
    void setInStream(std::unique_ptr<mne::ByteStream> stream, const std::string& name);

    //=========================================================================================================
    /**
     * Writes the output to a stream instead of the output file.
     *
     * @param[in] stream    An empty stream the anonymized FIFF is written to; closed when anonymizeFile() ends.
     * @param[in] name      Its name in messages.
     *
     * @since 3.0.0
     */
    void setOutStream(std::unique_ptr<mne::ByteStream> stream, const std::string& name);

    //=========================================================================================================
    /**
     * Keeps the subject's ID in the hospital information system (MNE-Python's keep_his "his_id").
     *
     * @param[in] keep  Whether to keep it; false by default.
     *
     * @since 3.0.0
     */
    void setKeepHisId(bool keep);

    //=========================================================================================================
    /**
     * Keeps the subject's sex (MNE-Python's keep_his "sex").
     *
     * @param[in] keep  Whether to keep it; false by default.
     *
     * @since 3.0.0
     */
    void setKeepSex(bool keep);

    //=========================================================================================================
    /**
     * Keeps the subject's handedness (MNE-Python's keep_his "hand").
     *
     * @param[in] keep  Whether to keep it; false by default.
     *
     * @since 3.0.0
     */
    void setKeepHand(bool keep);

    //=========================================================================================================
    /**
     * The measurement date is moved to this day at 00:00:00 UTC and every other date by the same time span.
     *
     * @param[in] d     The day; 2000-01-01 by default, as MNE-Python's anonymize_info.
     */
    void setMeasurementDate(const std::chrono::year_month_day& d);

    //=========================================================================================================
    /**
     * Sets the number of days every date is shifted back with setUseMeasurementDateOffset() (MNE-Python's daysback).
     *
     * @param[in] iMeasDateDaysOffset   The days.
     */
    void setMeasurementDateOffset(int iMeasDateDaysOffset);

    //=========================================================================================================
    /**
     * Shifts every date back by the days of setMeasurementDateOffset() instead of moving the measurement date to
     * the day of setMeasurementDate().
     *
     * @param[in] b   Whether to shift by days.
     */
    void setUseMeasurementDateOffset(bool b);

    //=========================================================================================================
    /**
     * Specifies the subject's id text information you want the output file to have. If a hisID tag is found in the fiff file,
     * then, the subject's hisID information will be changed to match the one specified with this method.
     *
     * @param[in] sSubjectHisId   UTF-8 string with the subject's id; "0" by default, as MNE-Python's.
     */
    void setSubjectHisId(const std::string& sSubjectHisId);

    //=========================================================================================================
    /**
     * Sets the FreeSurfer subject written into the source spaces of forward and inverse solutions and source space
     * files (FIFF_SUBJ_HIS_ID in FIFFB_MNE_SOURCE_SPACE), which names the subject's folder of the FreeSurfer
     * subjects directory: a source estimate made with the file is morphed with the anatomy of that folder.
     *
     * @param[in] subject   The subject written; empty (the default) keeps the subject of the file, as MNE-Python.
     *
     * @since 3.0.0
     */
    void setSourceSpaceSubject(const std::string& subject);

    //=========================================================================================================
    /**
     * Sets the names that replace the names of other files the input refers to (FIFF_REF_FILE_NAME), e.g. the
     * parts of a split recording that are anonymized with it, so the anonymized parts refer to each other.
     *
     * @param[in] names     The file name in the input (without folder) and the name written for it.
     *
     * @since 3.0.0
     */
    void setReferencedFileNames(std::map<std::string, std::string> names);

    //=========================================================================================================
    /**
     * Sets the state of the FiffAnonymizer object's desired verbose mode. If set to TRUE, different messages will be
     * printed on screen during the anonymizing process. If set to false only a single line confirmation message will be
     * printed on each execution.
     *
     * @param[in] bFlag    Bool argument whether to use the verbose mode.
     */
    void setVerboseMode(bool bFlag);

    //=========================================================================================================
    /**
     * Keeps the information about the MNE tools that wrote the file: their working directory and command line and
     * the files a forward or inverse solution was computed from, whose paths may name people.
     *
     * @param[in] keep  Whether to keep it; false (replace it) by default.
     *
     * @since 3.0.0
     */
    void setKeepMNEEnvironment(bool keep);

    //=========================================================================================================
    /**
     * Returns the input file which will be anonymized. .
     *
     * @return The absolute UTF-8 path of the input file.
     */
    std::string getFileNameIn() const;

    //=========================================================================================================
    /**
     * Returns the output file where anonymized data will be saved.
     *
     * @return The absolute UTF-8 path of the output file.
     */
    std::string getFileNameOut() const;

    //=========================================================================================================
    /**
     * Retrieves the state of the FiffAnonyzer object's desired verbose mode.
     *
     * @param[in, out] Bool value with the actual verbose mode.
     *
     */
    bool getVerboseMode() const;

    /** @return Whether the hospital ID is kept. @since 3.0.0 */
    bool getKeepHisId() const;

    /** @return Whether the sex is kept. @since 3.0.0 */
    bool getKeepSex() const;

    /** @return Whether the handedness is kept. @since 3.0.0 */
    bool getKeepHand() const;

    //=========================================================================================================
    /**
     * Retrieve the day the measurement date is moved to, at 00:00:00 UTC.
     */
    std::chrono::year_month_day getMeasurementDate() const;

    //=========================================================================================================
    /**
     * Get the number of days every date is shifted back.
     */
    int getMeasurementDayOffset() const;

    //=========================================================================================================
    /**
     * Get whether every date is shifted back by days.
     */
    bool getUseMeasurementDayOffset() const;

    //=========================================================================================================
    /**
     * Get value of Subjects's His Id text.
     */
    std::string getSubjectHisID() const;

    /** @return The FreeSurfer subject written into source spaces; empty if it is kept. @since 3.0.0 */
    std::string getSourceSpaceSubject() const;

    //=========================================================================================================
    /**
     * Check if the input file to be anonymized has already been set up.
     */
    bool isFileInSet() const;

    //=========================================================================================================
    /**
     * Check if the output file where to save the anonymized input filee has already been defined.
     */
    bool isFileOutSet() const;

    /** @return Whether the MNE environment is kept. @since 3.0.0 */
    bool getKeepMNEEnvironment() const;

private:
    //=========================================================================================================
    /**
     * Updates a stack (m_blockTypeList) with the type of block the input stream is in.
     * While reading an input file as a data stream, we will read tag by tag. Each tag can be inside a specific
     * block, as defined in Fiff file standard docs. FIFF_COMMENT tag (#206) will need to be censored/anonymized
     * only if it is contained inside a block of type "measurement info". Thus, we need to keep track of which
     * are we in, while reading. We do this by checking the first element in this stack (see censorTag() in case
     * FIFF_COMMENT.
     * This is a refactoring method, designed to make anonymizeFile() more readable.
     */
    void updateBlockTypeList();

    //=========================================================================================================
    /**
     * Acquisition sw stamps in the fiff file the version of the fiff standard used to code the fiff file. This
     * anonymizer class has been developed according to a specific fiff version of this standard. If in the future,
     * this standard were to change, it should be noted through this method.
     */
    bool checkValidFiffFormatVersion();

    //=========================================================================================================
    /**
     * For a specific input tag, check if that tag belongs to a set of tags where relevant information should be
     * censored/anonymized. If so, perform such anonymization while copying the new tag into an output Tag.
     * This is the core method of the class where the actual anonymization takes place.
     *
     * @return Whether the tag holds a field of the report (FiffAnonymizerCallbacks::censoredTag).
     */
    bool censorTag();

    //=========================================================================================================
    /**
     * Censors the tag like censorTag() and reports it to FiffAnonymizerCallbacks::censoredTag before and after.
     */
    void censorAndReportTag();

    //=========================================================================================================
    /**
     * Sets the time span every date is shifted back with from the outline of the input.
     *
     * @param[in] outline   The outline of the input.
     *
     * @return Whether the dates can be shifted: the measurement date stays a FIFF date.
     */
    bool prepareDates(const FiffOutline& outline);

    //=========================================================================================================
    /**
     * Shifts a date back by the time span of the anonymization, as MNE-Python's anonymize_info shifts the dates of
     * the file and measurement IDs: a placeholder (0 s, 2147483647 us) stays, without a measurement date every date
     * becomes the placeholder.
     *
     * @param[in] secs      Seconds since the epoch.
     * @param[in] usecs     Microseconds.
     *
     * @return The date written, seconds and microseconds.
     */
    std::pair<std::int32_t, std::int32_t> shiftedDate(std::int64_t secs, std::int64_t usecs) const;

    //=========================================================================================================
    /**
     * @brief print string to console if the object is set to Verbose Mode on.
     *
     * @param[in] str String to print.
     *
     */
    void printIfVerbose(const std::string& str) const;

    //=========================================================================================================
    /**
     * @return The current tag's text up to its first NUL, as UTF-8 with invalid bytes replaced by U+FFFD.
     */
    std::string tagText() const;

    //=========================================================================================================
    /**
     * Replaces the current tag's payload with @p text.
     *
     * @param[in] text   The new UTF-8 text.
     */
    void setTagText(const std::string& text);

    //=========================================================================================================
    /**
     * Replaces the current tag's text by @p text, with a verbose message naming @p field.
     *
     * @param[in] field  What the tag holds.
     * @param[in] text   The new UTF-8 text.
     */
    void replaceText(const char* field, const std::string& text);

    //=========================================================================================================
    /**
     * Leaves the current tag out of the output, with a verbose message naming @p field.
     *
     * @param[in] field  What the tag holds.
     */
    void dropTag(const char* field);

    //=========================================================================================================
    /**
     * Configure and setup the in and out stream (Fiffstreams) to read from and write to.
     */
    int openInOutStreams();

    //=========================================================================================================
    /**
     * Closes the streams (Fiffstream) for the input and output files.
     */
    int closeInOutStreams();

    //=========================================================================================================
    /**
     * The first 2-4 tags have to be a specific set, although not all are mandatory. First tag must be a FiffID tag,
     * second must be a Tag Directory pointer tag. 3 and 4 are optional and must be a Free List pointer and a
     * parent file FiffID tag. This method goes through tags #1 and #2 and verifies that they follow the fiff
     * format.
     *
     */
    void processHeaderTags();

    //=========================================================================================================
    /**
     * Will read a tag and update the block type list and stores it in m_pTag.
     */
    void readTag();

    //=========================================================================================================
    /**
     * Will overwrite the 'next' field in the tag stored in m_pTag. It will store the output tag in the tag
     * directory and will finally write the tag into the output file stream.
     */
    void writeTag();

    //=========================================================================================================
    /**
     * @return Whether the current tag is in a block of @p type, at any depth.
     */
    bool inBlock(std::int32_t type) const;

    //=========================================================================================================

    std::unique_ptr<mne::FIFFStream> m_pInStream;  /**< Pointer to FIFFStream object for reading.*/
    std::unique_ptr<mne::FIFFStream> m_pOutStream; /**< Pointer to FIFFStream object for writing the result.*/
    std::optional<mne::FIFFTag> m_pTag;            /**< Pointer to FIFFTag used for reading and writing each tag.*/

    std::vector<std::int32_t> m_blockTypeList; /**< Stack storing info related to the blocks of tags in the file.*/

    FiffAnonymizerCallbacks m_callbacks; /**< Functions called while reading the input file. */

    std::filesystem::path m_fFileIn;  /**< Input file.*/
    std::filesystem::path m_fFileOut; /**< Output file.*/

    bool m_bFileInSet;  /**< Input file set.*/
    bool m_bFileOutSet; /**< Output file set.*/

    std::unique_ptr<mne::ByteStream> m_inBytes;  /**< Input stream instead of the input file; nullptr for the file. */
    std::unique_ptr<mne::ByteStream> m_outBytes; /**< Output stream instead of the output file; nullptr for the file. */
    std::string m_sInName;                       /**< Name of the input stream. */
    std::string m_sOutName;                      /**< Name of the output stream. */
    bool m_bReadFailed = false;                  /**< A tag of the input could not be read. */
    bool m_bDropTag = false;                     /**< The tag just read is not written, e.g. the UTC offset. */
    bool m_bMriFound = false;                    /**< The input holds MRI data; it is warned about once. */

    bool m_bVerboseMode;                /**< Verbosity mode enabler.*/
    bool m_bKeepHisId = false;          /**< Keep the subject's hospital ID. */
    bool m_bKeepSex = false;            /**< Keep the subject's sex. */
    bool m_bKeepHand = false;           /**< Keep the subject's handedness. */
    bool m_bKeepMNEEnvironment = false; /**< Keep the information about the MNE tools that wrote the file. */
    const double m_dMaxValidFiffVerion; /**< Maximum version of the Fiff file standard compatible with this application.*/

    std::string m_sDefaultString; /**< String to be used as substitution of other strings in a fiff file. */

    std::chrono::year_month_day m_dMeasurementDate; /**< The day the measurement date moves to, at 00:00:00 UTC.*/
    int m_iMeasurementDateOffset;                   /**< Number of days every date is shifted back.*/
    bool m_bUseMeasurementDateOffset;               /**< Shift by days instead of moving the measurement date.*/

    bool m_bHasMeasurementDate = false; /**< The input has a measurement date: dates are shifted, else replaced by the placeholder. */
    std::int64_t m_iShiftUsecs = 0;     /**< The time span every date is shifted back, in microseconds. */

    std::string m_sSubjectHisId;                              /**< Subject's HIS ID substitutor.*/
    std::string m_sSourceSpaceSubject;                        /**< FreeSurfer subject of source spaces; empty to keep it. */
    std::map<std::string, std::string> m_referencedFileNames; /**< Names of referenced files and the names written for them. */
};

} // namespace MNEANONYMIZE

#endif // MNEANONYMIZE_FIFFANONYMIZER_H
