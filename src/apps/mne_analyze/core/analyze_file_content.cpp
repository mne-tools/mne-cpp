//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_file_content.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A file as MNE Analyze opens it: its data, read by the library reader of its kind, and its report.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_file_content.h"

#include <mne/inv/beamformer/beamformer_io.h>
#include <mne/inv/morph/source_morph_io.h>
#include <mne/inv/source_estimate_h5.h>
#include <mne/io/eeglab/eeglab_reader.h>
#include <mne/io/hdf5/hdf5_file.h>
#include <mne/io/io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <numbers>
#include <set>
#include <string_view>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Tags of one kind in a row of a block beyond this many are one node, e.g. the data buffers of raw data. */
constexpr std::size_t kRunLength = 3;

/** Tags whose value is read and shown when they are at most this large. */
constexpr int kValueBytes = 256;

std::string type_name(int type)
{
    switch (type & 0xFFFF) {
        case FIFFT_VOID:
            return "void";
        case FIFFT_BYTE:
            return "byte";
        case FIFFT_SHORT:
            return "int16";
        case FIFFT_INT:
            return "int32";
        case FIFFT_FLOAT:
            return "float";
        case FIFFT_DOUBLE:
            return "double";
        case FIFFT_JULIAN:
            return "julian";
        case FIFFT_USHORT:
            return "uint16";
        case FIFFT_UINT:
            return "uint32";
        case FIFFT_STRING:
            return "string";
        case FIFFT_COMPLEX_FLOAT:
            return "complex float";
        case FIFFT_COMPLEX_DOUBLE:
            return "complex double";
        case FIFFT_CH_INFO_STRUCT:
            return "channel info";
        case FIFFT_ID_STRUCT:
            return "id";
        case FIFFT_DIR_ENTRY_STRUCT:
            return "directory";
        case FIFFT_DIG_POINT_STRUCT:
            return "digitizer point";
        case FIFFT_COORD_TRANS_STRUCT:
            return "coordinate transform";
        default:
            return std::format("type {}", type & 0xFFFF);
    }
}

std::string bytes_text(double bytes)
{
    if (bytes < 1024.0) {
        return std::format("{:.0f} B", bytes);
    }
    if (bytes < 1024.0 * 1024.0) {
        return std::format("{:.1f} kB", bytes / 1024.0);
    }
    return std::format("{:.1f} MB", bytes / (1024.0 * 1024.0));
}

/** @return The value of a small tag, or empty. */
std::string tag_value(FIFFStream& stream, const FIFFDirEntry& entry)
{
    if (entry.size > kValueBytes || (entry.type & ~0xFFFF) != 0) {
        return {};
    }
    const int type = entry.type & 0xFFFF;
    if (type != FIFFT_INT && type != FIFFT_FLOAT && type != FIFFT_DOUBLE && type != FIFFT_STRING && type != FIFFT_COORD_TRANS_STRUCT) {
        return {};
    }
    const std::optional<FIFFTag> tag = stream.read_tag(entry.pos);
    if (!tag) {
        return {};
    }
    const auto list = [](auto* values, std::size_t count) {
        std::string text;
        for (std::size_t i = 0; i < std::min<std::size_t>(count, 6); ++i) {
            text += (i > 0 ? ", " : "") + std::format("{:g}", static_cast<double>(values[i]));
        }
        return count > 6 ? text + ", \xE2\x80\xA6" : text;
    };
    switch (type) {
        case FIFFT_INT:
            return tag->to_int() ? list(tag->to_int(), tag->size() / 4) : std::string();
        case FIFFT_FLOAT:
            return tag->to_float() ? list(tag->to_float(), tag->size() / 4) : std::string();
        case FIFFT_DOUBLE:
            return tag->to_double() ? list(tag->to_double(), tag->size() / 8) : std::string();
        case FIFFT_STRING: {
            std::string text = tag->to_string();
            std::ranges::replace(text, '\n', ' ');
            return text.size() > 80 ? text.substr(0, 78) + "\xE2\x80\xA6" : text;
        }
        case FIFFT_COORD_TRANS_STRUCT: {
            const Transform trans = tag->to_coord_trans();
            return std::format("{} \xE2\x86\x92 {}", Transform::frame_name(trans.from), Transform::frame_name(trans.to));
        }
        default:
            return {};
    }
}

std::string tag_name(int kind)
{
    const std::string name = FIFFExplain::tag(kind);
    return name.empty() ? std::format("tag {}", kind) : name;
}

/** Adds the blocks and tags of a FIFF directory node. */
void add_fiff_node(FIFFStream& stream, const FIFFDirNode& node, AnalyzeTreeNode& out, bool values)
{
    const std::string block = FIFFExplain::block(node.type);
    out.text = node.type < 0 ? "file" : (block.empty() ? std::format("block {}", node.type) : block);
    out.detail = std::format("block {} \xC2\xB7 {} tags", node.type, node.dir.size());
    for (std::size_t i = 0; i < node.dir.size();) {
        const FIFFDirEntry& entry = node.dir[i];
        std::size_t run = 1;
        while (i + run < node.dir.size() && node.dir[i + run].kind == entry.kind) {
            ++run;
        }
        AnalyzeTreeNode tag;
        tag.text = tag_name(entry.kind);
        if (run > kRunLength) {
            double bytes = 0.0;
            for (std::size_t k = 0; k < run; ++k) {
                bytes += node.dir[i + k].size;
            }
            tag.text += std::format(" \xC3\x97 {}", run);
            tag.detail = std::format("{} \xC2\xB7 {}", type_name(entry.type), bytes_text(bytes));
            out.children.push_back(std::move(tag));
            i += run;
            continue;
        }
        for (std::size_t k = 0; k < run; ++k) {
            const FIFFDirEntry& one = node.dir[i + k];
            AnalyzeTreeNode item;
            item.text = tag_name(one.kind);
            item.detail = std::format("{} \xC2\xB7 {}", type_name(one.type), bytes_text(one.size));
            if (values) {
                if (const std::string value = tag_value(stream, one); !value.empty()) {
                    item.detail += " \xC2\xB7 " + value;
                }
            }
            out.children.push_back(std::move(item));
        }
        i += run;
    }
    for (const std::shared_ptr<FIFFDirNode>& child : node.children) {
        AnalyzeTreeNode childNode;
        add_fiff_node(stream, *child, childNode, values);
        out.children.push_back(std::move(childNode));
    }
}

std::string frame_text(int frame)
{
    switch (frame) {
        case FIFFV_COORD_DEVICE:
            return "device";
        case FIFFV_COORD_HEAD:
            return "head";
        case FIFFV_COORD_MRI:
            return "MRI (surface RAS)";
        default:
            return std::string(Transform::frame_name(frame));
    }
}

std::string unit_text(int unit)
{
    switch (unit) {
        case FIFF_UNIT_T:
            return "T";
        case FIFF_UNIT_T_M:
            return "T/m";
        case FIFF_UNIT_V:
            return "V";
        default:
            return FIFFExplain::unit(unit);
    }
}

/** Adds the facts, channels and frames of a measurement info. */
void report_info(const Info& info, AnalyzeFileReport& report)
{
    std::map<std::string, int> counts;
    const std::set<std::string> bads(info.bads.begin(), info.bads.end());
    for (const ChannelInfo& channel : info.chs) {
        AnalyzeChannel row;
        row.name = channel.ch_name;
        row.type = analyze_channel_type(channel.kind, channel.unit);
        row.unit = unit_text(channel.unit);
        if (row.type == "grad" || row.type == "mag") {
            row.frame = "device";
        } else if (row.type == "eeg" || row.type == "seeg" || row.type == "ecog") {
            row.frame = "head";
        }
        row.bad = bads.contains(channel.ch_name);
        ++counts[row.type];
        report.channels.push_back(std::move(row));
    }
    std::string summary;
    for (const auto& [type, count] : counts) {
        summary += (summary.empty() ? "" : ", ") + std::format("{} {}", count, type);
    }
    report.facts.emplace_back("Channels", std::format("{} ({})", info.chs.size(), summary));
    report.facts.emplace_back("Sampling rate", std::format("{:g} Hz", info.sfreq));
    if (info.highpass > 0.0f || info.lowpass > 0.0f) {
        report.facts.emplace_back("Filter", std::format("{:g} - {:g} Hz", info.highpass, info.lowpass));
    }
    report.facts.emplace_back("Bad channels", info.bads.empty() ? std::string("none") : join(info.bads, ", "));
    report.facts.emplace_back("Projectors", std::to_string(info.projs.size()));
    report.facts.emplace_back("Digitizer points", std::to_string(info.dig.size()));
    if (counts.contains("grad") || counts.contains("mag")) {
        report.frames.emplace_back("MEG sensors", "device");
    }
    if (!info.dev_head_t.empty()) {
        report.frames.emplace_back("Device to head transform", std::format("{} \xE2\x86\x92 {}", frame_text(info.dev_head_t.from), frame_text(info.dev_head_t.to)));
        const Eigen::Vector3f t = info.dev_head_t.trans.block<3, 1>(0, 3);
        report.facts.emplace_back("Device origin in head", std::format("({:.1f}, {:.1f}, {:.1f}) mm", t.x() * 1000.0f, t.y() * 1000.0f, t.z() * 1000.0f));
    }
    if (counts.contains("eeg")) {
        report.frames.emplace_back("EEG electrodes", "head");
    }
    if (!info.dig.empty()) {
        report.frames.emplace_back("Digitizer points", frame_text(info.dig.front().coord_frame));
    }
}

void report_source_spaces(const SourceSpaces& spaces, AnalyzeFileReport& report, AnalyzeTreeNode& tree)
{
    for (std::int32_t s = 0; s < spaces.size(); ++s) {
        const int hemi = spaces.hemiOf(s);
        const SourceSpaceHemisphere* hemisphere = spaces.hemisphereAt(s);
        const std::string name = hemi == 0 ? "Left hemisphere" : (hemi == 1 ? "Right hemisphere" : std::format("Source space {}", s));
        if (hemisphere != nullptr) {
            report.facts.emplace_back(name, std::format("{} of {} vertices", hemisphere->nuse, hemisphere->np));
            AnalyzeTreeNode node{name, std::format("{} sources", hemisphere->nuse), {}};
            node.children.push_back({"vertices", std::to_string(hemisphere->np), {}});
            node.children.push_back({"triangles", std::to_string(hemisphere->ntri), {}});
            node.children.push_back({"coordinate frame", frame_text(hemisphere->coord_frame), {}});
            tree.children.push_back(std::move(node));
            if (s == 0) {
                report.frames.emplace_back("Source positions", frame_text(hemisphere->coord_frame));
            }
        }
    }
}

std::string orientation_text(int ori)
{
    return ori == FIFFV_MNE_FIXED_ORI ? "fixed" : (ori == FIFFV_MNE_FREE_ORI ? "free" : std::to_string(ori));
}

/** Port of MNE Inspect's CSV reader: name, x, y, z [, lead [, type]] in metres; a header row has no numbers. */
Expected<IEEGImplantation> read_electrode_csv(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) {
        return fail(ErrorCode::NotFound, "cannot open {}", utf8_from_path(path));
    }
    const std::string stem = utf8_from_path(path.filename());
    const std::string fallbackLead = stem.substr(0, stem.find('.'));
    std::vector<IEEGContact> contacts;
    std::map<std::string, IEEGLeadType> declared;
    std::map<std::string, int> leadSize;
    std::string rawLine;
    while (std::getline(file, rawLine)) {
        const std::string_view line = trimmed(rawLine);
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const StringList parts = split(line, line.find('\t') != std::string_view::npos ? '\t' : ',');
        if (parts.size() < 4) {
            continue;
        }
        const std::optional<double> x = to_double(parts[1]);
        const std::optional<double> y = to_double(parts[2]);
        const std::optional<double> z = to_double(parts[3]);
        if (!x || !y || !z) {
            continue;
        }
        const std::string name(trimmed(parts[0]));
        const std::string lead = parts.size() >= 5 && !trimmed(parts[4]).empty() ? std::string(trimmed(parts[4])) : fallbackLead;
        if (parts.size() >= 6) {
            const std::string type = to_lower(trimmed(parts[5]));
            const IEEGLeadType leadType = type == "strip" ? IEEGLeadType::Strip : (type == "grid" ? IEEGLeadType::Grid : IEEGLeadType::Depth);
            if (const auto it = declared.find(lead); it == declared.end() || it->second == IEEGLeadType::Depth) {
                declared[lead] = leadType;
            }
        }
        IEEGContact contact;
        contact.name = name.empty() ? std::format("{}_{}", lead, leadSize[lead]) : name;
        contact.position = Eigen::Vector3f(static_cast<float>(*x), static_cast<float>(*y), static_cast<float>(*z));
        contact.lead = lead;
        contacts.push_back(contact);
        ++leadSize[lead];
    }
    if (contacts.empty()) {
        return fail(ErrorCode::Format, "no contact rows in {}", utf8_from_path(path));
    }
    IEEGImplantation implantation(contacts);
    for (const auto& [lead, type] : declared) {
        implantation.setLeadType(lead, type);
    }
    return implantation;
}

/** Port of MNE Inspect's reader of contact values: name and value per row, comma or tab separated. */
Expected<std::map<std::string, float>> read_contact_values(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) {
        return fail(ErrorCode::NotFound, "cannot open {}", utf8_from_path(path));
    }
    std::map<std::string, float> values;
    std::string rawLine;
    int lineNumber = 0;
    while (std::getline(file, rawLine)) {
        const std::string_view line = trimmed(rawLine);
        ++lineNumber;
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const StringList parts = split(line, line.find('\t') != std::string_view::npos ? '\t' : ',');
        double value = std::numeric_limits<double>::quiet_NaN();
        if (parts.size() >= 2) {
            value = to_double(parts[1]).value_or(value);
        }
        const std::string name = parts.empty() ? std::string() : std::string(trimmed(parts[0]));
        if (name.empty() || !std::isfinite(value)) {
            if (values.empty() && parts.size() >= 2) {
                continue; // a header
            }
            return fail(ErrorCode::Format, "line {} is not 'name, value': {}", lineNumber, line);
        }
        values[name] = static_cast<float>(value);
    }
    if (values.empty()) {
        return fail(ErrorCode::Format, "no values in {}", utf8_from_path(path));
    }
    return values;
}

std::string extent_text(const Eigen::MatrixX3f& rr)
{
    if (rr.rows() == 0) {
        return "\xE2\x80\x94";
    }
    const Eigen::RowVector3f lo = rr.colwise().minCoeff();
    const Eigen::RowVector3f hi = rr.colwise().maxCoeff();
    return std::format("{:.0f} \xC3\x97 {:.0f} \xC3\x97 {:.0f} mm", (hi.x() - lo.x()) * 1000.0f, (hi.y() - lo.y()) * 1000.0f, (hi.z() - lo.z()) * 1000.0f);
}

/** @return The format of raw data that is no FIFF file, by its name as read_raw() reads it. */
std::string raw_format(const std::filesystem::path& path)
{
    const std::string extension = to_lower(utf8_from_path(path.extension()));
    for (const auto& [suffix, format] : std::array<std::pair<std::string_view, std::string_view>, 6>{
             {{".edf", "EDF"}, {".bdf", "BDF"}, {".vhdr", "BrainVision"}, {".ahdr", "BrainVision"}, {".set", "EEGLAB"}, {".snirf", "SNIRF"}}}) {
        if (extension == suffix) {
            return std::string(format);
        }
    }
    return extension.empty() ? std::string("raw data") : std::format("raw data ({})", extension.substr(1));
}

/** @return Whether a file is named as a FIFF file. */
bool fiff_name(const std::filesystem::path& path)
{
    const std::string name = to_lower(utf8_from_path(path.filename()));
    return name.ends_with(".fif") || name.ends_with(".fiff");
}

/** @return Whether a file is named as an HDF5 file of MNE-Python. */
bool is_hdf5_name(const std::filesystem::path& path)
{
    const std::string name = to_lower(utf8_from_path(path.filename()));
    return name.ends_with(".h5") || name.ends_with(".hdf5");
}

/** @return Whether a file may be HDF5 by its name: MNE-Python's files, SNIRF and the MAT-files of MATLAB v7.3 (EEGLAB). */
bool may_be_hdf5(const std::string& name)
{
    return std::ranges::any_of(std::array<std::string_view, 5>{".h5", ".hdf5", ".snirf", ".set", ".mat"}, [&name](std::string_view suffix) { return name.ends_with(suffix); });
}

/** @return The type of a source space as MNE-Python names it (src_type). */
std::string space_type_text(SourceSpaceType type)
{
    switch (type) {
        case SourceSpaceType::Surface:
            return "surface";
        case SourceSpaceType::Volume:
            return "volume";
        case SourceSpaceType::Mixed:
            return "mixed";
        case SourceSpaceType::Discrete:
            return "discrete";
        case SourceSpaceType::Unknown:
            break;
    }
    return "unknown";
}

/** @return A frequency axis as "4 to 40 Hz (10 frequencies)". */
std::string frequencies_text(const Eigen::RowVectorXd& freqs)
{
    if (freqs.size() == 0) {
        return "none";
    }
    return std::format("{:g} to {:g} Hz ({} frequencies)", freqs(0), freqs(freqs.size() - 1), freqs.size());
}

/** @return The axes of a TFR as "4 to 40 Hz (10 frequencies), -100 to 400 ms". */
std::string axes_text(const Eigen::RowVectorXd& freqs, const Eigen::RowVectorXd& times)
{
    if (times.size() == 0) {
        return frequencies_text(freqs);
    }
    return std::format("{}, {:.0f} to {:.0f} ms", frequencies_text(freqs), times(0) * 1000.0, times(times.size() - 1) * 1000.0);
}

/** @return MNE-Python's name of a weight normalization (weight_norm). */
std::string weight_norm_text(BeamformerWeightNorm norm)
{
    switch (norm) {
        case BeamformerWeightNorm::UnitNoiseGain:
            return "unit-noise-gain";
        case BeamformerWeightNorm::NAI:
            return "nai";
        case BeamformerWeightNorm::UnitNoiseGainInv:
            return "unit-noise-gain-invariant";
        case BeamformerWeightNorm::None:
            break;
    }
    return "none";
}

/** @return MNE-Python's name of an orientation pick (pick_ori). */
std::string pick_ori_text(BeamformerPickOri pick)
{
    switch (pick) {
        case BeamformerPickOri::Normal:
            return "normal";
        case BeamformerPickOri::MaxPower:
            return "max-power";
        case BeamformerPickOri::Vector:
            return "vector";
        case BeamformerPickOri::None:
            break;
    }
    return "all orientations";
}

/** Adds the groups and datasets of an HDF5 group to @p out, at most @p budget nodes in all. */
void add_hdf5_node(const HDF5Group& group, AnalyzeTreeNode& out, std::size_t& budget, int depth)
{
    Expected<std::vector<std::string>> names = group.linkNames();
    if (!names) {
        return;
    }
    out.detail = std::format("{} members", names->size());
    for (const std::string& name : *names) {
        if (budget == 0) {
            out.children.push_back({"\xE2\x80\xA6", "more members", {}});
            return;
        }
        --budget;
        AnalyzeTreeNode node{name, {}, {}};
        Expected<HDF5ObjectKind> kind = group.kindOf(name);
        if (kind && *kind == HDF5ObjectKind::Group) {
            if (Expected<HDF5Group> child = group.group(name); child && depth < 16) {
                add_hdf5_node(*child, node, budget, depth + 1);
            }
        } else if (kind && *kind == HDF5ObjectKind::Dataset) {
            if (Expected<HDF5Dataset> dataset = group.dataset(name)) {
                std::vector<std::string> dims;
                for (const std::uint64_t dim : dataset->dataspace().dims()) {
                    dims.push_back(std::to_string(dim));
                }
                node.detail = std::format("{} \xC2\xB7 {}", dataset->datatype().description(), dims.empty() ? std::string("scalar") : join(dims, " \xC3\x97 "));
            }
        } else {
            node.detail = "link";
        }
        out.children.push_back(std::move(node));
    }
}

/** Reads the data of a kind into @p content and reports it. */
/** Reports epochs and keeps them in the content. */
Expected<void> report_epochs(EpochsFile epochs, AnalyzeFileContent& content)
{
    AnalyzeFileReport& report = content.report;
    report.facts.emplace_back("Epochs", std::to_string(epochs.epochs.size()));
    std::string ids;
    for (const auto& [name, id] : epochs.eventId) {
        std::size_t count = 0;
        for (std::size_t row = 0; row < epochs.events.extent(0); ++row) {
            if (epochs.events[row, 2] == id) {
                ++count;
            }
        }
        ids += (ids.empty() ? "" : ", ") + std::format("{} ({}): {}", name, id, count);
    }
    report.facts.emplace_back("Events", ids.empty() ? std::string("none") : ids);
    report.facts.emplace_back("Time", std::format("{:.0f} to {:.0f} ms ({} samples)", epochs.tmin * 1000.0, epochs.tmax * 1000.0, epochs.times.size()));
    report.facts.emplace_back("Baseline", epochs.baselineMin || epochs.baselineMax ? std::format("{} to {} ms", epochs.baselineMin ? std::format("{:.0f}", *epochs.baselineMin * 1000.0) : std::string("start"), epochs.baselineMax ? std::format("{:.0f}", *epochs.baselineMax * 1000.0) : std::string("end")) : std::string("none"));
    report_info(epochs.info, report);
    content.digitizer = std::make_shared<const DigPointSet>(epochs.info.dig);
    content.info = std::make_shared<const Info>(epochs.info);
    content.epochs = std::make_shared<const EpochsFile>(std::move(epochs));
    return {};
}

Expected<void> read_kind(AnalyzeFileContent& content)
{
    const std::filesystem::path& path = content.path;
    AnalyzeFileReport& report = content.report;
    AnalyzeTreeNode& tree = report.structure;
    switch (content.kind) {
        case AnalyzeFileKind::Project: {
            Expected<Project> project = MnaFile::read(path);
            if (!project) {
                return std::unexpected(project.error());
            }
            const std::string name = to_lower(utf8_from_path(path.extension()));
            report.format = name == ".mnx" ? "MNA (CBOR, .mnx)" : "MNA (JSON, .mna)";
            report.facts.emplace_back("Name", project->name);
            report.facts.emplace_back("Schema", project->mna_version);
            if (!project->description.empty()) {
                report.facts.emplace_back("Description", project->description);
            }
            std::size_t sessions = 0;
            std::size_t recordings = 0;
            std::size_t files = 0;
            std::size_t embedded = 0;
            for (const Subject& subject : project->subjects) {
                sessions += subject.sessions.size();
                for (const Session& session : subject.sessions) {
                    recordings += session.recordings.size();
                    for (const Recording& recording : session.recordings) {
                        files += recording.files.size();
                        embedded += static_cast<std::size_t>(std::ranges::count_if(recording.files, [](const ProjectFileRef& ref) { return ref.embedded; }));
                    }
                }
            }
            report.facts.emplace_back("Subjects", std::to_string(project->subjects.size()));
            report.facts.emplace_back("Sessions", std::to_string(sessions));
            report.facts.emplace_back("Recordings", std::to_string(recordings));
            report.facts.emplace_back("Files", std::format("{} ({} embedded)", files, embedded));
            report.facts.emplace_back("Pipeline nodes", std::to_string(project->pipeline.size()));
            tree = analyze_json_structure(JSONValue(project->to_json()), utf8_from_path(path.filename()));
            content.project = std::make_shared<const Project>(std::move(*project));
            return {};
        }
        case AnalyzeFileKind::Raw: {
            Expected<Raw> raw = read_raw(path);
            // An epoched EEGLAB file is no raw data: its trials, as mne.read_epochs_eeglab reads them
            if (!raw && raw.error().code == ErrorCode::Unsupported && to_lower(utf8_from_path(path.extension())) == ".set") {
                Expected<EEGLABEpochs> trials = read_epochs_eeglab(path);
                if (!trials) {
                    return std::unexpected(trials.error());
                }
                EpochsFile epochs;
                epochs.info = std::move(trials->info);
                epochs.epochs = std::move(trials->epochs);
                epochs.events = std::move(trials->events);
                epochs.eventId = std::move(trials->eventId);
                epochs.times = std::move(trials->times);
                epochs.tmin = epochs.times.size() > 0 ? epochs.times[0] : 0.0;
                epochs.tmax = epochs.times.size() > 0 ? epochs.times.view().back() : 0.0;
                content.kind = AnalyzeFileKind::Epochs;
                report.kind = AnalyzeFileKind::Epochs;
                report.format = "EEGLAB (epoched)";
                return report_epochs(std::move(epochs), content);
            }
            if (!raw) {
                return std::unexpected(raw.error());
            }
            if (report.format.empty()) {
                report.format = raw_format(path);
            }
            const double seconds = (raw->last_samp - raw->first_samp + 1) / static_cast<double>(raw->info.sfreq);
            report.facts.emplace_back("Duration", std::format("{:.1f} s ({} samples)", seconds, raw->last_samp - raw->first_samp + 1));
            report.facts.emplace_back("First sample", std::to_string(raw->first_samp));
            report_info(raw->info, report);
            content.raw_samples = std::array<int, 2>{raw->first_samp, raw->last_samp};
            content.digitizer = std::make_shared<const DigPointSet>(raw->info.dig);
            content.info = std::make_shared<const Info>(raw->info);
            return {};
        }
        case AnalyzeFileKind::Evoked: {
            Expected<EvokedSet> evoked = read_evokeds(path);
            if (!evoked) {
                return std::unexpected(evoked.error());
            }
            report.facts.emplace_back("Conditions", std::to_string(evoked->evoked.size()));
            AnalyzeTreeNode sets{"Conditions", std::to_string(evoked->evoked.size()), {}};
            for (const Evoked& set : evoked->evoked) {
                const float tmin = set.times.size() > 0 ? set.times(0) : 0.0f;
                const float tmax = set.times.size() > 0 ? set.times(set.times.size() - 1) : 0.0f;
                report.facts.emplace_back(set.comment, std::format("{} averaged, {:.0f} to {:.0f} ms", set.nave, tmin * 1000.0f, tmax * 1000.0f));
                sets.children.push_back({set.comment, std::format("nave {} \xC2\xB7 {} samples", set.nave, set.times.size()), {}});
            }
            report_info(evoked->info, report);
            tree.children.insert(tree.children.begin(), std::move(sets));
            content.digitizer = std::make_shared<const DigPointSet>(evoked->info.dig);
            content.info = std::make_shared<const Info>(evoked->info);
            content.evoked = std::make_shared<const EvokedSet>(std::move(*evoked));
            return {};
        }
        case AnalyzeFileKind::Epochs: {
            // Without the projectors applied: the file's data as it is
            Expected<EpochsFile> epochs = read_epochs(path, false);
            if (!epochs) {
                return std::unexpected(epochs.error());
            }
            return report_epochs(std::move(*epochs), content);
        }
        case AnalyzeFileKind::Events: {
            Expected<Events> events = read_events(path);
            if (!events) {
                return std::unexpected(events.error());
            }
            if (!fiff_name(path)) {
                report.format = "MNE events (text)";
            }
            report.facts.emplace_back("Events", std::to_string(events->num_events()));
            for (const auto& [id, count] : events->count()) {
                report.facts.emplace_back(std::format("Event {}", id), std::to_string(count));
            }
            if (events->num_events() > 0) {
                report.facts.emplace_back("Samples", std::format("{} to {}", events->events.col(0).minCoeff(), events->events.col(0).maxCoeff()));
            }
            content.events = std::make_shared<const Events>(std::move(*events));
            return {};
        }
        case AnalyzeFileKind::Projectors: {
            Expected<FIFFStream> stream = FIFFStream::open(path);
            if (!stream) {
                return std::unexpected(stream.error());
            }
            std::vector<Projection> projectors = stream->read_proj(stream->dirtree());
            if (projectors.empty()) {
                return fail(ErrorCode::Format, "{} holds no projectors", utf8_from_path(path));
            }
            report.facts.emplace_back("Projectors", std::to_string(projectors.size()));
            for (const Projection& projector : projectors) {
                report.facts.emplace_back(projector.desc, std::format("{} channels{}", projector.data.ncol, projector.active ? ", active" : ""));
            }
            content.projectors = std::make_shared<const std::vector<Projection>>(std::move(projectors));
            return {};
        }
        case AnalyzeFileKind::Covariance: {
            Expected<Covariance> covariance = read_cov(path);
            if (!covariance) {
                return std::unexpected(covariance.error());
            }
            report.facts.emplace_back("Channels", std::to_string(covariance->names.size()));
            report.facts.emplace_back("Degrees of freedom", std::to_string(covariance->nfree));
            report.facts.emplace_back("Diagonal", covariance->diag ? "yes" : "no");
            report.facts.emplace_back("Projectors", std::to_string(covariance->projs.size()));
            report.facts.emplace_back("Bad channels", covariance->bads.empty() ? std::string("none") : join(covariance->bads, ", "));
            if (covariance->data.size() > 0) {
                report.facts.emplace_back("Largest variance", std::format("{:.3g}", covariance->data.diagonal().maxCoeff()));
            }
            content.covariance = std::make_shared<const Covariance>(std::move(*covariance));
            return {};
        }
        case AnalyzeFileKind::Forward: {
            Expected<Forward> forward = Forward::read(path);
            if (!forward) {
                return std::unexpected(forward.error());
            }
            report.facts.emplace_back("Sources", std::to_string(forward->nsource));
            report.facts.emplace_back("Channels", std::to_string(forward->nchan));
            report.facts.emplace_back("Orientation", orientation_text(forward->source_ori));
            report.facts.emplace_back("Coordinate frame", frame_text(forward->coord_frame));
            report.facts.emplace_back("Clustered", forward->isClustered() ? "yes" : "no");
            AnalyzeTreeNode spaces{"Source spaces", std::to_string(forward->src.size()), {}};
            report_source_spaces(forward->src, report, spaces);
            tree.children.insert(tree.children.begin(), std::move(spaces));
            if (!forward->mri_head_t.empty()) {
                report.frames.emplace_back("MRI to head transform", std::format("{} \xE2\x86\x92 {}", frame_text(forward->mri_head_t.from), frame_text(forward->mri_head_t.to)));
            }
            content.forward = std::make_shared<const Forward>(std::move(*forward));
            return {};
        }
        case AnalyzeFileKind::Inverse: {
            Expected<InverseOperator> inverse = InverseOperator::read(path);
            if (!inverse) {
                return std::unexpected(inverse.error());
            }
            report.facts.emplace_back("Channels", std::to_string(inverse->nchan));
            report.facts.emplace_back("Sources", std::to_string(inverse->nsource));
            report.facts.emplace_back("Orientation", orientation_text(inverse->source_ori));
            report.facts.emplace_back("Coordinate frame", frame_text(inverse->coord_frame));
            report.facts.emplace_back("Averages (nave)", std::to_string(inverse->nave));
            // How it was made (mne.minimum_norm.make_inverse_operator): the loose orientation prior of the tangential
            // directions, depth weighting, the rank of the whitened gain and the noise covariance with its projectors
            std::set<float> priors;
            for (Eigen::Index i = 0; i < inverse->orient_prior.data.size(); ++i) {
                priors.insert(std::round(static_cast<float>(inverse->orient_prior.data(i)) * 1e4f) / 1e4f);
            }
            priors.erase(1.0f);
            report.facts.emplace_back("Loose", inverse->source_ori == FIFFV_MNE_FIXED_ORI ? std::string("0 (fixed orientation)") : priors.empty() ? std::string("1 (free orientation)")
                                                                                                                                                  : std::format("{:g}", *priors.begin()));
            if (inverse->depth_prior.data.size() > 0) {
                report.facts.emplace_back("Depth weighting", std::format("yes, weights {:.3g} to {:.3g}", inverse->depth_prior.data.minCoeff(), inverse->depth_prior.data.maxCoeff()));
            } else {
                report.facts.emplace_back("Depth weighting", "none");
            }
            report.facts.emplace_back("Rank", std::format("{} of {}", (inverse->sing.array() > 0.0).count(), inverse->sing.size()));
            const Covariance& noise = inverse->noise_cov;
            const std::string noiseRank = noise.eig.size() > 0 ? std::format(", rank {}", (noise.eig.array() > 0.0).count()) : std::string();
            report.facts.emplace_back("Noise covariance", std::format("{} channels{}, {} bad", noise.dim, noiseRank, noise.bads.size()));
            std::vector<std::string> projectors;
            for (const Projection& projector : inverse->projs) {
                projectors.push_back(projector.desc);
            }
            report.facts.emplace_back("Projectors", projectors.empty() ? std::string("none") : std::format("{}: {}", projectors.size(), join(projectors, ", ")));
            report.facts.emplace_back("Methods", "MNE, dSPM, sLORETA, eLORETA");
            AnalyzeTreeNode spaces{"Source spaces", std::to_string(inverse->src.size()), {}};
            report_source_spaces(inverse->src, report, spaces);
            tree.children.insert(tree.children.begin(), std::move(spaces));
            if (!inverse->mri_head_t.empty()) {
                report.frames.emplace_back("MRI to head transform", std::format("{} \xE2\x86\x92 {}", frame_text(inverse->mri_head_t.from), frame_text(inverse->mri_head_t.to)));
            }
            content.inverse = std::make_shared<const InverseOperator>(std::move(*inverse));
            return {};
        }
        case AnalyzeFileKind::SourceSpace: {
            Expected<SourceSpaces> spaces = SourceSpaces::read(path);
            if (!spaces) {
                return std::unexpected(spaces.error());
            }
            AnalyzeTreeNode node{"Source spaces", std::to_string(spaces->size()), {}};
            report_source_spaces(*spaces, report, node);
            tree.children.insert(tree.children.begin(), std::move(node));
            content.source_spaces = std::make_shared<const SourceSpaces>(std::move(*spaces));
            return {};
        }
        case AnalyzeFileKind::SourceEstimate: {
            Expected<SourceEstimate> estimate = read_analyze_estimate(path);
            if (!estimate) {
                return std::unexpected(estimate.error());
            }
            const bool h5 = is_hdf5_name(path);
            content.hemisphere = h5 ? -1 : analyze_hemisphere_of(path);
            report.format = h5 ? "MNE-Python source estimate (-stc.h5)" : "MNE source estimate (.stc)";
            if (h5) {
                if (analyze_is_cortical_pair(*estimate)) {
                    report.facts.emplace_back("Hemispheres", std::format("left {} and right {} vertices", estimate->spaceSizes[0], estimate->spaceSizes[1]));
                } else if (estimate->sourceSpaceType == SourceSpaceType::Mixed && estimate->spaceSizes.size() > 2) {
                    // The cortex and the volumes of a mixed source space, as MixedSourceEstimate.surface() and volume()
                    const MixedSourceEstimate mixed(estimate->data, estimate->vertices, estimate->spaceSizes, estimate->tmin, estimate->tstep);
                    report.facts.emplace_back("Source spaces", std::format("mixed: cortex {} and {} volume(s) {} vertices", mixed.surface().vertices.size(), estimate->spaceSizes.size() - 2, mixed.volume().vertices.size()));
                } else {
                    std::vector<std::string> sizes;
                    for (const int size : estimate->spaceSizes) {
                        sizes.push_back(std::to_string(size));
                    }
                    report.facts.emplace_back("Source spaces", std::format("{}: {} ({} vertices)", space_type_text(estimate->sourceSpaceType), estimate->spaceSizes.size(), join(sizes, " + ")));
                }
                if (estimate->data.rows() == 3 * std::ssize(estimate->vertices)) {
                    report.facts.emplace_back("Orientation", "vector (x, y, z of each source)");
                }
                if (!estimate->subject.empty()) {
                    report.facts.emplace_back("Subject", estimate->subject);
                }
            } else {
                report.facts.emplace_back("Hemisphere", content.hemisphere == 0 ? "left" : (content.hemisphere == 1 ? "right" : "unknown"));
            }
            report.facts.emplace_back("Sources", std::to_string(estimate->vertices.size()));
            report.facts.emplace_back("Samples", std::to_string(estimate->data.cols()));
            report.facts.emplace_back("Time", std::format("{:.1f} to {:.1f} ms, step {:.2f} ms", estimate->tmin * 1000.0f, (estimate->tmin + estimate->tstep * static_cast<float>(std::max<Eigen::Index>(estimate->data.cols() - 1, 0))) * 1000.0f, estimate->tstep * 1000.0f));
            if (estimate->data.size() > 0) {
                report.facts.emplace_back("Values", std::format("{:.3g} to {:.3g}", estimate->data.minCoeff(), estimate->data.maxCoeff()));
            }
            report.frames.emplace_back("Sources", estimate->sourceSpaceType == SourceSpaceType::Surface || !h5 ? "vertices of the subject's surfaces" : "points of the subject's source spaces");
            if (!h5) {
                tree.text = utf8_from_path(path.filename());
                tree.children = {{"vertices", std::to_string(estimate->vertices.size()), {}},
                                 {"data", std::format("{} \xC3\x97 {} float", estimate->data.rows(), estimate->data.cols()), {}}};
            }
            content.estimate = std::make_shared<const SourceEstimate>(std::move(*estimate));
            return {};
        }
        case AnalyzeFileKind::TimeFrequency: {
            Expected<std::vector<TFR>> tfrs = read_tfrs(path);
            if (!tfrs) {
                return std::unexpected(tfrs.error());
            }
            report.format = "MNE-Python time-frequency power (-tfr.h5)";
            report.facts.emplace_back("Conditions", std::to_string(tfrs->size()));
            std::shared_ptr<const Info> info;
            for (const TFR& tfr : *tfrs) {
                if (const auto* average = std::get_if<AverageTFR>(&tfr)) {
                    const std::string what = average->nave ? std::format("{} averaged", *average->nave) : std::string("continuous data");
                    report.facts.emplace_back(average->comment.empty() ? std::string("Power") : average->comment,
                                              std::format("{} of {} ({}), {}", average->method, average->instType, what, axes_text(average->vecFreqs, average->vecTimes)));
                    info = info ? info : average->info;
                } else if (const auto* epochs = std::get_if<EpochsTFR>(&tfr)) {
                    report.facts.emplace_back("Epochs", std::format("{} of {}, {}", epochs->epochData.size(), epochs->method, axes_text(epochs->vecFreqs, epochs->vecTimes)));
                    info = info ? info : epochs->info;
                }
            }
            if (info) {
                report_info(*info, report);
                content.info = info;
            }
            content.tfrs = std::make_shared<const std::vector<TFR>>(std::move(*tfrs));
            return {};
        }
        case AnalyzeFileKind::Spectrum: {
            Expected<SpectrumOrEpochs> spectrum = read_spectrum(path);
            if (!spectrum) {
                return std::unexpected(spectrum.error());
            }
            report.format = "MNE-Python spectrum (-spectrum.h5)";
            std::shared_ptr<const Info> info;
            if (const auto* single = std::get_if<Spectrum>(&*spectrum)) {
                const std::string what = single->nave ? std::format("{} averaged", *single->nave) : std::string("continuous data");
                report.facts.emplace_back("Power", std::format("{} of {} ({})", single->method, single->instType, what));
                report.facts.emplace_back("Frequencies", frequencies_text(single->vecFreqs));
                info = single->info;
            } else if (const auto* epochs = std::get_if<EpochsSpectrum>(&*spectrum)) {
                report.facts.emplace_back("Epochs", std::format("{} of {}", epochs->epochPsd.size(), epochs->method));
                report.facts.emplace_back("Frequencies", frequencies_text(epochs->vecFreqs));
                info = epochs->info;
            }
            if (info) {
                report_info(*info, report);
                content.info = info;
            }
            content.spectrum = std::make_shared<const SpectrumOrEpochs>(std::move(*spectrum));
            return {};
        }
        case AnalyzeFileKind::CrossSpectralDensity: {
            Expected<CrossSpectralDensity> csd = read_csd(path);
            if (!csd) {
                return std::unexpected(csd.error());
            }
            report.format = "MNE-Python cross-spectral density (-csd.h5)";
            report.facts.emplace_back("Channels", std::to_string(csd->chNames.size()));
            report.facts.emplace_back("Frequencies", frequencies_text(csd->vecFreqs));
            if (!csd->frequencyBins.empty()) {
                report.facts.emplace_back("Frequency bins", std::to_string(csd->frequencyBins.size()));
            }
            if (csd->tmin && csd->tmax) {
                report.facts.emplace_back("Time", std::format("{:.3g} to {:.3g} s", *csd->tmin, *csd->tmax));
            }
            report.facts.emplace_back("FFT length", std::to_string(csd->nFft));
            report.facts.emplace_back("Projectors", std::to_string(csd->projs.size()));
            for (const std::string& name : csd->chNames) {
                report.channels.push_back(AnalyzeChannel{name, {}, {}, {}, false});
            }
            content.csd = std::make_shared<const CrossSpectralDensity>(std::move(*csd));
            return {};
        }
        case AnalyzeFileKind::SourceMorph: {
            Expected<SourceMorph> morph = read_source_morph(path);
            if (!morph) {
                return std::unexpected(morph.error());
            }
            const SourceMorphSettings& settings = morph->settings();
            report.format = "MNE-Python source morph (-morph.h5)";
            report.facts.emplace_back("Kind", settings.kind);
            report.facts.emplace_back("Subjects", std::format("{} \xE2\x86\x92 {}", settings.subjectFrom, settings.subjectTo));
            report.facts.emplace_back("Sources", std::format("{} \xE2\x86\x92 {}", morph->verticesFrom().size(), morph->nVerticesTo()));
            if (settings.kind == "surface") {
                report.facts.emplace_back("Spacing", settings.spacing ? std::format("ico {}", *settings.spacing) : std::string("the vertices given"));
                report.facts.emplace_back("Smoothing", settings.smooth ? std::format("{} steps", *settings.smooth) : std::string("automatic"));
                if (settings.xhemi) {
                    report.facts.emplace_back("Hemispheres", "to the other one");
                }
            } else {
                report.facts.emplace_back("Grid", std::format("{} \xC3\x97 {} \xC3\x97 {} voxels", settings.shape.x(), settings.shape.y(), settings.shape.z()));
                if (settings.zooms) {
                    report.facts.emplace_back("Voxel size", std::format("{:g} mm", settings.zooms->x()));
                }
            }
            report.facts.emplace_back("Matrix", std::format("{} \xC3\x97 {}, {} non-zero", morph->matrix().rows(), morph->matrix().cols(), morph->matrix().nonZeros()));
            report.frames.emplace_back("Sources", settings.kind == "surface" ? "vertices of the subjects' spheres" : "voxels of the subjects' MRI");
            content.morph = std::make_shared<const SourceMorph>(std::move(*morph));
            return {};
        }
        case AnalyzeFileKind::Beamformer: {
            Expected<Beamformer> beamformer = read_beamformer(path);
            if (!beamformer) {
                return std::unexpected(beamformer.error());
            }
            report.format = std::format("MNE-Python {} beamformer (-{}.h5)", beamformer->kind, to_lower(beamformer->kind));
            report.facts.emplace_back("Kind", beamformer->kind);
            if (!beamformer->subject.empty()) {
                report.facts.emplace_back("Subject", beamformer->subject);
            }
            report.facts.emplace_back("Sources", std::format("{} of a {} source space", beamformer->nSourcesTotal, beamformer->srcType));
            report.facts.emplace_back("Channels", std::to_string(beamformer->chNames.size()));
            report.facts.emplace_back("Orientation", std::format("{}, {}", beamformer->isFreOri ? "free" : "fixed", pick_ori_text(beamformer->pickOri)));
            report.facts.emplace_back("Weight normalization", weight_norm_text(beamformer->weightNorm));
            // MNE-Python's default LCMV (max-power orientation, unit-noise-gain weights) has complex weights
            const bool complex = !beamformer->complexWeights.empty();
            const Eigen::Index rows = complex ? beamformer->complexWeights.front().rows() : (beamformer->weights.empty() ? 0 : beamformer->weights.front().rows());
            report.facts.emplace_back("Weights", std::format("{} {} \xC3\x97 {}{}", complex ? "complex" : "real", rows, beamformer->nChannels(), complex ? "; MNE-CPP applies real filters only, so this one is shown, not applied" : ""));
            if (beamformer->frequencies.size() > 0) {
                report.facts.emplace_back("Frequencies", frequencies_text(beamformer->frequencies.transpose()));
            }
            for (const std::string& name : beamformer->chNames) {
                report.channels.push_back(AnalyzeChannel{name, {}, {}, {}, false});
            }
            content.beamformer = std::make_shared<const Beamformer>(std::move(*beamformer));
            return {};
        }
        case AnalyzeFileKind::Surface: {
            // A surface of no hemisphere (the BEM surfaces of mne watershed_bem, *.surf) by its geometry alone, as
            // mne.read_surface reads it
            const std::string name = to_lower(utf8_from_path(path.filename()));
            if (!name.starts_with("lh.") && !name.starts_with("rh.")) {
                Expected<FreeSurferSurface::Geometry> geometry = FreeSurferSurface::read_geometry(path);
                if (!geometry) {
                    return std::unexpected(geometry.error());
                }
                report.format = "FreeSurfer surface";
                report.facts.emplace_back("Vertices", std::to_string(geometry->rr.rows()));
                report.facts.emplace_back("Triangles", std::to_string(geometry->tris.rows()));
                report.facts.emplace_back("Extent", extent_text(geometry->rr));
                report.frames.emplace_back("Vertices", "MRI (surface RAS)");
                tree.text = utf8_from_path(path.filename());
                tree.children = {{"vertices", std::to_string(geometry->rr.rows()), {}}, {"triangles", std::to_string(geometry->tris.rows()), {}}};
                return {};
            }
            auto surface = std::make_shared<FreeSurferSurface>();
            if (!FreeSurferSurface::read(path, *surface, true) || surface->empty()) {
                return fail(ErrorCode::Format, "{} is no FreeSurfer surface", utf8_from_path(path));
            }
            content.hemisphere = analyze_hemisphere_of(path);
            report.format = "FreeSurfer surface";
            report.facts.emplace_back("Vertices", std::to_string(surface->rr().rows()));
            report.facts.emplace_back("Triangles", std::to_string(surface->tris().rows()));
            report.facts.emplace_back("Extent", extent_text(surface->rr()));
            report.facts.emplace_back("Curvature", surface->curv().size() > 0 ? "loaded" : "none");
            report.frames.emplace_back("Vertices", "MRI (surface RAS)");
            tree.text = utf8_from_path(path.filename());
            tree.children = {{"vertices", std::to_string(surface->rr().rows()), {}},
                             {"triangles", std::to_string(surface->tris().rows()), {}},
                             {"curvature", std::to_string(surface->curv().size()), {}}};
            content.surface = std::move(surface);
            return {};
        }
        case AnalyzeFileKind::Annotation: {
            auto annotation = std::make_shared<FreeSurferAnnotation>();
            if (!FreeSurferAnnotation::read(path, *annotation) || annotation->empty()) {
                return fail(ErrorCode::Format, "{} is no FreeSurfer annotation", utf8_from_path(path));
            }
            content.hemisphere = analyze_hemisphere_of(path);
            report.format = "FreeSurfer annotation";
            const FreeSurferColorTable table = annotation->getColortable();
            const Eigen::VectorXi ids = table.getLabelIds();
            const Eigen::VectorXi labels = annotation->getLabelIds();
            report.facts.emplace_back("Vertices", std::to_string(labels.size()));
            // The entries of the colour table the file has (a version 2 table may leave indices out), as nibabel's
            // read_annot names them
            const auto present = std::ranges::count_if(table.getNames(), [](const std::string& entry) { return !entry.empty(); });
            report.facts.emplace_back("Labels", std::to_string(present));
            tree.text = utf8_from_path(path.filename());
            for (Eigen::Index i = 0; i < ids.size(); ++i) {
                const std::string& entry = table.getNames()[static_cast<std::size_t>(i)];
                if (entry.empty()) {
                    continue;
                }
                const int count = static_cast<int>((labels.array() == ids(i)).count());
                tree.children.push_back({entry, std::format("{} vertices", count), {}});
            }
            content.annotation = std::move(annotation);
            return {};
        }
        case AnalyzeFileKind::Label: {
            auto label = std::make_shared<Label>();
            if (!Label::read(path, *label) || label->empty()) {
                return fail(ErrorCode::Format, "{} is no FreeSurfer label", utf8_from_path(path));
            }
            content.hemisphere = label->hemi >= 0 ? label->hemi : analyze_hemisphere_of(path);
            report.format = "FreeSurfer label";
            report.facts.emplace_back("Name", label->name);
            report.facts.emplace_back("Hemisphere", content.hemisphere == 0 ? "left" : (content.hemisphere == 1 ? "right" : "unknown"));
            report.facts.emplace_back("Vertices", std::to_string(label->vertices.size()));
            report.facts.emplace_back("Extent", extent_text(label->pos));
            report.frames.emplace_back("Positions", "MRI (surface RAS)");
            tree.text = utf8_from_path(path.filename());
            tree.children = {{"comment", label->comment, {}}, {"vertices", std::to_string(label->vertices.size()), {}}};
            content.label = std::move(label);
            return {};
        }
        case AnalyzeFileKind::Bem:
        case AnalyzeFileKind::BemSolution: {
            Expected<BEMSurfaceSet> bem = BEMSurfaceSet::read(path);
            if (!bem) {
                return std::unexpected(bem.error());
            }
            report.facts.emplace_back("Surfaces", std::to_string(bem->size()));
            for (const BEMSurface& surface : *bem) {
                // The conductivity of the compartment inside, as mne.make_bem_model takes it (S/m)
                const std::string conductivity = surface.sigma > 0.0f ? std::format(", conductivity {:g} S/m", surface.sigma) : std::string();
                report.facts.emplace_back(BEMSurface::id_name(surface.id), std::format("{} vertices, {} triangles{}", surface.np, surface.ntri, conductivity));
            }
            if (bem->size() > 0) {
                report.frames.emplace_back("Surfaces", frame_text(bem->begin()->coord_frame));
            }
            if (content.kind == AnalyzeFileKind::BemSolution) {
                report.facts.emplace_back("Solution", "linear collocation (BEM potential solution)");
            }
            content.bem = std::make_shared<const BEMSurfaceSet>(std::move(*bem));
            return {};
        }
        case AnalyzeFileKind::Transform: {
            Expected<Transform> trans = read_trans(path);
            if (!trans) {
                return std::unexpected(trans.error());
            }
            const Eigen::Matrix4f& m = trans->trans;
            const Eigen::Vector3f t = m.block<3, 1>(0, 3) * 1000.0f;
            const Eigen::AngleAxisf rotation(Eigen::Matrix3f(m.block<3, 3>(0, 0)));
            report.facts.emplace_back("From", frame_text(trans->from));
            report.facts.emplace_back("To", frame_text(trans->to));
            report.facts.emplace_back("Translation", std::format("({:.1f}, {:.1f}, {:.1f}) mm", t.x(), t.y(), t.z()));
            report.facts.emplace_back("Rotation", std::format("{:.2f}\xC2\xB0", rotation.angle() * 180.0f / std::numbers::pi_v<float>));
            for (int r = 0; r < 3; ++r) {
                report.facts.emplace_back(std::format("Row {}", r + 1), std::format("{:+.4f} {:+.4f} {:+.4f} {:+.2f} mm", m(r, 0), m(r, 1), m(r, 2), m(r, 3) * 1000.0f));
            }
            report.frames.emplace_back("Transform", std::format("{} \xE2\x86\x92 {}", frame_text(trans->from), frame_text(trans->to)));
            content.transform = std::make_shared<const Transform>(std::move(*trans));
            return {};
        }
        case AnalyzeFileKind::Digitizer: {
            Expected<DigPointSet> points = read_dig_fif(path);
            if (!points) {
                return std::unexpected(points.error());
            }
            std::map<int, int> counts;
            for (const DigPoint& point : *points) {
                ++counts[point.kind];
            }
            report.facts.emplace_back("Points", std::to_string(points->size()));
            report.facts.emplace_back("Cardinal", std::to_string(counts[FIFFV_POINT_CARDINAL]));
            report.facts.emplace_back("HPI coils", std::to_string(counts[FIFFV_POINT_HPI]));
            report.facts.emplace_back("EEG", std::to_string(counts[FIFFV_POINT_EEG]));
            report.facts.emplace_back("Extra (head shape)", std::to_string(counts[FIFFV_POINT_EXTRA]));
            if (!points->empty()) {
                report.frames.emplace_back("Digitizer points", frame_text(points->front().coord_frame));
            }
            content.digitizer = std::make_shared<const DigPointSet>(std::move(*points));
            return {};
        }
        case AnalyzeFileKind::Dipoles: {
            // xfit's binary records or the text of MNE-C and MNE-Python
            const bool binary = path.extension() == ".bdip";
            auto dipoles = std::make_shared<Dipole>(binary ? Dipole::read_dipoles_bdip(path) : Dipole::read_dipoles_dip(path));
            if (dipoles->size() == 0) {
                return fail(ErrorCode::Format, "{} holds no dipoles", utf8_from_path(path));
            }
            report.format = binary ? "Dipoles (.bdip, xfit)" : "Dipoles (.dip)";
            float best = 0.0f;
            for (int i = 0; i < dipoles->size(); ++i) {
                best = std::max(best, (*dipoles)[i].good);
            }
            report.facts.emplace_back("Dipoles", std::to_string(dipoles->size()));
            report.facts.emplace_back("Time", std::format("{:.1f} to {:.1f} ms", (*dipoles)[0].time * 1000.0f, (*dipoles)[dipoles->size() - 1].time * 1000.0f));
            report.facts.emplace_back("Best goodness of fit", std::format("{:.1f} %", best * 100.0f));
            report.frames.emplace_back("Dipole positions", "head");
            tree.text = utf8_from_path(path.filename());
            for (int i = 0; i < std::min(dipoles->size(), 200); ++i) {
                const ECD& ecd = (*dipoles)[i];
                tree.children.push_back({std::format("{:.1f} ms", ecd.time * 1000.0f),
                                         std::format("({:.1f}, {:.1f}, {:.1f}) mm \xC2\xB7 {:.1f} nAm \xC2\xB7 {:.0f} %", ecd.rd.x() * 1000.0f, ecd.rd.y() * 1000.0f, ecd.rd.z() * 1000.0f,
                                                     ecd.Q.norm() * 1e9f, ecd.good * 100.0f),
                                         {}});
            }
            content.dipoles = std::move(dipoles);
            return {};
        }
        case AnalyzeFileKind::MriVolume: {
            auto volume = std::make_shared<MRIVolume>();
            const std::string name = to_lower(utf8_from_path(path.filename()));
            const bool read = name.ends_with(".nii") || name.ends_with(".nii.gz") ? NIfTIReader::read(utf8_from_path(path), *volume) : volume->read(utf8_from_path(path));
            if (!read || !volume->isValid()) {
                return fail(ErrorCode::Format, "{} is no MRI volume MNE Analyze reads", utf8_from_path(path));
            }
            report.format = name.ends_with(".nii") || name.ends_with(".nii.gz") ? "NIfTI" : "FreeSurfer MGH";
            report.facts.emplace_back("Dimensions", std::format("{} \xC3\x97 {} \xC3\x97 {} \xC3\x97 {}", volume->width, volume->height, volume->depth, volume->nframes));
            report.facts.emplace_back("Voxel size", std::format("{:.2f} \xC3\x97 {:.2f} \xC3\x97 {:.2f} mm", volume->xsize, volume->ysize, volume->zsize));
            report.facts.emplace_back("Field of view", std::format("{:.0f} \xC3\x97 {:.0f} \xC3\x97 {:.0f} mm", volume->width * volume->xsize, volume->height * volume->ysize, volume->depth * volume->zsize));
            report.frames.emplace_back("Voxels", "MRI (surface RAS) by vox2ras-tkr; scanner RAS by vox2ras");
            const Eigen::Matrix4f tkr = volume->computeVox2RasTkr();
            for (int r = 0; r < 3; ++r) {
                report.facts.emplace_back(std::format("vox2ras-tkr row {}", r + 1),
                                          std::format("{:+.3f} {:+.3f} {:+.3f} {:+.1f}", tkr(r, 0) * 1000.0f, tkr(r, 1) * 1000.0f, tkr(r, 2) * 1000.0f, tkr(r, 3) * 1000.0f));
            }
            tree.text = utf8_from_path(path.filename());
            tree.children = {{"dimensions", std::format("{} {} {}", volume->width, volume->height, volume->depth), {}},
                             {"frames", std::to_string(volume->nframes), {}},
                             {"voxel size", std::format("{:g} {:g} {:g} mm", volume->xsize, volume->ysize, volume->zsize), {}}};
            content.volume = std::move(volume);
            return {};
        }
        case AnalyzeFileKind::Electrodes: {
            const std::string name = to_lower(utf8_from_path(path.filename()));
            IEEGImplantation implantation;
            if (name.ends_with("_electrodes.tsv")) {
                std::string error;
                implantation = read_implantation_bids(utf8_from_path(path), &error);
                if (implantation.empty()) {
                    return fail(ErrorCode::Format, "{}", error.empty() ? "no electrodes" : error);
                }
                content.electrode_frame = implantation.isScannerRas() ? "scanner" : "mri";
                report.format = "BIDS iEEG electrodes";
                report.facts.emplace_back("Coordinate system", implantation.coordinateSystem());
            } else {
                Expected<IEEGImplantation> csv = read_electrode_csv(path);
                if (!csv) {
                    return std::unexpected(csv.error());
                }
                implantation = std::move(*csv);
                content.electrode_frame = "mri";
                report.format = "CSV (name, x, y, z in m)";
            }
            report.facts.emplace_back("Contacts", std::to_string(implantation.contacts().size()));
            report.facts.emplace_back("Leads", std::to_string(implantation.leads().size()));
            report.frames.emplace_back("Contacts", content.electrode_frame == "scanner" ? "scanner RAS of the T1" : "MRI (surface RAS)");
            tree.text = utf8_from_path(path.filename());
            for (const IEEGLead& lead : implantation.leads()) {
                AnalyzeTreeNode node{lead.name, std::format("{} contacts", lead.contacts.size()), {}};
                for (const int c : lead.contacts) {
                    const IEEGContact& contact = implantation.contacts()[static_cast<std::size_t>(c)];
                    node.children.push_back({contact.name, std::format("({:.1f}, {:.1f}, {:.1f}) mm", contact.position.x() * 1000.0f, contact.position.y() * 1000.0f, contact.position.z() * 1000.0f), {}});
                }
                tree.children.push_back(std::move(node));
            }
            content.electrodes = std::make_shared<const IEEGImplantation>(std::move(implantation));
            return {};
        }
        case AnalyzeFileKind::ContactValues: {
            Expected<std::map<std::string, float>> values = read_contact_values(path);
            if (!values) {
                return std::unexpected(values.error());
            }
            report.format = "Contact values (name, value)";
            float lo = std::numeric_limits<float>::max();
            float hi = std::numeric_limits<float>::lowest();
            for (const auto& [contact, value] : *values) {
                lo = std::min(lo, value);
                hi = std::max(hi, value);
            }
            report.facts.emplace_back("Contacts", std::to_string(values->size()));
            report.facts.emplace_back("Values", std::format("{:.3g} to {:.3g}", lo, hi));
            tree.text = utf8_from_path(path.filename());
            for (const auto& [name, value] : *values) {
                tree.children.push_back({name, std::format("{:g}", value), {}});
            }
            content.contact_values = std::make_shared<const std::map<std::string, float>>(std::move(*values));
            return {};
        }
        case AnalyzeFileKind::Image: {
            Expected<RasterImage> image = RasterImage::load_png(path);
            if (!image) {
                return std::unexpected(image.error());
            }
            report.format = "PNG";
            report.facts.emplace_back("Pixels", std::format("{} \xC3\x97 {}", image->width(), image->height()));
            report.frames.emplace_back("Overlay", "placed on the head by the multimodal scene");
            tree.text = utf8_from_path(path.filename());
            content.image = std::make_shared<const RasterImage>(std::move(*image));
            return {};
        }
        case AnalyzeFileKind::Unknown:
            return {};
    }
    return {};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject AnalyzeTreeNode::to_json() const
{
    JSONArray items;
    for (const AnalyzeTreeNode& child : children) {
        items.append(child.to_json());
    }
    JSONObject json{{"text", text}, {"detail", detail}};
    if (!items.empty()) {
        json.insert("children", items);
    }
    return json;
}

//=============================================================================================================

std::size_t AnalyzeTreeNode::count() const
{
    std::size_t total = 1;
    for (const AnalyzeTreeNode& child : children) {
        total += child.count();
    }
    return total;
}

//=============================================================================================================

JSONObject AnalyzeFileReport::to_json(bool with_structure) const
{
    JSONArray factList;
    for (const auto& [label, value] : facts) {
        factList.append(JSONObject{{"label", label}, {"value", value}});
    }
    JSONArray frameList;
    for (const auto& [what, frame] : frames) {
        frameList.append(JSONObject{{"what", what}, {"frame", frame}});
    }
    JSONArray channelList;
    for (const AnalyzeChannel& channel : channels) {
        channelList.append(JSONObject{{"name", channel.name}, {"type", channel.type}, {"unit", channel.unit}, {"frame", channel.frame}, {"bad", channel.bad}});
    }
    JSONObject json{{"kind", std::string(analyze_file_kind_name(kind))},
                    {"format", format},
                    {"facts", factList},
                    {"frames", frameList},
                    {"channels", channelList},
                    {"structure_nodes", static_cast<std::int64_t>(structure.count())}};
    if (with_structure) {
        json.insert("structure", structure.to_json());
    }
    return json;
}

//=============================================================================================================

std::string AnalyzeFileReport::fact(std::string_view label) const
{
    const auto found = std::ranges::find(facts, label, &std::pair<std::string, std::string>::first);
    return found != facts.end() ? found->second : std::string();
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string mne::analyze_channel_type(int kind, int unit)
{
    switch (kind) {
        case FIFFV_MEG_CH:
            return unit == FIFF_UNIT_T_M ? "grad" : "mag";
        case FIFFV_REF_MEG_CH:
            return "ref_meg";
        case FIFFV_EEG_CH:
            return "eeg";
        case FIFFV_EOG_CH:
            return "eog";
        case FIFFV_ECG_CH:
            return "ecg";
        case FIFFV_EMG_CH:
            return "emg";
        case FIFFV_STIM_CH:
            return "stim";
        case FIFFV_SEEG_CH:
            return "seeg";
        case FIFFV_ECOG_CH:
            return "ecog";
        case FIFFV_RESP_CH:
            return "resp";
        case FIFFV_SYST_CH:
            return "syst";
        case FIFFV_IAS_CH:
            return "ias";
        default:
            return "misc";
    }
}

//=============================================================================================================

Expected<AnalyzeTreeNode> mne::analyze_fiff_structure(const std::filesystem::path& path, bool values)
{
    Expected<FIFFStream> stream = FIFFStream::open(path);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    if (!stream->dirtree()) {
        return fail(ErrorCode::Format, "{} has no FIFF directory", utf8_from_path(path));
    }
    AnalyzeTreeNode root;
    add_fiff_node(*stream, *stream->dirtree(), root, values);
    root.text = utf8_from_path(path.filename());
    return root;
}

//=============================================================================================================

AnalyzeTreeNode mne::analyze_json_structure(const JSONValue& json, const std::string& name)
{
    AnalyzeTreeNode node;
    node.text = name;
    if (json.is_object()) {
        const JSONObject& object = json.to_object();
        node.detail = std::format("{} keys", object.size());
        for (const auto& [key, value] : object) {
            // Embedded files are base64 text: their size says more than their bytes
            if (key == "data" && value.is_string()) {
                node.children.push_back({key, std::format("embedded, {}", bytes_text(static_cast<double>(value.to_string().size()) * 3.0 / 4.0)), {}});
                continue;
            }
            node.children.push_back(analyze_json_structure(value, key));
        }
    } else if (json.is_array()) {
        const JSONArray& array = json.to_array();
        node.detail = std::format("{} items", array.size());
        for (std::size_t i = 0; i < array.size(); ++i) {
            const JSONValue& item = array.at(i);
            std::string label = std::format("[{}]", i);
            if (item.is_object()) {
                for (const char* key : {"id", "name", "path"}) {
                    if (item[key].is_string()) {
                        label += " " + item[key].to_std_string();
                        break;
                    }
                }
            }
            node.children.push_back(analyze_json_structure(item, label));
        }
    } else if (json.is_string()) {
        node.detail = json.to_std_string();
        if (node.detail.size() > 120) {
            node.detail = node.detail.substr(0, 118) + "\xE2\x80\xA6";
        }
    } else if (json.is_bool()) {
        node.detail = json.to_bool() ? "true" : "false";
    } else if (json.is_null()) {
        node.detail = "null";
    } else {
        node.detail = std::format("{:g}", json.to_double());
    }
    return node;
}

//=============================================================================================================

Expected<SourceEstimate> mne::read_analyze_estimate(const std::filesystem::path& path)
{
    const std::string name = to_lower(utf8_from_path(path.filename()));
    if (!name.ends_with(".h5")) {
        return SourceEstimate::read(path);
    }
    return read_source_estimate_h5(path);
}

//=============================================================================================================

bool mne::analyze_is_cortical_pair(const SourceEstimate& estimate)
{
    return estimate.sourceSpaceType == SourceSpaceType::Surface && estimate.spaceSizes.size() == 2 && estimate.data.rows() == std::ssize(estimate.vertices);
}

//=============================================================================================================

Expected<AnalyzeTreeNode> mne::analyze_hdf5_structure(const std::filesystem::path& path)
{
    Expected<HDF5File> file = HDF5File::open(path);
    if (!file) {
        return std::unexpected(file.error());
    }
    AnalyzeTreeNode root;
    std::size_t budget = 5000;
    add_hdf5_node(file->root(), root, budget, 0);
    root.text = utf8_from_path(path.filename());
    return root;
}

//=============================================================================================================

std::array<SourceEstimate, 2> mne::analyze_split_hemispheres(const SourceEstimate& whole)
{
    std::array<SourceEstimate, 2> halves;
    const Eigen::Index left = whole.spaceSizes.empty() ? whole.nVerticesLh : whole.spaceSizes.front();
    for (std::size_t h = 0; h < 2; ++h) {
        SourceEstimate& half = halves.at(h);
        const Eigen::Index begin = h == 0 ? 0 : left;
        const Eigen::Index rows = h == 0 ? left : whole.data.rows() - left;
        half.data = whole.data.middleRows(begin, rows);
        half.vertices.assign(whole.vertices.begin() + begin, whole.vertices.begin() + begin + rows);
        half.times = whole.times;
        half.tmin = whole.tmin;
        half.tstep = whole.tstep;
        half.subject = whole.subject;
        half.sourceSpaceType = whole.sourceSpaceType;
    }
    return halves;
}

//=============================================================================================================

Expected<AnalyzeFileContent> mne::read_analyze_file(const std::filesystem::path& path, AnalyzeFileKind kind)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return fail(ErrorCode::Io, "{} does not exist", utf8_from_path(path));
    }
    AnalyzeFileContent content;
    content.path = path;
    content.kind = kind == AnalyzeFileKind::Unknown ? detect_analyze_file_kind(path) : kind;
    content.report.kind = content.kind;
    const std::string name = to_lower(utf8_from_path(path.filename()));
    const bool fiff = name.ends_with(".fif") || name.ends_with(".fiff");
    if (fiff) {
        content.report.format = "FIFF";
        Expected<AnalyzeTreeNode> structure = analyze_fiff_structure(path);
        if (!structure) {
            return std::unexpected(structure.error());
        }
        content.report.structure = std::move(*structure);
    } else if (Expected<AnalyzeTreeNode> structure = may_be_hdf5(name) ? analyze_hdf5_structure(path) : fail(ErrorCode::Format, "no HDF5 file")) {
        content.report.structure = std::move(*structure);
    } else {
        content.report.structure.text = utf8_from_path(path.filename());
    }
    content.report.facts.emplace_back("File", utf8_from_path(path.filename()));
    content.report.facts.emplace_back("Size", bytes_text(static_cast<double>(std::filesystem::file_size(path, error))));
    if (content.kind == AnalyzeFileKind::Unknown && !fiff) {
        return fail(ErrorCode::Format, "{} is no file MNE Analyze reads", utf8_from_path(path.filename()));
    }
    if (Expected<void> read = read_kind(content); !read) {
        return std::unexpected(read.error());
    }
    return content;
}
