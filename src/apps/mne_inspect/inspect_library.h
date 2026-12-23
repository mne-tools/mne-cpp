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
 *           with their metadata, search and filters, and the flags, ratings and notes kept in the user's settings for
 *           the dataset's root - the only file MNE Inspect writes; the dataset is never written.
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
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

struct BIDSRecording;

/** The browser viewer has only the files chosen for this page, no desktop processes or library annotations. @since 3.0.0 */
#if defined(WASMBUILD)
inline constexpr bool kInspectBrowser = true;
#else
inline constexpr bool kInspectBrowser = false;
#endif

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
    std::vector<std::pair<std::string, std::string>> facts{}; /**< What the file's kind tells beside, as the File contents tile shows it: conditions and their averages, epochs, sources, ... @since 3.0.0 */

    /** @return The number of channels. @since 3.0.0 */
    [[nodiscard]] int channel_count() const;

    /** @return The metadata as JSON, unknown values null. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;

    /** @param[in] json What to_json() wrote. @return The metadata. @since 3.0.0 */
    [[nodiscard]] static InspectRecordingInfo from_json(const JSONObject& json);

    /** @param[in] label A label of facts. @return Its value; empty if there is none of that label. @since 3.0.0 */
    [[nodiscard]] std::string fact(std::string_view label) const;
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
    bool read = false;                               /**< Whether its metadata was read (from the sidecars or the file); false until the library's scan reaches it. @since 3.0.0 */

    /** @return The folder it lies in below the root, with '/'; empty in the root. @since 3.0.0 */
    [[nodiscard]] std::string folder() const;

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
 * @brief The flags, ratings and notes of a library, kept in the user's settings: a file of the library's root in
 * user_settings_dir()/mne_inspect/libraries (file_of()).
 *
 * The file is the only one MNE Inspect writes; nothing is written into the dataset, which may be shared or read-only.
 * Its format:
 *
 * @code
 * {"schema": "mne-cpp.inspect-library/1", "root": "/data/ds000248",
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
    /** The schema of the file. @since 3.0.0 */
    static constexpr std::string_view kSchema = "mne-cpp.inspect-library/1";

    //=========================================================================================================
    /**
     * @param[in] root  The root of a library.
     *
     * @return The file of its annotations: user_settings_dir()/mne_inspect/libraries/\<inspect_key_of(root)\>.json.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::filesystem::path file_of(const std::filesystem::path& root);

    //=========================================================================================================
    /**
     * Reads the annotations of a root.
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
     * Writes the annotations of a root to file_of(), through a file beside it that replaces it, so it is never half
     * written.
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

    /** @param[in] root The root of the library. @return The file's content. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json(const std::filesystem::path& root = {}) const;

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
 * listed and filtered, and annotated in the user's settings.
 *
 * A BIDS dataset (BIDSDataset::is_dataset()) lists its recordings of MEG, EEG and iEEG with the metadata of their
 * sidecars; a value the sidecars do not give is read from the data file's header (read_raw(): FIFF, EDF, BDF,
 * BrainVision), never from its samples. The files MNE reads in derivatives/ and the MRI volumes of anat/ come
 * beside them. Any other folder lists every file MNE reads below it (detect_analyze_file_kind()), each with the
 * metadata of its kind (inspect_read_metadata()).
 *
 * Listing (list()) only walks the folder and finds the kinds; the metadata of the files are read afterwards
 * (inspect_read_metadata(), update()) - by MNE Inspect as a job of its own, with progress, while the library is shown -
 * and kept in a cache of the user (header_cache_of()), so that a library opens again at once.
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
     * Lists a folder or BIDS dataset: its files with their kinds, the metadata of the BIDS sidecars and those of the
     * cache of headers (header_cache_of()) for files that did not change since; the other files are not read yet
     * (InspectLibraryItem::read).
     *
     * @param[in] root          The folder.
     * @param[in] cancelled     Asked between files; true ends the listing with the error Cancelled.
     *
     * @return The library, or an error: NotFound for a folder that does not exist, Format for an unreadable file of
     *         annotations.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<InspectLibrary> list(const std::filesystem::path& root, const std::function<bool()>& cancelled = {});

    //=========================================================================================================
    /**
     * Lists a folder or BIDS dataset and reads the metadata of every file (list(), inspect_read_metadata()), at once.
     *
     * @param[in] root  The folder.
     *
     * @return The library, or the error of list().
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<InspectLibrary> open(const std::filesystem::path& root);

    //=========================================================================================================
    /**
     * @param[in] root  The root of a library.
     *
     * @return The cache of its headers: user_cache_dir()/mne_inspect/headers/\<inspect_key_of(root)\>.json.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::filesystem::path header_cache_of(const std::filesystem::path& root);

    //=========================================================================================================
    /**
     * Adds the metadata of files to the cache of headers of a root, each with its size and last write time.
     *
     * @param[in] root  The root of a library.
     * @param[in] items Files whose metadata were read.
     *
     * @return Nothing, or an Io error.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<void> cache_headers(const std::filesystem::path& root, const std::vector<InspectLibraryItem>& items);

    /** @return Copies of the files whose metadata are not read yet. @since 3.0.0 */
    [[nodiscard]] std::vector<InspectLibraryItem> unread() const;

    //=========================================================================================================
    /**
     * Takes the metadata of a file that were read.
     *
     * @param[in] read  The file with its metadata, as inspect_read_metadata() left it.
     *
     * @return Whether the library has the file (the same id, size and last write time).
     *
     * @since 3.0.0
     */
    bool update(const InspectLibraryItem& read);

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
     * Changes the annotation of an item and writes the annotations (InspectAnnotations::write()).
     *
     * @param[in] id            The item.
     * @param[in] annotation    Its new annotation.
     *
     * @return Nothing, or an error: NotFound for an unknown item or a file that is gone, Io if the annotations
     *         cannot be written (the annotation is then not changed).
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
 * @param[in] root  The root of a library.
 *
 * @return A name for it in the user's settings and caches: the first 8 bytes of the SHA-256 of its absolute path, in
 *         hex.
 *
 * @since 3.0.0
 */
[[nodiscard]] std::string inspect_key_of(const std::filesystem::path& root);

//=============================================================================================================
/**
 * Reads the metadata of a file as its kind holds them, for the values the file does not have yet, and marks it
 * read: the header of raw data (inspect_read_header()), else what the File contents tile reads (read_analyze_file()) -
 * the measurement info of evoked responses and epochs (sampling rate, channels by type, bad channels, power line
 * frequency, digitization, acquisition time), the bad channels of a covariance, the number of events, and the
 * facts of the kind (conditions and their averages, epochs, sources, ...). An epoched EEGLAB file becomes epochs.
 *
 * @param[in, out] item The file; its kind, metadata, error and read flag are set.
 *
 * @return Nothing, or why the file could not be read (also kept in item.error).
 *
 * @since 3.0.0
 */
Expected<void> inspect_read_metadata(InspectLibraryItem& item);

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
 * differ - the facts of their kinds too (conditions, averages, epochs, sources, ...) - and the channels bad in one
 * but not in the other.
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
