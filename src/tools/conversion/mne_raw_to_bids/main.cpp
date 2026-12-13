//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_raw_to_bids: writes a raw recording into a BIDS dataset with its sidecars, as mne_bids raw_to_bids
 *           does - FIFF, EDF, BDF and BrainVision; a FIFF recording can be cropped and its events found on a
 *           stimulus channel.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <print>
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

/** Says what went wrong and returns the exit code of a failure. */
int failed(const std::string& message)
{
    Log::critical("{}", message);
    return 1;
}

/** @return The description of a label the tool needs. */
CommandLineValueInfo required_label()
{
    CommandLineValueInfo info;
    info.type = CommandLineType::String;
    info.required = true;
    return info;
}

/** @return Whether a recording has MEG channels. */
bool has_meg(const Info& info)
{
    for (const ChannelInfo& channel : info.chs) {
        if (channel.kind == FIFFV_MEG_CH) {
            return true;
        }
    }
    return false;
}

/** @return The number of an option, nothing if it is not given, or an error message if it is no number. */
std::expected<std::optional<double>, std::string> number_option(const CommandLineParser& parser, const std::string& name)
{
    if (!parser.is_set(name)) {
        return std::optional<double>();
    }
    const std::optional<double> value = to_double(parser.value(name));
    if (!value) {
        return std::unexpected(std::format("--{} is no number: {}", name, parser.value(name)));
    }
    return value;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Writes a raw recording (FIFF, EDF, BDF or BrainVision) into a BIDS dataset with its sidecars - channels.tsv, the "
                             "datatype's JSON, coordsystem.json, electrodes.tsv, events.tsv, participants.tsv and the session's scans.tsv - as "
                             "mne_bids raw_to_bids does. A FIFF recording can be cropped (--tmin, --tmax) and its events found on a stimulus channel "
                             "(--events).");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"raw"}, "The recording: .fif, .edf, .bdf or .vhdr.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"bids-root"}, "The root folder of the BIDS dataset; made if it does not exist.", "folder", {}, CommandLineValueInfo::output_file(true)});
    parser.add_option({{"subject"}, "The subject label, without \"sub-\".", "label", {}, required_label()});
    parser.add_option({{"task"}, "The task label.", "label", {}, required_label()});
    parser.add_option({{"session"}, "The session label, without \"ses-\"; none if not given.", "label", {}});
    parser.add_option({{"run"}, "The run index; none if not given.", "index", {}});
    parser.add_option({{"acquisition"}, "The acquisition label; none if not given.", "label", {}});
    parser.add_option({{"datatype"}, "meg, eeg or ieeg; meg for a recording with MEG channels, else eeg, if not given.", "type", {}, CommandLineValueInfo::one_of({"meg", "eeg", "ieeg"})});
    parser.add_option({{"line-freq"}, "The power line frequency, Hz, for the sidecar; the recording's if not given.", "Hz", {}, CommandLineValueInfo::number(0.0)});
    parser.add_option({{"bads"}, "Channels to mark bad in channels.tsv beside those of the recording, separated by commas.", "names", {}});
    parser.add_option({{"tmin"}, "Start of the part of a FIFF recording to write, s from its first sample.", "s", {}, CommandLineValueInfo::number(0.0)});
    parser.add_option({{"tmax"}, "End of the part of a FIFF recording to write, s from its first sample; its end if not given.", "s", {}, CommandLineValueInfo::number(0.0)});
    parser.add_option({{"events"}, "A stimulus channel whose events go to events.tsv, as mne.find_events finds them, e.g. \"STI 014\".", "channel", {}});
    parser.add_option({{"dataset-name"}, "The Name of dataset_description.json when it is made.", "name", {}});
    parser.add_option({{"overwrite"}, "Replace the files of the recording if they exist.", {}, {}});
    parser.set_effects({"write_file"});
    parser.process(argc, argv, "mne_raw_to_bids", MNE_CPP_VERSION);

    for (const char* required : {"raw", "bids-root", "subject", "task"}) {
        if (parser.value(required).empty()) {
            std::print("{}", parser.help_text("mne_raw_to_bids"));
            return failed(std::format("--{} is required.", required));
        }
    }
    const std::filesystem::path source = path_from_utf8(parser.value("raw"));
    const std::string extension = to_lower(utf8_from_path(source.extension()));
    const bool fiff = extension == ".fif";
    Expected<Raw> raw = fiff ? read_raw_fif(source, true) : read_raw(source);
    if (!raw) {
        return failed(std::format("Cannot read {}: {}", utf8_from_path(source), raw.error().what()));
    }
    const std::expected<std::optional<double>, std::string> tmin = number_option(parser, "tmin");
    const std::expected<std::optional<double>, std::string> tmax = number_option(parser, "tmax");
    const std::expected<std::optional<double>, std::string> lineFreq = number_option(parser, "line-freq");
    for (const auto* number : {&tmin, &tmax, &lineFreq}) {
        if (!*number) {
            return failed(number->error());
        }
    }

    // A part of a FIFF recording is written to a file of its own first, which the dataset then gets
    std::filesystem::path copied = source;
    const TemporaryDirectory work("mne_raw_to_bids");
    if (tmin->has_value() || tmax->has_value()) {
        if (!fiff) {
            return failed("--tmin and --tmax crop FIFF recordings only");
        }
        const double sfreq = static_cast<double>(raw->info.sfreq);
        const int from = raw->first_samp + static_cast<int>(std::lround(tmin->value_or(0.0) * sfreq));
        const int to = tmax->has_value() ? std::min(raw->last_samp, raw->first_samp + static_cast<int>(std::lround(**tmax * sfreq)) - 1) : raw->last_samp;
        if (from > to || from > raw->last_samp) {
            return failed(std::format("--tmin {} and --tmax {} leave no sample of the {:.3f} s of {}", tmin->value_or(0.0), tmax->value_or(0.0),
                                      static_cast<double>(raw->last_samp - raw->first_samp + 1) / sfreq, utf8_from_path(source.filename())));
        }
        copied = work.file_path("crop_raw.fif");
        if (!write_raw_fif(copied, *raw, Eigen::RowVectorXi(), 1, from, to)) {
            return failed(std::format("Cannot write the part of {} to {}", utf8_from_path(source), utf8_from_path(copied)));
        }
        raw = read_raw_fif(copied, true);
        if (!raw) {
            return failed(std::format("Cannot read the part of {}: {}", utf8_from_path(source), raw.error().what()));
        }
    }

    BIDSRawData data;
    data.raw = std::move(*raw);
    if (const std::string stim = parser.value("events"); !stim.empty()) {
        const Expected<Events> found = Events::find_events(data.raw, stim);
        if (!found) {
            return failed(std::format("Cannot find the events of {}: {}", stim, found.error().what()));
        }
        const double sfreq = static_cast<double>(data.raw.info.sfreq);
        for (Eigen::Index e = 0; e < found->events.rows(); ++e) {
            BIDSEvent event;
            event.sample = found->events(e, 0) - data.raw.first_samp;
            event.onset = static_cast<float>(static_cast<double>(event.sample) / sfreq);
            event.value = found->events(e, 2);
            event.trialType = std::format("event_{}", event.value);
            data.events.push_back(std::move(event));
        }
    }
    for (const std::string& bad : split(parser.value("bads"), ',', true)) {
        if (const std::string name(trimmed(bad)); !name.empty() && std::ranges::find(data.raw.info.bads, name) == data.raw.info.bads.end()) {
            data.raw.info.bads.push_back(name);
        }
    }
    if (lineFreq->has_value()) {
        data.raw.info.linefreq = static_cast<float>(**lineFreq);
    }

    const std::string datatype = parser.value("datatype").empty() ? std::string(has_meg(data.raw.info) ? "meg" : "eeg") : parser.value("datatype");
    BIDSPath path(path_from_utf8(parser.value("bids-root")), parser.value("subject"), parser.value("session"), parser.value("task"), datatype, datatype, extension);
    path.set_run(parser.value("run"));
    path.set_acquisition(parser.value("acquisition"));
    BIDSRawData::WriteOptions options;
    options.overwrite = parser.is_set("overwrite");
    options.datasetName = parser.value("dataset-name");
    if (data.write(path, copied, options) != path) {
        return failed(std::format("Cannot write {} (it exists without --overwrite, or the folder cannot be written)", utf8_from_path(path.file_path())));
    }
    std::println("{}", utf8_from_path(path.file_path()));
    return 0;
}
