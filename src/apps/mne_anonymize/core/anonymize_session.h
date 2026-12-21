//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     anonymize_session.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnonymizeSession: the files MNE Anonymize has open, what it will write for each (the fields before and
 *           after), its options, where it writes and its log; anonymize_stream() anonymizes one FIFF stream.
 */

#ifndef MNE_ANONYMIZE_SESSION_H
#define MNE_ANONYMIZE_SESSION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "anonymize_fields.h"
#include "anonymize_file_access.h"
#include "anonymize_options.h"

#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief One message of MNE Anonymize's log.
 *
 * @since 3.0.0
 */
struct AnonymizeLogEntry
{
    std::string severity; /**< "info", "warning" or "error". */
    std::string text;     /**< The message. */
    std::string file;     /**< The file it concerns; empty for none. */

    /** @return The entry as JSON. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief What one anonymization of a FIFF stream read and wrote.
 *
 * @since 3.0.0
 */
struct AnonymizeReport
{
    bool ok = false;                    /**< Whether the whole input was read and written. */
    std::vector<AnonymizeField> fields; /**< The personal information found, before and after. */
    bool mri = false;                   /**< The input holds MRI data, which is not anonymized. */
    double fiff_version = 0.0;          /**< The FIFF version of the file ID. */
    std::uint64_t bytes = 0;            /**< Bytes written. */
    std::string sha256;                 /**< SHA-256 of the bytes written, hexadecimal. */
    std::vector<AnonymizeLogEntry> log; /**< Warnings and errors of the run (and every change with verbose). */

    /** @return The fields with a value that changes. */
    [[nodiscard]] int changed() const;

    /** @return The report as JSON. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * Anonymizes one FIFF stream with FiffAnonymizer, as mne_anonymize does: every tag is copied, those with personal
 * information censored, the tag list made linear.
 *
 * @param[in] in        The FIFF bytes.
 * @param[in] out       Where the anonymized FIFF is written; nullptr to only see what would be written.
 * @param[in] options   The options.
 * @param[in] name      The name of the input in messages.
 * @param[in] output    The name of the output in messages; empty for @p name with " (anonymized)".
 * @param[in] references    The names the other files the input refers to are written with (the parts of a split
 *                          recording), by their names in the input; a reference not in it is copied with a warning.
 *
 * @return What was read and written.
 *
 * @since 3.0.0
 */
AnonymizeReport anonymize_stream(std::unique_ptr<ByteStream> in, std::unique_ptr<ByteStream> out, const AnonymizeOptions& options, const std::string& name,
                                 const std::string& output = {}, const std::map<std::string, std::string>& references = {});

//=============================================================================================================
/**
 * @param[in] access    Where the files are read.
 * @param[in] file      A FIFF file, as access knows it.
 *
 * @return The parts of the split recording @p file is a part of, first to last, found by their references to the
 *         previous and next part (FIFFB_REF) in the folder of @p file; @p file alone if it is no split recording.
 *
 * @since 3.0.0
 */
std::vector<std::string> anonymize_split_parts(AnonymizeFileAccess& access, const std::string& file);

//=============================================================================================================
/**
 * @param[in] first     The file the first part of a split recording is written to.
 * @param[in] part      The number of a later part, from 1.
 *
 * @return The file that part is written to, named as MNE-Python names the parts it writes (split_naming
 *         "neuromag"): s_raw.fif, s_raw-1.fif, s_raw-2.fif.
 *
 * @since 3.0.0
 */
std::string anonymize_split_part_name(const std::string& first, int part);

//=============================================================================================================
/**
 * @param[in] file      An input file.
 * @param[in] suffix    Added to its name, e.g. "_anonymized".
 *
 * @return The output file of mne_anonymize without --out: the name up to its first dot, the suffix, then the rest
 *         of the name (sample_audvis_raw.fif -> sample_audvis_raw_anonymized.fif), in the same folder.
 *
 * @since 3.0.0
 */
std::string anonymize_output_name(const std::string& file, const std::string& suffix);

//=============================================================================================================
/**
 * @brief Where MNE Anonymize writes the anonymized files.
 *
 * @since 3.0.0
 */
struct AnonymizeOutput
{
    /** Where each file goes. */
    enum class Mode
    {
        Suffix,   /**< Next to the input, its name with the suffix. */
        Folder,   /**< Into the folder, its name with the suffix. */
        Overwrite /**< Over the input; asks for confirmation in the window and needs overwrite=true otherwise. */
    };

    Mode mode = Mode::Suffix;          /**< Where each file goes. */
    std::string suffix{"_anonymized"}; /**< Added to the names; may be empty in a folder. */
    std::string folder{};              /**< The folder of Mode::Folder. */

    /** @return The output as JSON: {"mode", "suffix", "folder"}. */
    [[nodiscard]] JSONObject to_json() const;

    //=========================================================================================================
    /**
     * Sets what @p params has.
     *
     * @param[in] params    Properties of schema().
     *
     * @return Nothing, or what is wrong.
     */
    std::expected<void, std::string> apply(const JSONObject& params);

    /** @return The JSON Schema of its properties, without defaults. */
    [[nodiscard]] static JSONObject schema();

    /** @return The name of a mode: "suffix", "folder" or "overwrite". */
    [[nodiscard]] static std::string mode_name(Mode mode);

    bool operator==(const AnonymizeOutput& other) const = default;
};

//=============================================================================================================
/**
 * @brief One anonymized file.
 *
 * @since 3.0.0
 */
struct AnonymizeWritten
{
    std::string file;       /**< The input. */
    std::string output;     /**< The file written. */
    AnonymizeReport report; /**< What was read and written. */

    /** @return {"file", "output", "bytes", "sha256", "changed", "mri", "log"}. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief The state of MNE Anonymize that the window, the anonymize.* commands, mne_anonymize and agents share: the
 * opened files with the preview of each (the fields before and after with the current options), the options, the
 * output and the log. Files are read and written through an AnonymizeFileAccess, so a browser keeps them local.
 *
 * @since 3.0.0
 */
class AnonymizeSession
{
public:
    /** What changed. */
    enum class Change
    {
        Files,     /**< Files opened or closed, or a preview renewed. */
        Selection, /**< Another file is shown. */
        Options,   /**< The options. */
        Output,    /**< Where files are written. */
        Written,   /**< Files were written. */
        Log        /**< The log. */
    };

    /** An opened file. */
    struct File
    {
        std::string id;          /**< "1", "2", ... in the order opened. */
        std::string path;        /**< The file, canonical. */
        std::string name;        /**< Its name without folder. */
        std::uint64_t bytes = 0; /**< Its size. */
        AnonymizeReport preview; /**< What anonymizing it with the current options writes. */
        std::string target;      /**< The file it is written to with the current output (since 3.0.0). */
        std::string output;      /**< The file it was written to; empty until written. */
        AnonymizeReport written; /**< What was written. */

        /** @return "open", "ready", "written" or "failed". */
        [[nodiscard]] std::string state() const;

        /** @return The file as JSON, without the fields. */
        [[nodiscard]] JSONObject to_json() const;
    };

    using Listener = std::function<void(Change change)>; /**< Called after a change. */

    /** @param[in] access   Where files are read and written. */
    explicit AnonymizeSession(std::shared_ptr<AnonymizeFileAccess> access = native_file_access());

    AnonymizeSession(const AnonymizeSession&) = delete;
    AnonymizeSession& operator=(const AnonymizeSession&) = delete;

    /** @return Where files are read and written. */
    [[nodiscard]] AnonymizeFileAccess& access()
    {
        return *m_access;
    }

    //=========================================================================================================
    /**
     * Opens files and previews them: a file already open stays.
     *
     * @param[in] files     The files.
     *
     * @return The ids of the files, or an error naming a file that is missing or no FIFF file (none is opened then).
     */
    std::expected<std::vector<std::string>, CommandError> open(const std::vector<std::string>& files);

    /** @param[in] id A file; empty for all. @return Whether any file was closed. */
    bool close(std::string_view id);

    /** @param[in] id A file. @return Whether it is open; it is shown then. */
    bool select(std::string_view id);

    /** @return The opened files, in the order opened. */
    [[nodiscard]] const std::vector<File>& files() const
    {
        return m_files;
    }

    /** @param[in] id A file's id or path. @return The file, or nullptr. */
    [[nodiscard]] const File* file(std::string_view id) const;

    /** @return The file shown; empty if none is open. */
    [[nodiscard]] const std::string& selected() const
    {
        return m_selected;
    }

    /** @return The options. */
    [[nodiscard]] const AnonymizeOptions& options() const
    {
        return m_options;
    }

    /** @param[in] options  The options; the previews follow them. */
    void set_options(const AnonymizeOptions& options);

    /** @return Where files are written. */
    [[nodiscard]] const AnonymizeOutput& output() const
    {
        return m_output;
    }

    /** @param[in] output   Where files are written. */
    void set_output(const AnonymizeOutput& output);

    /**
     * @param[in] file  An input file.
     *
     * @return The file it is written to with the current output; a later part of a split recording is named after
     *         the file its first part is written to (anonymize_split_part_name()).
     */
    [[nodiscard]] std::string output_of(const std::string& file) const;

    //=========================================================================================================
    /**
     * Anonymizes a file - opened or not - into another file, or over itself. A part of a split recording is
     * anonymized with every other part of it: the first part goes to the output, the others are named after it
     * (anonymize_split_part_name()), and each refers to the others by their new names, so the anonymized parts are
     * read as one recording without the originals.
     *
     * @param[in] file          The input.
     * @param[in] output        The file written; empty for output_of(file). Of a split recording, the file of its first part.
     * @param[in] options       The options.
     * @param[in] overwrite     Whether the output may be the input itself; it is replaced once the whole file is written.
     *
     * @return What was written, one per part, or an error (invalid_params for a missing input, options that are
     *         wrong, an output over an input without @p overwrite, or an output given for a later part of a split
     *         recording; failed if a file could not be read or written).
     */
    std::expected<std::vector<AnonymizeWritten>, CommandError> write(const std::string& file, const std::string& output, const AnonymizeOptions& options, bool overwrite);

    /** @return The log, oldest first. */
    [[nodiscard]] const std::vector<AnonymizeLogEntry>& log() const
    {
        return m_log;
    }

    /** @param[in] entry    A message for the log. */
    void add_log(AnonymizeLogEntry entry);

    /** Empties the log. */
    void clear_log();

    /** @param[in] listener Called after each change. @return A handle for remove_listener(). */
    int add_listener(Listener listener);

    /** @param[in] handle   What add_listener() returned. */
    void remove_listener(int handle);

    /** @return The files, options and output as JSON, the "anonymize" section of a session document. */
    [[nodiscard]] JSONObject to_json() const;

    //=========================================================================================================
    /**
     * Replaces the state by a section written by to_json(): opens its files, sets its options and output.
     *
     * @param[in] section   The section.
     *
     * @return The files that could not be opened.
     */
    std::vector<std::string> from_json(const JSONObject& section);

private:
    /** The parts of a split recording, the files they are written to and the names they refer to each other by. */
    struct Plan
    {
        std::vector<std::string> inputs;
        std::vector<std::string> outputs;
        std::map<std::string, std::string> names;
    };

    std::expected<Plan, CommandError> plan(const std::string& input, const std::string& output) const;
    std::string own_output(const std::string& file) const;
    std::expected<AnonymizeWritten, CommandError> write_part(const std::string& input, const std::string& target, const AnonymizeOptions& options,
                                                             const std::map<std::string, std::string>& names);
    void notify(Change change);
    void preview(File& file);

    std::shared_ptr<AnonymizeFileAccess> m_access;
    std::vector<File> m_files;
    std::string m_selected;
    AnonymizeOptions m_options;
    AnonymizeOutput m_output;
    std::vector<AnonymizeLogEntry> m_log;
    std::vector<std::pair<int, Listener>> m_listeners;
    int m_nextListener = 1;
    int m_nextFile = 1;
};

} // namespace mne

#endif // MNE_ANONYMIZE_SESSION_H
