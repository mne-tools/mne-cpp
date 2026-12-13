//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_anatomy.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Anatomy step of MNE Analyze: the analyze.anatomy.* commands, FreeSurfer and the BEM contours.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_anatomy.h"
#include "analyze_commands.h"
#include "analyze_session.h"

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/fwd/fwd.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <format>
#include <memory>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

using Outcome = std::expected<JSONValue, CommandError>;

JSONObject object_schema(JSONObject properties = {}, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

JSONObject result_schema(std::string_view description)
{
    return JSONObject{{"type", "object"}, {"description", std::string(description)}};
}

JSONObject file_property(const std::string& description)
{
    return JSONObject{{"type", "string"}, {"description", description}};
}

JSONObject overwrite_property()
{
    return JSONObject{{"type", "boolean"}, {"default", false}, {"description", "Replace the file if it exists."}};
}

CommandError error_of(const Error& error, std::string hint = {})
{
    std::string code = "failed";
    switch (error.code) {
        case ErrorCode::NotFound:
            code = "not_found";
            break;
        case ErrorCode::InvalidArgument:
            code = "invalid_params";
            break;
        case ErrorCode::Io:
            code = "io_error";
            break;
        case ErrorCode::Cancelled:
            code = "cancelled";
            break;
        case ErrorCode::Format:
        case ErrorCode::Unsupported:
            break;
    }
    return CommandError{code, error.what(), std::move(hint)};
}

CommandError no_subject()
{
    return CommandError{"not_found", "no subject is open", "open a FreeSurfer subject first (analyze.subject.open)"};
}

/** The file a step writes: the "file" parameter or @p fallback; refused if it exists and may not be replaced. */
std::expected<std::filesystem::path, CommandError> output_file(const JSONObject& params, const std::filesystem::path& fallback)
{
    const std::string given = params["file"].to_std_string();
    const std::filesystem::path file = given.empty() ? fallback : path_from_utf8(given);
    std::error_code error;
    if (std::filesystem::exists(file, error) && !params["overwrite"].to_bool(false)) {
        return std::unexpected(CommandError{"exists", std::format("{} exists", utf8_from_path(file)), "Allow overwrite, or give another file."});
    }
    std::filesystem::create_directories(file.parent_path(), error);
    if (!std::filesystem::is_directory(file.parent_path(), error)) {
        return std::unexpected(CommandError{"io_error", std::format("cannot make the folder {}", utf8_from_path(file.parent_path())), {}});
    }
    return file;
}

/** Runs a FreeSurfer program with the environment it needs, its progress taken from its output lines. */
Outcome run_freesurfer(const AnalyzeFreeSurfer& freesurfer, const std::string& program, const std::vector<std::string>& args,
                       const std::filesystem::path& subjects_dir, const viz::JobContext& job, const std::function<void(std::string_view line)>& on_line = {})
{
    const auto found = freesurfer.programs.find(program);
    if (found == freesurfer.programs.end()) {
        return std::unexpected(CommandError{"unavailable", std::format("{} of FreeSurfer is not available", program), freesurfer.explanation()});
    }
    ProcessOptions options;
#ifdef _WIN32
    constexpr const char* kPathSeparator = ";";
#else
    constexpr const char* kPathSeparator = ":";
#endif
    const char* path = std::getenv("PATH");
    options.environment = {{"FREESURFER_HOME", utf8_from_path(freesurfer.home)},
                           {"SUBJECTS_DIR", utf8_from_path(subjects_dir)},
                           {"PATH", utf8_from_path(freesurfer.home / "bin") + (path != nullptr ? std::string(kPathSeparator) + path : std::string())}};
    std::string pending;
    std::deque<std::string> tail;
    options.on_output = [&](ProcessChannel, std::string_view text) {
        pending += text;
        for (std::size_t end = pending.find('\n'); end != std::string::npos; end = pending.find('\n')) {
            const std::string line = pending.substr(0, end);
            pending.erase(0, end + 1);
            // The last lines tell why a program failed
            tail.push_back(line);
            if (tail.size() > 12) {
                tail.pop_front();
            }
            if (on_line) {
                on_line(line);
            }
        }
    };
    options.cancelled = [&job]() {
        return job.cancelled();
    };
    const ProcessResult result = run_process(found->second, args, options);
    if (result.cancelled) {
        return std::unexpected(CommandError{"cancelled", std::format("{} was cancelled", program), {}});
    }
    if (!result.ok()) {
        const std::string why = !result.started ? result.error : (result.crashed ? "it crashed" : std::format("it ended with exit code {}", result.exit_code));
        std::string last;
        for (const std::string& line : tail) {
            last += line + "\n";
        }
        return std::unexpected(CommandError{"failed", std::format("{} failed: {}", program, why), last});
    }
    return JSONValue(JSONObject{{"program", program}});
}

/** @return The SHA-256 of the source vertex numbers as little-endian int32, in hex: equal for source spaces with the same sources. */
std::string source_vertices_sha256(const SourceSpaceHemisphere& hemi)
{
    SHA256 hash;
    for (const VertexIndex vertex : hemi.vertno) {
        const auto bits = static_cast<std::uint32_t>(vertex.value());
        const std::array<std::byte, 4> bytes = {std::byte(bits & 0xFFU), std::byte((bits >> 8U) & 0xFFU), std::byte((bits >> 16U) & 0xFFU),
                                                std::byte((bits >> 24U) & 0xFFU)};
        hash.update(bytes);
    }
    return to_hex(hash.digest());
}

/** The surfaces of a BEM model as JSON. */
JSONArray surfaces_json(const BEMSurfaceSet& surfaces)
{
    JSONArray list;
    for (const BEMSurface& surface : surfaces) {
        list.append(JSONObject{{"id", surface.id},
                               {"name", BEMSurface::id_name(surface.id)},
                               {"sigma", static_cast<double>(surface.sigma)},
                               {"vertices", surface.np},
                               {"triangles", surface.ntri}});
    }
    return list;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

JSONObject AnalyzeFreeSurfer::to_json() const
{
    JSONObject list;
    for (const auto& [name, program] : programs) {
        list.insert(name, utf8_from_path(program));
    }
    return JSONObject{{"home", utf8_from_path(home)}, {"available", !home.empty() && programs.size() == 3}, {"programs", list}, {"explanation", explanation()}};
}

//=============================================================================================================

std::string AnalyzeFreeSurfer::explanation() const
{
    if (home.empty()) {
        return "FreeSurfer is not set up: FREESURFER_HOME is not set. Install FreeSurfer (surfer.nmr.mgh.harvard.edu), source "
               "$FREESURFER_HOME/SetUpFreeSurfer.sh and start MNE Analyze from that shell to run recon-all, mri_watershed and mkheadsurf.";
    }
    std::vector<std::string> missing;
    for (const char* program : {"recon-all", "mri_watershed", "mkheadsurf"}) {
        if (!programs.contains(program)) {
            missing.emplace_back(program);
        }
    }
    if (missing.empty()) {
        return {};
    }
    std::string names;
    for (const std::string& name : missing) {
        names += (names.empty() ? "" : ", ") + name;
    }
    return std::format("FREESURFER_HOME ({}) has no {} in its bin folder.", utf8_from_path(home), names);
}

//=============================================================================================================

AnalyzeFreeSurfer mne::analyze_freesurfer()
{
    AnalyzeFreeSurfer freesurfer;
    const char* home = std::getenv("FREESURFER_HOME");
    if (home == nullptr || *home == '\0') {
        return freesurfer;
    }
    freesurfer.home = path_from_utf8(home);
    std::error_code error;
    for (const char* program : {"recon-all", "mri_watershed", "mkheadsurf"}) {
        const std::filesystem::path file = freesurfer.home / "bin" / program;
        if (std::filesystem::is_regular_file(file, error)) {
            freesurfer.programs[program] = file;
        }
    }
    return freesurfer;
}

//=============================================================================================================

std::string mne::analyze_spacing_file_name(std::string_view spacing)
{
    if (spacing.size() > 3 && (spacing.starts_with("oct") || spacing.starts_with("ico"))) {
        return std::format("{}-{}", spacing.substr(0, 3), spacing.substr(3));
    }
    return std::string(spacing);
}

//=============================================================================================================

std::vector<AnalyzeContourSegment> mne::analyze_plane_contour(const AnalyzeMriPlanes& planes, AnalyzeMriPlanes::Plane plane, const Eigen::Vector3d& point,
                                                              const Eigen::MatrixX3f& rr, const Eigen::MatrixX3i& tris)
{
    const int axis = plane == AnalyzeMriPlanes::Plane::Axial ? 2 : (plane == AnalyzeMriPlanes::Plane::Coronal ? 1 : 0);
    const double level = point[axis];
    std::vector<AnalyzeContourSegment> segments;
    for (Eigen::Index t = 0; t < tris.rows(); ++t) {
        std::array<Eigen::Vector3d, 3> corners;
        std::array<double, 3> side{};
        for (int c = 0; c < 3; ++c) {
            corners[static_cast<std::size_t>(c)] = rr.row(tris(t, c)).cast<double>().transpose();
            side[static_cast<std::size_t>(c)] = corners[static_cast<std::size_t>(c)][axis] - level;
        }
        std::vector<Eigen::Vector3d> crossings;
        for (int c = 0; c < 3; ++c) {
            const auto a = static_cast<std::size_t>(c);
            const auto b = static_cast<std::size_t>((c + 1) % 3);
            // An edge crosses the plane when its ends lie on both sides; an end on the plane counts on the upper side
            if ((side[a] < 0.0) != (side[b] < 0.0)) {
                const double f = side[a] / (side[a] - side[b]);
                crossings.push_back(corners[a] + f * (corners[b] - corners[a]));
            }
        }
        if (crossings.size() == 2) {
            AnalyzeContourSegment segment;
            segment.from = planes.image_position(plane, crossings[0]);
            segment.to = planes.image_position(plane, crossings[1]);
            segments.push_back(segment);
        }
    }
    return segments;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void AnalyzeCommands::add_job(CommandEntry entry, viz::Application::JobHandler plan)
{
    const std::string id = entry.id;
    if (EngineExpected<void> added = m_application.add_job_command(std::move(entry), std::move(plan)); !added) {
        m_errors.push_back(std::format("{}: {}", id, added.error().message));
    }
}

//=============================================================================================================

void AnalyzeCommands::show_anatomy(const std::filesystem::path& file, const std::string& layer, JSONObject& result)
{
    Expected<std::vector<std::string>> opened = m_session.open_file(file);
    if (opened) {
        result.insert("id", opened->front());
        m_session.select_file(opened->front());
    } else {
        result.insert("open_error", std::string(opened.error().what()));
    }
    AnalyzeViewState view = m_session.view();
    // The sources lie on the white matter surface and the BEM in the head: both are seen with the white surface
    view.surface = "white";
    view.layers[layer] = true;
    m_session.set_view(std::move(view));
    m_session.set_step("anatomy");
}

//=============================================================================================================

void AnalyzeCommands::register_anatomy_commands()
{
    const auto subject_dir = [this]() {
        return m_session.subject().subjects_dir / path_from_utf8(m_session.subject().name);
    };

    CommandEntry status;
    status.id = "analyze.anatomy.status";
    status.label = "Anatomy status";
    status.group = "Anatomy";
    status.description = "What the Anatomy step has and can do: the subject's surfaces for the source space and the BEM (?h.white, ?h.sphere, "
                         "bem/inner_skull.surf, ...), the source space, BEM model, solution and head surface opened, and FreeSurfer.";
    status.kind = CommandKind::Status;
    status.params = object_schema();
    status.result = result_schema("{\"subject\", \"inputs\": {file: exists}, \"source_space\", \"bem_model\", \"bem_solution\", \"head\", \"freesurfer\"}");
    status.effects = EffectObserve;
    status.handler = [this, subject_dir](const JSONObject&) -> Outcome {
        JSONObject inputs;
        if (!m_session.subject().empty()) {
            std::error_code error;
            for (const char* file : {"surf/lh.white", "surf/rh.white", "surf/lh.sphere", "surf/rh.sphere", "surf/lh.seghead", "bem/inner_skull.surf",
                                     "bem/outer_skull.surf", "bem/outer_skin.surf", "mri/T1.mgz"}) {
                inputs.insert(file, std::filesystem::exists(subject_dir() / path_from_utf8(file), error));
            }
        }
        const auto latest = [this](AnalyzeFileKind kind, const std::function<bool(const AnalyzeFileContent&)>& matches) -> JSONValue {
            for (auto it = m_session.files().rbegin(); it != m_session.files().rend(); ++it) {
                if (it->content->kind == kind && matches(*it->content)) {
                    return JSONValue(JSONObject{{"id", it->id}, {"file", utf8_from_path(it->content->path)}});
                }
            }
            return JSONValue(nullptr);
        };
        const auto any = [](const AnalyzeFileContent&) {
            return true;
        };
        const auto is_head = [](const AnalyzeFileContent& content) {
            return content.bem && content.bem->size() == 1 && (*content.bem)[0].id == FIFFV_BEM_SURF_ID_HEAD;
        };
        const auto is_model = [is_head](const AnalyzeFileContent& content) {
            return !is_head(content);
        };
        return JSONValue(JSONObject{{"subject", m_session.subject().name},
                                    {"inputs", inputs},
                                    {"source_space", latest(AnalyzeFileKind::SourceSpace, any)},
                                    {"bem_model", latest(AnalyzeFileKind::Bem, is_model)},
                                    {"bem_solution", latest(AnalyzeFileKind::BemSolution, any)},
                                    {"head", latest(AnalyzeFileKind::Bem, is_head)},
                                    {"freesurfer", analyze_freesurfer().to_json()}});
    };
    add(std::move(status));

    // The source space, as mne.setup_source_space(subject, spacing, add_dist="patch") and mne.write_source_spaces
    CommandEntry sourceSpace;
    sourceSpace.id = "analyze.anatomy.source_space";
    sourceSpace.label = "Set up the source space";
    sourceSpace.group = "Anatomy";
    sourceSpace.menu_path = "Anatomy/Set Up Source Space\xE2\x80\xA6";
    sourceSpace.description = "Sets up the cortical source space of the subject as mne.setup_source_space(add_dist='patch') does: the points of a subdivided "
                              "octahedron or icosahedron mapped onto ?h.sphere pick the sources on ?h.white, with the nearest source of every vertex and the "
                              "patches; writes it (bem/<subject>-oct-6-src.fif) and shows the sources on the white matter surface.";
    sourceSpace.params = object_schema(
        JSONObject{{"spacing",
                    JSONObject{{"type", "string"},
                               {"enum", JSONArray::from_string_list(std::vector<std::string>{"oct4", "oct5", "oct6", "oct7", "ico3", "ico4", "ico5", "all"})},
                               {"default", "oct6"},
                               {"description", "oct6: 4098 sources per hemisphere (4.9 mm apart), ico4: 2562 (6.2 mm), ico5: 10242 (3.1 mm), all: every vertex."}}},
                   {"surface", JSONObject{{"type", "string"}, {"enum", JSONArray::from_string_list(std::vector<std::string>{"white", "pial"})}, {"default", "white"}, {"description", "The surface the sources lie on."}}},
                   {"file", file_property("Where to write it; empty for bem/<subject>-<spacing>-src.fif of the subject.")},
                   {"overwrite", overwrite_property()}});
    sourceSpace.result = result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"spacing\", \"hemispheres\": [{\"hemi\", \"vertices\", \"sources\", \"triangles\", \"patches\", "
                                       "\"source_vertices_sha256\": the SHA-256 of the source vertex numbers as little-endian int32, equal for the same sources}]}");
    sourceSpace.effects = EffectConfigure | EffectWriteFile;
    sourceSpace.examples = {JSONObject{}, JSONObject{{"spacing", "ico4"}, {"file", "sample-ico-4-src.fif"}, {"overwrite", true}}};
    add_job(std::move(sourceSpace), [this, subject_dir](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        if (m_session.subject().empty()) {
            return std::unexpected(no_subject());
        }
        const std::string spacingName = params["spacing"].to_std_string().empty() ? std::string("oct6") : params["spacing"].to_std_string();
        Expected<SourceSpacing> spacing = SourceSpacing::parse(spacingName);
        if (!spacing) {
            return std::unexpected(error_of(spacing.error()));
        }
        const std::string subject = m_session.subject().name;
        auto file = output_file(params, subject_dir() / "bem" / std::format("{}-{}-src.fif", subject, analyze_spacing_file_name(spacingName)));
        if (!file) {
            return std::unexpected(file.error());
        }
        SourceSpaceSetup setup;
        setup.spacing = *spacing;
        setup.surface = params["surface"].to_std_string().empty() ? std::string("white") : params["surface"].to_std_string();
        viz::JobPlan plan;
        plan.label = std::format("Setting up the {} source space of {}", spacingName, subject);
        plan.work = [subjectsDir = m_session.subject().subjects_dir, subject, setup, out = *file, spacingName](const viz::JobContext& job) mutable -> Outcome {
            setup.progress = job.reporter();
            Expected<SourceSpaces> src = setup_source_space(subjectsDir, subject, setup);
            if (!src) {
                return std::unexpected(error_of(src.error(), "the subject needs surf/?h.white and surf/?h.sphere of recon-all"));
            }
            job.progress(0.98, std::format("Writing {}", utf8_from_path(out.filename())));
            if (auto written = src->write(out); !written) {
                return std::unexpected(error_of(written.error()));
            }
            JSONArray hemis;
            for (std::int32_t h = 0; h < src->size(); ++h) {
                const SourceSpaceHemisphere* hemi = src->hemisphereAt(h);
                hemis.append(JSONObject{{"hemi", h == 0 ? "lh" : "rh"},
                                        {"vertices", hemi->np},
                                        {"sources", hemi->nuse},
                                        {"triangles", hemi->nuse_tri},
                                        {"patches", static_cast<std::int64_t>(hemi->pinfo.size())},
                                        {"source_vertices_sha256", source_vertices_sha256(*hemi)}});
            }
            return JSONValue(JSONObject{{"file", utf8_from_path(out)}, {"spacing", spacingName}, {"hemispheres", hemis}});
        };
        plan.finish = [this](const JSONValue& result) -> Outcome {
            JSONObject json = result.to_object(JSONObject());
            show_anatomy(path_from_utf8(json["file"].to_std_string()), "source_space", json);
            return JSONValue(json);
        };
        return plan;
    });

    // The BEM model, as mne.make_bem_model and mne.write_bem_surfaces
    CommandEntry model;
    model.id = "analyze.anatomy.bem_model";
    model.label = "Make the BEM model";
    model.group = "Anatomy";
    model.menu_path = "Anatomy/Make BEM Model\xE2\x80\xA6";
    model.description = "Makes the BEM model of the subject as mne.make_bem_model does: bem/inner_skull.surf (and outer_skull.surf, outer_skin.surf for "
                        "three layers) of the watershed or FLASH segmentation reduced to an ico grade, checked (closed, nested, no defects) and given their "
                        "conductivities; writes it (bem/<subject>-5120-5120-5120-bem.fif) and shows the surfaces in the brain and on the MRI.";
    model.params = object_schema(
        JSONObject{{"model", JSONObject{{"type", "string"}, {"enum", JSONArray::from_string_list(std::vector<std::string>{"three-layer", "single-layer"})}, {"default", "three-layer"}, {"description", "three-layer (scalp, skull, brain) for MEG and EEG; single-layer (inner skull) for MEG only."}}},
                   {"ico", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 5}, {"default", 4}, {"description", "The ico grade of the surfaces: 4 is 5120 triangles, 3 is 1280."}}},
                   {"conductivity", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "number"}, {"minimum", 0.0001}}}, {"maxItems", 3}, {"description", "S/m of brain, skull and scalp; empty for 0.3, 0.006, 0.3 (0.3 for one layer)."}}},
                   {"file", file_property("Where to write it; empty for bem/<subject>-<triangles>-bem.fif of the subject.")},
                   {"overwrite", overwrite_property()}});
    model.result = result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"surfaces\": [...], \"thickness_mm\": [...]}");
    model.effects = EffectConfigure | EffectWriteFile;
    model.examples = {JSONObject{}, JSONObject{{"model", "single-layer"}, {"ico", 4}}, JSONObject{{"conductivity", JSONArray{0.3, 0.006, 0.3}}, {"overwrite", true}}};
    add_job(std::move(model), [this, subject_dir](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        if (m_session.subject().empty()) {
            return std::unexpected(no_subject());
        }
        BEMModelSetup setup;
        setup.ico = static_cast<int>(params["ico"].to_integer(4));
        const int layers = params["model"].to_std_string() == "single-layer" ? 1 : 3;
        const JSONArray given = params["conductivity"].to_array();
        if (given.size() > 0) {
            setup.conductivity.clear();
            for (std::size_t i = 0; i < given.size(); ++i) {
                setup.conductivity.push_back(static_cast<float>(given.at(i).to_double()));
            }
        } else if (layers == 1) {
            setup.conductivity = {0.3f};
        }
        if (setup.conductivity.size() != 1 && setup.conductivity.size() != 3) {
            return std::unexpected(CommandError{"invalid_params", "give one conductivity or three", {}});
        }
        const std::string subject = m_session.subject().name;
        const int triangles = 20 * (1 << (2 * *setup.ico));
        std::string name = subject;
        for (std::size_t i = 0; i < setup.conductivity.size(); ++i) {
            name += std::format("-{}", triangles);
        }
        auto file = output_file(params, subject_dir() / "bem" / (name + "-bem.fif"));
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Making the {}-layer BEM model of {}", setup.conductivity.size(), subject);
        plan.work = [subjectsDir = m_session.subject().subjects_dir, subject, setup, out = *file](const viz::JobContext& job) -> Outcome {
            job.progress(0.1, "Reading and checking the surfaces");
            Expected<BEMModel> built = make_bem_model(subjectsDir, subject, setup);
            if (!built) {
                return std::unexpected(error_of(built.error(), "the subject needs bem/inner_skull.surf (and outer_skull.surf, outer_skin.surf): run the watershed "
                                                               "(analyze.anatomy.watershed) or mne flash_bem"));
            }
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            job.progress(0.9, std::format("Writing {}", utf8_from_path(out.filename())));
            if (auto written = built->surfaces.write(out); !written) {
                return std::unexpected(error_of(written.error()));
            }
            JSONArray thickness;
            for (const double t : built->thicknesses) {
                thickness.append(t * 1000.0);
            }
            return JSONValue(JSONObject{{"file", utf8_from_path(out)}, {"surfaces", surfaces_json(built->surfaces)}, {"thickness_mm", thickness}});
        };
        plan.finish = [this](const JSONValue& result) -> Outcome {
            JSONObject json = result.to_object(JSONObject());
            show_anatomy(path_from_utf8(json["file"].to_std_string()), "bem", json);
            return JSONValue(json);
        };
        return plan;
    });

    // The BEM solution, as mne.make_bem_solution and mne.write_bem_solution
    CommandEntry solution;
    solution.id = "analyze.anatomy.bem_solution";
    solution.label = "Compute the BEM solution";
    solution.group = "Anatomy";
    solution.menu_path = "Anatomy/Compute BEM Solution\xE2\x80\xA6";
    solution.description = "Computes the linear collocation solution of a BEM model as mne.make_bem_solution does (isolated skull approach for three layers) "
                           "and writes it next to the model (-bem-sol.fif), for the forward solution.";
    solution.params = object_schema(JSONObject{{"model", file_property("The BEM model: an opened file's id or a -bem.fif; empty for the model opened last.")},
                                               {"file", file_property("Where to write it; empty for the model's name with -bem-sol.fif.")},
                                               {"overwrite", overwrite_property()}});
    solution.result = result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"unknowns\", \"solution_norm\": the Frobenius norm of the solution matrix, \"surfaces\": [...]}");
    solution.effects = EffectConfigure | EffectWriteFile;
    solution.examples = {JSONObject{}, JSONObject{{"model", "f3"}, {"overwrite", true}}};
    add_job(std::move(solution), [this](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        std::filesystem::path modelFile;
        const std::string given = params["model"].to_std_string();
        if (const AnalyzeSession::File* file = given.empty() ? nullptr : m_session.file(given)) {
            modelFile = file->content->path;
        } else if (!given.empty()) {
            modelFile = path_from_utf8(given);
        } else {
            for (auto it = m_session.files().rbegin(); it != m_session.files().rend(); ++it) {
                const auto& content = *it->content;
                if (content.kind == AnalyzeFileKind::Bem && content.bem && (content.bem->size() == 3 || (content.bem->size() == 1 && (*content.bem)[0].id == FIFFV_BEM_SURF_ID_BRAIN))) {
                    modelFile = content.path;
                    break;
                }
            }
        }
        std::error_code error;
        if (modelFile.empty() || !std::filesystem::exists(modelFile, error)) {
            return std::unexpected(CommandError{"not_found", "no BEM model is open", "make one (analyze.anatomy.bem_model) or open a -bem.fif"});
        }
        std::string stem = utf8_from_path(modelFile.filename());
        if (stem.ends_with("-bem.fif")) {
            stem.resize(stem.size() - 8);
        } else if (stem.ends_with(".fif")) {
            stem.resize(stem.size() - 4);
        }
        auto file = output_file(params, modelFile.parent_path() / (stem + "-bem-sol.fif"));
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Computing the BEM solution of {}", utf8_from_path(modelFile.filename()));
        plan.work = [modelFile, out = *file](const viz::JobContext& job) -> Outcome {
            Expected<std::unique_ptr<ConductorModel>> solved = make_bem_solution(modelFile, job.reporter());
            if (!solved) {
                return std::unexpected(error_of(solved.error()));
            }
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            if ((*solved)->fwd_bem_save_model(out) != 0) {
                return std::unexpected(CommandError{"io_error", std::format("cannot write {}", utf8_from_path(out)), {}});
            }
            JSONArray surfaces;
            for (const auto& surface : (*solved)->surfs) {
                surfaces.append(JSONObject{{"name", BEMSurface::id_name(surface->id)}, {"vertices", surface->np}, {"sigma", static_cast<double>(surface->sigma)}});
            }
            // The Frobenius norm of the solution matrix tells two solutions of the same model apart
            return JSONValue(JSONObject{{"file", utf8_from_path(out)},
                                        {"unknowns", (*solved)->nsol},
                                        {"solution_norm", (*solved)->solution.cast<double>().norm()},
                                        {"surfaces", surfaces}});
        };
        plan.finish = [this](const JSONValue& result) -> Outcome {
            JSONObject json = result.to_object(JSONObject());
            show_anatomy(path_from_utf8(json["file"].to_std_string()), "bem", json);
            return JSONValue(json);
        };
        return plan;
    });

    // The head surface, as mne.bem.make_scalp_surfaces (the dense one)
    CommandEntry head;
    head.id = "analyze.anatomy.head";
    head.label = "Make the head surface";
    head.group = "Anatomy";
    head.menu_path = "Anatomy/Make Head Surface\xE2\x80\xA6";
    head.description = "Makes the dense head surface for the alignment as mne make_scalp_surfaces does: surf/lh.seghead of FreeSurfer's mkheadsurf (run first "
                       "when it is missing and FreeSurfer is set up) as a BEM surface, written to bem/<subject>-head-dense.fif.";
    head.params = object_schema(JSONObject{{"file", file_property("Where to write it; empty for bem/<subject>-head-dense.fif of the subject.")},
                                           {"overwrite", overwrite_property()}});
    head.result = result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"vertices\", \"triangles\", \"mkheadsurf\"}");
    head.effects = EffectConfigure | EffectWriteFile;
    head.examples = {JSONObject{}, JSONObject{{"overwrite", true}}};
    add_job(std::move(head), [this, subject_dir](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        if (m_session.subject().empty()) {
            return std::unexpected(no_subject());
        }
        const std::string subject = m_session.subject().name;
        std::error_code error;
        const bool hasSeghead = std::filesystem::exists(subject_dir() / "surf" / "lh.seghead", error) || std::filesystem::exists(subject_dir() / "surf" / "lh.smseghead", error);
        const AnalyzeFreeSurfer freesurfer = analyze_freesurfer();
        if (!hasSeghead && !freesurfer.has("mkheadsurf")) {
            return std::unexpected(CommandError{"unavailable", "the subject has no scalp surface surf/lh.seghead, and mkheadsurf of FreeSurfer cannot make it here",
                                                freesurfer.explanation()});
        }
        auto file = output_file(params, subject_dir() / "bem" / (subject + "-head-dense.fif"));
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Making the head surface of {}", subject);
        plan.work = [subjectsDir = m_session.subject().subjects_dir, subject, hasSeghead, freesurfer, out = *file](const viz::JobContext& job) -> Outcome {
            if (!hasSeghead) {
                job.progress(0.05, "Running mkheadsurf");
                Outcome ran = run_freesurfer(freesurfer, "mkheadsurf", {"-subjid", subject, "-srcvol", "T1.mgz", "-thresh1", "20", "-thresh2", "20"}, subjectsDir, job,
                                             [&job](std::string_view line) { job.progress(0.3, line); });
                if (!ran) {
                    return ran;
                }
            }
            job.progress(0.7, "Reading the scalp surface");
            Expected<BEMSurface> surface = make_head_surface(subjectsDir, subject);
            if (!surface) {
                return std::unexpected(error_of(surface.error()));
            }
            BEMSurfaceSet set;
            set.push_back(*surface);
            job.progress(0.9, std::format("Writing {}", utf8_from_path(out.filename())));
            if (auto written = set.write(out); !written) {
                return std::unexpected(error_of(written.error()));
            }
            return JSONValue(JSONObject{{"file", utf8_from_path(out)}, {"vertices", surface->np}, {"triangles", surface->ntri}, {"mkheadsurf", !hasSeghead}});
        };
        plan.finish = [this](const JSONValue& result) -> Outcome {
            JSONObject json = result.to_object(JSONObject());
            show_anatomy(path_from_utf8(json["file"].to_std_string()), "bem", json);
            return JSONValue(json);
        };
        return plan;
    });

    // The watershed BEM surfaces, as mne.bem.make_watershed_bem: FreeSurfer's mri_watershed
    CommandEntry watershed;
    watershed.id = "analyze.anatomy.watershed";
    watershed.label = "Make the BEM surfaces (watershed)";
    watershed.group = "Anatomy";
    watershed.menu_path = "Anatomy/Make BEM Surfaces (Watershed)\xE2\x80\xA6";
    watershed.description = "Makes the BEM surfaces of the subject with FreeSurfer's mri_watershed as mne watershed_bem does: brain, inner skull, outer skull "
                            "and outer skin in bem/watershed, copied to bem/<surface>.surf, and bem/<subject>-head.fif. Needs FreeSurfer (FREESURFER_HOME).";
    watershed.params = object_schema(JSONObject{
        {"preflood", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 100}, {"description", "The preflood height of mri_watershed (-h); its default if not given."}}},
        {"atlas", JSONObject{{"type", "boolean"}, {"default", false}, {"description", "Use the atlas option of mri_watershed (-atlas)."}}},
        {"overwrite", JSONObject{{"type", "boolean"}, {"default", false}, {"description", "Replace bem/watershed and the surfaces of the bem folder."}}}});
    watershed.result = result_schema("{\"job\", \"label\"}; the job's result: {\"surfaces\": [files], \"head\", \"id\"}");
    watershed.effects = EffectConfigure | EffectWriteFile;
    watershed.examples = {JSONObject{}, JSONObject{{"preflood", 25}, {"overwrite", true}}};
    add_job(std::move(watershed), [this, subject_dir](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        if (m_session.subject().empty()) {
            return std::unexpected(no_subject());
        }
        const AnalyzeFreeSurfer freesurfer = analyze_freesurfer();
        if (!freesurfer.has("mri_watershed")) {
            return std::unexpected(CommandError{"unavailable", "mri_watershed of FreeSurfer is not available", freesurfer.explanation()});
        }
        const std::filesystem::path folder = subject_dir();
        const std::filesystem::path t1 = folder / "mri" / "T1.mgz";
        std::error_code error;
        if (!std::filesystem::exists(t1, error)) {
            return std::unexpected(CommandError{"not_found", std::format("{} does not exist", utf8_from_path(t1)), "run recon-all first (analyze.anatomy.recon_all)"});
        }
        const bool overwrite = params["overwrite"].to_bool(false);
        const std::filesystem::path wsDir = folder / "bem" / "watershed";
        if (std::filesystem::exists(wsDir, error) && !overwrite) {
            return std::unexpected(CommandError{"exists", std::format("{} exists", utf8_from_path(wsDir)), "Allow overwrite to make it again."});
        }
        const std::string subject = m_session.subject().name;
        std::vector<std::string> args;
        if (params.contains("preflood")) {
            args.insert(args.end(), {"-h", std::to_string(params["preflood"].to_integer())});
        }
        if (params["atlas"].to_bool(false)) {
            args.emplace_back("-atlas");
        }
        args.insert(args.end(), {"-useSRAS", "-surf", utf8_from_path(wsDir / subject), utf8_from_path(t1), utf8_from_path(wsDir / "ws.mgz")});
        viz::JobPlan plan;
        plan.label = std::format("Running the watershed of {}", subject);
        plan.work = [subjectsDir = m_session.subject().subjects_dir, subject, freesurfer, args, wsDir, folder, overwrite](const viz::JobContext& job) -> Outcome {
            std::error_code fsError;
            std::filesystem::remove_all(wsDir, fsError);
            std::filesystem::create_directories(wsDir, fsError);
            job.progress(0.05, "Running mri_watershed");
            Outcome ran = run_freesurfer(freesurfer, "mri_watershed", args, subjectsDir, job, [&job](std::string_view line) { job.progress(0.4, line); });
            if (!ran) {
                return ran;
            }
            JSONArray surfaces;
            for (const char* name : {"brain", "inner_skull", "outer_skull", "outer_skin"}) {
                const std::filesystem::path from = wsDir / std::format("{}_{}_surface", subject, name);
                const std::filesystem::path to = folder / "bem" / std::format("{}.surf", name);
                if (!std::filesystem::exists(from, fsError)) {
                    return std::unexpected(CommandError{"failed", std::format("mri_watershed made no {}", utf8_from_path(from.filename())), {}});
                }
                if (overwrite || !std::filesystem::exists(to, fsError)) {
                    std::filesystem::remove(to, fsError);
                    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, fsError);
                }
                surfaces.append(utf8_from_path(to));
            }
            job.progress(0.9, "Writing the head surface");
            const std::filesystem::path headFile = folder / "bem" / (subject + "-head.fif");
            std::unique_ptr<SourceSpace> skin = SourceSpace::load_surface_geom(wsDir / std::format("{}_outer_skin_surface", subject), {}, false, false);
            if (skin) {
                BEMSurface surface;
                surface.id = FIFFV_BEM_SURF_ID_HEAD;
                surface.sigma = 1.0f;
                surface.coord_frame = FIFFV_COORD_MRI;
                surface.np = skin->np;
                surface.ntri = skin->ntri;
                surface.rr = skin->rr;
                surface.itris = skin->itris;
                surface.add_geometry_info();
                surface.nn = surface_vertex_normals(skin->rr.cast<double>(), skin->itris).cast<float>();
                BEMSurfaceSet set;
                set.push_back(surface);
                static_cast<void>(set.write(headFile));
            }
            return JSONValue(JSONObject{{"surfaces", surfaces}, {"file", utf8_from_path(headFile)}});
        };
        plan.finish = [this](const JSONValue& result) -> Outcome {
            JSONObject json = result.to_object(JSONObject());
            show_anatomy(path_from_utf8(json["file"].to_std_string()), "bem", json);
            return JSONValue(json);
        };
        return plan;
    });

    // The cortical surface reconstruction, as the cookbook's recon-all
    CommandEntry recon;
    recon.id = "analyze.anatomy.recon_all";
    recon.label = "Reconstruct the cortex (recon-all)";
    recon.group = "Anatomy";
    recon.menu_path = "Anatomy/Reconstruct Cortex (recon-all)\xE2\x80\xA6";
    recon.description = "Runs FreeSurfer's recon-all -all on a T1 image (DICOM, NIfTI or mgz) for a new subject of SUBJECTS_DIR - the cortical surfaces, "
                        "the sphere and the parcellations the source space needs; it takes hours. Needs FreeSurfer (FREESURFER_HOME). The subject opens when "
                        "it is done.";
    recon.params = object_schema(JSONObject{{"subject", JSONObject{{"type", "string"}, {"description", "The new subject's name."}}},
                                            {"t1", file_property("The T1 image: a DICOM file of the series, a NIfTI or an mgz.")},
                                            {"subjects_dir", file_property("SUBJECTS_DIR; empty for the open subject's or $SUBJECTS_DIR.")}},
                                 {"subject", "t1"});
    recon.result = result_schema("{\"job\", \"label\"}; the job's result: {\"subject\", \"subjects_dir\"}");
    recon.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "T1 images"}, {"pattern", "dcm;nii;gz;mgz;mgh;IMA"}}}}};
    recon.effects = EffectConfigure | EffectWriteFile;
    recon.examples = {JSONObject{{"subject", "bert"}, {"t1", "bert/T1.nii.gz"}}};
    add_job(std::move(recon), [this](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const AnalyzeFreeSurfer freesurfer = analyze_freesurfer();
        if (!freesurfer.has("recon-all")) {
            return std::unexpected(CommandError{"unavailable", "recon-all of FreeSurfer is not available", freesurfer.explanation()});
        }
        std::filesystem::path subjectsDir = path_from_utf8(params["subjects_dir"].to_std_string());
        if (subjectsDir.empty()) {
            const char* env = std::getenv("SUBJECTS_DIR");
            subjectsDir = !m_session.subject().empty() ? m_session.subject().subjects_dir : (env != nullptr ? path_from_utf8(env) : std::filesystem::path());
        }
        if (subjectsDir.empty()) {
            return std::unexpected(CommandError{"invalid_params", "no SUBJECTS_DIR is given", "give subjects_dir"});
        }
        const std::string subject = params["subject"].to_std_string();
        const std::filesystem::path t1 = path_from_utf8(params["t1"].to_std_string());
        std::error_code error;
        if (!std::filesystem::exists(t1, error)) {
            return std::unexpected(CommandError{"not_found", std::format("{} does not exist", utf8_from_path(t1)), {}});
        }
        if (std::filesystem::exists(subjectsDir / path_from_utf8(subject), error)) {
            return std::unexpected(CommandError{"exists", std::format("the subject {} exists in {}", subject, utf8_from_path(subjectsDir)), "choose a new name"});
        }
        viz::JobPlan plan;
        plan.label = std::format("Reconstructing the cortex of {} (recon-all)", subject);
        plan.work = [freesurfer, subjectsDir, subject, t1](const viz::JobContext& job) -> Outcome {
            // recon-all announces each of its about 30 stages with a line "#@# <stage>"
            int stages = 0;
            Outcome ran = run_freesurfer(freesurfer, "recon-all", {"-s", subject, "-i", utf8_from_path(t1), "-all"}, subjectsDir, job, [&](std::string_view line) {
                if (line.starts_with("#@#")) {
                    ++stages;
                    job.progress(std::min(0.95, stages / 32.0), line.substr(3));
                }
            });
            if (!ran) {
                return ran;
            }
            return JSONValue(JSONObject{{"subject", subject}, {"subjects_dir", utf8_from_path(subjectsDir)}, {"stages", stages}});
        };
        plan.finish = [this](const JSONValue& result) -> Outcome {
            if (Expected<void> opened = m_session.open_subject(path_from_utf8(result["subjects_dir"].to_std_string()), result["subject"].to_std_string()); !opened) {
                return std::unexpected(error_of(opened.error()));
            }
            m_session.set_step("anatomy");
            return result;
        };
        return plan;
    });
}
