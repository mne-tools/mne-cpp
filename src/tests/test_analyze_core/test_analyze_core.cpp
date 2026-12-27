//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_analyze_core.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Qt-free core of MNE Analyze: the kind of every file, the File contents tile's report of one file of
 *           every kind against MNE-Python (data/file_oracle.json), MNA projects written and read again, the MRI
 *           planes against vox2ras-tkr, the session with its document, and the analyze.* commands with undo and
 *           redo - among them the dSPM of the auditory response of the sample data, whose peak time, vertex, aparc
 *           label and position equal MNE-Python's (data/analyze_oracle.json).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <analyze_anatomy.h>
#include <analyze_command_line.h>
#include <analyze_commands.h>
#include <analyze_connectivity.h>
#include <analyze_coreg.h>
#include <analyze_dipoles.h>
#include <analyze_file_content.h>
#include <analyze_file_kind.h>
#include <analyze_mri_planes.h>
#include <analyze_inverse.h>
#include <analyze_project.h>
#include <analyze_results.h>
#include <analyze_schema.h>
#include <analyze_session.h>

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/constants.h>
#include <mne/core/evoked.h>
#include <mne/core/projection.h>
#include <mne/dsp/eeg_reference.h>
#include <mne/engine/command_registry.h>
#include <mne/fwd/bem/bem_model_setup.h>
#include <mne/fwd/source_space/source_space_setup.h>
#include <mne/inv/dipole_fit/dipole.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_session.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/sourceestimateoverlay.h>
#include <mne/viz/figures/source_colormap.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <cstdio>
#include <chrono>
#include <thread>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <iterator>
#include <string>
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

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

std::filesystem::path data(const std::string& relative)
{
    return resource_path("data") / path_from_utf8(relative);
}

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

/** @return The number a fact starts with, e.g. 376 of "376 (306 grad ...)". */
long long leading(const std::string& text)
{
    return std::atoll(text.c_str());
}

bool near(double a, double b, double tolerance)
{
    return std::abs(a - b) <= tolerance;
}

const AnalyzeTreeNode* find_node(const AnalyzeTreeNode& node, const std::string& text)
{
    if (node.text == text) {
        return &node;
    }
    for (const AnalyzeTreeNode& child : node.children) {
        if (const AnalyzeTreeNode* found = find_node(child, text)) {
            return found;
        }
    }
    return nullptr;
}

//=============================================================================================================

void test_kinds()
{
    for (const AnalyzeFileKind kind : analyze_file_kinds()) {
        CHECK(analyze_file_kind_from_name(analyze_file_kind_name(kind)) == kind);
        CHECK(!analyze_file_kind_label(kind).empty());
    }
    CHECK(!analyze_file_kind_from_name("nonsense").has_value());
    CHECK(analyze_stc_partner("/a/b/x-lh.stc") == std::filesystem::path("/a/b/x-rh.stc"));
    CHECK(analyze_stc_partner("/a/b/x-rh.stc") == std::filesystem::path("/a/b/x-lh.stc"));
    CHECK(analyze_stc_partner("/a/b/x.stc").empty());
    CHECK(analyze_hemisphere_of("lh.pial") == 0 && analyze_hemisphere_of("rh.aparc.annot") == 1 && analyze_hemisphere_of("T1.mgz") == -1);
    CHECK(detect_analyze_file_kind(data("mne-cpp-test-data/does-not-exist-ave.fif")) == AnalyzeFileKind::Unknown);

    const std::vector<std::pair<std::string, AnalyzeFileKind>> files = {
        {"mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif", AnalyzeFileKind::Raw},
        {"mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif", AnalyzeFileKind::Evoked},
        {"mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif", AnalyzeFileKind::Covariance},
        {"mne-cpp-test-data/MEG/sample/all-trans.fif", AnalyzeFileKind::Transform},
        {"mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif", AnalyzeFileKind::Forward},
        {"mne-cpp-test-data/Result/icp-trans.fif", AnalyzeFileKind::Transform},
        {"mne-cpp-test-data/Result/parity/compute_raw_inverse/ref-lh.stc", AnalyzeFileKind::SourceEstimate},
        {"mne-cpp-test-data/subjects/sample/bem/sample-oct-6-src.fif", AnalyzeFileKind::SourceSpace},
        {"mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif", AnalyzeFileKind::Bem},
        {"mne-cpp-test-data/subjects/sample/bem/sample-5120-bem-sol.fif", AnalyzeFileKind::BemSolution},
        {"mne-cpp-test-data/subjects/sample/bem/sample-inner_skull-5120.surf", AnalyzeFileKind::Surface},
        {"mne-cpp-test-data/subjects/sample/surf/lh.white", AnalyzeFileKind::Surface},
        {"mne-cpp-test-data/subjects/sample/label/lh.aparc.annot", AnalyzeFileKind::Annotation},
        {"mne-cpp-test-data/subjects/sample/label/lh.V1.label", AnalyzeFileKind::Label},
        {"mne-cpp-test-data/BIDS/sub-01/ses-01/ieeg/sub-01_ses-01_electrodes.tsv", AnalyzeFileKind::Electrodes},
        {"mne-cpp-test-data/EEG/test_reduced.edf", AnalyzeFileKind::Raw},
    };
    for (const auto& [file, kind] : files) {
        const AnalyzeFileKind found = detect_analyze_file_kind(data(file));
        if (found != kind) {
            std::fprintf(stderr, "%s: %s instead of %s\n", file.c_str(), std::string(analyze_file_kind_name(found)).c_str(), std::string(analyze_file_kind_name(kind)).c_str());
        }
        CHECK(found == kind);
    }
    CHECK(detect_analyze_file_kind(resource_path("mne_scan/setups/scan_dspm.mna")) == AnalyzeFileKind::Project);
    CHECK(detect_analyze_file_kind(resource_path("mne_scan/images/mne_scan_logo_128.png")) == AnalyzeFileKind::Image);
    // BrainVision recordings are raw data too, as EDF
    CHECK(detect_analyze_file_kind(data("mne-cpp-test-data/BIDS/sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_ieeg.vhdr")) == AnalyzeFileKind::Raw);
}

//=============================================================================================================

/** Reads a file of each kind and compares what the inspector reports with what MNE-Python reads. */
void test_reports(const std::filesystem::path& dir)
{
    const JSONDocument oracle = read_json(std::filesystem::path(DATA_DIR) / "file_oracle.json");
    CHECK(oracle.is_object());
    const auto open = [](const std::string& relative, AnalyzeFileKind kind = AnalyzeFileKind::Unknown) -> AnalyzeFileContent {
        Expected<AnalyzeFileContent> read = read_analyze_file(data(relative), kind);
        if (!read) {
            std::fprintf(stderr, "%s: %s\n", relative.c_str(), read.error().what());
            ++g_failures;
            return {};
        }
        CHECK(read->report.structure.count() > 1 || read->report.facts.size() > 2);
        return std::move(*read);
    };
    const auto expect = [&oracle](const std::string& file) {
        return oracle.object()[file].to_object(JSONObject());
    };

    {
        const std::string file = "mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
        const JSONObject want = expect(file);
        const AnalyzeFileContent raw = open(file);
        CHECK(raw.kind == AnalyzeFileKind::Raw && raw.info);
        CHECK(std::ssize(raw.report.channels) == want["nchan"].to_integer());
        CHECK(leading(raw.report.fact("Channels")) == want["nchan"].to_integer());
        CHECK(raw.info && near(raw.info->sfreq, want["sfreq"].to_double(), 1e-3));
        CHECK(raw.raw_samples && (*raw.raw_samples)[0] == want["first_samp"].to_integer());
        CHECK(raw.raw_samples && (*raw.raw_samples)[1] - (*raw.raw_samples)[0] + 1 == want["n_times"].to_integer());
        CHECK(leading(raw.report.fact("Digitizer points")) == want["dig"].to_integer());
        CHECK(std::ranges::count_if(raw.report.channels, [](const AnalyzeChannel& c) { return c.bad; }) == want["bads"].to_integer());
        // Positions carry their frame: MEG in device, EEG in head, the device to head transform named
        CHECK(std::ranges::any_of(raw.report.frames, [](const auto& f) { return f.first == "MEG sensors" && f.second == "device"; }));
        CHECK(std::ranges::any_of(raw.report.frames, [](const auto& f) { return f.first == "EEG electrodes" && f.second == "head"; }));
        CHECK(std::ranges::any_of(raw.report.frames, [](const auto& f) { return f.first == "Device to head transform"; }));
        // The FIFF tag tree: measurement info inside the measurement, the data buffers as one run
        CHECK(raw.report.format == "FIFF");
        CHECK(find_node(raw.report.structure, "measurement") != nullptr && find_node(raw.report.structure, "meas. info") != nullptr);
        const AnalyzeFileContent dig = open(file, AnalyzeFileKind::Digitizer);
        CHECK(dig.digitizer && std::ssize(*dig.digitizer) == want["dig"].to_integer());
        CHECK(leading(dig.report.fact("Cardinal")) == want["dig_cardinal"].to_integer() && leading(dig.report.fact("HPI coils")) == want["dig_hpi"].to_integer());
        CHECK(leading(dig.report.fact("EEG")) == want["dig_eeg"].to_integer() && leading(dig.report.fact("Extra (head shape)")) == want["dig_extra"].to_integer());
    }
    {
        const std::string file = "mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif";
        const JSONObject want = expect(file);
        const AnalyzeFileContent evoked = open(file);
        CHECK(evoked.evoked && std::ssize(evoked.evoked->evoked) == std::ssize(want["conditions"].to_array()));
        for (std::size_t i = 0; evoked.evoked && i < evoked.evoked->evoked.size(); ++i) {
            CHECK(evoked.evoked->evoked[i].comment == want["conditions"].to_array().at(i).to_std_string());
            CHECK(evoked.evoked->evoked[i].nave == want["nave"].to_array().at(i).to_integer());
            CHECK(leading(evoked.report.fact(evoked.evoked->evoked[i].comment)) == want["nave"].to_array().at(i).to_integer());
        }
        CHECK(leading(evoked.report.fact("Channels")) == want["nchan"].to_integer());
        CHECK(evoked.evoked && near(evoked.evoked->evoked[0].times(0) * 1000.0, want["tmin_ms"].to_double(), 1e-3));
    }
    {
        const std::string file = "mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif";
        const AnalyzeFileContent cov = open(file);
        CHECK(leading(cov.report.fact("Channels")) == expect(file)["nchan"].to_integer());
        CHECK(leading(cov.report.fact("Degrees of freedom")) == expect(file)["nfree"].to_integer());
    }
    {
        const std::string file = "mne-cpp-test-data/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        const AnalyzeFileContent fwd = open(file);
        CHECK(leading(fwd.report.fact("Sources")) == expect(file)["nsource"].to_integer());
        CHECK(leading(fwd.report.fact("Channels")) == expect(file)["nchan"].to_integer());
        CHECK(fwd.report.fact("Coordinate frame") == "head");
    }
    {
        const std::string file = "MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif";
        const AnalyzeFileContent inv = open(file);
        const JSONObject want = expect(file);
        CHECK(leading(inv.report.fact("Sources")) == want["nsource"].to_integer());
        CHECK(leading(inv.report.fact("Channels")) == want["nchan"].to_integer());
        // How it was made (IN-007): loose 0.2, depth weights, the rank of the whitened gain, the noise covariance's
        // rank and the projectors, as MNE-Python reads them
        CHECK(inv.report.fact("Loose") == std::format("{:g}", want["loose"].to_double()));
        CHECK(inv.report.fact("Depth weighting") == std::format("yes, weights {:.3g} to {:.3g}", want["depth"][0].to_double(), want["depth"][1].to_double()));
        CHECK(inv.report.fact("Rank") == std::format("{} of {}", want["rank"].to_integer(), want["nchan"].to_integer()));
        CHECK(inv.report.fact("Noise covariance").contains(std::format("rank {}", want["noise_rank"].to_integer())));
        CHECK(inv.report.fact("Projectors").starts_with(std::format("{}: {}", want["projs"].to_array().size(), want["projs"][0].to_std_string())));
    }
    {
        const std::string file = "mne-cpp-test-data/subjects/sample/bem/sample-oct-6-src.fif";
        const JSONObject want = expect(file);
        const AnalyzeFileContent src = open(file);
        CHECK(src.report.fact("Left hemisphere") == std::format("{} of {} vertices", want["nuse"].to_array().at(0).to_integer(), want["np"].to_array().at(0).to_integer()));
        CHECK(src.report.fact("Right hemisphere") == std::format("{} of {} vertices", want["nuse"].to_array().at(1).to_integer(), want["np"].to_array().at(1).to_integer()));
        CHECK(std::ranges::any_of(src.report.frames, [](const auto& f) { return f.second == "MRI (surface RAS)"; }));
    }
    {
        const std::string file = "mne-cpp-test-data/Result/parity/compute_raw_inverse/ref-lh.stc";
        const JSONObject want = expect(file);
        const AnalyzeFileContent stc = open(file);
        CHECK(stc.hemisphere == 0 && leading(stc.report.fact("Sources")) == want["lh_vertices"].to_integer());
        CHECK(leading(stc.report.fact("Samples")) == want["n_times"].to_integer());
        CHECK(stc.estimate && near(stc.estimate->tmin * 1000.0, want["tmin_ms"].to_double(), 1e-3) && near(stc.estimate->tstep * 1000.0, want["tstep_ms"].to_double(), 1e-4));
    }
    {
        const std::string file = "mne-cpp-test-data/subjects/sample/surf/lh.white";
        const AnalyzeFileContent surface = open(file);
        CHECK(leading(surface.report.fact("Vertices")) == expect(file)["vertices"].to_integer());
        CHECK(leading(surface.report.fact("Triangles")) == expect(file)["triangles"].to_integer());
        CHECK(surface.hemisphere == 0 && surface.report.frames.front().second == "MRI (surface RAS)");
    }
    {
        const std::string file = "mne-cpp-test-data/subjects/sample/label/lh.aparc.annot";
        const AnalyzeFileContent annotation = open(file);
        CHECK(leading(annotation.report.fact("Vertices")) == expect(file)["vertices"].to_integer());
        CHECK(leading(annotation.report.fact("Labels")) == expect(file)["labels"].to_integer());
        CHECK(find_node(annotation.report.structure, "superiortemporal") != nullptr);
    }
    {
        const std::string file = "mne-cpp-test-data/subjects/sample/label/lh.V1.label";
        const AnalyzeFileContent label = open(file);
        CHECK(leading(label.report.fact("Vertices")) == expect(file)["vertices"].to_integer());
        CHECK(label.hemisphere == 0);
    }
    for (const std::string file : {"mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif", "mne-cpp-test-data/subjects/sample/bem/sample-5120-bem-sol.fif",
                                   "mne-cpp-test-data/subjects/sample/bem/sample-1280-1280-1280-bem.fif"}) {
        const JSONObject want = expect(file);
        const AnalyzeFileContent bem = open(file);
        CHECK(bem.bem && std::ssize(*bem.bem) == std::ssize(want["np"].to_array()));
        CHECK(leading(bem.report.fact("Surfaces")) == std::ssize(want["np"].to_array()));
        std::size_t i = 0;
        for (const BEMSurface& surface : bem.bem ? *bem.bem : BEMSurfaceSet()) {
            CHECK(surface.np == want["np"].to_array().at(i).to_integer() && surface.ntri == want["ntri"].to_array().at(i).to_integer());
            // The conductivity of each compartment (IN-007), as mne.read_bem_surfaces reads it
            CHECK(near(surface.sigma, want["sigma"].to_array().at(i).to_double(), 1e-7));
            CHECK(bem.report.fact(BEMSurface::id_name(surface.id)).ends_with(std::format("conductivity {:g} S/m", surface.sigma)));
            ++i;
        }
    }
    {
        const std::string file = "MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif";
        const JSONObject want = expect(file);
        const AnalyzeFileContent trans = open(file);
        CHECK(trans.transform && trans.transform->from == want["from"].to_integer() && trans.transform->to == want["to"].to_integer());
        for (int k = 0; trans.transform && k < 3; ++k) {
            CHECK(near(trans.transform->trans(k, 3) * 1000.0, want["translation_mm"].to_array().at(static_cast<std::size_t>(k)).to_double(), 1e-3));
        }
        CHECK(trans.report.fact("From") == "head" && trans.report.fact("To") == "MRI (surface RAS)");
    }
    {
        const std::string file = "MNE-sample-data/MEG/sample/sample_audvis_set1.dip";
        const JSONObject want = expect(file);
        const AnalyzeFileContent dip = open(file);
        CHECK(dip.dipoles && dip.dipoles->size() == want["count"].to_integer());
        CHECK(dip.dipoles && near((*dip.dipoles)[0].time * 1000.0, want["first_ms"].to_double(), 1e-3));
        CHECK(dip.report.fact("Best goodness of fit") == std::format("{:.1f} %", want["best_gof"].to_double()));
        CHECK(dip.report.frames.front().second == "head");
        // The same dipoles in xfit's binary format, written by MNE-Python, read as MNE-Python reads them back
        const JSONObject bin = expect("sample_audvis_set1.bdip");
        CHECK(detect_analyze_file_kind(std::filesystem::path(DATA_DIR) / "sample_audvis_set1.bdip") == AnalyzeFileKind::Dipoles);
        Expected<AnalyzeFileContent> bdip = read_analyze_file(std::filesystem::path(DATA_DIR) / "sample_audvis_set1.bdip");
        CHECK(bdip && bdip->dipoles && bdip->dipoles->size() == bin["count"].to_integer() && bdip->report.format == "Dipoles (.bdip, xfit)");
        if (bdip && bdip->dipoles && bdip->dipoles->size() > 0) {
            const ECD& first = (*bdip->dipoles)[0];
            CHECK(near(first.time * 1000.0, bin["first_ms"].to_double(), 1e-3));
            for (int k = 0; k < 3; ++k) {
                CHECK(near(first.rd[k] * 1000.0, bin["first_pos_mm"].to_array().at(static_cast<std::size_t>(k)).to_double(), 1e-3));
            }
            CHECK(near(first.Q.norm() * 1e9, bin["first_amplitude_nam"].to_double(), 1e-3));
            CHECK(bdip->report.fact("Best goodness of fit") == std::format("{:.1f} %", bin["best_gof"].to_double()));
            // Equal to the text file it was written from
            for (int i = 0; dip.dipoles && i < dip.dipoles->size() && i < bdip->dipoles->size(); ++i) {
                CHECK(((*dip.dipoles)[i].rd - (*bdip->dipoles)[i].rd).norm() < 1e-6f && std::abs((*dip.dipoles)[i].good - (*bdip->dipoles)[i].good) < 1e-6f);
            }
        }
        CHECK(Dipole::read_dipoles_bdip(std::filesystem::path(DATA_DIR) / "file_oracle.json").size() == 0);
    }
    {
        const std::string file = "MNE-sample-data/subjects/sample/mri/T1.mgz";
        const JSONObject want = expect(file);
        const AnalyzeFileContent t1 = open(file);
        CHECK(t1.volume && t1.volume->width == want["shape"].to_array().at(0).to_integer() && t1.volume->depth == want["shape"].to_array().at(2).to_integer());
        CHECK(t1.volume && near(t1.volume->xsize, want["zooms"].to_array().at(0).to_double(), 1e-6));
    }
    {
        const std::string file = "mne-cpp-test-data/BIDS/sub-01/ses-01/ieeg/sub-01_ses-01_electrodes.tsv";
        const AnalyzeFileContent electrodes = open(file);
        CHECK(electrodes.electrodes && std::ssize(electrodes.electrodes->contacts()) == expect(file)["contacts"].to_integer());
        CHECK(!electrodes.electrode_frame.empty());
    }
    // Contact values and a CSV of electrodes, as the former MNE Inspect read them
    {
        std::ofstream(dir / "values.csv") << "name,value\nLA1,1.5\nLA2,-2\n";
        std::ofstream(dir / "contacts.csv") << "# name,x,y,z,lead,type\nLA1,0.01,0.02,0.03,LA,depth\nLA2,0.012,0.02,0.03,LA,depth\nG1,0.05,0,0.06,G,grid\n";
        std::ofstream(dir / "broken.csv") << "LA1,one\n";
        Expected<AnalyzeFileContent> values = read_analyze_file(dir / "values.csv");
        CHECK(values && values->kind == AnalyzeFileKind::ContactValues && values->contact_values->size() == 2 && values->contact_values->at("LA2") == -2.0f);
        Expected<AnalyzeFileContent> contacts = read_analyze_file(dir / "contacts.csv");
        CHECK(contacts && contacts->kind == AnalyzeFileKind::Electrodes && contacts->electrodes->contacts().size() == 3 && contacts->electrodes->leads().size() == 2);
        CHECK(contacts && near(contacts->electrodes->contacts()[0].position.z(), 0.03, 1e-6) && contacts->electrode_frame == "mri");
        CHECK(!read_analyze_file(dir / "broken.csv", AnalyzeFileKind::ContactValues).has_value());
        CHECK(!read_analyze_file(dir / "broken.csv").has_value());
        CHECK(!read_analyze_file(dir / "missing.fif").has_value());
    }
    // A camera frame and an MNA project of MNE Scan with its document tree
    {
        Expected<AnalyzeFileContent> image = read_analyze_file(resource_path("mne_scan/images/mne_scan_logo_128.png"));
        CHECK(image && image->image && image->image->width() == 128 && image->report.fact("Pixels") == "128 \xC3\x97 128");
        Expected<AnalyzeFileContent> project = read_analyze_file(resource_path("mne_scan/setups/scan_dspm.mna"));
        CHECK(project && project->project && project->report.fact("Name") == "Auditory Source Estimate");
        CHECK(project && project->report.format == "MNA (JSON, .mna)" && find_node(project->report.structure, "setups") != nullptr);
    }
    // A FIFF file of no kind MNE Analyze reads still shows its structure: a measurement block of nothing it reads
    {
        const std::filesystem::path empty = dir / "nothing.fif";
        {
            std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(empty);
            CHECK(stream != nullptr);
            stream->start_block(FIFFB_MEAS);
            stream->end_block(FIFFB_MEAS);
            stream->end_file();
            stream->close();
        }
        Expected<AnalyzeFileContent> unknown = read_analyze_file(empty);
        CHECK(unknown && unknown->kind == AnalyzeFileKind::Unknown && unknown->report.structure.count() > 1);
        const JSONObject json = unknown ? unknown->report.to_json() : JSONObject();
        CHECK(json["kind"].to_string() == "unknown" && json["structure"]["children"].to_array().size() > 0);
    }
}

//=============================================================================================================

/**
 * A dipole file opened is the dipoles of the session while it has none (IN-010): analyze.dipoles.list lists them, the
 * best selected - 34 dipoles of sample_audvis_set1.dip, the best #18 at 70 ms with 60.9 % (mne.read_dipole).
 */
void test_dipole_file_session()
{
    AnalyzeSession session;
    const Expected<std::vector<std::string>> opened = session.open_file(data("MNE-sample-data/MEG/sample/sample_audvis_set1.dip"));
    CHECK(opened.has_value());
    const AnalyzeDipoles* dipoles = session.dipoles();
    CHECK(dipoles != nullptr && dipoles->set.size() == 34 && dipoles->method == "file" && dipoles->selected == 18 && dipoles->best() == 18);
    CHECK(dipoles != nullptr && near(dipoles->set[18].time, 0.070, 1e-6) && near(dipoles->set[18].good, 0.609, 1e-3));
}

//=============================================================================================================

/**
 * Epochs, events and projectors (IN-002): by name and, named otherwise, by their blocks - epochs were taken for
 * digitizer points by the Isotrak block of their measurement info - and read as MNE-Python reads them
 * (mne.read_epochs: 21 epochs of 24 channels, 4 event ids, bads MEG 2443 and EEG 053; mne.read_proj: 6;
 * mne.read_events: 320). Text tables of
 * other programs are no electrodes or contact values.
 */
void test_epochs_events_projectors(const std::filesystem::path& dir)
{
    const std::filesystem::path epochs = std::filesystem::path(DATA_DIR).parent_path().parent_path() / "test_io_epochs_python" / "data" / "sample-epo.fif";
    const std::filesystem::path projectors = data("MNE-sample-data/MEG/sample/sample_audvis_ecg-proj.fif");
    const std::filesystem::path events = data("MNE-sample-data/MEG/sample/sample_audvis_raw-eve.fif");
    std::filesystem::copy_file(epochs, dir / "epochs.fif", std::filesystem::copy_options::overwrite_existing);
    std::filesystem::copy_file(projectors, dir / "ssp.fif", std::filesystem::copy_options::overwrite_existing);
    std::filesystem::copy_file(events, dir / "triggers.fif", std::filesystem::copy_options::overwrite_existing);
    for (const auto& [file, kind] : std::vector<std::pair<std::filesystem::path, AnalyzeFileKind>>{{epochs, AnalyzeFileKind::Epochs},
                                                                                                   {dir / "epochs.fif", AnalyzeFileKind::Epochs},
                                                                                                   {projectors, AnalyzeFileKind::Projectors},
                                                                                                   {dir / "ssp.fif", AnalyzeFileKind::Projectors},
                                                                                                   {events, AnalyzeFileKind::Events},
                                                                                                   {dir / "triggers.fif", AnalyzeFileKind::Events}}) {
        const AnalyzeFileKind found = detect_analyze_file_kind(file);
        if (found != kind) {
            std::fprintf(stderr, "%s: %s instead of %s\n", utf8_from_path(file).c_str(), std::string(analyze_file_kind_name(found)).c_str(), std::string(analyze_file_kind_name(kind)).c_str());
        }
        CHECK(found == kind);
    }
    Expected<AnalyzeFileContent> read = read_analyze_file(dir / "epochs.fif");
    CHECK(read && read->epochs && read->epochs->epochs.size() == 21 && read->epochs->info.nchan == 24 && read->epochs->eventId.size() == 4);
    CHECK(read && read->report.fact("Epochs") == "21" && read->info && read->report.fact("Bad channels") == "MEG 2443, EEG 053");
    read = read_analyze_file(dir / "ssp.fif");
    CHECK(read && read->projectors && read->projectors->size() == 6 && read->report.fact("Projectors") == "6");
    CHECK(read && read->report.fact("ECG-eeg-999--0.200-0.400-PCA-01") == "59 channels");
    read = read_analyze_file(dir / "triggers.fif");
    CHECK(read && read->events && read->events->num_events() == 320 && read->report.fact("Events") == "320");

    // Columns of numbers of other programs (ARTEMIS123, EGI, BOXY) are no table of contacts; a text file needs a
    // header naming its columns
    std::ofstream(dir / "artemis.txt") << "-1842.68\t-1389.27\t-980.28\t-673.02\n-1841.72\t-1388.57\t-979.59\t-671.94\n";
    std::ofstream(dir / "boxy.txt") << "<start main header>\nProject Name\tInfant_Social\n";
    std::ofstream(dir / "values.txt") << "LA1\t1.5\nLA2\t-2\n";
    std::ofstream(dir / "contacts.txt") << "name\tx\ty\tz\nLA1\t0.01\t0.02\t0.03\n";
    std::ofstream(dir / "numbers.csv") << "1,0.01,0.02,0.03\n2,0.01,0.02,0.04\n";
    CHECK(detect_analyze_file_kind(dir / "artemis.txt") == AnalyzeFileKind::Unknown);
    CHECK(detect_analyze_file_kind(dir / "boxy.txt") == AnalyzeFileKind::Unknown);
    CHECK(detect_analyze_file_kind(dir / "values.txt") == AnalyzeFileKind::Unknown);
    CHECK(detect_analyze_file_kind(dir / "contacts.txt") == AnalyzeFileKind::Electrodes);
    CHECK(detect_analyze_file_kind(dir / "numbers.csv") == AnalyzeFileKind::Unknown);

    // Found by reading MNE-Python's testing and sample data through MNE Inspect's readers (IN-001): NIRx names its
    // configuration .set, which is no EEGLAB MAT-file; the BEM surfaces of watershed_bem (*.surf) have no hemisphere
    // and read as mne.read_surface reads them (2562 vertices, 5120 triangles); the colour table of an annotation
    // with an alpha of 255 (fsaverage's PALS_B12) gives the label ids nibabel's read_annot gives (R + G 2^8 + B 2^16:
    // every one of the 163842 vertices labelled, 141 labels)
    std::ofstream(dir / "NIRS-2020-12-02_021.set") << "raw_data_name='NIRS-2020-12-02_021';\nSubject=1\n";
    CHECK(detect_analyze_file_kind(dir / "NIRS-2020-12-02_021.set") == AnalyzeFileKind::Unknown);
    Expected<AnalyzeFileContent> skull = read_analyze_file(data("mne-cpp-test-data/subjects/sample/bem/sample-inner_skull-5120.surf"));
    CHECK(skull && skull->kind == AnalyzeFileKind::Surface && skull->report.fact("Vertices") == "2562" && skull->report.fact("Triangles") == "5120");
    Expected<AnalyzeFileContent> lobes = read_analyze_file(data("MNE-sample-data/subjects/fsaverage/label/lh.PALS_B12_Lobes.annot"));
    CHECK(lobes && lobes->annotation && lobes->report.fact("Labels") == "141");
    if (lobes && lobes->annotation) {
        const Eigen::VectorXi ids = lobes->annotation->getColortable().getLabelIds();
        const Eigen::VectorXi labels = lobes->annotation->getLabelIds();
        CHECK(labels.size() == 163842 && std::ranges::all_of(labels, [&ids](int label) { return (ids.array() == label).any(); }));
    }
}

//=============================================================================================================

void test_projects(const std::filesystem::path& dir)
{
    AnalyzeSession session;
    Expected<std::vector<std::string>> opened = session.open_file(data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif"));
    CHECK(opened && opened->size() == 1);
    CHECK(session.open_file(data("mne-cpp-test-data/subjects/sample/label/lh.aparc.annot")).has_value());
    // A referencing .mna and an embedding .mnx
    CHECK(session.write_project(dir / "session.mna").has_value());
    CHECK(session.write_project(dir / "session.mnx").has_value());
    for (const char* name : {"session.mna", "session.mnx"}) {
        AnalyzeSession other;
        Expected<std::vector<std::string>> project = other.open_file(dir / name);
        CHECK(project && project->size() == 3);
        CHECK(other.latest(AnalyzeFileKind::Project) != nullptr && other.latest(AnalyzeFileKind::Evoked) != nullptr && other.latest(AnalyzeFileKind::Annotation) != nullptr);
        CHECK(other.latest(AnalyzeFileKind::Evoked) && other.latest(AnalyzeFileKind::Evoked)->project == project->front());
        // The files of a project close with it
        CHECK(other.close_file(project->front()) && other.files().empty());
    }
    AnalyzeSession processed;
    const auto raw = processed.open_file(data("mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif"));
    CHECK(raw && raw->size() == 1);
    if (raw && !raw->empty()) {
        const JSONArray nodes{JSONObject{{"op_type", "analyze.preprocess.filter"}, {"attributes", JSONObject{{"h_freq", 30.0}}}}};
        processed.set_processing(raw->front(), nodes);
        AnalyzeSession restored;
        CHECK(restored.from_json(processed.to_json()).empty());
        CHECK(restored.latest(AnalyzeFileKind::Raw) && restored.latest(AnalyzeFileKind::Raw)->processing == nodes);
        for (const char* name : {"processed.mna", "processed.mnx"}) {
            CHECK(processed.write_project(dir / name).has_value());
            AnalyzeSession reopened;
            CHECK(reopened.open_file(dir / name).has_value());
            CHECK(reopened.latest(AnalyzeFileKind::Raw) && reopened.latest(AnalyzeFileKind::Raw)->processing == nodes);
        }
    }
    AnalyzeSession branched;
    const auto inverse = branched.open_file(data("MNE-sample-data/MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif"));
    CHECK(inverse.has_value());
    if (inverse) {
        const JSONArray graph{JSONObject{{"id", "average"}, {"op_type", "analyze.evoked.average"}},
                              JSONObject{{"op_type", "analyze.inverse.make"}, {"inputs", JSONArray{JSONObject{{"name", "measurement"}, {"source_node", "average"}}}}}};
        branched.set_processing(inverse->front(), graph);
        for (const char* name : {"branch.mna", "branch.mnx"}) {
            CHECK(branched.write_project(dir / name).has_value());
            AnalyzeSession reopened;
            CHECK(reopened.open_file(dir / name).has_value());
            CHECK(reopened.latest(AnalyzeFileKind::Inverse) && reopened.latest(AnalyzeFileKind::Inverse)->processing == graph && !reopened.estimate());
        }
    }
    // A file written again since it was opened is read again when it is opened again, and is the one opened last
    // (a BEM solution made again with other conductivities was the stale one); unchanged, it is not read again
    const std::filesystem::path copied = dir / "again-ave.fif";
    std::filesystem::copy_file(data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif"), copied, std::filesystem::copy_options::overwrite_existing);
    AnalyzeSession reread;
    const Expected<std::vector<std::string>> first = reread.open_file(copied);
    CHECK(first && reread.open_file(data("mne-cpp-test-data/subjects/sample/label/lh.aparc.annot")).has_value());
    const AnalyzeSession::File* read = first ? reread.file(first->front()) : nullptr;
    const AnalyzeFileContent* content = read != nullptr ? read->content.get() : nullptr;
    const Expected<std::vector<std::string>> same = reread.open_file(copied);
    CHECK(same && first && *same == *first && reread.file(first->front())->content.get() == content && reread.files().back().id != first->front());
    std::filesystem::last_write_time(copied, std::filesystem::last_write_time(copied) + std::chrono::seconds(10));
    const Expected<std::vector<std::string>> changed = reread.open_file(copied);
    CHECK(changed && first && *changed == *first && reread.files().size() == 2 && reread.files().back().id == first->front());
    CHECK(first && reread.file(first->front())->content.get() != content && reread.latest(AnalyzeFileKind::Evoked) != nullptr);
    // Closed by an undo and opened again by its redo, a file keeps its id (agents and later steps name it by it)
    CHECK(first && reread.close_file(first->front()) && reread.file(first->front()) == nullptr);
    const Expected<std::vector<std::string>> reopened = first ? reread.reopen_file(copied, first->front()) : Expected<std::vector<std::string>>{};
    CHECK(reopened && first && reopened->front() == first->front() && reread.file(first->front()) != nullptr);
    const Expected<std::vector<std::string>> fresh = reread.open_file(data("mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif"));
    CHECK(fresh && first && fresh->front() != first->front());
    CHECK(analyze_kind_of_role(ProjectFileRole::Evoked) == AnalyzeFileKind::Evoked && analyze_role_of_kind(AnalyzeFileKind::Bem) == ProjectFileRole::Bem);
    CHECK(analyze_role_of_kind(AnalyzeFileKind::Image) == ProjectFileRole::Custom);
    // An opened project keeps its metadata and the files of roles MNE Analyze does not show
    Project base;
    base.name = "Study";
    Subject subject;
    subject.id = "s01";
    Session visit;
    visit.id = "v1";
    Recording recording;
    recording.id = "r1";
    ProjectFileRef events;
    events.role = ProjectFileRole::Event;
    events.path = utf8_from_path(data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif"));
    recording.files.push_back(events);
    visit.recordings.push_back(recording);
    subject.sessions.push_back(visit);
    base.subjects.push_back(subject);
    const Project written = build_analyze_export_project(base, {AnalyzeExportFile{data("mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif"), ProjectFileRole::Covariance}},
                                                         dir / "study.mna", false);
    CHECK(written.name == "Study" && written.subjects[0].sessions[0].recordings[0].files.size() == 2);
    std::vector<std::string> missing;
    Project broken = base;
    broken.subjects[0].sessions[0].recordings[0].files[0].path = "nowhere.fif";
    CHECK(resolve_analyze_project_files(broken, dir / "study.mna", dir / "x", &missing).empty() && missing.size() == 1);
    CHECK(analyze_project_extraction_root(base).filename() == "mne_analyze_study");
}

//=============================================================================================================

void test_mri_planes()
{
    CHECK(!AnalyzeMriPlanes(nullptr).valid());
    auto volume = std::make_shared<MRIVolume>();
    if (!volume->read(utf8_from_path(data("MNE-sample-data/subjects/sample/mri/T1.mgz")))) {
        std::fprintf(stderr, "T1.mgz does not read\n");
        ++g_failures;
        return;
    }
    const AnalyzeMriPlanes planes(volume);
    CHECK(planes.valid() && near(planes.half_size(), 0.128, 1e-9));
    // A point maps to the voxel of vox2ras-tkr's inverse, and every plane puts it where its image says
    const Eigen::Vector3d point(-0.047, 0.0069, 0.0637);
    const std::optional<Eigen::Vector3i> voxel = planes.voxel_of(point);
    const Eigen::Vector4d expected = volume->computeVox2RasTkr().cast<double>().inverse() * point.homogeneous();
    CHECK(voxel && voxel->x() == std::lround(expected.x()) && voxel->y() == std::lround(expected.y()) && voxel->z() == std::lround(expected.z()));
    for (const AnalyzeMriPlanes::Plane plane : {AnalyzeMriPlanes::Plane::Axial, AnalyzeMriPlanes::Plane::Coronal, AnalyzeMriPlanes::Plane::Sagittal}) {
        const Eigen::Vector2d uv = planes.image_position(plane, point);
        CHECK((planes.point_at(plane, point, uv.x(), uv.y()) - point).norm() < 1e-9);
        const AnalyzeMriPlanes::Slice slice = planes.sample(plane, point, 64);
        CHECK(slice.size == 64 && slice.grey.size() == 64u * 64u);
        CHECK(std::ranges::count_if(slice.grey, [](std::uint8_t g) { return g > 40; }) > 500);
        CHECK(!AnalyzeMriPlanes::name(plane).empty());
    }
    // Neurological convention: the subject's left (x < 0) on the left of the axial and coronal images, anterior up
    // on the axial and on the left of the sagittal image
    CHECK(planes.image_position(AnalyzeMriPlanes::Plane::Axial, {-0.05, 0.0, 0.0}).x() < 0.5);
    CHECK(planes.image_position(AnalyzeMriPlanes::Plane::Axial, {0.0, 0.05, 0.0}).y() < 0.5);
    CHECK(planes.image_position(AnalyzeMriPlanes::Plane::Coronal, {-0.05, 0.0, 0.0}).x() < 0.5);
    CHECK(planes.image_position(AnalyzeMriPlanes::Plane::Sagittal, {0.0, 0.05, 0.0}).x() < 0.5);
    CHECK(!planes.voxel_of({1.0, 1.0, 1.0}).has_value() && !planes.grey_at({1.0, 1.0, 1.0}).has_value());
}

//=============================================================================================================

void set_environment(const char* name, const std::string& value)
{
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    if (value.empty()) {
        unsetenv(name);
    } else {
        setenv(name, value.c_str(), 1);
    }
#endif
}

/** Runs a job and the application's posted tasks until it ended; @return its status. */
viz::JobStatus run_job(viz::Application& application, const std::string& id, const JSONObject& params)
{
    const CommandOutcome started = application.run(id, params);
    if (!started) {
        std::fprintf(stderr, "%s: %s\n", id.c_str(), started.error().message.c_str());
        ++g_failures;
        return {};
    }
    const std::string job = (*started)["job"].to_std_string();
    for (int i = 0; i < 120000; ++i) {
        application.process_posted();
        if (const std::optional<viz::JobStatus> status = application.job(job); status && status->state != viz::JobState::Running) {
            if (status->state == viz::JobState::Failed) {
                std::fprintf(stderr, "%s failed: %s\n", id.c_str(), status->error_message.c_str());
            }
            return *status;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return application.job(job).value_or(viz::JobStatus{});
}

/** The BEM on the MRI (D45): the contours of a surface on the planes, and the scalp of the BEM on the skin of the T1. */
void test_bem_on_mri()
{
    auto volume = std::make_shared<MRIVolume>();
    if (!volume->read(utf8_from_path(data("MNE-sample-data/subjects/sample/mri/T1.mgz")))) {
        ++g_failures;
        return;
    }
    const AnalyzeMriPlanes planes(volume);
    // A sphere of 60 mm around (10, -20, 30) mm cuts each plane through its centre in a circle of 60 mm
    Eigen::MatrixX3d unit;
    Eigen::MatrixX3i tris;
    tessellate_octahedron(5, unit, tris);
    const Eigen::Vector3d centre(0.010, -0.020, 0.030);
    const Eigen::MatrixX3f sphere = ((unit * 0.060).rowwise() + centre.transpose()).cast<float>();
    for (const AnalyzeMriPlanes::Plane plane : {AnalyzeMriPlanes::Plane::Axial, AnalyzeMriPlanes::Plane::Coronal, AnalyzeMriPlanes::Plane::Sagittal}) {
        const std::vector<AnalyzeContourSegment> contour = analyze_plane_contour(planes, plane, centre, sphere, tris);
        CHECK(contour.size() > 100);
        double worst = 0.0;
        for (const AnalyzeContourSegment& segment : contour) {
            for (const Eigen::Vector2d& uv : {segment.from, segment.to}) {
                worst = std::max(worst, std::abs((planes.point_at(plane, centre, uv.x(), uv.y()) - centre).norm() - 0.060));
            }
        }
        CHECK(worst < 0.0005);
        // A plane beyond the sphere does not cut it
        CHECK(analyze_plane_contour(planes, plane, centre + Eigen::Vector3d::Constant(0.07), sphere, tris).empty());
    }
    // The scalp of the sample's BEM lies on the skin of its T1: brighter just inside than just outside
    BEMModelSetup setup;
    const Expected<BEMModel> model = make_bem_model(data("MNE-sample-data/subjects"), "sample", setup);
    CHECK(model && model->surfaces.size() == 3 && model->surfaces[0].id == FIFFV_BEM_SURF_ID_HEAD);
    if (!model) {
        return;
    }
    const BEMSurface& scalp = model->surfaces[0];
    int skin = 0;
    for (int k = 0; k < scalp.np; ++k) {
        const Eigen::Vector3d r = scalp.rr.row(k).cast<double>().transpose();
        const Eigen::Vector3d n = scalp.nn.row(k).cast<double>().transpose();
        const std::optional<std::uint8_t> inside = planes.grey_at(r - 0.004 * n);
        const std::optional<std::uint8_t> outside = planes.grey_at(r + 0.004 * n);
        skin += inside && outside && *inside > *outside + 10 ? 1 : 0;
    }
    std::printf("BEM scalp on the T1: %d of %d vertices brighter inside than outside\n", skin, scalp.np);
    CHECK(skin > scalp.np * 85 / 100);
}

/** The Anatomy step's commands as jobs on the sample subject, and the FreeSurfer steps with a stand-in FreeSurfer. */
void test_anatomy(const std::filesystem::path& dir)
{
    viz::Application application(analyze_application_description(), dir / "anatomy-settings");
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session, data("MNE-sample-data"));
    CHECK(commands.errors().empty());
    set_environment("FREESURFER_HOME", "");
    CHECK(analyze_spacing_file_name("oct6") == "oct-6" && analyze_spacing_file_name("ico4") == "ico-4" && analyze_spacing_file_name("all") == "all");
    const AnalyzeFreeSurfer none = analyze_freesurfer();
    CHECK(none.home.empty() && !none.has("recon-all") && none.explanation().contains("FREESURFER_HOME"));
    CHECK(!none.to_json()["available"].to_bool(true));

    // Nothing without a subject; the step is one of A2's that works
    CHECK(application.run("analyze.anatomy.source_space").error().code == "not_found");
    CHECK(application.run("analyze.anatomy.bem_model").error().code == "not_found");
    CHECK(application.run("analyze.anatomy.bem_solution").error().code == "not_found");
    CHECK(application.run("analyze.anatomy.head").error().code == "not_found");
    CHECK(application.run("analyze.anatomy.watershed").error().code == "not_found");
    CHECK(application.run("analyze.anatomy.recon_all", JSONObject{{"subject", "x"}, {"t1", "x.nii"}}).error().code == "unavailable");
    const auto anatomyStep = std::ranges::find(analyze_steps(), std::string("anatomy"), &AnalyzeStep::id);
    CHECK(anatomyStep != analyze_steps().end() && anatomyStep->available && anatomyStep->package == "A2");
    CHECK(application.registry().find("analyze.anatomy.source_space")->kind == CommandKind::Job);

    const std::filesystem::path subjects = data("MNE-sample-data/subjects");
    CHECK(application.run("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(subjects)}, {"subject", "sample"}}).has_value());
    const CommandOutcome status = application.run("analyze.anatomy.status");
    CHECK(status && (*status)["inputs"]["surf/lh.sphere"].to_bool() && (*status)["source_space"].is_null() && !(*status)["freesurfer"]["available"].to_bool(true));

    // The source space: written, opened and shown on the white matter surface of the Anatomy step
    const viz::JobStatus src = run_job(application, "analyze.anatomy.source_space", JSONObject{{"spacing", "ico3"}, {"file", utf8_from_path(dir / "sample-ico-3-src.fif")}});
    CHECK(src.state == viz::JobState::Done && src.result["hemispheres"].to_array(JSONArray()).size() == 2);
    CHECK(src.result["hemispheres"].to_array(JSONArray()).at(0)["sources"].to_integer() == 642);
    const AnalyzeSession::File* srcFile = session.latest(AnalyzeFileKind::SourceSpace);
    CHECK(srcFile != nullptr && srcFile->id == src.result["id"].to_std_string() && session.selected_file() == srcFile->id);
    CHECK(session.step() == "anatomy" && session.view().surface == "white" && session.view().layers.at("source_space"));
    CHECK(application.run("analyze.anatomy.source_space", JSONObject{{"spacing", "ico3"}, {"file", utf8_from_path(dir / "sample-ico-3-src.fif")}}).error().code == "exists");
    CHECK(run_job(application, "analyze.anatomy.source_space", JSONObject{{"spacing", "ico3"}, {"file", utf8_from_path(dir / "sample-ico-3-src.fif")}, {"overwrite", true}}).state ==
          viz::JobState::Done);

    // The single-layer model of ico grade 3 and its solution, and the dense head surface
    const viz::JobStatus model = run_job(application, "analyze.anatomy.bem_model", JSONObject{{"model", "single-layer"}, {"ico", 3}, {"file", utf8_from_path(dir / "sample-1280-bem.fif")}});
    CHECK(model.state == viz::JobState::Done && model.result["surfaces"].to_array(JSONArray()).size() == 1);
    CHECK(model.result["surfaces"].to_array(JSONArray()).at(0)["triangles"].to_integer() == 1280);
    CHECK(application.run("analyze.anatomy.bem_model", JSONObject{{"conductivity", JSONArray{0.3, 0.006}}, {"file", utf8_from_path(dir / "two.fif")}}).error().code ==
          "invalid_params");
    const viz::JobStatus solved = run_job(application, "analyze.anatomy.bem_solution", JSONObject{});
    CHECK(solved.state == viz::JobState::Done && solved.result["unknowns"].to_integer() == 642);
    CHECK(std::filesystem::exists(dir / "sample-1280-bem-sol.fif") && session.latest(AnalyzeFileKind::BemSolution) != nullptr);
    CHECK(application.run("analyze.anatomy.bem_solution", JSONObject{{"model", utf8_from_path(dir / "none-bem.fif")}}).error().code == "not_found");
    const viz::JobStatus head = run_job(application, "analyze.anatomy.head", JSONObject{{"file", utf8_from_path(dir / "sample-head-dense.fif")}});
    CHECK(head.state == viz::JobState::Done && head.result["vertices"].to_integer() == 267122 && !head.result["mkheadsurf"].to_bool(true));
    const CommandOutcome after = application.run("analyze.anatomy.status");
    CHECK(after && !(*after)["source_space"].is_null() && !(*after)["bem_model"].is_null() && !(*after)["bem_solution"].is_null() && !(*after)["head"].is_null());
    CHECK(application.run("analyze.anatomy.watershed").error().code == "unavailable");

#ifndef _WIN32
    // A stand-in FreeSurfer: its programs make what the real ones make from the sample's surfaces
    const std::filesystem::path home = dir / "freesurfer";
    std::filesystem::create_directories(home / "bin");
    const std::string sample = utf8_from_path(subjects / "sample");
    const auto script = [&home](const std::string& name, const std::string& body) {
        std::ofstream out(home / "bin" / name);
        out << "#!/bin/sh\n"
            << body;
        out.close();
        std::filesystem::permissions(home / "bin" / name, std::filesystem::perms::owner_all);
    };
    // mri_watershed [-h n] [-atlas] -useSRAS -surf <prefix> T1.mgz ws.mgz
    script("mri_watershed", "while [ \"$1\" != \"-surf\" ]; do shift; done\nprefix=\"$2\"\necho \"watershed of $prefix\"\n"
                            "for s in inner_skull outer_skull outer_skin; do cp \"" +
               sample + "/bem/$s.surf\" \"${prefix}_${s}_surface\"; done\n"
                        "cp \"" +
               sample + "/bem/inner_skull.surf\" \"${prefix}_brain_surface\"\n");
    script("mkheadsurf", "cp \"" + sample + "/surf/lh.seghead\" \"$SUBJECTS_DIR/$2/surf/lh.seghead\"\n");
    script("recon-all", "if [ \"$2\" = \"broken\" ]; then echo \"ERROR: no T1\" >&2; exit 3; fi\nmkdir -p \"$SUBJECTS_DIR/$2\"\n"
                        "echo \"#@# Motion Correction\"\necho \"#@# Surf\"\nln -s \"" +
               sample + "/surf\" \"$SUBJECTS_DIR/$2/surf\"\nln -s \"" + sample + "/label\" \"$SUBJECTS_DIR/$2/label\"\n");
    set_environment("FREESURFER_HOME", utf8_from_path(home));
    const AnalyzeFreeSurfer freesurfer = analyze_freesurfer();
    CHECK(freesurfer.has("recon-all") && freesurfer.has("mri_watershed") && freesurfer.has("mkheadsurf") && freesurfer.explanation().empty());

    // A subject of its own, its surfaces linked to the sample's but no scalp and no BEM surfaces
    const std::filesystem::path own = dir / "subjects";
    std::filesystem::create_directories(own / "fake" / "surf");
    for (const char* hemi : {"lh", "rh"}) {
        for (const char* surface : {"pial", "white", "inflated", "sphere"}) {
            std::filesystem::create_symlink(subjects / "sample" / "surf" / std::format("{}.{}", hemi, surface), own / "fake" / "surf" / std::format("{}.{}", hemi, surface));
        }
    }
    std::filesystem::create_directory_symlink(subjects / "sample" / "mri", own / "fake" / "mri");
    std::filesystem::create_directory_symlink(subjects / "sample" / "label", own / "fake" / "label");
    CHECK(application.run("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(own)}, {"subject", "fake"}}).has_value());
    CHECK(application.run("analyze.anatomy.bem_model").error().code == "exists" || run_job(application, "analyze.anatomy.bem_model", JSONObject{}).state == viz::JobState::Failed);

    const viz::JobStatus watershed = run_job(application, "analyze.anatomy.watershed", JSONObject{{"preflood", 25}, {"atlas", true}});
    CHECK(watershed.state == viz::JobState::Done && watershed.result["surfaces"].to_array(JSONArray()).size() == 4);
    CHECK(std::filesystem::exists(own / "fake" / "bem" / "outer_skin.surf") && std::filesystem::exists(own / "fake" / "bem" / "fake-head.fif"));
    CHECK(application.run("analyze.anatomy.watershed").error().code == "exists");
    // With the watershed's surfaces the model of the subject is made
    CHECK(run_job(application, "analyze.anatomy.bem_model", JSONObject{}).state == viz::JobState::Done);
    CHECK(std::filesystem::exists(own / "fake" / "bem" / "fake-5120-5120-5120-bem.fif"));
    // mkheadsurf makes the missing scalp first
    const viz::JobStatus scalp = run_job(application, "analyze.anatomy.head", JSONObject{});
    CHECK(scalp.state == viz::JobState::Done && scalp.result["mkheadsurf"].to_bool());

    // recon-all of a new subject opens it; a failing one says why
    const viz::JobStatus recon = run_job(application, "analyze.anatomy.recon_all",
                                         JSONObject{{"subject", "bert"}, {"t1", utf8_from_path(subjects / "sample" / "mri" / "T1.mgz")}, {"subjects_dir", utf8_from_path(own)}});
    CHECK(recon.state == viz::JobState::Done && recon.result["stages"].to_integer() == 2 && session.subject().name == "bert");
    CHECK(application.run("analyze.anatomy.recon_all", JSONObject{{"subject", "bert"}, {"t1", utf8_from_path(subjects / "sample" / "mri" / "T1.mgz")}}).error().code == "exists");
    CHECK(application.run("analyze.anatomy.recon_all", JSONObject{{"subject", "x"}, {"t1", utf8_from_path(dir / "none.nii")}}).error().code == "not_found");
    const viz::JobStatus broken = run_job(application, "analyze.anatomy.recon_all",
                                          JSONObject{{"subject", "broken"}, {"t1", utf8_from_path(subjects / "sample" / "mri" / "T1.mgz")}, {"subjects_dir", utf8_from_path(own)}});
    CHECK(broken.state == viz::JobState::Failed && broken.error_message.contains("exit code 3"));
    set_environment("FREESURFER_HOME", "");
#endif
}

//=============================================================================================================

void test_signed_colours(viz::Application& application, AnalyzeSession& session);

/** The session and its commands on the sample data: dSPM of the auditory response against MNE-Python, undo and redo. */
void test_sample(const std::filesystem::path& dir)
{
    const JSONDocument oracle = read_json(std::filesystem::path(DATA_DIR) / "analyze_oracle.json");
    viz::Application application(analyze_application_description(), dir / "settings");
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session, data("MNE-sample-data"));
    CHECK(commands.errors().empty());
    CHECK(application.description().accent == viz::ThemeAccent::Magenta);
    for (const std::string& error : commands.errors()) {
        std::fprintf(stderr, "%s\n", error.c_str());
    }
    int changes = 0;
    session.add_listener([&changes](AnalyzeSession::Change) { ++changes; });

    // Nothing to compute yet, and the hints say what is missing; a pick without a subject is refused
    const CommandOutcome nothing = application.run("analyze.results.apply_inverse");
    CHECK(!nothing && nothing.error().code == "not_found" && nothing.error().hint.contains("analyze.file.open"));
    const CommandOutcome noCourses = application.run("analyze.labels.time_courses", JSONObject{{"labels", JSONArray{"superiortemporal-lh"}}});
    CHECK(!noCourses && noCourses.error().code == "not_found" && noCourses.error().hint.contains("analyze.results.apply_inverse"));
    CHECK(application.run("analyze.pick", JSONObject{{"hemisphere", "lh"}, {"vertex", 1}}).error().code == "not_found");
    CHECK(application.run("analyze.results.peak").error().code == "not_found");
    CHECK(application.run("analyze.file.contents").error().code == "not_found");
    CHECK(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(dir / "none.fif")}}).error().code == "io_error");
    CHECK(application.run("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(dir)}, {"subject", "nobody"}}).error().code == "not_found");

    const CommandOutcome sample = application.run("analyze.sample.open");
    CHECK(sample.has_value());
    if (!sample) {
        std::fprintf(stderr, "analyze.sample.open: %s\n", sample.error().message.c_str());
        return;
    }
    CHECK(changes > 0 && session.step() == "results" && session.subject().name == "sample");
    CHECK(session.head_to_mri() && session.head_to_mri_source() == "sample_audvis_raw-trans.fif");

    // The labels of both hemispheres, read into one list as mne.read_labels_from_annot does (the right hemisphere's
    // colours once overflowed a list that held only its own); the estimate in labels of either hemisphere
    const CommandOutcome names = application.run("analyze.labels.list");
    const JSONArray labelNames = names ? (*names)["labels"].to_array(JSONArray()) : JSONArray();
    CHECK(labelNames.size() == 68 && labelNames.at(0).to_std_string() == "bankssts-lh" && labelNames.at(1).to_std_string() == "bankssts-rh" &&
          labelNames.at(67).to_std_string() == "transversetemporal-rh");
    const CommandOutcome courses = application.run("analyze.labels.time_courses", JSONObject{{"labels", JSONArray{"superiortemporal-lh", "superiortemporal-rh"}}, {"modes", JSONArray{"mean", "max"}}});
    CHECK(courses && (*courses)["courses"].to_array(JSONArray()).size() == 4 && session.label_courses() != nullptr && session.label_courses()->courses.allFinite());
    CHECK(session.label_courses() != nullptr && session.label_courses()->sources.size() == 2 && session.label_courses()->sources[0] > 0 && session.label_courses()->sources[1] > 0);
    // An unknown label points to the list of labels, an unknown parcellation or mode says so; nothing changes
    const CommandOutcome nowhere = application.run("analyze.labels.time_courses", JSONObject{{"labels", JSONArray{"nowhere-lh"}}});
    CHECK(!nowhere && nowhere.error().code == "invalid_params" && nowhere.error().hint.contains("analyze.labels.list") && nowhere.error().hint.contains("nowhere-lh"));
    const CommandOutcome noParcellation = application.run("analyze.labels.time_courses", JSONObject{{"labels", JSONArray{"superiortemporal-lh"}}, {"parcellation", "nothing"}});
    CHECK(!noParcellation && noParcellation.error().code == "not_found" && noParcellation.error().hint.contains("parcellation nothing"));
    CHECK(session.label_courses() != nullptr && session.label_courses()->labels.size() == 2);
    CHECK(application.run("edit.undo").has_value() && session.label_courses() == nullptr);
    CHECK(application.run("analyze.step", JSONObject{{"step", "results"}}).has_value());
    // The views face the subject's Talairach-aligned axes, as mne.viz.Brain's: the sample subject's head is pitched by
    // about 23 degrees in the MRI (test_fwd_head_to_mri_fit compares the rotation with MNE-Python's)
    const Eigen::Matrix3d& aligned = session.subject().talairach_rotation;
    CHECK((aligned * aligned.transpose()).isIdentity(1e-9) && aligned.determinant() > 0.0);
    const double pitch = std::atan2(aligned(1, 2), aligned(2, 2)) * 180.0 / std::numbers::pi;
    std::printf("Talairach alignment of sample: pitched by %.1f degrees\n", pitch);
    CHECK(pitch > 20.0 && pitch < 27.0);

    // The peak equals MNE-Python's: sample, time, hemisphere, vertex, aparc label, position and value
    const CommandOutcome peak = application.run("analyze.results.peak");
    CHECK(peak.has_value());
    const JSONValue& want = oracle["peak"];
    const JSONValue got = peak ? *peak : JSONValue();
    std::printf("dSPM peak: MNE-CPP %s %lld '%s' %.4f s value %.4f at (%.2f, %.2f, %.2f) mm; MNE-Python %s %lld '%s' %.4f s value %.4f\n", got["hemisphere"].to_std_string().c_str(),
                static_cast<long long>(got["vertex"].to_integer()), got["label"].to_std_string().c_str(), got["time"].to_double(), got["value"].to_double(),
                got["position_mm"].to_array(JSONArray()).size() == 3 ? got["position_mm"].to_array().at(0).to_double() : 0.0,
                got["position_mm"].to_array(JSONArray()).size() == 3 ? got["position_mm"].to_array().at(1).to_double() : 0.0,
                got["position_mm"].to_array(JSONArray()).size() == 3 ? got["position_mm"].to_array().at(2).to_double() : 0.0, want["hemi"].to_integer() == 0 ? "lh" : "rh",
                static_cast<long long>(want["vertex"].to_integer()), want["label"].to_std_string().c_str(), oracle["peak_time"].to_double(), want["value"].to_double());
    CHECK(got["sample"].to_integer() == oracle["peak_sample"].to_integer());
    CHECK(near(got["time"].to_double(), oracle["peak_time"].to_double(), 1e-6));
    CHECK(got["hemisphere"].to_std_string() == (want["hemi"].to_integer() == 0 ? "lh" : "rh"));
    CHECK(got["vertex"].to_integer() == want["vertex"].to_integer());
    CHECK(got["label"].to_std_string() == want["label"].to_std_string());
    CHECK(near(got["value"].to_double(), want["value"].to_double(), 1e-4 * std::abs(want["value"].to_double())));
    for (std::size_t k = 0; k < 3 && got["position_mm"].to_array(JSONArray()).size() == 3; ++k) {
        CHECK(near(got["position_mm"].to_array().at(k).to_double(), want["position_mm"].to_array().at(k).to_double(), 0.01));
    }
    CHECK(got["frame"].to_std_string() == "MRI (surface RAS)");
    // The auditory response lies on the auditory cortex: superior temporal or transverse temporal gyrus at ~100 ms
    CHECK(got["label"].to_std_string() == "superiortemporal" || got["label"].to_std_string() == "transversetemporal");
    CHECK(got["time"].to_double() > 0.08 && got["time"].to_double() < 0.12);
    // Values of every 100th source at the peak and the automatic thresholds equal MNE-Python's
    const AnalyzeEstimate* estimate = session.estimate();
    CHECK(estimate != nullptr && estimate->stc.data.rows() == oracle["nsource"].to_integer() && estimate->stc.data.cols() == oracle["nsample"].to_integer());
    double worst = 0.0;
    for (const auto& [row, value] : oracle["values_at_peak"].to_object()) {
        if (estimate != nullptr) {
            worst = std::max(worst, std::abs(estimate->stc.data(std::stoi(row), got["sample"].to_integer()) - value.to_double()));
        }
    }
    std::printf("largest difference of the values at the peak: %.3g (peak %.4g)\n", worst, want["value"].to_double());
    CHECK(worst < 1e-4 * want["value"].to_double());
    const std::array<double, 3> limits = session.effective_thresholds();
    for (std::size_t k = 0; k < 3; ++k) {
        CHECK(near(limits.at(k), oracle["clim"].to_array().at(k).to_double(), 1e-3 * oracle["clim"].to_array().at(k).to_double()));
    }
    // dSPM of free orientations is a magnitude: drawn one-sided, as MNE-Python's colormap="auto" draws it
    CHECK(session.view().colormap == "auto" && session.shown_colormap() == "hot");
    // The second hemisphere's largest source at the peak time
    const JSONValue& right = oracle["hemispheres"].to_array().at(1);
    Eigen::Index best = estimate->left_rows;
    for (Eigen::Index r = estimate->left_rows; r < estimate->stc.data.rows(); ++r) {
        if (std::abs(estimate->stc.data(r, got["sample"].to_integer())) > std::abs(estimate->stc.data(best, got["sample"].to_integer()))) {
            best = r;
        }
    }
    CHECK(estimate->stc.vertices[static_cast<std::size_t>(best)].value() == right["vertex"].to_integer());

    // The view went to the peak; the crosshair to its source
    CHECK(near(session.view().time, oracle["peak_time"].to_double(), 1e-6));
    CHECK(near(session.view().crosshair[0] * 1000.0, want["position_mm"].to_array().at(0).to_double(), 0.01));

    // Picking the peak vertex names its label and places it in the T1
    const CommandOutcome picked = application.run("analyze.pick", JSONObject{{"hemisphere", "lh"}, {"vertex", want["vertex"].to_integer()}});
    CHECK(picked && (*picked)["label"].to_std_string() == want["label"].to_std_string() && (*picked)["voxel"].to_array(JSONArray()).size() == 3);
    CHECK(picked && (*picked)["surface"].to_std_string() == "pial" && (*picked)["scanner_ras_mm"].to_array(JSONArray()).size() == 3);
    CHECK(picked && near((*picked)["value"].to_double(), want["value"].to_double(), 1e-3 * want["value"].to_double()));
    // Scanner RAS is surface RAS shifted by the T1's c_ras (MGH header); the voxel rounds by at most half a voxel
    const JSONDocument fileOracle = read_json(std::filesystem::path(DATA_DIR) / "file_oracle.json");
    const JSONValue cRas = fileOracle["MNE-sample-data/subjects/sample/mri/T1.mgz"]["c_ras_mm"];
    for (std::size_t k = 0; picked && k < 3 && (*picked)["scanner_ras_mm"].to_array(JSONArray()).size() == 3; ++k) {
        const double shift = (*picked)["scanner_ras_mm"].to_array().at(k).to_double() - (*picked)["position_mm"].to_array().at(k).to_double();
        CHECK(near(shift, cRas.to_array(JSONArray()).at(k).to_double(), 0.9));
    }
    // A vertex the surfaces do not have: what to give instead, not to open a subject that is open
    const CommandOutcome noVertex = application.run("analyze.pick", JSONObject{{"hemisphere", "rh"}, {"vertex", 999999999}});
    CHECK(noVertex.error().code == "invalid_params" && noVertex.error().hint.contains("analyze.results.peak"));

    // View commands are undoable; invalid ones are refused
    const AnalyzeViewState before = session.view();
    CHECK(application.run("analyze.view.surface", JSONObject{{"surface", "pial"}}).has_value());
    CHECK(application.run("analyze.view.preset", JSONObject{{"preset", "medial"}}).has_value());
    CHECK(application.run("analyze.view.hemisphere", JSONObject{{"hemisphere", "rh"}}).has_value());
    CHECK(application.run("analyze.view.colormap", JSONObject{{"colormap", "mne"}}).has_value());
    CHECK(application.run("analyze.view.time", JSONObject{{"time", 0.05}}).has_value());
    CHECK(application.run("analyze.view.layer", JSONObject{{"layer", "annotation"}, {"visible", true}}).has_value());
    CHECK(application.run("analyze.view.thresholds", JSONObject{{"min", 2.0}, {"mid", 5.0}, {"max", 10.0}}).has_value());
    const CommandOutcome falling = application.run("analyze.view.thresholds", JSONObject{{"min", 5.0}, {"mid", 2.0}, {"max", 10.0}});
    CHECK(falling.error().code == "invalid_params" && !falling.error().hint.empty());
    CHECK(application.run("analyze.view.condition", JSONObject{{"condition", 2}}).has_value());
    CHECK(application.run("analyze.view.condition", JSONObject{{"condition", 9}}).error().code == "invalid_params");
    CHECK(application.run("analyze.view.crosshair", JSONObject{{"x", 10.0}, {"y", 20.0}, {"z", 30.0}}).has_value());
    CHECK(application.run("analyze.view.surface", JSONObject{{"surface", "flat"}}).error().code == "invalid_params");
    const AnalyzeViewState& view = session.view();
    CHECK(view.surface == "pial" && view.preset == "medial" && view.hemisphere == "rh" && view.colormap == "mne" && near(view.time, 0.05, 1e-12));
    CHECK(view.layers.at("annotation") && !view.auto_thresholds && session.effective_thresholds()[1] == 5.0 && view.condition == 2);
    CHECK(near(view.crosshair[2], 0.03, 1e-12));
    for (int i = 0; i < 9; ++i) {
        CHECK(application.run("edit.undo").has_value());
    }
    CHECK(session.view().to_json() == before.to_json());
    CHECK(application.run("edit.redo").has_value() && session.view().surface == "pial");
    const CommandOutcome state = application.run("analyze.view.state");
    CHECK(state && (*state)["surface"].to_std_string() == "pial" && (*state)["thresholds_in_effect"].to_array(JSONArray()).size() == 3);

    // Steps: each one says whether it works in this version; every step of the cookbook to the dipoles does
    CHECK(application.run("analyze.step", JSONObject{{"step", "anatomy"}}) && (*application.run("analyze.step", JSONObject{{"step", "anatomy"}}))["available"].to_bool(false));
    CHECK(application.run("analyze.step", JSONObject{{"step", "forward"}}) && (*application.run("analyze.step", JSONObject{{"step", "forward"}}))["available"].to_bool(false));
    CHECK(application.run("analyze.step", JSONObject{{"step", "nowhere"}}).error().code == "invalid_params");
    CHECK(analyze_steps().size() == 11 && analyze_steps().front().id == "data" && analyze_steps().back().id == "dipoles");
    CHECK(std::ranges::all_of(analyze_steps(), &AnalyzeStep::available));

    // Files: listed, inspected, selected, closed
    const CommandOutcome files = application.run("analyze.files");
    CHECK(files && (*files)["files"].to_array().size() == 3);
    const CommandOutcome inspected = application.run("analyze.file.contents", JSONObject{{"id", "f2"}, {"structure", false}});
    CHECK(inspected && (*inspected)["kind"].to_std_string() == "inverse" && !inspected->to_object().contains("structure"));
    CHECK(application.run("analyze.file.select", JSONObject{{"id", "f1"}}).has_value() && session.selected_file() == "f1");
    CHECK(application.run("analyze.file.select", JSONObject{{"id", "f9"}}).error().code == "not_found");
    const CommandOutcome status = application.run("analyze.status");
    CHECK(status && (*status)["peak"]["vertex"].to_integer() == want["vertex"].to_integer() && (*status)["head_to_mri"].to_std_string() == "sample_audvis_raw-trans.fif");

    // The session document: written by app.save, read again by app.open with the estimate recomputed
    CHECK(application.run("app.save", JSONObject{{"file", utf8_from_path(dir / "analyze.json")}}).has_value());
    CHECK(application.run("analyze.file.close", JSONObject{{"id", "f2"}}).has_value() && session.estimate() == nullptr);
    CHECK(application.run("analyze.file.close", JSONObject{{"id", "f2"}}).error().code == "not_found");
    CHECK(application.run("app.open", JSONObject{{"file", utf8_from_path(dir / "analyze.json")}}).has_value());
    CHECK(session.files().size() == 3 && session.estimate() != nullptr && session.subject().name == "sample" && session.view().surface == "pial");
    CHECK(session.peak() && session.peak()->vertex == want["vertex"].to_integer());
    CHECK(application.run("analyze.project.write", JSONObject{{"file", utf8_from_path(dir / "sample.mna")}}).has_value());
    CHECK(std::filesystem::exists(dir / "sample.mna"));
    // The project opens beside the files it names, which stay open once, with the estimate
    const std::size_t before_project = session.files().size();
    const CommandOutcome project = application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(dir / "sample.mna")}});
    CHECK(project && (*project)["kind"].to_std_string() == "project");
    std::printf("project: %zu files before, %zu after, estimate %s\n", before_project, session.files().size(), session.estimate() ? "kept" : "gone");
    CHECK(session.files().size() == before_project + 1 && session.estimate() != nullptr);

    // The other methods run too
    CHECK(application.run("analyze.results.apply_inverse", JSONObject{{"method", "sLORETA"}, {"condition", 1}}).has_value());
    CHECK(session.estimate()->method == "sLORETA" && session.estimate()->condition == "Right Auditory");
    // A condition the evoked responses do not have is refused with the conditions there are, and nothing changes
    const CommandOutcome statusShown = application.run("analyze.status");
    const CommandOutcome seventh = application.run("analyze.results.apply_inverse", JSONObject{{"condition", 7}});
    CHECK(!seventh && seventh.error().code == "invalid_params" && seventh.error().hint.contains("condition") && seventh.error().hint.contains("0 'Left Auditory'"));
    std::printf("condition 7: %s (%s)\n", seventh ? "" : seventh.error().message.c_str(), seventh ? "" : seventh.error().hint.c_str());
    CHECK(statusShown && application.run("analyze.status")->to_object() == statusShown->to_object());

    // Computing an estimate is undone and redone: the estimate, its label time courses, the view and the step come
    // back as analyze.status saw them
    CHECK(application.run("analyze.labels.time_courses", JSONObject{{"labels", JSONArray{"superiortemporal-lh"}}, {"modes", JSONArray{"mean"}}}).has_value());
    CHECK(application.run("analyze.view.time", JSONObject{{"time", 0.05}}).has_value());
    const CommandOutcome beforeApply = application.run("analyze.status");
    const double* valuesBefore = session.estimate()->stc.data.data();
    CHECK(application.run("analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"condition", 0}}).has_value());
    const CommandOutcome afterApply = application.run("analyze.status");
    CHECK(session.label_courses() == nullptr && session.step() == "results" && session.view().time > 0.08);
    CHECK(application.run("edit.undo").has_value());
    CHECK(beforeApply && application.run("analyze.status")->to_object() == beforeApply->to_object());
    CHECK(session.estimate()->method == "sLORETA" && session.label_courses() != nullptr && session.step() == "labels" && near(session.view().time, 0.05, 1e-12));
    // The estimate moved back, not copied
    CHECK(session.estimate()->stc.data.data() == valuesBefore);
    CHECK(application.run("edit.redo").has_value());
    CHECK(afterApply && application.run("analyze.status")->to_object() == afterApply->to_object());
    CHECK(session.estimate()->method == "dSPM" && session.label_courses() == nullptr);

    // A head to MRI transform taken without digitized points places what lies in head coordinates; the distances
    // need the points, which start from it once loaded
    const std::filesystem::path transFile = data("MNE-sample-data") / "MEG" / "sample" / "sample_audvis_raw-trans.fif";
    CHECK(application.run("analyze.coreg.reset").error().code == "not_found");
    const CommandOutcome taken = application.run("analyze.coreg.trans", JSONObject{{"file", utf8_from_path(transFile)}});
    CHECK(taken && (*taken)["distances_mm"].is_null() && !session.coregistration().active() && session.coregistration().transform.has_value());
    const Expected<Transform> shipped = read_trans(transFile, FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    const std::optional<Transform> headToMri = session.head_to_mri();
    CHECK(shipped && headToMri && (headToMri->trans - shipped->trans).cwiseAbs().maxCoeff() < 1e-6 && session.head_to_mri_source() == "sample_audvis_raw-trans.fif");
    const CommandOutcome coregStatus = application.run("analyze.coreg.status");
    CHECK(coregStatus && (*coregStatus)["head_to_mri"].to_array(JSONArray()).size() == 4 && !coregStatus->to_object().contains("distances_mm"));
    const std::filesystem::path written = dir / "taken-trans.fif";
    CHECK(application.run("analyze.coreg.save", JSONObject{{"file", utf8_from_path(written)}}).has_value());
    const Expected<Transform> reread = read_trans(written, FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    CHECK(shipped && reread && (reread->trans - shipped->trans).cwiseAbs().maxCoeff() < 1e-6);
    // The step shows the points and the helmet; undone, the layers shown before are back (an agent's state did not match)
    AnalyzeViewState hidden = session.view();
    hidden.layers["digitizer"] = false;
    hidden.layers["helmet"] = false;
    session.set_view(hidden);
    const CommandOutcome points = application.run("analyze.coreg.digitization", JSONObject{{"file", utf8_from_path(data("MNE-sample-data") / "MEG" / "sample" / "sample_audvis_raw.fif")}});
    CHECK(points && session.coregistration().active() && session.coregistration().last_fit == "trans" && !session.coregistration().transform);
    CHECK(session.view().layers.at("digitizer") && session.view().layers.at("helmet"));
    CHECK(shipped && session.coregistration().active() && (session.coregistration().fit->headToMri().cast<float>() - shipped->trans).cwiseAbs().maxCoeff() < 1e-6);
    CHECK(application.run("analyze.coreg.status") && application.run("analyze.coreg.status")->to_object().contains("distances_mm"));
    // Undone, the transform alone is back; reset drops it
    CHECK(application.run("edit.undo").has_value() && !session.coregistration().active() && session.coregistration().transform.has_value());
    CHECK(!session.view().layers.at("digitizer") && !session.view().layers.at("helmet"));
    CHECK(application.run("edit.redo").has_value() && session.view().layers.at("digitizer") && session.view().layers.at("helmet"));
    CHECK(application.run("edit.undo").has_value() && !session.view().layers.at("helmet"));
    // (analyze.coreg.save opened the transform it wrote)
    CHECK(application.run("analyze.coreg.reset").has_value() && !session.coregistration().transform && session.head_to_mri_source() == "taken-trans.fif");

    // A project keeps the coregistration and gives it back: the fit with its omitted points and the MRI fiducials
    const std::filesystem::path subjectsDir = session.subject().subjects_dir;
    CHECK(application.run("analyze.coreg.digitization", JSONObject{{"file", utf8_from_path(data("MNE-sample-data") / "MEG" / "sample" / "sample_audvis_raw.fif")}}).has_value());
    CHECK(application.run("analyze.coreg.fit_fiducials").has_value());
    const CommandOutcome omitted = application.run("analyze.coreg.omit", JSONObject{{"distance", 2.0}});
    CHECK(omitted && !(*omitted)["omitted"].is_null());
    const JSONObject saved = session.coregistration().to_json();
    const Expected<AnalyzeCoregistration> restored = analyze_coreg_from_json(subjectsDir, "sample", saved);
    CHECK(restored && restored->fit && session.coregistration().fit);
    if (restored && restored->fit && session.coregistration().fit) {
        CHECK((restored->fit->headToMri() - session.coregistration().fit->headToMri()).cwiseAbs().maxCoeff() < 1e-12);
        CHECK(restored->fit->omittedHeadShapePoints() == session.coregistration().fit->omittedHeadShapePoints());
        CHECK(!restored->fit->omittedHeadShapePoints().empty() && near(restored->omit_distance, session.coregistration().omit_distance, 1e-12));
        CHECK(restored->mri_fiducials && session.coregistration().mri_fiducials &&
              (*restored->mri_fiducials - *session.coregistration().mri_fiducials).cwiseAbs().maxCoeff() < 1e-12);
        CHECK(restored->fiducials_source == session.coregistration().fiducials_source);
    }
    // A transform taken before any points comes back on its own
    JSONObject transformOnly = saved;
    transformOnly.insert("digitization", "");
    transformOnly.insert("head_to_mri", JSONArray{JSONArray{1.0, 0.0, 0.0, 0.01}, JSONArray{0.0, 1.0, 0.0, 0.02}, JSONArray{0.0, 0.0, 1.0, 0.03}, JSONArray{0.0, 0.0, 0.0, 1.0}});
    const Expected<AnalyzeCoregistration> seeded = analyze_coreg_from_json(subjectsDir, "sample", transformOnly);
    CHECK(seeded && !seeded->fit && seeded->transform && near((*seeded->transform)(2, 3), 0.03, 1e-15) && seeded->mri_fiducials);
    // Points from a file that cannot be read are refused
    JSONObject missing = saved;
    missing.insert("digitization", utf8_from_path(dir / "nowhere_raw.fif"));
    CHECK(!analyze_coreg_from_json(subjectsDir, "sample", missing));
    const CommandOutcome noPoints = application.run("analyze.coreg.digitization", JSONObject{{"file", utf8_from_path(dir / "nowhere_raw.fif")}});
    CHECK(!noPoints && noPoints.error().code == "not_found" && noPoints.error().message.contains("nowhere_raw.fif") && noPoints.error().hint.contains("FIFF"));
    // Reset takes the identity and every point again, as mne.coreg.Coregistration.reset
    CHECK(application.run("analyze.coreg.reset").has_value() && session.coregistration().fit);
    if (session.coregistration().fit) {
        CHECK(session.coregistration().fit->omittedHeadShapePoints().empty() && session.coregistration().fit->headToMri().isIdentity(1e-15));
    }

    test_signed_colours(application, session);
}

//=============================================================================================================

/**
 * A signed estimate is drawn signed (AN-001): the dSPM of the auditory response with pick_ori normal gets MNE-Python's
 * two-sided "mne" map and pos_lims, and four sources the colours MNE-Python's stc.plot() gives them
 * (data/signed_colour_oracle.json, generated with MNE-Python by make_signed_colour_oracle.py): the strongest response,
 * negative on the left superior temporal gyrus, cyan; the strongest positive source yellow; one at -(fmid + fmax) / 2
 * between blue and cyan; one between -fmin and fmin transparent. The brain overlay draws them so.
 */
void test_signed_colours(viz::Application& application, AnalyzeSession& session)
{
    const JSONDocument oracle = read_json(std::filesystem::path(DATA_DIR) / "signed_colour_oracle.json");
    CHECK(application.run("analyze.view.thresholds", JSONObject{{"auto", true}}).has_value());
    CHECK(application.run("analyze.view.colormap", JSONObject{{"colormap", "auto"}}).has_value());
    const CommandOutcome applied = application.run("analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"condition", 0}, {"pick_ori", "normal"}});
    CHECK(applied.has_value());
    const AnalyzeEstimate* estimate = session.estimate();
    if (estimate == nullptr || !estimate->normal) {
        CHECK(false);
        return;
    }
    CHECK(session.shown_colormap() == oracle["colormap"].to_std_string());
    CHECK(viz::is_two_sided_colormap(session.shown_colormap()));
    const std::array<double, 3> limits = session.effective_thresholds();
    std::printf("signed dSPM: map %s, limits +-%.4f / +-%.4f / +-%.4f; MNE-Python %s pos_lims %.4f / %.4f / %.4f\n", session.shown_colormap().c_str(), limits[0], limits[1], limits[2],
                oracle["colormap"].to_std_string().c_str(), oracle["clim"].to_array().at(0).to_double(), oracle["clim"].to_array().at(1).to_double(),
                oracle["clim"].to_array().at(2).to_double());
    for (std::size_t k = 0; k < 3; ++k) {
        CHECK(near(limits.at(k), oracle["clim"].to_array().at(k).to_double(), 1e-3 * oracle["clim"].to_array().at(k).to_double()));
    }
    const CommandOutcome viewState = application.run("analyze.view.state");
    CHECK(viewState && (*viewState)["colormap_shown"].to_std_string() == "mne" && (*viewState)["two_sided"].to_bool(false));

    const auto sample = static_cast<Eigen::Index>(oracle["sample"].to_integer());
    const viz::SourceColorLimits clim = viz::separate_source_color_limits(viz::SourceColorLimits{limits[0], limits[1], limits[2], true});
    const std::shared_ptr<const FreeSurferSurface> white = session.subject().surfaces.at("lh_white");
    viz::BrainSurface surface;
    surface.fromSurface(*white);
    surface.setHemi(0);
    viz::SourceEstimateOverlay overlay;
    overlay.setStcData(SourceEstimate(estimate->stc.data.topRows(estimate->left_rows), std::vector<VertexIndex>(estimate->stc.vertices.begin(), estimate->stc.vertices.begin() + estimate->left_rows),
                                      estimate->stc.tmin, estimate->stc.tstep),
                       0);
    overlay.setColormap(session.shown_colormap());
    overlay.setThresholds(static_cast<float>(limits[0]), static_cast<float>(limits[1]), static_cast<float>(limits[2]));
    overlay.applyToSurface(&surface, static_cast<int>(sample));
    for (const JSONValue& source : oracle["sources"].to_array()) {
        const auto row = static_cast<Eigen::Index>(source["row"].to_integer());
        const double value = estimate->stc.data(row, sample);
        const viz::Color color = viz::source_color(session.shown_colormap(), clim, value);
        const JSONArray want = source["rgba"].to_array();
        const std::array<double, 4> got{color.r / 255.0, color.g / 255.0, color.b / 255.0, color.a / 255.0};
        std::printf("  %-11s lh vertex %6lld value %8.3f (MNE-Python %8.3f): rgba %.3f %.3f %.3f %.3f, MNE-Python %.3f %.3f %.3f %.3f\n", source["kind"].to_std_string().c_str(),
                    static_cast<long long>(estimate->stc.vertices[static_cast<std::size_t>(row)].value()), value, source["value"].to_double(), got[0], got[1], got[2], got[3],
                    want.at(0).to_double(), want.at(1).to_double(), want.at(2).to_double(), want.at(3).to_double());
        CHECK(estimate->stc.vertices[static_cast<std::size_t>(row)].value() == source["vertex"].to_integer());
        CHECK(near(value, source["value"].to_double(), 1e-4 * std::abs(source["value"].to_double()) + 1e-6));
        // The opacity always, the colour where it shows; MNE-Python's colours come from two tables of 256 colours
        CHECK(near(got[3], want.at(3).to_double(), 0.02));
        if (want.at(3).to_double() > 0.0) {
            for (std::size_t c = 0; c < 3; ++c) {
                CHECK(near(got.at(c), want.at(c).to_double(), 0.03));
            }
            // The overlay draws that colour on the source's vertex (no interpolation matrix: the sources alone)
            const std::uint32_t drawn = surface.colorsRef()[static_cast<std::size_t>(source["vertex"].to_integer())];
            CHECK((drawn & 0xFFu) == color.r && ((drawn >> 8) & 0xFFu) == color.g && ((drawn >> 16) & 0xFFu) == color.b);
        }
    }
}

//=============================================================================================================

/**
 * The parts of an estimate that analyze.results.apply_inverse runs on two threads: one computed while its inverse
 * operator closed is not shown, and the eLORETA weights of one condition serve the next with the same estimate as
 * fitted ones.
 */
void test_estimate_parts()
{
    AnalyzeSession session;
    const std::filesystem::path meg = data("MNE-sample-data") / "MEG" / "sample";
    const Expected<std::vector<std::string>> evoked = session.open_file(meg / "sample_audvis-ave.fif");
    const Expected<std::vector<std::string>> inverse = session.open_file(meg / "sample_audvis-meg-oct-6-meg-inv.fif");
    CHECK(evoked.has_value() && inverse.has_value());
    if (!evoked || !inverse) {
        return;
    }

    // Closed while the estimate was computed: refused, nothing shown
    Expected<AnalyzeSession::EstimateRequest> request = session.plan_estimate("MNE", 3.0, 1);
    CHECK(request.has_value() && request->eloreta == nullptr);
    Expected<AnalyzeSession::ComputedEstimate> computed = AnalyzeSession::compute_estimate(*request);
    CHECK(computed.has_value() && computed->eloreta == nullptr);
    CHECK(session.close_file(inverse->front()));
    const Expected<AnalyzeSession::EstimateState> closed = session.show_estimate(*request, std::move(*computed));
    CHECK(!closed && closed.error().code == ErrorCode::InvalidArgument && session.estimate() == nullptr);
    CHECK(session.open_file(meg / "sample_audvis-meg-oct-6-meg-inv.fif").has_value());

    // The first estimate goes to the inflated cortex from the white matter surface the Anatomy step leaves, undone with
    // it; a later one stays on the surface chosen
    CHECK(session.open_subject(data("MNE-sample-data") / "subjects", "sample").has_value());
    AnalyzeViewState white = session.view();
    white.surface = "white";
    session.set_view(white);
    Expected<AnalyzeSession::EstimateState> first = session.apply_inverse("MNE", 3.0, 0);
    CHECK(first && !first->estimate && first->view.surface == "white" && session.view().surface == "inflated");
    session.set_view(white);
    CHECK(session.apply_inverse("MNE", 3.0, 1).has_value() && session.view().surface == "white");

    // Saving after opening another inverse must not silently replace the operator or baseline on restore.
    {
        CHECK(session.apply_inverse("dSPM", 3.0, 1, false).has_value());
        const auto peak = session.peak();
        auto saved = session.to_json();
        auto files = saved["files"].to_array();
        files.append(JSONObject{{"path", utf8_from_path(meg / "sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif")}, {"kind", "inverse"}});
        saved.insert("files", files);
        AnalyzeSession restored;
        CHECK(restored.from_json(saved).empty());
        CHECK(peak && restored.peak() && restored.peak()->to_json() == peak->to_json());
        CHECK(restored.estimate() && !restored.estimate()->baseline && restored.estimate()->inverse_id != restored.latest(AnalyzeFileKind::Inverse)->id);
        auto binding = saved["estimate"].to_object();
        binding.insert("inverse", utf8_from_path(meg / "missing-inv.fif"));
        saved.insert("estimate", binding);
        CHECK(!restored.from_json(saved).empty() && !restored.estimate());
    }

    // The stepper marks the steps done whose results the session has: the operator holds the alignment; the source
    // space and the BEM solution are the anatomy
    CHECK(session.step_done("data") && session.step_done("inverse") && session.step_done("alignment") && session.step_done("results"));
    CHECK(!session.step_done("anatomy") && !session.step_done("forward") && !session.step_done("covariance") && !session.step_done("labels"));
    CHECK(!session.step_done("morph") && !session.step_done("dipoles") && !session.step_done("movie") && !session.step_done("nowhere"));
    const std::filesystem::path bem = data("MNE-sample-data") / "subjects" / "sample" / "bem";
    CHECK(session.open_file(bem / "sample-oct-6-src.fif").has_value() && !session.step_done("anatomy"));
    CHECK(session.open_file(bem / "sample-5120-bem-sol.fif").has_value() && session.step_done("anatomy"));

    // eLORETA of the left auditory response keeps its weights; the right one reuses them (another nave) and gives the
    // estimate fitting them anew gives
    CHECK(session.apply_inverse("eLORETA", 3.0, 0).has_value());
    Expected<AnalyzeSession::EstimateRequest> right = session.plan_estimate("eLORETA", 3.0, 1);
    CHECK(right.has_value() && right->eloreta != nullptr);
    CHECK(session.plan_estimate("eLORETA", 2.0, 1)->eloreta == nullptr);
    if (!right || !right->eloreta) {
        return;
    }
    const Expected<AnalyzeSession::ComputedEstimate> reused = AnalyzeSession::compute_estimate(*right);
    right->eloreta = nullptr;
    const Expected<AnalyzeSession::ComputedEstimate> fitted = AnalyzeSession::compute_estimate(*right);
    CHECK(reused && fitted && reused->estimate.stc.data.rows() == fitted->estimate.stc.data.rows() && reused->estimate.stc.data.cols() == fitted->estimate.stc.data.cols());
    if (reused && fitted && reused->estimate.stc.data.size() == fitted->estimate.stc.data.size()) {
        const double scale = fitted->estimate.stc.data.cwiseAbs().maxCoeff();
        const double worst = (reused->estimate.stc.data - fitted->estimate.stc.data).cwiseAbs().maxCoeff();
        std::printf("eLORETA of the right auditory response with the weights of the left one: largest difference %.1e of %.4e\n", worst, scale);
        CHECK(worst < 1e-8 * scale);
    }
}

//=============================================================================================================

/**
 * An estimate belongs to its subject and is drawn on its cortex alone (AN-002): the sample estimate of the sample data
 * (an .stc, named sample) peaks at lh vertex 70819 on the superior temporal gyrus as MNE-Python's stc.get_peak()
 * finds it; with fsaverage opened it is no longer drawn or peaked (rather than drawn by sample's vertex numbers on
 * fsaverage's cortex, where 70819 is precentral) and sample's head to MRI transform is not used; with sample opened
 * again both come back. An estimate of another subject opened while sample is open is not drawn.
 */
void test_subject_change(const std::filesystem::path& dir)
{
    viz::Application application(analyze_application_description(), dir / "settings-subject");
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session, data("MNE-sample-data"));
    const std::filesystem::path subjects = data("MNE-sample-data") / "subjects";
    const std::filesystem::path meg = data("MNE-sample-data") / "MEG" / "sample";
    CHECK(application.run("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(subjects)}, {"subject", "sample"}}).has_value());

    // Opened without its subject: not drawn, the subject is asked for
    const CommandOutcome unnamed = application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(meg / "sample_audvis-meg-lh.stc")}});
    CHECK(unnamed && !(*unnamed)["estimate_shown"].to_bool(true) && (*unnamed)["subject"].to_std_string().empty() && session.estimate() == nullptr);
    CHECK(unnamed && (*unnamed)["notes"].to_array(JSONArray()).size() == 1 && (*unnamed)["notes"].to_array().at(0).to_std_string().contains("analyze.file.subject"));
    CHECK(application.run("analyze.results.peak").error().code == "not_found");
    const CommandOutcome named = application.run("analyze.file.subject");
    CHECK(named && (*named)["subject"].to_std_string() == "sample" && (*named)["estimate_shown"].to_bool(false) && session.estimate() != nullptr);
    const CommandOutcome peak = application.run("analyze.results.peak");
    CHECK(peak && (*peak)["hemisphere"].to_std_string() == "lh" && (*peak)["vertex"].to_integer() == 70819 && (*peak)["label"].to_std_string() == "superiortemporal");
    CHECK(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(meg / "sample_audvis_raw-trans.fif")}}).has_value());
    CHECK(session.head_to_mri() && session.head_to_mri_source() == "sample_audvis_raw-trans.fif");
    const CommandOutcome status = application.run("analyze.files");
    CHECK(status && (*status)["files"].to_array(JSONArray()).size() == 3 && (*status)["files"].to_array().at(2)["subject"].to_std_string() == "sample");

    // fsaverage: neither the estimate nor the transform of sample is used on it
    const CommandOutcome other = application.run("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(subjects)}, {"subject", "fsaverage"}});
    CHECK(other && session.subject().name == "fsaverage" && session.estimate() == nullptr);
    const JSONArray notes = other ? (*other)["notes"].to_array(JSONArray()) : JSONArray();
    for (const JSONValue& note : notes) {
        std::printf("on fsaverage: %s\n", note.to_std_string().c_str());
    }
    CHECK(notes.size() == 2 && std::ranges::any_of(notes, [](const JSONValue& n) { return n.to_std_string().contains("sample_audvis_raw-trans.fif belongs to sample"); }) &&
          std::ranges::any_of(notes, [](const JSONValue& n) { return n.to_std_string().contains("not drawn on fsaverage"); }));
    CHECK(application.run("analyze.results.peak").error().code == "not_found");
    CHECK(!session.head_to_mri() && session.head_to_mri_source().empty());
    const CommandOutcome state = application.run("analyze.status");
    CHECK(state && (*state)["head_to_mri"].to_std_string().empty() && !state->to_object().contains("estimate"));

    // sample again: its estimate shows and its transform places the head again
    CHECK(application.run("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(subjects)}, {"subject", "sample"}}).has_value());
    CHECK(session.estimate() != nullptr && session.estimate()->subject == "sample" && session.head_to_mri_source() == "sample_audvis_raw-trans.fif");
    CHECK(session.peak() && session.peak()->vertex == 70819 && session.peak()->label == "superiortemporal");

    // An estimate of fsaverage (named by its name beside the measurement, as the window finds it) is not drawn on sample
    const std::optional<AnalyzeSubjectFolder> morphed = analyze_estimate_subject(meg / "fsaverage_audvis-meg-lh.stc");
    CHECK(morphed && morphed->subject == "fsaverage" && analyze_estimate_subject(meg / "sample_audvis-meg-lh.stc")->subject == "sample");
    const CommandOutcome foreign = application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(meg / "fsaverage_audvis-meg-lh.stc")}, {"subject", "fsaverage"}});
    CHECK(foreign && !(*foreign)["estimate_shown"].to_bool(true) && (*foreign)["subject"].to_std_string() == "fsaverage");
    CHECK(foreign && (*foreign)["notes"].to_array(JSONArray()).size() == 1 && (*foreign)["notes"].to_array().at(0).to_std_string().contains("is an estimate of fsaverage"));
    CHECK(session.estimate() != nullptr && session.estimate()->subject == "sample");
}

/**
 * EEG inverse modelling needs the average reference projector (AN-003): for the 'Left Auditory' responses of the sample
 * data without it, the MEG and EEG inverse operator is not made and MNE-Python's operator is not applied (as
 * MNE-Python's apply_inverse refuses); analyze.evoked.eeg_reference adds the projector MNE-Python's
 * set_eeg_reference(projection=True) adds, and the operator then made gives MNE-Python's dSPM estimate
 * (data/eeg_reference_oracle.json, generated with MNE-Python by make_eeg_reference_oracle.py).
 */
void test_eeg_reference(const std::filesystem::path& dir)
{
    const JSONDocument oracle = read_json(std::filesystem::path(DATA_DIR) / "eeg_reference_oracle.json");
    viz::Application application(analyze_application_description(), dir / "settings-eeg");
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session, data("MNE-sample-data"));
    const std::filesystem::path meg = data("MNE-sample-data") / "MEG" / "sample";
    CHECK(application.run("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(data("MNE-sample-data") / "subjects")}, {"subject", "sample"}}).has_value());

    // The responses without their average reference projector, as the oracle's
    Expected<EvokedSet> shipped = read_evokeds(meg / "sample_audvis-ave.fif");
    CHECK(shipped.has_value());
    if (!shipped) {
        return;
    }
    CHECK(!needs_eeg_average_ref_proj(shipped->info) && has_eeg_average_ref_proj(shipped->info, true));
    EvokedSet unreferenced = *shipped;
    const auto average = [](const Projection& proj) {
        return proj.desc == "Average EEG reference";
    };
    std::erase_if(unreferenced.info.projs, average);
    for (Evoked& response : unreferenced.evoked) {
        std::erase_if(response.info.projs, average);
    }
    CHECK(unreferenced.info.projs.size() == 3 && needs_eeg_average_ref_proj(unreferenced.info));
    const std::filesystem::path noReference = dir / "noref-ave.fif";
    CHECK(write_evokeds(noReference, unreferenced).has_value());
    for (const std::filesystem::path& file : {noReference, meg / "sample_audvis-meg-eeg-oct-6-fwd.fif", meg / "sample_audvis-cov.fif"}) {
        CHECK(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(file)}}).has_value());
    }

    // Refused: the operator is not made, MNE-Python's is not applied
    const viz::JobStatus refused = run_job(application, "analyze.inverse.make", JSONObject{{"file", utf8_from_path(dir / "noref-inv.fif")}});
    CHECK(refused.state == viz::JobState::Failed && refused.error == "eeg_reference_missing" && refused.error_message.starts_with(kAnalyzeEegReferenceMessage));
    CHECK(!std::filesystem::exists(dir / "noref-inv.fif"));
    CHECK(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(meg / "sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif")}}).has_value());
    const CommandOutcome notApplied = application.run("analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}});
    CHECK(!notApplied && notApplied.error().code == "eeg_reference_missing" && notApplied.error().hint.contains("analyze.evoked.eeg_reference"));
    CHECK(!notApplied || oracle["refused"].to_std_string().starts_with(notApplied.error().message.substr(0, kAnalyzeEegReferenceMessage.size())));
    CHECK(session.estimate() == nullptr);

    // The projector of MNE-Python's set_eeg_reference(projection=True), inactive, the data unchanged
    const CommandOutcome added = application.run("analyze.evoked.eeg_reference");
    CHECK(added && (*added)["added"].to_bool(false));
    const JSONValue& want = oracle["projector"];
    CHECK(added && (*added)["projector"]["desc"].to_std_string() == want["desc"].to_std_string() && (*added)["projector"]["kind"].to_integer() == want["kind"].to_integer() &&
          (*added)["projector"]["active"].to_bool(true) == want["active"].to_bool(false) && (*added)["projector"]["channels"].to_integer() == want["channels"].to_integer());
    const std::filesystem::path referenced = dir / "noref-avgref-ave.fif";
    CHECK(added && path_from_utf8((*added)["file"].to_std_string()) == referenced);
    const Expected<EvokedSet> written = read_evokeds(referenced, {}, {}, false);
    CHECK(written && written->info.projs.size() == 4 && !needs_eeg_average_ref_proj(written->info) && !has_eeg_average_ref_proj(written->info, true));
    if (written && written->info.projs.size() == 4) {
        const Projection& proj = written->info.projs.back();
        CHECK(std::abs(proj.data.data(0, 0) - want["value"].to_double()) < 1e-7 && (proj.data.data.array() == proj.data.data(0, 0)).all());
        const Expected<EvokedSet> before = read_evokeds(noReference, {}, {}, false);
        CHECK(before && written->evoked.size() == before->evoked.size() && (written->evoked[0].data - before->evoked[0].data).cwiseAbs().maxCoeff() == 0.0);
    }
    const CommandOutcome again = application.run("analyze.evoked.eeg_reference");
    CHECK(again && !(*again)["added"].to_bool(true));

    // The operator made for them, applied, gives MNE-Python's estimate, where MNE-Python's lands
    const viz::JobStatus made = run_job(application, "analyze.inverse.make", JSONObject{{"file", utf8_from_path(dir / "avgref-inv.fif")}});
    CHECK(made.state == viz::JobState::Done && made.result["channels"].to_integer() == oracle["channels"].to_integer());
    const CommandOutcome applied = application.run("analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"condition", 0}});
    CHECK(applied.has_value());
    const AnalyzeEstimate* estimate = session.estimate();
    const std::optional<AnalyzePeak> peak = session.peak();
    CHECK(estimate != nullptr && peak && estimate->stc.data.rows() == oracle["nsource"].to_integer());
    if (estimate == nullptr || !peak) {
        return;
    }
    const JSONValue& top = oracle["peak"];
    std::printf("MEG and EEG dSPM with the average reference: MNE-CPP %s vertex %d '%s' %.4f s %.4f; MNE-Python %s vertex %lld %.4f s %.4f\n", peak->hemisphere == 0 ? "lh" : "rh",
                peak->vertex, peak->label.c_str(), peak->time, peak->value, top["hemi"].to_integer() == 0 ? "lh" : "rh", static_cast<long long>(top["vertex"].to_integer()),
                oracle["peak_time"].to_double(), top["value"].to_double());
    CHECK(peak->sample == oracle["peak_sample"].to_integer() && peak->hemisphere == top["hemi"].to_integer() && peak->vertex == top["vertex"].to_integer());
    CHECK(near(peak->value, top["value"].to_double(), 1e-4 * std::abs(top["value"].to_double())));
    double worst = 0.0;
    for (const auto& [row, value] : oracle["values_at_peak"].to_object()) {
        worst = std::max(worst, std::abs(estimate->stc.data(std::stoi(row), peak->sample) - value.to_double()));
    }
    std::printf("  largest difference of the values at the peak: %.3g (peak %.4g)\n", worst, top["value"].to_double());
    CHECK(worst < 1e-4 * std::abs(top["value"].to_double()));
    const std::array<double, 3> limits = session.effective_thresholds();
    for (std::size_t k = 0; k < 3; ++k) {
        CHECK(near(limits.at(k), oracle["clim"].to_array().at(k).to_double(), 1e-3 * oracle["clim"].to_array().at(k).to_double()));
    }

    // A custom reference (MNE-Python's info["custom_ref_applied"]) needs no projector but is refused, as MNE-Python's
    // _check_reference refuses it: "Custom EEG reference is not allowed for inverse modeling"; the projector, added as
    // set_eeg_reference(projection=True) adds it, clears it and makes the EEG modellable again
    EvokedSet custom = unreferenced;
    custom.info.custom_ref_applied = FIFFV_MNE_CUSTOM_REF_ON;
    for (Evoked& response : custom.evoked) {
        response.info.custom_ref_applied = FIFFV_MNE_CUSTOM_REF_ON;
    }
    CHECK(!needs_eeg_average_ref_proj(custom.info) && analyze_needs_eeg_reference(custom.info, {}));
    const std::filesystem::path customFile = dir / "custom-ave.fif";
    CHECK(write_evokeds(customFile, custom).has_value());
    CHECK(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(customFile)}}).has_value());
    const CommandOutcome customRefused = application.run("analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}});
    CHECK(!customRefused && customRefused.error().code == "eeg_reference_missing" && customRefused.error().message.starts_with(kAnalyzeCustomReferenceMessage) &&
          customRefused.error().hint.contains("custom_ref_applied"));
    const CommandOutcome customAdded = application.run("analyze.evoked.eeg_reference");
    CHECK(customAdded && (*customAdded)["added"].to_bool(false));
    const Expected<EvokedSet> customReferenced = read_evokeds(dir / "custom-avgref-ave.fif", {}, {}, false);
    CHECK(customReferenced && customReferenced->info.custom_ref_applied == FIFFV_MNE_CUSTOM_REF_OFF && !analyze_needs_eeg_reference(customReferenced->info, {}));
    CHECK(application.run("analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"condition", 0}}).has_value());
    const std::optional<AnalyzePeak> customPeak = session.peak();
    CHECK(customPeak && customPeak->vertex == top["vertex"].to_integer() && customPeak->sample == oracle["peak_sample"].to_integer());
}

/**
 * Connectivity is computed over single trials (AN-004): of the averaged label time courses alone it is refused (their
 * phase locking value and coherence would be 1 by construction); over the epochs of the left auditory tones the label
 * time courses of every epoch and the connectivity of five labels in a band, of every method in multitaper and
 * fourier mode, equal mne-connectivity's (data/connectivity_epochs_oracle.json, generated with MNE-Python and
 * mne-connectivity 0.9.0 by make_connectivity_epochs_oracle.py); too few epochs are refused.
 */
void test_connectivity_epochs(const std::filesystem::path& dir)
{
    const JSONDocument oracle = read_json(std::filesystem::path(DATA_DIR) / "connectivity_epochs_oracle.json");
    viz::Application application(analyze_application_description(), dir / "settings-connectivity");
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session, data("MNE-sample-data"));
    const std::filesystem::path meg = data("MNE-sample-data") / "MEG" / "sample";
    CHECK(application.run("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(data("MNE-sample-data") / "subjects")}, {"subject", "sample"}}).has_value());
    for (const char* name : {"sample_audvis-ave.fif", "sample_audvis-meg-oct-6-meg-inv.fif"}) {
        CHECK(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(meg / name)}}).has_value());
    }
    CHECK(application.run("analyze.results.apply_inverse", JSONObject{{"method", "dSPM"}, {"pick_ori", "normal"}}).has_value());
    const std::vector<std::string> labels = oracle["labels"].to_array().to_string_list();
    CHECK(application.run("analyze.labels.time_courses", JSONObject{{"labels", JSONArray::from_string_list(labels)}, {"modes", JSONArray{"mean_flip"}}}).has_value());

    // The averaged time courses alone: refused, with why
    const CommandOutcome averaged = application.run("analyze.connectivity.compute", JSONObject{{"events", JSONArray{1}}});
    CHECK(!averaged && averaged.error().code == "not_found" && averaged.error().message.contains("single trials") && averaged.error().message.contains("1 by construction"));
    CHECK(session.network() == nullptr);

    // The label time courses of every epoch
    CHECK(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(meg / "sample_audvis_raw.fif")}}).has_value());
    Expected<AnalyzeLabelEpochsRequest> request = session.plan_label_epochs({}, {1}, EpochParameters{});
    CHECK(request && request->method == "dSPM" && request->normal && request->label_mode == "mean_flip" && request->labels.size() == labels.size());
    if (!request) {
        return;
    }
    Expected<AnalyzeLabelEpochs> epochs = analyze_label_epochs(*request);
    CHECK(epochs.has_value());
    if (!epochs) {
        std::fprintf(stderr, "analyze_label_epochs: %s\n", epochs.error().what());
        return;
    }
    std::printf("label epochs: %zu kept, %d dropped (MNE-Python %lld, %lld), %.3f Hz, %lld samples\n", epochs->courses.size(), epochs->dropped,
                static_cast<long long>(oracle["epochs"].to_integer()), static_cast<long long>(oracle["dropped"].to_integer()), epochs->sfreq,
                static_cast<long long>(epochs->courses.empty() ? 0 : epochs->courses.front().cols()));
    CHECK(std::ssize(epochs->courses) == oracle["epochs"].to_integer() && epochs->dropped == oracle["dropped"].to_integer());
    CHECK(near(epochs->sfreq, oracle["sfreq"].to_double(), 1e-3) && !epochs->courses.empty() && epochs->courses.front().cols() == oracle["samples"].to_integer());
    if (epochs->courses.empty()) {
        return;
    }
    double worstCourse = 0.0;
    double scale = 0.0;
    for (std::size_t l = 0; l < labels.size(); ++l) {
        const JSONArray want = oracle["first_epoch"][labels[l]].to_array();
        const std::array<Eigen::Index, 5> samples{0, 120, 180, 240, 420};
        for (std::size_t k = 0; k < samples.size(); ++k) {
            worstCourse = std::max(worstCourse, std::abs(epochs->courses.front()(static_cast<Eigen::Index>(l), samples.at(k)) - want.at(k).to_double()));
            scale = std::max(scale, std::abs(want.at(k).to_double()));
        }
    }
    std::printf("  first epoch's label time courses: largest difference %.3g of %.3g\n", worstCourse, scale);
    CHECK(worstCourse < 1e-4 * scale);

    // The largest difference of the edges of a network from mne-connectivity's lower triangle
    const auto difference = [](const Eigen::MatrixXd& weights, const JSONObject& pairs, bool antisymmetric) {
        double worst = 0.0;
        for (const auto& [pair, value] : pairs) {
            const auto dash = pair.find('-');
            const Eigen::Index a = std::stoi(pair.substr(0, dash));
            const Eigen::Index b = std::stoi(pair.substr(dash + 1));
            // mne-connectivity's entry (a, b) is of seed a and target b; the edge of b and a holds that of seed b,
            // which for the antisymmetric imaginary coherence has the other sign
            worst = std::max(worst, std::abs((antisymmetric ? -1.0 : 1.0) * weights(b, a) - value.to_double()));
        }
        return worst;
    };

    // Their connectivity, every method in every mode
    const Expected<Eigen::MatrixX3f> positions = session.label_centroids();
    CHECK(positions.has_value());
    for (const auto& [mode, band] : oracle["bands"].to_object()) {
        const double fmin = band["fmin"].to_double();
        const double fmax = band["fmax"].to_double();
        AnalyzeCwtParameters cwt;
        for (const JSONValue& f : band["cwt_freqs"].to_array(JSONArray())) {
            cwt.freqs.push_back(f.to_double());
        }
        cwt.n_cycles = {band["cwt_n_cycles"].to_double(7.0)};
        for (const auto& [method, pairs] : band["methods"].to_object()) {
            Expected<AnalyzeConnectivity> computed = analyze_spectral_connectivity(epochs->courses, epochs->sfreq, method, mode, fmin, fmax, positions ? *positions : Eigen::MatrixX3f(), cwt);
            CHECK(computed.has_value());
            if (!computed) {
                std::fprintf(stderr, "%s %s: %s\n", mode.c_str(), method.c_str(), computed.error().what());
                continue;
            }
            CHECK(near(computed->freqs.front(), band["freqs"].to_array().at(0).to_double(), 1e-4) && near(computed->freqs.back(), band["freqs"].to_array().at(1).to_double(), 1e-4));
            const double worst = difference(computed->network.connectivity_matrix(), pairs.to_object(), method == "imcoh");
            std::printf("  %-10s %-14s %zu frequencies, %d tapers, %d times: largest difference from mne-connectivity %.3g\n", mode.c_str(), method.c_str(), computed->freqs.size(),
                        computed->tapers, computed->times, worst);
            CHECK(worst < 1e-6);
        }
    }
    // The wavelets: a number of cycles per frequency, averaged over every time point of the epochs; too long refused
    const JSONValue cwtBand = oracle["bands"]["cwt_morlet"];
    AnalyzeCwtParameters perFrequency;
    for (const JSONValue& f : cwtBand["cwt_freqs"].to_array()) {
        perFrequency.freqs.push_back(f.to_double());
    }
    for (const JSONValue& n : cwtBand["coh_per_freq_cycles"]["cwt_n_cycles"].to_array()) {
        perFrequency.n_cycles.push_back(n.to_double());
    }
    perFrequency.n_cycles.erase(perFrequency.n_cycles.begin());
    Expected<AnalyzeConnectivity> cycles = analyze_spectral_connectivity(epochs->courses, epochs->sfreq, "coh", "cwt_morlet", 8.0, 13.0, Eigen::MatrixX3f(), perFrequency);
    CHECK(cycles && cycles->times == cwtBand["times"].to_integer() && cycles->tapers == 0);
    if (cycles) {
        const double worst = difference(cycles->network.connectivity_matrix(), cwtBand["coh_per_freq_cycles"]["pairs"].to_object(), false);
        std::printf("  cwt_morlet coh, cycles per frequency: largest difference from mne-connectivity %.3g\n", worst);
        CHECK(worst < 1e-6);
    }
    Expected<AnalyzeConnectivity> tooLong = analyze_spectral_connectivity(epochs->courses, epochs->sfreq, "coh", "cwt_morlet", 8.0, 13.0, Eigen::MatrixX3f(), AnalyzeCwtParameters{{8.0}, {7.0}});
    CHECK(!tooLong && std::string_view(tooLong.error().what()).starts_with("At least one of the wavelets"));
    Expected<AnalyzeConnectivity> aboveNyquist = analyze_spectral_connectivity(epochs->courses, epochs->sfreq, "coh", "cwt_morlet", 8.0, 1000.0, Eigen::MatrixX3f(), AnalyzeCwtParameters{{8.0, 400.0}, {3.0}});
    CHECK(!aboveNyquist && std::string_view(aboveNyquist.error().what()).contains("Nyquist"));
    // Time-course methods are not spectral
    CHECK(!analyze_spectral_connectivity(epochs->courses, epochs->sfreq, "pearson", "multitaper", 8.0, 13.0, Eigen::MatrixX3f()).has_value());

    // The band-passed time courses, as raw.filter(8, 13) before the epochs: the envelope correlation of mne-connectivity,
    // the Pearson correlation and the peak normalised cross-correlation (numpy and scipy, their closed form)
    const JSONValue time = oracle["time"];
    AnalyzeLabelEpochsRequest filtered = *request;
    filtered.l_freq = time["l_freq"].to_double();
    filtered.h_freq = time["h_freq"].to_double();
    Expected<AnalyzeLabelEpochs> band = analyze_label_epochs(filtered);
    CHECK(band.has_value());
    if (!band) {
        std::fprintf(stderr, "analyze_label_epochs, filtered: %s\n", band.error().what());
        return;
    }
    std::printf("band-passed label epochs: %zu kept, %d dropped (MNE-Python %lld, %lld)\n", band->courses.size(), band->dropped, static_cast<long long>(time["epochs"].to_integer()),
                static_cast<long long>(time["dropped"].to_integer()));
    CHECK(std::ssize(band->courses) == time["epochs"].to_integer() && band->dropped == time["dropped"].to_integer());
    double worstBand = 0.0;
    double bandScale = 0.0;
    for (std::size_t l = 0; l < labels.size() && !band->courses.empty(); ++l) {
        const JSONArray want = time["first_epoch"][labels[l]].to_array();
        const std::array<Eigen::Index, 5> samples{0, 120, 180, 240, 420};
        for (std::size_t k = 0; k < samples.size(); ++k) {
            worstBand = std::max(worstBand, std::abs(band->courses.front()(static_cast<Eigen::Index>(l), samples.at(k)) - want.at(k).to_double()));
            bandScale = std::max(bandScale, std::abs(want.at(k).to_double()));
        }
    }
    std::printf("  first band-passed epoch's label time courses: largest difference %.3g of %.3g\n", worstBand, bandScale);
    CHECK(worstBand < 1e-4 * bandScale);
    for (const auto& [key, entry] : time["envelope_correlation"].to_object()) {
        AnalyzeEnvelopeParameters options;
        options.orthogonalize = entry["options"]["orthogonalize"].to_string() == "pairwise";
        options.log = entry["options"]["log"].to_bool(false);
        options.absolute = entry["options"]["absolute"].to_bool(true);
        Expected<AnalyzeConnectivity> computed = analyze_time_connectivity(band->courses, band->sfreq, "envelope_correlation", options, positions ? *positions : Eigen::MatrixX3f());
        CHECK(computed.has_value());
        if (computed) {
            const double worst = difference(computed->network.connectivity_matrix(), entry["pairs"].to_object(), false);
            std::printf("  envelope_correlation %-16s largest difference from mne-connectivity %.3g\n", key.c_str(), worst);
            CHECK(worst < 1e-6);
        }
    }
    for (const char* method : {"pearson", "xcorr_peak"}) {
        Expected<AnalyzeConnectivity> computed = analyze_time_connectivity(band->courses, band->sfreq, method, {}, Eigen::MatrixX3f());
        CHECK(computed.has_value());
        if (computed) {
            const double worst = difference(computed->network.connectivity_matrix(), time[method].to_object(), false);
            std::printf("  %-20s largest difference from numpy/scipy %.3g\n", method, worst);
            CHECK(worst < 1e-6);
        }
    }
    CHECK(!analyze_time_connectivity({band->courses.front()}, band->sfreq, "pearson", {}, Eigen::MatrixX3f()).has_value());

    // Through the command: the network of the labels, at their centroids; too few epochs refused
    const viz::JobStatus made = run_job(application, "analyze.connectivity.compute", JSONObject{{"events", JSONArray{1}}, {"method", "coh"}, {"mode", "multitaper"}, {"fmin", 8.0}, {"fmax", 13.0}});
    CHECK(made.state == viz::JobState::Done && made.result["epochs"].to_integer() == oracle["epochs"].to_integer() && session.network() != nullptr);
    CHECK(session.network() != nullptr && session.network()->nodes().size() == labels.size() && session.network()->frame() == FIFFV_COORD_MRI);
    const JSONArray madePairs = made.result["pairs"].to_array(JSONArray());
    CHECK(madePairs.size() == labels.size() * (labels.size() - 1) / 2 && !madePairs.empty() &&
          near(madePairs.at(0)["weight"].to_double(), oracle["bands"]["multitaper"]["methods"]["coh"]["1-0"].to_double(), 1e-6));
    const viz::JobStatus few = run_job(application, "analyze.connectivity.compute", JSONObject{{"events", JSONArray{1}}, {"min_epochs", 100}});
    CHECK(few.state == viz::JobState::Failed && few.error == "invalid_params" && few.error_message.contains("fewer than 100"));
    // The envelope correlation through the command: the raw data filtered first
    const viz::JobStatus envelope = run_job(application, "analyze.connectivity.compute", JSONObject{{"events", JSONArray{1}}, {"method", "envelope_correlation"}, {"fmin", 8.0}, {"fmax", 13.0}});
    CHECK(envelope.state == viz::JobState::Done && envelope.result["epochs"].to_integer() == time["epochs"].to_integer() &&
          envelope.result["filter"]["l_freq"].to_double() == 8.0 && envelope.result["envelope"]["orthogonalize"].to_string() == "pairwise");
    const JSONArray envelopePairs = envelope.result["pairs"].to_array(JSONArray());
    CHECK(!envelopePairs.empty() && near(envelopePairs.at(0)["weight"].to_double(), time["envelope_correlation"]["pairwise"]["pairs"]["1-0"].to_double(), 1e-4));
    // Wavelets of too many cycles for the epochs: refused, with what to change
    const viz::JobStatus wavelets = run_job(application, "analyze.connectivity.compute", JSONObject{{"events", JSONArray{1}}, {"mode", "cwt_morlet"}});
    CHECK(wavelets.state == viz::JobState::Failed && wavelets.error == "invalid_params" && wavelets.error_message.contains("longer than the signal"));
}

/** A source estimate from files opens with its other hemisphere and peaks on it; the sample data is not needed. */
void test_estimate_files()
{
    AnalyzeSession session;
    CHECK(session.open_subject(data("mne-cpp-test-data/subjects"), "sample").has_value());
    CHECK(session.subject().surfaces.contains("lh_white") && session.subject().aparc[0] != nullptr);
    // An .stc names no subject: as for MNE-Python's stc.plot() it needs one, so it is not drawn until it is named
    Expected<std::vector<std::string>> opened = session.open_file(data("mne-cpp-test-data/Result/parity/compute_raw_inverse/ref-lh.stc"));
    CHECK(opened && opened->size() == 2 && session.estimate() == nullptr && !session.peak());
    CHECK(session.subject_notes().size() == 1 && session.subject_notes().front().contains("names no subject"));
    CHECK(opened && session.file(opened->back()) != nullptr && session.file(opened->back())->subject.empty());
    CHECK(opened && session.set_file_subject(opened->front(), "sample").has_value());
    // Named, both hemispheres' files belong to it
    CHECK(opened && session.file(opened->back()) != nullptr && session.file(opened->back())->subject == "sample");
    const AnalyzeEstimate* estimate = session.estimate();
    CHECK(estimate != nullptr && estimate->method == "file" && estimate->subject == "sample" && estimate->left_rows == 3732 && estimate->stc.data.rows() == 3732 + 3766);
    const std::optional<AnalyzePeak> peak = session.peak();
    CHECK(peak && peak->label != "unknown" && peak->time >= 0.0);
    // The same file again is the open one
    Expected<std::vector<std::string>> again = session.open_file(data("mne-cpp-test-data/Result/parity/compute_raw_inverse/ref-lh.stc"));
    CHECK(again && again->front() == opened->front() && session.files().size() == 2);
    CHECK(session.close_file(opened->front()) && session.estimate() == nullptr);
    Expected<AnalyzePick> pick = session.pick(0, 100);
    CHECK(pick && pick->surface == "white" && !pick->voxel.has_value());
    CHECK(!session.pick(2, 0).has_value());
    session.clear();
    CHECK(session.files().empty() && session.subject().empty() && session.step() == "data");
    CHECK(session.to_json()["files"].to_array().empty());
}

/**
 * A surface estimate MNE-Python saved as HDF5 (stc.save(..., ftype="h5"), the auditory dSPM estimate of
 * test_inv_source_estimate_h5_python) opens with both hemispheres and peaks on the superior temporal gyrus, as it
 * does in MNE-Python; a volume estimate opens in the File contents tile, not on the cortex.
 */
void test_estimate_h5()
{
    const std::filesystem::path tests = std::filesystem::path(DATA_DIR).parent_path().parent_path();
    const std::filesystem::path file = tests / "test_inv_source_estimate_h5_python" / "data" / "surface-stc.h5";
    CHECK(detect_analyze_file_kind(file) == AnalyzeFileKind::SourceEstimate);
    Expected<AnalyzeFileContent> content = read_analyze_file(file);
    CHECK(content && content->hemisphere == -1 && content->report.format == "MNE-Python source estimate (-stc.h5)" && analyze_is_cortical_pair(*content->estimate));
    if (!content) {
        return;
    }
    CHECK(content->report.fact("Hemispheres") == std::format("left {} and right {} vertices", content->estimate->spaceSizes[0], content->estimate->spaceSizes[1]));
    CHECK(content->report.fact("Subject") == "sample");
    // The File contents tile shows the groups and datasets of the HDF5 file
    const AnalyzeTreeNode* dataset = find_node(content->report.structure, "key_data");
    CHECK(dataset != nullptr && dataset->detail.starts_with("float64") && dataset->detail.ends_with(std::format("{} \xC3\x97 {}", content->estimate->data.rows(), content->estimate->data.cols())));
    const std::array<SourceEstimate, 2> halves = analyze_split_hemispheres(*content->estimate);
    CHECK(std::ssize(halves[0].vertices) == content->estimate->spaceSizes[0] && halves[0].data.rows() + halves[1].data.rows() == content->estimate->data.rows());

    // A volume and a vector estimate are no estimates of the cortex
    for (const std::string_view name : {"volume-stc.h5", "vector-stc.h5"}) {
        Expected<AnalyzeFileContent> other = read_analyze_file(tests / "test_inv_source_estimate_h5_python" / "data" / std::string(name));
        CHECK(other && !analyze_is_cortical_pair(*other->estimate));
    }
    Expected<AnalyzeFileContent> volume = read_analyze_file(tests / "test_inv_source_estimate_h5_python" / "data" / "volume-stc.h5");
    CHECK(volume && volume->report.fact("Source spaces").starts_with("volume: 1 ("));
    // A mixed estimate: its cortex and its volumes, as MixedSourceEstimate.surface() and volume()
    Expected<AnalyzeFileContent> mixed = read_analyze_file(tests / "test_inv_source_estimate_h5_python" / "data" / "mixed-stc.h5");
    CHECK(mixed && mixed->report.fact("Source spaces").starts_with("mixed: cortex "));

    AnalyzeSession session;
    CHECK(session.open_subject(data("mne-cpp-test-data/subjects"), "sample").has_value());
    Expected<std::vector<std::string>> opened = session.open_file(file);
    CHECK(opened && opened->size() == 1);
    const AnalyzeEstimate* estimate = session.estimate();
    CHECK(estimate != nullptr && estimate->left_rows == content->estimate->spaceSizes[0] && estimate->stc.data.rows() == content->estimate->data.rows());
    const std::optional<AnalyzePeak> peak = session.peak();
    CHECK(peak.has_value());
    if (peak) {
        std::printf("-stc.h5: peak at %.1f ms, vertex %d of hemisphere %d, %s\n", peak->time * 1000.0, peak->vertex, peak->hemisphere, peak->label.c_str());
        CHECK(peak->label.starts_with("superiortemporal"));
    }
}

/**
 * MNE-Python's other HDF5 files open by their name and, named otherwise, by the keys h5io saved in them; the file
 * inspector reports what MNE-Python wrote (tfr_oracle.json, beamformer_oracle.json, morph_oracle.json of the
 * readers' tests, generated with MNE-Python); SNIRF and EEGLAB recordings in HDF5 are raw data with their structure.
 */
void test_hdf5_files(const std::filesystem::path& dir)
{
    const std::filesystem::path tests = std::filesystem::path(DATA_DIR).parent_path().parent_path();
    const std::filesystem::path tfr = tests / "test_dsp_tfr_io_python" / "data";
    const std::filesystem::path beamformer = tests / "test_inv_beamformer_io_python" / "data";
    const std::filesystem::path morph = tests / "test_inv_source_morph_io_python" / "data";
    const std::vector<std::pair<std::filesystem::path, AnalyzeFileKind>> files = {
        {tfr / "average-tfr.h5", AnalyzeFileKind::TimeFrequency},
        {tfr / "conditions-tfr.h5", AnalyzeFileKind::TimeFrequency},
        {tfr / "epochs-tfr.h5", AnalyzeFileKind::TimeFrequency},
        {tfr / "raw-spectrum.h5", AnalyzeFileKind::Spectrum},
        {tfr / "epochs-spectrum.h5", AnalyzeFileKind::Spectrum},
        {tfr / "csd.h5", AnalyzeFileKind::CrossSpectralDensity},
        {beamformer / "lcmv-lcmv.h5", AnalyzeFileKind::Beamformer},
        {beamformer / "dics-dics.h5", AnalyzeFileKind::Beamformer},
        {morph / "surface-morph.h5", AnalyzeFileKind::SourceMorph},
        {morph / "volume-morph.h5", AnalyzeFileKind::SourceMorph},
        {tests / "test_inv_source_estimate_h5_python" / "data" / "mixed-stc.h5", AnalyzeFileKind::SourceEstimate},
        {tests / "test_io_snirf_python" / "data" / "kernel_hb.snirf", AnalyzeFileKind::Raw},
        {tests / "test_io_eeglab_python" / "data" / "raw-h5.set", AnalyzeFileKind::Raw},
    };
    for (const auto& [file, kind] : files) {
        CHECK(detect_analyze_file_kind(file) == kind);
        // Named otherwise, by what the file holds
        if (file.extension() == ".h5") {
            const std::filesystem::path renamed = dir / "renamed.h5";
            std::filesystem::copy_file(file, renamed, std::filesystem::copy_options::overwrite_existing);
            const AnalyzeFileKind found = detect_analyze_file_kind(renamed);
            if (found != kind) {
                std::fprintf(stderr, "%s renamed: %s instead of %s\n", utf8_from_path(file.filename()).c_str(), std::string(analyze_file_kind_name(found)).c_str(), std::string(analyze_file_kind_name(kind)).c_str());
            }
            CHECK(found == kind);
        }
        Expected<AnalyzeFileContent> content = read_analyze_file(file);
        if (!content) {
            std::fprintf(stderr, "%s: %s\n", utf8_from_path(file.filename()).c_str(), content.error().what());
        }
        CHECK(content && content->kind == kind && !content->report.structure.children.empty());
        CHECK(analyze_view_of(kind) == (kind == AnalyzeFileKind::Raw ? "raw" : (kind == AnalyzeFileKind::SourceEstimate ? "brain" : "files")));
    }
    // Something else in HDF5 is no file MNE Analyze reads
    CHECK(detect_analyze_file_kind(tfr / "averages.h5") == AnalyzeFileKind::Unknown);

    const auto open = [](const std::filesystem::path& file) {
        Expected<AnalyzeFileContent> content = read_analyze_file(file);
        return content ? std::move(*content) : AnalyzeFileContent{};
    };
    const AnalyzeFileContent average = open(tfr / "average-tfr.h5");
    CHECK(average.report.format == "MNE-Python time-frequency power (-tfr.h5)" && average.report.fact("Conditions") == "1" && average.report.channels.size() == 4);
    CHECK(average.report.fact("Channels").starts_with("4 (") && average.tfrs && average.tfrs->size() == 1);
    const AnalyzeFileContent conditions = open(tfr / "conditions-tfr.h5");
    CHECK(conditions.report.fact("Conditions") == "2");
    const AnalyzeFileContent epochs = open(tfr / "epochs-tfr.h5");
    CHECK(epochs.report.fact("Epochs").starts_with("8 of morlet, 15 to 30 Hz (3 frequencies)"));
    const AnalyzeFileContent raw = open(tfr / "raw-spectrum.h5");
    CHECK(raw.report.fact("Power") == "welch of Raw (continuous data)" && raw.report.fact("Frequencies").ends_with("(137 frequencies)") && raw.report.channels.size() == 5);
    const AnalyzeFileContent spectra = open(tfr / "epochs-spectrum.h5");
    CHECK(spectra.report.fact("Epochs") == "8 of multitaper" && spectra.report.fact("Frequencies").ends_with("(21 frequencies)"));
    const AnalyzeFileContent csd = open(tfr / "csd.h5");
    CHECK(csd.report.format == "MNE-Python cross-spectral density (-csd.h5)" && csd.report.fact("Channels") == "4" && csd.report.fact("FFT length") == "301" && csd.report.fact("Projectors") == "2");
    CHECK(csd.report.fact("Frequencies") == "9.97699 to 11.9724 Hz (2 frequencies)" && csd.report.channels.front().name == "MEG 0113");
    const AnalyzeFileContent lcmv = open(beamformer / "lcmv-lcmv.h5");
    CHECK(lcmv.report.format == "MNE-Python LCMV beamformer (-lcmv.h5)" && lcmv.report.fact("Subject") == "sample" && lcmv.report.fact("Sources") == "42 of a surface source space");
    CHECK(lcmv.report.fact("Channels") == "52" && lcmv.report.fact("Orientation") == "fixed, max-power" && lcmv.report.fact("Weight normalization") == "unit-noise-gain");
    const AnalyzeFileContent dics = open(beamformer / "dics-dics.h5");
    CHECK(dics.report.fact("Kind") == "DICS" && !dics.report.fact("Frequencies").empty());
    const AnalyzeFileContent surface = open(morph / "surface-morph.h5");
    CHECK(surface.report.fact("Subjects") == "sample \xE2\x86\x92 fsaverage" && surface.report.fact("Sources") == "7498 \xE2\x86\x92 1284");
    CHECK(surface.report.fact("Spacing") == "ico 3" && surface.report.fact("Smoothing") == "automatic" && surface.report.fact("Matrix") == "1284 \xC3\x97 7498, 41896 non-zero");
    const AnalyzeFileContent volume = open(morph / "volume-morph.h5");
    CHECK(volume.report.fact("Kind") == "volume" && volume.report.fact("Grid") == "17 \xC3\x97 17 \xC3\x97 17 voxels" && volume.report.fact("Voxel size") == "15 mm");
    CHECK(volume.report.fact("Matrix") == "1582 \xC3\x97 392, 32028 non-zero");
    const AnalyzeFileContent snirf = open(tests / "test_io_snirf_python" / "data" / "kernel_hb.snirf");
    CHECK(find_node(snirf.report.structure, "nirs") != nullptr && !snirf.report.channels.empty());
}

/** The names of the files of the A4 steps and the frames of a movie. */
void test_results_names()
{
    // Every error reaches the agent with a hint, the caller's or one for its kind
    CHECK(analyze_error_of(Error(ErrorCode::Io, "unreadable"), "open another").hint == "open another");
    for (const ErrorCode code : {ErrorCode::NotFound, ErrorCode::InvalidArgument, ErrorCode::Io, ErrorCode::Cancelled, ErrorCode::Format, ErrorCode::Unsupported}) {
        CHECK(!analyze_error_of(Error(code, "x")).hint.empty());
    }
    CHECK(analyze_fiff_stem("sample_audvis_raw.fif") == "sample_audvis" && analyze_fiff_stem("sample_audvis-ave.fif") == "sample_audvis");
    CHECK(analyze_source_space_spacing("sample-oct-6-src.fif") == "oct-6" && analyze_source_space_spacing("sample-all-src.fif") == "all");
    CHECK(analyze_forward_file("/d/sample_audvis_raw.fif", "/s/sample-oct-6-src.fif", true, true) == std::filesystem::path("/d/sample_audvis-meg-eeg-oct-6-fwd.fif"));
    CHECK(analyze_forward_file("/d/sample_audvis_raw.fif", "/s/sample-ico-4-src.fif", true, false) == std::filesystem::path("/d/sample_audvis-meg-ico-4-fwd.fif"));
    CHECK(analyze_inverse_file("/d/sample_audvis-meg-eeg-oct-6-fwd.fif", true) == std::filesystem::path("/d/sample_audvis-meg-eeg-oct-6-fixed-inv.fif"));
    CHECK(analyze_file_slug("Left Auditory") == "left_auditory" && analyze_file_slug("  a--b ") == "a_b");
    CHECK(analyze_morph_file("/d/sample_audvis-ave.fif", "dSPM", "Left Auditory", "fsaverage") == std::filesystem::path("/d/sample_audvis-dspm-left_auditory-fsaverage"));
    // Frames every 20 ms from 50 to 150 ms of samples every 10 ms from -0.1 s: the nearest samples, none twice
    const Eigen::RowVectorXf times = Eigen::RowVectorXf::LinSpaced(41, -0.1f, 0.3f);
    const std::vector<Eigen::Index> samples = analyze_movie_samples(times, 0.05, 0.15, 0.02);
    CHECK((samples == std::vector<Eigen::Index>{15, 17, 19, 21, 23, 25}));
    CHECK(analyze_movie_samples(times, 0.0, 0.02, 0.001).size() == 3);
    CHECK(analyze_movie_samples(times, 1.0, 2.0, 0.1).empty() && analyze_movie_samples(times, 0.2, 0.1, 0.01).empty());
    // What estimated the covariance: the method kept, its log-likelihood and those of the others
    const JSONValue chosen(JSONObject{{"method", "shrunk"},
                                      {"loglik", -1466.59},
                                      {"regularized", false},
                                      {"estimators", JSONArray{JSONObject{{"method", "shrunk"}, {"loglik", -1466.59}}, JSONObject{{"method", "empirical"}, {"loglik", -1574.61}}}}});
    CHECK(analyze_covariance_summary(chosen) == "shrunk, log-likelihood -1466.6 (empirical -1574.6)");
    const JSONValue regularised(JSONObject{{"method", "empirical"}, {"loglik", nullptr}, {"regularized", JSONObject{{"mag", 0.1}}}});
    CHECK(analyze_covariance_summary(regularised) == "empirical, regularised");
    CHECK(analyze_covariance_summary(JSONValue(JSONObject{})).empty());
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const TemporaryDirectory dir("test_analyze_core");
    test_kinds();
    test_results_names();
    test_reports(dir.path());
    test_projects(dir.path());
    test_epochs_events_projectors(dir.path());
    test_dipole_file_session();
    test_mri_planes();
    test_estimate_files();
    test_estimate_h5();
    test_hdf5_files(dir.path());
    test_estimate_parts();
    test_sample(dir.path());
    test_subject_change(dir.path());
    test_eeg_reference(dir.path());
    test_connectivity_epochs(dir.path());
    test_bem_on_mri();
    test_anatomy(dir.path());
    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_analyze_core: all checks passed\n");
    return 0;
}
