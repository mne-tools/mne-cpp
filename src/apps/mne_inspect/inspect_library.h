//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_library.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The library of MNE Inspect (D62, T27.2): a folder or BIDS dataset as a list of its recordings and files
 *           with their metadata, search and filters, and the flags, ratings and notes kept in a sidecar file of the
 *           dataset's root (.mne_inspect.json) - the only file MNE Inspect writes.
 */

#ifndef MNE_INSPECT_LIBRARY_H
#define MNE_INSPECT_LIBRARY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <analyze_file_kind.h>

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

struct BIDSRecording;

//=============================================================================================================
/**
 * @brief The metadata of a recording as the library lists it, each value with where it came from.
 *
 * @since 3.0.0
 */
struct InspectRecordingInfo
{
    std::optional<double> sfreq{};                            /**< Sampling frequency, Hz. */
    std::optional<double> line_freq{};                        /**< Power line frequency, Hz. */
    std::optional<double> duration{};                         /**< Duration, s: (samples - 1) / sfreq, as raw.times[-1]. */
    std::map<std::string, int, std::less<>> channel_types{};  /**< Channels by MNE-Python's type, e.g. {"grad": 204, "mag": 102}. */
    std::vector<std::string> bads{};                          /**< Bad channels. */
    std::optional<int> events{};                              /**< Events: rows of events.tsv, else the markers of a BrainVision file; unset if unknown. */
    std::optional<bool> digitized{};                          /**< Whether digitized points (head shape, electrodes) are present. */
    std::string acq_time{};                                   /**< Acquisition time, ISO 8601 UTC; empty if unknown. */
    std::map<std::string, std::string, std::less<>> source{}; /**< Where each value came from: "sidecar" or "header". */

    /** @return The number of channels. @since 3.0.0 */
    [[nodiscard]] int channel_count() const;

    /** @return The metadata as JSON, unknown values null. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief A file of the library: a recording of a BIDS dataset, or a file of a folder MNE reads.
 *
 * @since 3.0.0
 */
struct InspectLibraryItem
{
    std::string id{};                                /**< Its path below the root with '/', e.g. "sub-01/meg/sub-01_task-rest_meg.fif". */
    std::filesystem::path path{};                    /**< The file. */
    AnalyzeFileKind kind = AnalyzeFileKind::Unknown; /**< What it holds. */
    bool bids = false;                               /**< Whether it is a recording of a BIDS dataset. */
    std::string subject{};                           /**< BIDS entities; empty for a file without them. */
    std::string session{};                           /**< Session label. */
    std::string task{};                              /**< Task label. */
    std::string acquisition{};                       /**< Acquisition label. */
    std::string run{};                               /**< Run, as written ("01"). */
    std::string datatype{};                          /**< "meg", "eeg", "ieeg", or the folder of another BIDS file. */
    std::uintmax_t size = 0;                         /**< Bytes. */
    std::int64_t modified = 0;                       /**< Last write time of the file, in the ticks of its clock. */
    InspectRecordingInfo info{};                     /**< Its metadata. */
    std::string error{};                             /**< Why its header could not be read; empty if it could or was not needed. */

    /** @return A short title: "sub-01 · ses-01 · audvis · run 01", or the file name. @since 3.0.0 */
    [[nodiscard]] std::string title() const;

    /** @return The item as JSON: id, file, kind, entities, size and its metadata. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief A flag of the library: picked or rejected.
 *
 * @since 3.0.0
 */
enum class InspectFlag
{
    None,  /**< Not flagged. */
    Pick,  /**< Picked: a recording to keep or to look at further. */
    Reject /**< Rejected: a recording to leave out. */
};

/** @param[in] flag A flag. @return "none", "pick" or "reject". @since 3.0.0 */
std::string_view inspect_flag_name(InspectFlag flag) noexcept;

/** @param[in] name "none", "pick" or "reject". @return The flag, or nothing for another name. @since 3.0.0 */
std::optional<InspectFlag> inspect_flag_from_name(std::string_view name) noexcept;

//=============================================================================================================
/**
 * @brief What a person noted about a file: a flag, 0 to 5 stars and a note.
 *
 * @since 3.0.0
 */
struct InspectAnnotation
{
    InspectFlag flag = InspectFlag::None; /**< The flag. */
    int rating = 0;                       /**< Stars, 0 to 5. */
    std::string note{};                   /**< A note. */
    std::string changed{};                /**< When it was last changed, ISO 8601 UTC. */

    /** @return Whether it says nothing (no flag, no stars, no note). @since 3.0.0 */
    [[nodiscard]] bool empty() const;

    /** @return {"flag", "rating", "note", "changed"}. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief The flags, ratings and notes of a library, kept in the sidecar file .mne_inspect.json of its root.
 *
 * The file is the only one MNE Inspect writes; the dataset's own files are never changed. Its format:
 *
 * @code
 * {"schema": "mne-cpp.inspect-library/1",
 *  "items": {"sub-01/ses-01/meg/sub-01_ses-01_task-audvis_run-01_meg.fif":
 *              {"flag": "pick", "rating": 4, "note": "clean", "changed": "2026-12-13T07:30:00Z"}}}
 * @endcode
 *
 * Items are the paths below the root with '/'; an item with no flag, no stars and no note is left out. Unknown keys
 * are kept when the file is written again.
 *
 * @since 3.0.0
 */
class InspectAnnotations
{
public:
    /** The name of the sidecar file in the root of a library. @since 3.0.0 */
    static constexpr std::string_view kFileName = ".mne_inspect.json";

    /** The schema of the file. @since 3.0.0 */
    static constexpr std::string_view kSchema = "mne-cpp.inspect-library/1";

    //=========================================================================================================
    /**
     * Reads the sidecar of a root.
     *
     * @param[in] root  The root of a library.
     *
     * @return The annotations, none without the file, or an error: Format for a file that is no JSON or of
     *         another schema.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<InspectAnnotations> read(const std::filesystem::path& root);

    //=========================================================================================================
    /**
     * Writes the sidecar of a root, through a file beside it that replaces it, so it is never half written.
     *
     * @param[in] root  The root of a library.
     *
     * @return Nothing, or an Io error.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<void> write(const std::filesystem::path& root) const;

    //=========================================================================================================
    /**
     * @param[in] id    An item.
     *
     * @return Its annotation; an empty one if it has none.
     *
     * @since 3.0.0
     */
    [[nodiscard]] InspectAnnotation of(std::string_view id) const;

    //=========================================================================================================
    /**
     * @param[in] id            An item.
     * @param[in] annotation    Its annotation; an empty one removes it.
     *
     * @since 3.0.0
     */
    void set(const std::string& id, InspectAnnotation annotation);

    /** @return The annotated items. @since 3.0.0 */
    [[nodiscard]] const std::map<std::string, InspectAnnotation, std::less<>>& items() const noexcept
    {
        return m_items;
    }

    /** @return The file's content. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;

private:
    std::map<std::string, InspectAnnotation, std::less<>> m_items;
    JSONObject m_extra;
};

//=============================================================================================================
/**
 * @brief Which items of a library to list: every set criterion must hold.
 *
 * @since 3.0.0
 */
struct InspectLibraryFilter
{
    std::string text{};                /**< Words that must all occur (case-insensitive) in the item's name or metadata. */
    std::string subject{};             /**< The subject, without "sub-". */
    std::string session{};             /**< The session, without "ses-". */
    std::string task{};                /**< The task. */
    std::string datatype{};            /**< The datatype, e.g. "meg". */
    std::string kind{};                /**< The kind of file (analyze_file_kind_name()), e.g. "raw", "evoked". */
    std::optional<bool> has_bads{};    /**< Whether it has bad channels. */
    std::optional<double> sfreq{};     /**< The sampling frequency, Hz, within 0.5 Hz. */
    std::optional<InspectFlag> flag{}; /**< The flag. */
    int min_rating = 0;                /**< At least this many stars. */

    /** @return Whether it lets every item through. @since 3.0.0 */
    [[nodiscard]] bool empty() const;

    //=========================================================================================================
    /**
     * @param[in] item          An item.
     * @param[in] annotation    Its annotation.
     *
     * @return Whether it lists the item.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool matches(const InspectLibraryItem& item, const InspectAnnotation& annotation) const;

    /** @return The set criteria as JSON. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief A folder or BIDS dataset as the library of MNE Inspect: its recordings and files with their metadata,
 * listed and filtered, and annotated in its sidecar.
 *
 * A BIDS dataset (BIDSDataset::is_dataset()) lists its recordings of MEG, EEG and iEEG with the metadata of their
 * sidecars; a value the sidecars do not give is read from the data file's header (read_raw(): FIFF, EDF, BDF,
 * BrainVision), never from its samples. The files MNE reads in derivatives/ and the MRI volumes of anat/ come
 * beside them. Any other folder lists every file MNE reads below it (detect_analyze_file_kind()), raw data with the
 * metadata of its header.
 *
 * @since 3.0.0
 */
class InspectLibrary
{
public:
    /** At most this many files are listed of a folder. @since 3.0.0 */
    static constexpr std::size_t kMaxFiles = 5000;

    //=========================================================================================================
    /**
     * Lists a folder or BIDS dataset.
     *
     * @param[in] root  The folder.
     *
     * @return The library, or an error: NotFound for a folder that does not exist, Format for an unreadable sidecar
     *         of flags.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<InspectLibrary> open(const std::filesystem::path& root);

    /** @return The root. @since 3.0.0 */
    [[nodiscard]] const std::filesystem::path& root() const noexcept
    {
        return m_root;
    }

    /** @return Whether it is a BIDS dataset. @since 3.0.0 */
    [[nodiscard]] bool bids() const noexcept
    {
        return m_bids;
    }

    /** @return Its name: the dataset's Name, else the folder's. @since 3.0.0 */
    [[nodiscard]] const std::string& name() const noexcept
    {
        return m_name;
    }

    /** @return The items, ordered by id. @since 3.0.0 */
    [[nodiscard]] const std::vector<InspectLibraryItem>& items() const noexcept
    {
        return m_items;
    }

    /** @param[in] id An item's id. @return The item; nullptr if there is none. @since 3.0.0 */
    [[nodiscard]] const InspectLibraryItem* find(std::string_view id) const;

    /** @return The flags, ratings and notes. @since 3.0.0 */
    [[nodiscard]] const InspectAnnotations& annotations() const noexcept
    {
        return m_annotations;
    }

    //=========================================================================================================
    /**
     * @param[in] filter    Which items.
     *
     * @return The items it lists, in order.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<const InspectLibraryItem*> list(const InspectLibraryFilter& filter) const;

    //=========================================================================================================
    /**
     * @return The values the items take, for the filters: {"subject": [...], "session": [...], "task": [...],
     *         "datatype": [...], "kind": [...], "sfreq": [...]}, each sorted.
     *
     * @since 3.0.0
     */
    [[nodiscard]] JSONObject facets() const;

    //=========================================================================================================
    /**
     * Changes the annotation of an item and writes the sidecar.
     *
     * @param[in] id            The item.
     * @param[in] annotation    Its new annotation.
     *
     * @return Nothing, or an error: NotFound for an unknown item, Io if the sidecar cannot be written (the
     *         annotation is then not changed).
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<void> annotate(std::string_view id, InspectAnnotation annotation);

private:
    std::filesystem::path m_root;
    std::string m_name;
    bool m_bids = false;
    std::vector<InspectLibraryItem> m_items;
    InspectAnnotations m_annotations;
};

//=============================================================================================================
/**
 * Fills the metadata of a raw recording from its header, for the values @p info does not have yet.
 *
 * @param[in] path      The data file (FIFF, EDF, BDF, BrainVision).
 * @param[in, out] info The metadata; values it has stay.
 *
 * @return Nothing, or why the header could not be read.
 *
 * @since 3.0.0
 */
[[nodiscard]] Expected<void> inspect_read_header(const std::filesystem::path& path, InspectRecordingInfo& info);

//=============================================================================================================
/**
 * @param[in] recording     A recording of a BIDS dataset.
 *
 * @return Its metadata from its sidecars, each value marked "sidecar".
 *
 * @since 3.0.0
 */
[[nodiscard]] InspectRecordingInfo inspect_info_of(const BIDSRecording& recording);

//=============================================================================================================
/**
 * Compares two items, for the compare view: one row per field of the metadata with both values and whether they
 * differ, and the channels bad in one but not in the other.
 *
 * @param[in] a     One item.
 * @param[in] b     The other.
 *
 * @return {"a", "b", "rows": [{"field", "label", "a", "b", "differs"}], "differences", "bads_only_a", "bads_only_b"}.
 *
 * @since 3.0.0
 */
[[nodiscard]] JSONObject inspect_compare(const InspectLibraryItem& a, const InspectLibraryItem& b);

} // namespace mne

#endif // MNE_INSPECT_LIBRARY_H
