//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inspect_readers.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Every file of MNE-Python's testing data and sample data through the readers MNE Inspect uses: the kind
 *           of the file, its content as the quick viewer opens it, the header of its library row and its preview.
 *           Each reads or gives an error, never crashes (IN-001: an evoked file of the Elekta averager crashed the
 *           previews); the files MNE-Python reads read with its values, which were generated with MNE-Python
 *           (data/make_readers_oracle.py, data/readers_oracle.json). Run it under -fsanitize=address,undefined after
 *           a change of a reader. CI has MNE-sample-data only; MNE-testing-data is read where it is (MNE_DATA or
 *           ~/mne_data).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <analyze_file_content.h>
#include <analyze_file_kind.h>
#include <inspect_library.h>
#include <inspect_previews.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The datasets read, by their folder names. */
constexpr std::array<std::string_view, 2> kDatasets = {"MNE-testing-data", "MNE-sample-data"};

/** @return The folder of a dataset: MNE_DATA, ~/mne_data or, for the sample data, resources/data; empty if absent. */
std::filesystem::path dataset_root(std::string_view name)
{
    std::vector<std::filesystem::path> roots;
    if (const char* env = std::getenv("MNE_DATA"); env != nullptr && *env != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        roots.emplace_back(path_from_utf8(env));
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        roots.emplace_back(path_from_utf8(home) / "mne_data");
    }
    roots.push_back(resource_path("data"));
    for (const std::filesystem::path& root : roots) {
        std::error_code error;
        if (std::filesystem::is_directory(root / path_from_utf8(name), error)) {
            return root / path_from_utf8(name);
        }
    }
    return {};
}

/** @return The numbers of a file's content as the oracle names them; empty for a kind the oracle does not cover. */
JSONObject values_of(const AnalyzeFileContent& content)
{
    JSONObject values;
    switch (content.kind) {
        case AnalyzeFileKind::Raw:
            if (content.info && content.raw_samples) {
                values.insert("channels", content.info->nchan);
                values.insert("sfreq", static_cast<double>(content.info->sfreq));
                values.insert("samples", (*content.raw_samples)[1] - (*content.raw_samples)[0] + 1);
                values.insert("bads", static_cast<int>(content.info->bads.size()));
            }
            break;
        case AnalyzeFileKind::Evoked:
            if (content.evoked && !content.evoked->evoked.empty()) {
                const Evoked& first = content.evoked->evoked.front();
                values.insert("sets", static_cast<int>(content.evoked->evoked.size()));
                values.insert("channels", first.info.nchan);
                values.insert("sfreq", static_cast<double>(first.info.sfreq));
                values.insert("samples", static_cast<int>(first.data.cols()));
                values.insert("bads", static_cast<int>(first.info.bads.size()));
                JSONArray naves;
                for (const Evoked& evoked : content.evoked->evoked) {
                    naves.append(JSONValue(evoked.nave));
                }
                values.insert("nave", naves);
                values.insert("abs_sum", first.data.cwiseAbs().sum());
            }
            break;
        case AnalyzeFileKind::Covariance:
            if (content.covariance) {
                values.insert("channels", content.covariance->dim);
                values.insert("nfree", content.covariance->nfree);
                values.insert("bads", static_cast<int>(content.covariance->bads.size()));
            }
            break;
        case AnalyzeFileKind::Forward:
            if (content.forward) {
                values.insert("sources", content.forward->nsource);
                values.insert("channels", content.forward->nchan);
            }
            break;
        case AnalyzeFileKind::Inverse:
            if (content.inverse) {
                values.insert("sources", content.inverse->nsource);
                values.insert("channels", content.inverse->nchan);
            }
            break;
        case AnalyzeFileKind::SourceSpace:
            if (content.source_spaces) {
                int sources = 0;
                for (std::int32_t i = 0; i < content.source_spaces->size(); ++i) {
                    sources += (*content.source_spaces)[i].nuse;
                }
                values.insert("spaces", content.source_spaces->size());
                values.insert("sources", sources);
            }
            break;
        case AnalyzeFileKind::Bem:
        case AnalyzeFileKind::BemSolution:
            if (content.bem) {
                JSONArray triangles;
                for (const BEMSurface& surface : content.bem->surfaces()) {
                    triangles.append(JSONValue(surface.ntri));
                }
                values.insert("surfaces", static_cast<int>(content.bem->size()));
                values.insert("triangles", triangles);
            }
            break;
        case AnalyzeFileKind::Transform:
            if (content.transform) {
                values.insert("from", content.transform->from);
                values.insert("to", content.transform->to);
            }
            break;
        case AnalyzeFileKind::Digitizer:
            if (content.digitizer) {
                values.insert("points", static_cast<int>(content.digitizer->size()));
            }
            break;
        case AnalyzeFileKind::Dipoles:
            if (content.dipoles) {
                values.insert("count", content.dipoles->size());
            }
            break;
        case AnalyzeFileKind::SourceEstimate:
            if (content.estimate) {
                values.insert("sources", static_cast<int>(content.estimate->data.rows()));
                values.insert("times", static_cast<int>(content.estimate->data.cols()));
            }
            break;
        case AnalyzeFileKind::Events:
            if (content.events) {
                values.insert("events", content.events->num_events());
            }
            break;
        case AnalyzeFileKind::Projectors:
            if (content.projectors) {
                values.insert("projectors", static_cast<int>(content.projectors->size()));
            }
            break;
        case AnalyzeFileKind::Epochs:
            if (content.epochs) {
                values.insert("epochs", static_cast<int>(content.epochs->epochs.size()));
                values.insert("channels", content.epochs->info.nchan);
                values.insert("sfreq", static_cast<double>(content.epochs->info.sfreq));
                values.insert("samples", static_cast<int>(content.epochs->times.size()));
            }
            break;
        case AnalyzeFileKind::Surface:
            // Hemispheres and BEM surfaces (*.surf) alike, as the file inspector reports them
            values.insert("vertices", std::atoi(content.report.fact("Vertices").c_str()));
            values.insert("triangles", std::atoi(content.report.fact("Triangles").c_str()));
            break;
        case AnalyzeFileKind::Annotation:
            if (content.annotation) {
                const Eigen::VectorXi ids = content.annotation->getColortable().getLabelIds();
                const Eigen::VectorXi labels = content.annotation->getLabelIds();
                int labelled = 0;
                for (Eigen::Index i = 0; i < labels.size(); ++i) {
                    labelled += labels(i) != 0 && (ids.array() == labels(i)).any() ? 1 : 0;
                }
                values.insert("vertices", static_cast<int>(labels.size()));
                values.insert("labelled", labelled);
                values.insert("labels", std::atoi(content.report.fact("Labels").c_str()));
            }
            break;
        case AnalyzeFileKind::Label:
            if (content.label) {
                values.insert("vertices", static_cast<int>(content.label->vertices.size()));
            }
            break;
        default:
            break;
    }
    return values;
}

/** @return A value of the oracle as text. */
std::string text_of(const JSONValue& value)
{
    if (value.is_array()) {
        std::string text = "[";
        for (std::size_t i = 0; i < value.to_array().size(); ++i) {
            text += (i > 0 ? ", " : "") + text_of(value.to_array().at(i));
        }
        return text + "]";
    }
    if (value.is_double()) {
        return std::format("{:.10g}", value.to_double());
    }
    return value.is_undefined() || value.is_null() ? std::string("none") : value.to_std_string();
}

/** @return Whether two values of the oracle are equal: numbers within a relative 1e-6 (sampling frequencies and data are floats). */
bool same(const JSONValue& expected, const JSONValue& actual)
{
    if (expected.is_array() && actual.is_array()) {
        const JSONArray& a = expected.to_array();
        const JSONArray& b = actual.to_array();
        if (a.size() != b.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (!same(a.at(i), b.at(i))) {
                return false;
            }
        }
        return true;
    }
    if (expected.is_double() || actual.is_double()) {
        const double a = expected.to_double();
        const double b = actual.to_double();
        return std::abs(a - b) <= 1e-6 * std::max(std::abs(a), std::abs(b));
    }
    return text_of(expected) == text_of(actual);
}

} // namespace

//=============================================================================================================
// DEFINE CLASS TestInspectReaders
//=============================================================================================================

class TestInspectReaders
{
public:
    void readsEveryFileOrFails();
};

//=============================================================================================================

void TestInspectReaders::readsEveryFileOrFails()
{
    const Expected<std::string> text = read_text_file(std::filesystem::path(DATA_DIR) / "readers_oracle.json");
    MNE_VERIFY(text.has_value());
    const JSONDocument oracle = JSONDocument::from_json(*text);
    const JSONObject& expected = oracle.object()["files"].to_object();

    int files = 0;
    int readable = 0;
    int compared = 0;
    std::map<std::string, int> kinds;
    std::vector<std::string> problems;
    std::vector<std::string> errors;
    std::set<std::string> seen;
    const auto started = std::chrono::steady_clock::now();
    for (const std::string_view dataset : kDatasets) {
        const std::filesystem::path root = dataset_root(dataset);
        if (root.empty()) {
            std::printf("  %s is not here; its files are not read\n", std::string(dataset).c_str());
            continue;
        }
        std::error_code error;
        // Links to folders are not followed: a dataset may hold one to itself
        for (auto it = std::filesystem::recursive_directory_iterator(root, error);
             it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
            if (utf8_from_path(it->path().filename()).starts_with('.')) {
                if (it->is_directory(error)) {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (!it->is_regular_file(error)) {
                continue;
            }
            ++files;
            std::string id = std::string(dataset) + "/" + utf8_from_path(it->path().lexically_relative(root));
            std::ranges::replace(id, '\\', '/');
            const AnalyzeFileKind kind = detect_analyze_file_kind(it->path());
            ++kinds[std::string(analyze_file_kind_name(kind))];
            const bool fiff = to_lower(utf8_from_path(it->path().extension())) == ".fif";
            if (kind == AnalyzeFileKind::Unknown && !fiff) {
                if (expected.contains(id)) {
                    problems.push_back(std::format("{}: MNE-Python reads it as {}, MNE-CPP finds no kind", id, expected.value(id)["kind"].to_std_string()));
                }
                continue;
            }
            std::printf("  %-14s %s\n", std::string(analyze_file_kind_name(kind)).c_str(), id.c_str());
            std::fflush(stdout);
            // As the quick viewer opens it
            const Expected<AnalyzeFileContent> content = read_analyze_file(it->path(), kind);
            readable += content ? 1 : 0;
            if (!content) {
                errors.push_back(std::format("{}: {}", id, content.error().what()));
            }
            // As the library lists it, and its preview
            InspectLibraryItem item;
            item.path = it->path();
            item.id = id;
            item.kind = kind;
            if (kind == AnalyzeFileKind::Raw) {
                (void)inspect_read_header(item.path, item.info);
            }
            if (inspect_has_preview(kind)) {
                (void)inspect_render_preview(item, 160, 100);
            }
            if (!expected.contains(id)) {
                continue;
            }
            seen.insert(id);
            const JSONObject& want = expected.value(id).to_object();
            if (want.value("kind").to_std_string() != analyze_file_kind_name(kind)) {
                problems.push_back(std::format("{}: kind {} instead of MNE-Python's {}", id, analyze_file_kind_name(kind), want.value("kind").to_std_string()));
                continue;
            }
            if (!content) {
                problems.push_back(std::format("{}: MNE-Python reads it, MNE-CPP: {}", id, content.error().what()));
                continue;
            }
            const JSONObject have = values_of(*content);
            for (const auto& member : want) {
                if (member.key() == "kind") {
                    continue;
                }
                ++compared;
                if (!have.contains(member.key()) || !same(member.value(), have.value(member.key()))) {
                    problems.push_back(std::format("{}: {} {} instead of MNE-Python's {}", id, member.key(), text_of(have.value(member.key())), text_of(member.value())));
                }
            }
        }
    }
    if (files == 0) {
        MNE_SKIP("Neither MNE-testing-data nor MNE-sample-data is here (MNE_DATA, ~/mne_data, resources/data)");
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::printf("  %d files in %.1f s, %d read by the quick viewer, %zu of the oracle, %d values compared\n", files, seconds, readable, seen.size(), compared);
    for (const auto& [name, count] : kinds) {
        std::printf("    %-24s %d\n", name.c_str(), count);
    }
    // Files MNE-Python does not read either (with its defaults), or of a kind it has no reader of
    for (const std::string& message : errors) {
        std::printf("  error %s\n", message.c_str());
    }
    for (const std::string& problem : problems) {
        std::printf("  MISMATCH %s\n", problem.c_str());
    }
    MNE_VERIFY2(problems.empty(), std::format("{} files read otherwise than by MNE-Python", problems.size()));
}

//=============================================================================================================

MNE_TEST_MAIN(TestInspectReaders, MNE_TEST(readsEveryFileOrFails))
