//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan2x_reference.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Loads the reference outputs of the MNE Scan 2.x processing plugins and compares results with them.
 *
 * The 2.x plugins (averaging, covariance, hpi, noisereduction, rtfwd, rtclustmne, neuronalconnectivity,
 * writetofile) were run once on a FIFF replay before they were removed; their outputs live in
 * src/tests/test_scan2x_references/data (see the README there). Every plugin has a directory with a manifest.json:
 *
 * | Key          | Content                                                                                         |
 * |--------------|-------------------------------------------------------------------------------------------------|
 * | format       | Layout version, 1.                                                                              |
 * | plugin       | Directory name, e.g. "averaging".                                                               |
 * | plugin_class | The 2.x class, plugin_name its getName().                                                       |
 * | engine_node  | The 3.0 engine node that replaces it (D39).                                                     |
 * | kernel       | The library code the plugin called.                                                             |
 * | input        | measurement, connector, file (relative to resources/data), first_sample, last_sample, block_size.|
 * | output       | measurement and connector.                                                                      |
 * | captures     | Runs, each with id, settings, attributes (the plugin's getAttributes()) and results.           |
 * | arrays       | name -> file, rows, cols, tolerance: little-endian float64, column-major (Eigen's order).     |
 * | files        | name -> file, kind ("evoked", "covariance" or "raw"), tolerance: FIFF files.                    |
 * | tolerances   | name -> abs, rel, scale ("all" or "row"), compared, reason.                                     |
 * | notes        | What looks like a 2.x defect, what is not reachable, what is not deterministic.                 |
 * | reproduce    | What a replacement must reproduce exactly and what may differ.                                  |
 *
 * A result matches a reference when every |actual - expected| <= abs + rel * max |expected|, the maximum taken over
 * the whole reference (scale "all") or over the element's row (scale "row", for rows of channels of different units);
 * a tolerance with compared = false only checks the shape (outputs that were not deterministic in 2.x).
 *
 * @code
 * std::string error;
 * const auto reference = scan2x::ScanPluginReference::load(scan2x::reference_root() / "covariance", error);
 * QVERIFY2(reference, error.c_str());
 * const auto expected = reference->array("default/diagonal_1", error);
 * QVERIFY2(scan2x::matches(actual, *expected, reference->tolerance_of("default/diagonal_1"), error), error.c_str());
 * @endcode
 */

#ifndef MNE_TESTFRAMES_SCAN2X_REFERENCE_H
#define MNE_TESTFRAMES_SCAN2X_REFERENCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace scan2x
{

//=============================================================================================================
/**
 * How close a result must be to its reference.
 *
 * @since 3.0.0
 */
struct Tolerance
{
    double abs = 0.0;     /**< Absolute part of the bound. */
    double rel = 0.0;     /**< Part of the bound relative to the largest reference magnitude (of the row with per_row). */
    bool compared = true; /**< Whether values are compared at all (false: only the shape). */
    bool per_row = false; /**< Whether rel scales with each row's largest magnitude: rows of different units (channels). */
    std::string reason;   /**< Why the bound is what it is. */
};

//=============================================================================================================
/**
 * @return The directory of the committed references, from the compile definition SCAN2X_REFERENCE_DIR.
 *
 * @since 3.0.0
 */
inline std::filesystem::path reference_root()
{
#ifdef SCAN2X_REFERENCE_DIR
    return std::filesystem::path(SCAN2X_REFERENCE_DIR);
#else
    return std::filesystem::path("src/tests/test_scan2x_references/data");
#endif
}

//=============================================================================================================
/**
 * @param[in] path   The file.
 *
 * @return The content of @p path, or nothing if it cannot be read.
 *
 * @since 3.0.0
 */
inline std::optional<std::string> read_text(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << stream.rdbuf();
    return text.str();
}

//=============================================================================================================
/**
 * Writes a matrix as little-endian float64 in column-major order.
 *
 * @param[in] path     The file.
 * @param[in] matrix   The values.
 *
 * @return Whether the file was written.
 *
 * @since 3.0.0
 */
inline bool write_array(const std::filesystem::path& path, const Eigen::MatrixXd& matrix)
{
    static_assert(std::endian::native == std::endian::little, "the references are little-endian");
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return false;
    }
    stream.write(reinterpret_cast<const char*>(matrix.data()), static_cast<std::streamsize>(matrix.size() * sizeof(double)));
    return static_cast<bool>(stream);
}

//=============================================================================================================
/**
 * Reads a matrix written by write_array().
 *
 * @param[in] path    The file.
 * @param[in] rows    Rows of the matrix.
 * @param[in] cols    Columns of the matrix.
 * @param[out] error  Why the file does not hold such a matrix.
 *
 * @return The matrix, or nothing.
 *
 * @since 3.0.0
 */
inline std::optional<Eigen::MatrixXd> read_array(const std::filesystem::path& path, Eigen::Index rows, Eigen::Index cols, std::string& error)
{
    std::error_code code;
    const std::uintmax_t size = std::filesystem::file_size(path, code);
    if (code || rows < 0 || cols < 0 || size != static_cast<std::uintmax_t>(rows * cols) * sizeof(double)) {
        error = "cannot read a " + std::to_string(rows) + "x" + std::to_string(cols) + " float64 matrix from " + path.string();
        return std::nullopt;
    }
    Eigen::MatrixXd matrix(rows, cols);
    std::ifstream stream(path, std::ios::binary);
    stream.read(reinterpret_cast<char*>(matrix.data()), static_cast<std::streamsize>(size));
    if (!stream) {
        error = "cannot read " + path.string();
        return std::nullopt;
    }
    return matrix;
}

//=============================================================================================================
/**
 * Compares a result with its reference.
 *
 * @param[in] actual      The result.
 * @param[in] expected    The reference.
 * @param[in] tolerance   The allowed difference.
 * @param[out] message    What differs, if anything.
 *
 * @return Whether @p actual matches @p expected.
 *
 * @since 3.0.0
 */
inline bool matches(const Eigen::MatrixXd& actual, const Eigen::MatrixXd& expected, const Tolerance& tolerance, std::string& message)
{
    if (actual.rows() != expected.rows() || actual.cols() != expected.cols()) {
        message = "shape " + std::to_string(actual.rows()) + "x" + std::to_string(actual.cols()) + " instead of " +
            std::to_string(expected.rows()) + "x" + std::to_string(expected.cols());
        return false;
    }
    if (!tolerance.compared || expected.size() == 0) {
        return true;
    }
    if (!actual.allFinite()) {
        message = "the result is not finite";
        return false;
    }
    // The bound of every row: with per_row, magnitudes of MEG (T, T/m) and EEG (V) rows do not hide each other
    const Eigen::VectorXd scale = tolerance.per_row ? Eigen::VectorXd(expected.cwiseAbs().rowwise().maxCoeff())
                                                    : Eigen::VectorXd::Constant(expected.rows(), expected.cwiseAbs().maxCoeff());
    const Eigen::VectorXd bounds = Eigen::VectorXd::Constant(expected.rows(), tolerance.abs) + tolerance.rel * scale;
    const Eigen::MatrixXd excess = (actual - expected).cwiseAbs().colwise() - bounds;
    Eigen::Index row = 0;
    Eigen::Index col = 0;
    if (excess.maxCoeff(&row, &col) > 0.0) {
        std::ostringstream text;
        text.precision(17);
        text << "|difference| " << std::abs(actual(row, col) - expected(row, col)) << " at (" << row << ", " << col << ") exceeds "
             << bounds(row) << " (actual " << actual(row, col) << ", expected " << expected(row, col) << ")";
        message = text.str();
        return false;
    }
    return true;
}

//=============================================================================================================
/**
 * The reference outputs of one 2.x plugin: its manifest and the files next to it.
 *
 * @since 3.0.0
 */
class ScanPluginReference
{
public:
    //=========================================================================================================
    /**
     * @param[in] directory   Directory holding manifest.json.
     * @param[out] error      Why it cannot be loaded.
     *
     * @return The reference, or nothing.
     */
    static std::optional<ScanPluginReference> load(const std::filesystem::path& directory, std::string& error)
    {
        const std::optional<std::string> text = read_text(directory / "manifest.json");
        if (!text) {
            error = "cannot read " + (directory / "manifest.json").string();
            return std::nullopt;
        }
        mne::JSONParseError parseError;
        const mne::JSONDocument document = mne::JSONDocument::from_json(*text, &parseError);
        if (!document.is_object()) {
            error = (directory / "manifest.json").string() + " is not a JSON object";
            return std::nullopt;
        }
        ScanPluginReference reference;
        reference.m_directory = directory;
        reference.m_manifest = document.object();
        return reference;
    }

    /** @return The directory of the reference. */
    const std::filesystem::path& directory() const
    {
        return m_directory;
    }

    /** @return The parsed manifest.json. */
    const mne::JSONObject& manifest() const
    {
        return m_manifest;
    }

    //=========================================================================================================
    /**
     * @param[in] section   "arrays" or "files".
     *
     * @return The entry names of @p section.
     */
    std::vector<std::string> names(std::string_view section) const
    {
        return m_manifest[section].to_object().keys();
    }

    //=========================================================================================================
    /**
     * @param[in] name    An entry of "arrays" or "files".
     *
     * @return The tolerance the entry names; a missing one compares exactly.
     */
    Tolerance tolerance_of(std::string_view name) const
    {
        const mne::JSONValue& entry = m_manifest["arrays"].to_object().contains(name) ? m_manifest["arrays"][name] : m_manifest["files"][name];
        const mne::JSONValue& value = m_manifest["tolerances"][entry["tolerance"].to_string()];
        Tolerance tolerance;
        tolerance.abs = value["abs"].to_double();
        tolerance.rel = value["rel"].to_double();
        tolerance.compared = value["compared"].to_bool(true);
        tolerance.per_row = value["scale"].to_string() == "row";
        tolerance.reason = value["reason"].to_std_string();
        return tolerance;
    }

    //=========================================================================================================
    /**
     * @param[in] name    An entry of "arrays".
     * @param[out] error  Why it cannot be read.
     *
     * @return The matrix, or nothing.
     */
    std::optional<Eigen::MatrixXd> array(std::string_view name, std::string& error) const
    {
        const mne::JSONValue& entry = m_manifest["arrays"][name];
        if (!entry.is_object()) {
            error = "no array " + std::string(name) + " in " + m_directory.string();
            return std::nullopt;
        }
        return read_array(m_directory / entry["file"].to_std_string(), entry["rows"].to_int(-1), entry["cols"].to_int(-1), error);
    }

    //=========================================================================================================
    /**
     * @param[in] name    An entry of "files".
     *
     * @return The path of the file, empty for an unknown entry.
     */
    std::filesystem::path file_path(std::string_view name) const
    {
        const mne::JSONValue& entry = m_manifest["files"][name];
        return entry.is_object() ? m_directory / entry["file"].to_std_string() : std::filesystem::path();
    }

    //=========================================================================================================
    /**
     * @param[in] name    An entry of "files" of kind "evoked".
     * @param[out] error  Why it cannot be read.
     *
     * @return The evoked responses, as stored (no projectors applied), or nothing.
     */
    std::optional<mne::EvokedSet> evoked_set(std::string_view name, std::string& error) const
    {
        auto evoked = mne::read_evokeds(file_path(name), {}, {}, false);
        if (!evoked) {
            error = std::string(name) + ": " + evoked.error().what();
            return std::nullopt;
        }
        return std::move(*evoked);
    }

    //=========================================================================================================
    /**
     * @param[in] name    An entry of "files" of kind "covariance".
     * @param[out] error  Why it cannot be read.
     *
     * @return The covariance, or nothing.
     */
    std::optional<mne::Covariance> covariance(std::string_view name, std::string& error) const
    {
        auto cov = mne::read_cov(file_path(name));
        if (!cov) {
            error = std::string(name) + ": " + cov.error().what();
            return std::nullopt;
        }
        return std::move(*cov);
    }

    //=========================================================================================================
    /**
     * @param[in] id   A capture id.
     *
     * @return The capture of that id, or an undefined value.
     */
    const mne::JSONValue& capture(std::string_view id) const
    {
        for (const mne::JSONValue& run : m_manifest["captures"].to_array()) {
            if (run["id"].to_string() == id) {
                return run;
            }
        }
        return mne::JSONValue::undefined_value();
    }

    //=========================================================================================================
    /**
     * Checks that the manifest has every key, that every tolerance it names exists with a reason, and that every
     * array and file is there with the size the manifest gives.
     *
     * @return What is wrong, empty if nothing.
     */
    std::string check() const
    {
        std::string problems;
        const auto problem = [&problems, this](const std::string& text) {
            problems += m_directory.filename().string() + ": " + text + "\n";
        };
        if (m_manifest["format"].to_int() != 1) {
            problem("format is not 1");
        }
        for (const char* key : {"plugin", "plugin_class", "plugin_name", "engine_node", "kernel"}) {
            if (m_manifest[key].to_string().empty()) {
                problem(std::string("no ") + key);
            }
        }
        for (const char* key : {"measurement", "connector", "file"}) {
            if (m_manifest["input"][key].to_string().empty()) {
                problem(std::string("no input.") + key);
            }
        }
        if (m_manifest["input"]["block_size"].to_int() <= 0 || m_manifest["input"]["last_sample"].to_integer() < m_manifest["input"]["first_sample"].to_integer()) {
            problem("no input range or block size");
        }
        if (m_manifest["output"]["measurement"].to_string().empty() || m_manifest["captures"].to_array().empty() || m_manifest["reproduce"].to_array().empty()) {
            problem("no output, capture or reproduce section");
        }
        for (const mne::JSONValue& run : m_manifest["captures"].to_array()) {
            if (run["id"].to_string().empty() || !run["settings"].is_object() || !run["results"].is_object()) {
                problem("a capture without id, settings or results");
            }
        }
        for (const auto& [name, tolerance] : m_manifest["tolerances"].to_object()) {
            if (tolerance["reason"].to_string().empty() || tolerance["abs"].to_double(-1.0) < 0.0 || tolerance["rel"].to_double(-1.0) < 0.0) {
                problem("tolerance " + name + " without reason or with a negative bound");
            }
            if (tolerance["scale"].to_string() != "all" && tolerance["scale"].to_string() != "row") {
                problem("tolerance " + name + " has a scale other than \"all\" or \"row\"");
            }
        }
        for (const char* section : {"arrays", "files"}) {
            for (const auto& [name, entry] : m_manifest[section].to_object()) {
                if (!m_manifest["tolerances"].to_object().contains(entry["tolerance"].to_string())) {
                    problem(name + " names an unknown tolerance");
                }
                if (!std::filesystem::is_regular_file(m_directory / entry["file"].to_std_string())) {
                    problem(name + ": missing file " + entry["file"].to_std_string());
                }
            }
        }
        for (const std::string& name : names("arrays")) {
            std::string error;
            const std::optional<Eigen::MatrixXd> values = array(name, error);
            if (!values) {
                problem(error);
            } else if (!values->allFinite()) {
                problem(name + " is not finite");
            }
        }
        return problems;
    }

private:
    std::filesystem::path m_directory; /**< Directory of the reference. */
    mne::JSONObject m_manifest;        /**< The parsed manifest.json. */
};

//=============================================================================================================
/**
 * @param[in] root    The reference directory.
 * @param[out] error  Why index.json cannot be read.
 *
 * @return The plugin directories that index.json lists, in its order.
 *
 * @since 3.0.0
 */
inline std::vector<std::string> reference_plugins(const std::filesystem::path& root, std::string& error)
{
    const std::optional<std::string> text = read_text(root / "index.json");
    if (!text) {
        error = "cannot read " + (root / "index.json").string();
        return {};
    }
    const mne::JSONDocument document = mne::JSONDocument::from_json(*text);
    std::vector<std::string> plugins;
    for (const mne::JSONValue& plugin : document["plugins"].to_array()) {
        plugins.push_back(plugin.to_std_string());
    }
    return plugins;
}

//=============================================================================================================
/**
 * Compares the outputs of a new capture with the committed reference: every array and FIFF file within its
 * tolerance, and the results of every capture exactly.
 *
 * @param[in] fresh       The new capture.
 * @param[in] reference   The committed reference.
 *
 * @return What differs, empty if nothing.
 *
 * @since 3.0.0
 */
inline std::string compare_references(const ScanPluginReference& fresh, const ScanPluginReference& reference)
{
    std::string problems;
    const std::string plugin = reference.directory().filename().string();
    const auto problem = [&problems, &plugin](const std::string& text) {
        problems += plugin + ": " + text + "\n";
    };
    for (const mne::JSONValue& run : reference.manifest()["captures"].to_array()) {
        const mne::JSONValue& other = fresh.capture(run["id"].to_string());
        if (!(other["results"] == run["results"])) {
            problem("results of capture " + run["id"].to_std_string() + " differ: " +
                    mne::JSONDocument(other["results"].to_object()).to_json(mne::JSONDocument::Compact) + " instead of " +
                    mne::JSONDocument(run["results"].to_object()).to_json(mne::JSONDocument::Compact));
        }
    }
    for (const std::string& name : reference.names("arrays")) {
        std::string error;
        const std::optional<Eigen::MatrixXd> expected = reference.array(name, error);
        const std::optional<Eigen::MatrixXd> actual = expected ? fresh.array(name, error) : std::nullopt;
        if (!actual) {
            problem(error);
        } else if (std::string message; !matches(*actual, *expected, reference.tolerance_of(name), message)) {
            problem(name + ": " + message);
        }
    }
    for (const std::string& name : reference.names("files")) {
        const std::string kind = reference.manifest()["files"][name]["kind"].to_std_string();
        const Tolerance tolerance = reference.tolerance_of(name);
        std::string error;
        if (kind == "evoked") {
            const std::optional<mne::EvokedSet> expected = reference.evoked_set(name, error);
            const std::optional<mne::EvokedSet> actual = expected ? fresh.evoked_set(name, error) : std::nullopt;
            if (!actual) {
                problem(error);
                continue;
            }
            if (actual->evoked.size() != expected->evoked.size()) {
                problem(name + ": " + std::to_string(actual->evoked.size()) + " evoked responses instead of " + std::to_string(expected->evoked.size()));
                continue;
            }
            for (std::size_t i = 0; i < expected->evoked.size(); ++i) {
                const mne::Evoked& want = expected->evoked[i];
                const mne::Evoked& got = actual->evoked[i];
                std::string message;
                if (got.comment != want.comment || got.nave != want.nave || got.info.ch_names != want.info.ch_names) {
                    problem(name + ": evoked " + want.comment + " differs in comment, nave or channels");
                } else if (!matches(got.data, want.data, tolerance, message)) {
                    problem(name + ": evoked " + want.comment + ": " + message);
                }
            }
        } else if (kind == "covariance") {
            const std::optional<mne::Covariance> expected = reference.covariance(name, error);
            const std::optional<mne::Covariance> actual = expected ? fresh.covariance(name, error) : std::nullopt;
            std::string message;
            if (!actual) {
                problem(error);
            } else if (actual->names != expected->names || actual->nfree != expected->nfree) {
                problem(name + ": channels or degrees of freedom differ");
            } else if (!matches(actual->data, expected->data, tolerance, message)) {
                problem(name + ": " + message);
            }
        }
    }
    return problems;
}

} // namespace scan2x

#endif // MNE_TESTFRAMES_SCAN2X_REFERENCE_H
