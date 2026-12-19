//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_file_kind.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The kinds of files MNE Analyze opens and how a file's kind is found.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_file_kind.h"

#include <mne/base/base.h>
#include <mne/io/hdf5/hdf5_file.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <optional>
#include <string>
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

struct KindNames
{
    AnalyzeFileKind kind;
    std::string_view name;
    std::string_view label;
};

constexpr std::array<KindNames, 29> kKinds = {{
    {AnalyzeFileKind::Unknown, "unknown", "Other file"},
    {AnalyzeFileKind::Project, "project", "MNA project"},
    {AnalyzeFileKind::Raw, "raw", "Raw data"},
    {AnalyzeFileKind::Evoked, "evoked", "Evoked responses"},
    {AnalyzeFileKind::Covariance, "covariance", "Noise covariance"},
    {AnalyzeFileKind::Forward, "forward", "Forward solution"},
    {AnalyzeFileKind::Inverse, "inverse", "Inverse operator"},
    {AnalyzeFileKind::SourceSpace, "source_space", "Source spaces"},
    {AnalyzeFileKind::SourceEstimate, "source_estimate", "Source estimate"},
    {AnalyzeFileKind::Surface, "surface", "FreeSurfer surface"},
    {AnalyzeFileKind::Annotation, "annotation", "FreeSurfer parcellation"},
    {AnalyzeFileKind::Label, "label", "FreeSurfer label"},
    {AnalyzeFileKind::Bem, "bem", "BEM surfaces"},
    {AnalyzeFileKind::BemSolution, "bem_solution", "BEM solution"},
    {AnalyzeFileKind::Transform, "transform", "Coordinate transform"},
    {AnalyzeFileKind::Digitizer, "digitizer", "Digitizer points"},
    {AnalyzeFileKind::Dipoles, "dipoles", "Dipoles"},
    {AnalyzeFileKind::MriVolume, "mri", "MRI volume"},
    {AnalyzeFileKind::Electrodes, "electrodes", "Electrode contacts"},
    {AnalyzeFileKind::ContactValues, "contact_values", "Contact values"},
    {AnalyzeFileKind::Image, "image", "Camera frame"},
    {AnalyzeFileKind::TimeFrequency, "time_frequency", "Time-frequency power"},
    {AnalyzeFileKind::Spectrum, "spectrum", "Power spectrum"},
    {AnalyzeFileKind::CrossSpectralDensity, "cross_spectral_density", "Cross-spectral density"},
    {AnalyzeFileKind::SourceMorph, "source_morph", "Source morph"},
    {AnalyzeFileKind::Beamformer, "beamformer", "Beamformer"},
    {AnalyzeFileKind::Epochs, "epochs", "Epochs"},
    {AnalyzeFileKind::Events, "events", "Events"},
    {AnalyzeFileKind::Projectors, "projectors", "SSP projectors"},
}};

/** The FreeSurfer surfaces of a subject's surf folder, as lh.<name> and rh.<name>. */
constexpr std::array<std::string_view, 10> kSurfaceNames = {"pial", "white", "inflated", "orig", "smoothwm", "sphere", "sphere.reg", "inflated_pre", "pial-outer-smoothed", "seghead"};

/** @return The kind of a FIFF file by the blocks it holds. */
AnalyzeFileKind fiff_kind_by_content(const std::filesystem::path& path)
{
    Expected<FIFFStream> stream = FIFFStream::open(path);
    if (!stream || !stream->dirtree()) {
        return AnalyzeFileKind::Unknown;
    }
    const std::shared_ptr<FIFFDirNode>& tree = stream->dirtree();
    const auto has = [&tree](int kind) {
        return !tree->dir_tree_find(kind).empty();
    };
    const auto anyTag = [](const std::shared_ptr<FIFFDirNode>& node, int kind, const auto& self) -> bool {
        if (std::ranges::any_of(node->dir, [kind](const FIFFDirEntry& entry) { return entry.kind == kind; })) {
            return true;
        }
        return std::ranges::any_of(node->children, [&](const std::shared_ptr<FIFFDirNode>& child) { return self(child, kind, self); });
    };

    if (has(FIFFB_MNE_INVERSE_SOLUTION)) {
        return AnalyzeFileKind::Inverse;
    }
    if (has(FIFFB_MNE_FORWARD_SOLUTION)) {
        return AnalyzeFileKind::Forward;
    }
    // Epochs before evoked responses and raw data: their measurement info has digitizer points as any other
    if (has(FIFFB_MNE_EPOCHS)) {
        return AnalyzeFileKind::Epochs;
    }
    if (has(FIFFB_EVOKED)) {
        return AnalyzeFileKind::Evoked;
    }
    if (has(FIFFB_RAW_DATA) || has(FIFFB_CONTINUOUS_DATA) || has(FIFFB_SMSH_RAW_DATA)) {
        return AnalyzeFileKind::Raw;
    }
    if (has(FIFFB_MNE_COV)) {
        return AnalyzeFileKind::Covariance;
    }
    if (has(FIFFB_BEM)) {
        return anyTag(tree, FIFF_BEM_POT_SOLUTION, anyTag) ? AnalyzeFileKind::BemSolution : AnalyzeFileKind::Bem;
    }
    if (has(FIFFB_MNE_SOURCE_SPACE)) {
        return AnalyzeFileKind::SourceSpace;
    }
    if (has(FIFFB_MNE_EVENTS)) {
        return AnalyzeFileKind::Events;
    }
    if (has(FIFFB_ISOTRAK)) {
        return AnalyzeFileKind::Digitizer;
    }
    if (has(FIFFB_PROJ)) {
        return AnalyzeFileKind::Projectors;
    }
    if (anyTag(tree, FIFF_COORD_TRANS, anyTag)) {
        return AnalyzeFileKind::Transform;
    }
    return AnalyzeFileKind::Unknown;
}

/**
 * @return The kind of a CSV, TSV or text table by its rows: electrode contacts (name, x, y, z [, lead [, type]]) or
 *         contact values (name, value), each row a name that is no number followed by numbers. A header row (or a
 *         comment row before the first row) must name the columns as those; a text file (.txt) needs one. Unknown for
 *         anything else, for data of other programs that happen to be numbers in columns.
 */
AnalyzeFileKind table_kind(const std::filesystem::path& path, bool needsHeader)
{
    std::ifstream in(path);
    std::string line;
    std::optional<AnalyzeFileKind> kind;
    bool header = false;
    int rows = 0;
    // A few rows tell; a table of contacts is short
    while (rows < 64 && std::getline(in, line)) {
        std::string_view text = trimmed(line);
        if (text.empty()) {
            continue;
        }
        const bool comment = text.front() == '#';
        if (comment) {
            text = trimmed(text.substr(1));
        }
        const StringList parts = split(text, text.find('\t') != std::string_view::npos ? '\t' : ',');
        const bool numbers = parts.size() >= 2 && std::all_of(parts.begin() + 1, parts.begin() + std::min<std::ptrdiff_t>(4, std::ssize(parts)), [](const std::string& part) { return to_double(part).has_value(); });
        if (comment || (!numbers && rows == 0 && !header)) {
            if (header || rows > 0) {
                continue;
            }
            // The names of the columns: name, x, y, z for contacts, two columns for values
            const auto named = [&parts](std::size_t i, std::string_view name) {
                return parts.size() > i && to_lower(trimmed(parts[i])).starts_with(name);
            };
            if (named(1, "x") && named(2, "y") && named(3, "z")) {
                kind = AnalyzeFileKind::Electrodes;
                header = true;
            } else if (parts.size() == 2 && !to_double(parts[1])) {
                kind = AnalyzeFileKind::ContactValues;
                header = true;
            } else if (!comment) {
                return AnalyzeFileKind::Unknown;
            }
            continue;
        }
        if (parts.empty() || to_double(parts[0]) || !numbers) {
            return AnalyzeFileKind::Unknown;
        }
        const AnalyzeFileKind row = parts.size() >= 4 ? AnalyzeFileKind::Electrodes : (parts.size() == 2 ? AnalyzeFileKind::ContactValues : AnalyzeFileKind::Unknown);
        if (row == AnalyzeFileKind::Unknown || (kind && *kind != row)) {
            return AnalyzeFileKind::Unknown;
        }
        kind = row;
        ++rows;
    }
    if (rows == 0 || (needsHeader && !header)) {
        return AnalyzeFileKind::Unknown;
    }
    return kind.value_or(AnalyzeFileKind::Unknown);
}

/** @return Whether a file is a MAT-file: its header text starts with "MATLAB" (of MATLAB 5 and the user block of 7.3). */
bool mat_file(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::array<char, 6> head{};
    return in.read(head.data(), static_cast<std::streamsize>(head.size())) && std::string_view(head.data(), head.size()) == "MATLAB";
}

bool has_suffix(const std::string& name, std::initializer_list<std::string_view> suffixes)
{
    return std::ranges::any_of(suffixes, [&name](std::string_view suffix) { return name.ends_with(suffix); });
}

/** @return Whether a group of an HDF5 file holds every key of h5io's mapping of a Python dict ("key_<name>"). */
bool has_keys(const HDF5Group& group, std::initializer_list<std::string_view> keys)
{
    return std::ranges::all_of(keys, [&group](std::string_view key) { return group.contains(std::format("key_{}", key)); });
}

/** @return The kind of an object MNE-Python saved through h5io in a group, by the keys of its dict. */
AnalyzeFileKind h5io_kind(const HDF5Group& group)
{
    if (has_keys(group, {"subject_from", "subject_to", "morph_mat"})) {
        return AnalyzeFileKind::SourceMorph;
    }
    if (has_keys(group, {"kind", "weights", "ch_names", "n_sources"})) {
        return AnalyzeFileKind::Beamformer;
    }
    if (has_keys(group, {"data", "vertices", "tmin", "tstep"})) {
        return AnalyzeFileKind::SourceEstimate;
    }
    if (has_keys(group, {"data", "freqs", "times", "dims"})) {
        return AnalyzeFileKind::TimeFrequency;
    }
    if (has_keys(group, {"data", "freqs", "dims"})) {
        return AnalyzeFileKind::Spectrum;
    }
    return AnalyzeFileKind::Unknown;
}

/**
 * @return The kind of an HDF5 file by what MNE-Python saved in it: h5io's group "mnepython" (or "h5io") with the
 *         keys of the object or the conditions of mne.time_frequency.write_tfrs, or "conpy" for a CSD.
 */
AnalyzeFileKind hdf5_kind_by_content(const std::filesystem::path& path)
{
    Expected<HDF5File> file = HDF5File::open(path);
    if (!file) {
        return AnalyzeFileKind::Unknown;
    }
    const HDF5Group root = file->root();
    if (root.contains("conpy")) {
        Expected<HDF5Group> csd = root.group("conpy");
        return csd && has_keys(*csd, {"data", "frequencies", "ch_names"}) ? AnalyzeFileKind::CrossSpectralDensity : AnalyzeFileKind::Unknown;
    }
    for (const std::string_view title : {"mnepython", "h5io"}) {
        if (!root.contains(title)) {
            continue;
        }
        Expected<HDF5Group> group = root.group(title);
        if (!group) {
            continue;
        }
        if (const AnalyzeFileKind kind = h5io_kind(*group); kind != AnalyzeFileKind::Unknown) {
            return kind;
        }
        // The TFRs of several conditions (write_tfrs): a list of (comment, TFR) tuples, h5io's idx_<i> groups with
        // the comment in idx_0 and the TFR in idx_1
        Expected<std::vector<std::string>> names = group->linkNames();
        if (names && !names->empty() && std::ranges::all_of(*names, [&group](const std::string& name) {
                Expected<HDF5Group> condition = group->group(std::format("{}/idx_1", name));
                return condition && h5io_kind(*condition) == AnalyzeFileKind::TimeFrequency;
            })) {
            return AnalyzeFileKind::TimeFrequency;
        }
    }
    return AnalyzeFileKind::Unknown;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::analyze_file_kind_name(AnalyzeFileKind kind) noexcept
{
    const auto found = std::ranges::find(kKinds, kind, &KindNames::kind);
    return found != kKinds.end() ? found->name : "unknown";
}

//=============================================================================================================

std::string_view mne::analyze_file_kind_label(AnalyzeFileKind kind) noexcept
{
    const auto found = std::ranges::find(kKinds, kind, &KindNames::kind);
    return found != kKinds.end() ? found->label : "Other file";
}

//=============================================================================================================

std::string_view mne::analyze_view_of(AnalyzeFileKind kind) noexcept
{
    switch (kind) {
        case AnalyzeFileKind::Raw:
            return "raw";
        case AnalyzeFileKind::Evoked:
            return "evoked";
        case AnalyzeFileKind::MriVolume:
            return "mri";
        case AnalyzeFileKind::Electrodes:
        case AnalyzeFileKind::ContactValues:
        case AnalyzeFileKind::Image:
            return "inspect";
        case AnalyzeFileKind::Surface:
        case AnalyzeFileKind::Annotation:
        case AnalyzeFileKind::Label:
        case AnalyzeFileKind::SourceEstimate:
        case AnalyzeFileKind::SourceSpace:
        case AnalyzeFileKind::Bem:
        case AnalyzeFileKind::BemSolution:
        case AnalyzeFileKind::Dipoles:
        case AnalyzeFileKind::Transform:
        case AnalyzeFileKind::Inverse:
        case AnalyzeFileKind::Forward:
            return "brain";
        case AnalyzeFileKind::Unknown:
        case AnalyzeFileKind::Project:
        case AnalyzeFileKind::Covariance:
        case AnalyzeFileKind::Digitizer:
        case AnalyzeFileKind::TimeFrequency:
        case AnalyzeFileKind::Spectrum:
        case AnalyzeFileKind::CrossSpectralDensity:
        case AnalyzeFileKind::SourceMorph:
        case AnalyzeFileKind::Beamformer:
        case AnalyzeFileKind::Epochs:
        case AnalyzeFileKind::Events:
        case AnalyzeFileKind::Projectors:
            break;
    }
    return "files";
}

//=============================================================================================================

std::optional<AnalyzeFileKind> mne::analyze_file_kind_from_name(std::string_view name) noexcept
{
    const auto found = std::ranges::find(kKinds, name, &KindNames::name);
    if (found == kKinds.end()) {
        return std::nullopt;
    }
    return found->kind;
}

//=============================================================================================================

std::vector<AnalyzeFileKind> mne::analyze_file_kinds()
{
    std::vector<AnalyzeFileKind> kinds;
    for (const KindNames& entry : kKinds) {
        if (entry.kind != AnalyzeFileKind::Unknown) {
            kinds.push_back(entry.kind);
        }
    }
    return kinds;
}

//=============================================================================================================

int mne::analyze_hemisphere_of(const std::filesystem::path& path)
{
    const std::string name = to_lower(utf8_from_path(path.filename()));
    if (name.starts_with("lh.") || name.contains("-lh.") || name.contains("_lh.") || name.contains(".lh.")) {
        return 0;
    }
    if (name.starts_with("rh.") || name.contains("-rh.") || name.contains("_rh.") || name.contains(".rh.")) {
        return 1;
    }
    return -1;
}

//=============================================================================================================

AnalyzeFileKind mne::detect_analyze_file_kind(const std::filesystem::path& path)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return AnalyzeFileKind::Unknown;
    }
    const std::string name = to_lower(utf8_from_path(path.filename()));
    if (has_suffix(name, {".mna", ".mnx"})) {
        return AnalyzeFileKind::Project;
    }
    // MNE-Python's stc.save(fname, ftype="h5") names the file <stem>-stc.h5
    if (has_suffix(name, {".stc", "-stc.h5", "_stc.h5"})) {
        return AnalyzeFileKind::SourceEstimate;
    }
    // The names mne.time_frequency.read_tfrs, Spectrum.save, SourceMorph.save and Beamformer.save use
    if (has_suffix(name, {"-tfr.h5", "_tfr.h5", "-tfr.hdf5", "_tfr.hdf5"})) {
        return AnalyzeFileKind::TimeFrequency;
    }
    if (has_suffix(name, {"-spectrum.h5", "_spectrum.h5"})) {
        return AnalyzeFileKind::Spectrum;
    }
    if (has_suffix(name, {"-csd.h5", "_csd.h5"})) {
        return AnalyzeFileKind::CrossSpectralDensity;
    }
    if (has_suffix(name, {"-morph.h5", "_morph.h5"})) {
        return AnalyzeFileKind::SourceMorph;
    }
    if (has_suffix(name, {"-lcmv.h5", "-dics.h5"})) {
        return AnalyzeFileKind::Beamformer;
    }
    if (has_suffix(name, {".h5", ".hdf5"})) {
        return hdf5_kind_by_content(path);
    }
    if (has_suffix(name, {".dip", ".bdip"})) {
        return AnalyzeFileKind::Dipoles;
    }
    if (has_suffix(name, {".mgz", ".mgh", ".nii", ".nii.gz"})) {
        return AnalyzeFileKind::MriVolume;
    }
    // An EEGLAB .set is a MAT-file (MATLAB 5 or 7.3); other programs name other files so (NIRx's configuration)
    if (has_suffix(name, {".set"})) {
        return mat_file(path) ? AnalyzeFileKind::Raw : AnalyzeFileKind::Unknown;
    }
    // Raw data of EEG and fNIRS systems, which read_raw() reads beside FIFF
    if (has_suffix(name, {".edf", ".bdf", ".vhdr", ".ahdr", ".snirf"})) {
        return AnalyzeFileKind::Raw;
    }
    if (has_suffix(name, {".annot"})) {
        return AnalyzeFileKind::Annotation;
    }
    if (has_suffix(name, {".label"})) {
        return AnalyzeFileKind::Label;
    }
    if (has_suffix(name, {".png"})) {
        return AnalyzeFileKind::Image;
    }
    if (has_suffix(name, {"_electrodes.tsv"})) {
        return AnalyzeFileKind::Electrodes;
    }
    // MNE's text event files (mne.read_events)
    if (has_suffix(name, {".eve", "-eve.txt", "_eve.txt", "-eve.lst"})) {
        return AnalyzeFileKind::Events;
    }
    if (has_suffix(name, {".csv", ".tsv", ".txt"})) {
        return table_kind(path, has_suffix(name, {".txt"}));
    }
    if (has_suffix(name, {".surf"})) {
        return AnalyzeFileKind::Surface;
    }
    if (name.starts_with("lh.") || name.starts_with("rh.")) {
        const std::string_view surface = std::string_view(name).substr(3);
        if (std::ranges::find(kSurfaceNames, surface) != kSurfaceNames.end()) {
            return AnalyzeFileKind::Surface;
        }
    }
    if (!has_suffix(name, {".fif", ".fiff"})) {
        return AnalyzeFileKind::Unknown;
    }
    // MNE's names first, as mne.read_* checks them, then what the file holds
    if (has_suffix(name, {"-bem-sol.fif", "_bem-sol.fif", "-sol.fif"})) {
        return AnalyzeFileKind::BemSolution;
    }
    if (has_suffix(name, {"-bem.fif", "_bem.fif", "-head.fif", "-head-dense.fif", "-head-sparse.fif"})) {
        return AnalyzeFileKind::Bem;
    }
    if (has_suffix(name, {"-trans.fif", "_trans.fif"})) {
        return AnalyzeFileKind::Transform;
    }
    if (has_suffix(name, {"-inv.fif", "_inv.fif"})) {
        return AnalyzeFileKind::Inverse;
    }
    if (has_suffix(name, {"-fwd.fif", "_fwd.fif"})) {
        return AnalyzeFileKind::Forward;
    }
    if (has_suffix(name, {"-cov.fif", "_cov.fif"})) {
        return AnalyzeFileKind::Covariance;
    }
    if (has_suffix(name, {"-src.fif", "_src.fif"})) {
        return AnalyzeFileKind::SourceSpace;
    }
    if (has_suffix(name, {"-ave.fif", "_ave.fif"})) {
        return AnalyzeFileKind::Evoked;
    }
    if (has_suffix(name, {"-dig.fif", "_dig.fif"})) {
        return AnalyzeFileKind::Digitizer;
    }
    if (has_suffix(name, {"-epo.fif", "_epo.fif"})) {
        return AnalyzeFileKind::Epochs;
    }
    if (has_suffix(name, {"-eve.fif", "_eve.fif"})) {
        return AnalyzeFileKind::Events;
    }
    if (has_suffix(name, {"-proj.fif", "_proj.fif"})) {
        return AnalyzeFileKind::Projectors;
    }
    return fiff_kind_by_content(path);
}

//=============================================================================================================

std::filesystem::path mne::analyze_stc_partner(const std::filesystem::path& path)
{
    const std::string name = utf8_from_path(path.filename());
    for (const auto& [from, to] : {std::pair{"-lh.stc", "-rh.stc"}, std::pair{"-rh.stc", "-lh.stc"}}) {
        if (name.ends_with(from)) {
            return path.parent_path() / path_from_utf8(name.substr(0, name.size() - std::string_view(from).size()) + to);
        }
    }
    return {};
}
