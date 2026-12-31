//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2004
 * @brief    Rename channels in FIFF files using an alias file.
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
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================

struct ChannelAlias
{
    std::string from;
    std::string to;
    int toKind; // -1 means do not change kind
};

//=============================================================================================================

static std::string explainKind(int kind)
{
    switch (kind) {
        case FIFFV_MEG_CH:
            return "MEG";
        case FIFFV_MCG_CH:
            return "MCG";
        case FIFFV_EEG_CH:
            return "EEG";
        case FIFFV_EOG_CH:
            return "EOG";
        case FIFFV_EMG_CH:
            return "EMG";
        case FIFFV_ECG_CH:
            return "ECG";
        case FIFFV_MISC_CH:
            return "MISC";
        case FIFFV_STIM_CH:
            return "STI";
        case FIFFV_RESP_CH:
            return "RESP";
        default:
            return "Unknown";
    }
}

//=============================================================================================================

static std::vector<ChannelAlias> readAliases(const std::string& filename, bool reverse, std::optional<Error>* error = nullptr)
{
    const auto fail = [error](ErrorCode code, const std::string& message) {
        if (error) {
            error->emplace(code, message);
        } else {
            Log::critical("{}", message);
        }
        return std::vector<ChannelAlias>{};
    };
    std::vector<ChannelAlias> aliases;
    std::ifstream file(path_from_utf8(filename));
    if (!file) {
        return fail(ErrorCode::Io, std::format("Cannot open alias file: {}", filename));
    }
    std::string raw;
    while (std::getline(file, raw)) {
        const std::string_view line = trimmed(raw);
        if (line.empty() || line.starts_with('#'))
            continue;
        if (line.contains('\0') || !is_utf8(line)) {
            return fail(ErrorCode::Format, "Channel aliases must be UTF-8 text without embedded nulls.");
        }

        const StringList parts = split(line, ':');
        if (parts.size() < 2) {
            return fail(ErrorCode::Format, std::format("Alias line should contain a colon: {}", line));
        }
        if (parts.size() > 3) {
            return fail(ErrorCode::Format, std::format("Expected old:new[:kind], got {}", line));
        }

        ChannelAlias a;
        if (reverse) {
            a.from = trimmed(parts[1]);
            a.to = trimmed(parts[0]);
        } else {
            a.from = trimmed(parts[0]);
            a.to = trimmed(parts[1]);
        }

        a.toKind = -1;
        if (parts.size() >= 3) {
            const std::optional<int> kind = to_int(trimmed(parts[2]));
            if (!kind) {
                return fail(ErrorCode::Format, std::format("Cannot interpret new kind: {}", parts[2]));
            }
            a.toKind = *kind;
        }

        if (a.from.empty() || std::ranges::find(aliases, a.from, &ChannelAlias::from) != aliases.end()) {
            return fail(ErrorCode::Format, std::format("Missing or repeated source channel in alias: {}", line));
        }
        if (a.to.empty()) {
            return fail(ErrorCode::Format, std::format("Destination name missing (from = {})", a.from));
        }

        // The fixed FIFF field holds 15 bytes plus a terminator. Keep the reported and written names identical.
        if (a.to.size() > 15) {
            std::size_t prefix = 15;
            while (prefix && (static_cast<unsigned char>(a.to[prefix]) & 0xC0) == 0x80) {
                --prefix;
            }
            a.to.resize(prefix);
            Log::warning("Warning: name truncated to <{}>", a.to);
        }

        aliases.push_back(a);
    }
    if (file.bad()) {
        return fail(ErrorCode::Io, std::format("Cannot read alias file: {}", filename));
    }
    return aliases;
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Give new names to selected channels in a FIFF file.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"fif"}, "FIFF file to modify in place.", "name", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"alias"}, "Alias file (<old>:<new>[:<kind>]).", "name", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"revert", "reverse"}, "Swap old/new in the alias file.", {}, {}});
    const JSONObject text{{"type", "string"}};
    const JSONObject kind{{"type", "integer"}, {"description", "FIFF channel kind code."}};
    const JSONObject count{{"type", "integer"}, {"minimum", 0}};
    const JSONObject change{{"type", "object"},
                            {"properties", JSONObject{{"from", text}, {"to", text}, {"from_kind", kind}, {"to_kind", kind}}},
                            {"required", JSONArray{"from", "to", "from_kind", "to_kind"}}};
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties", JSONObject{{"file", text}, {"alias", text}, {"reverse", JSONObject{{"type", "boolean"}}}, {"alias_count", count}, {"change_count", count}, {"changes", JSONObject{{"type", "array"}, {"items", change}}}}},
                                      {"required", JSONArray{"file", "alias", "reverse", "alias_count", "change_count", "changes"}}});
    parser.set_effects({"write_file"});
    parser.process(argc, argv, "mne_rename_channels", PROGRAM_VERSION);

    const std::string fifName = parser.value("fif");
    const std::string aliasName = parser.value("alias");
    const bool reverse = parser.is_set("revert");

    if (fifName.empty() || aliasName.empty()) {
        if (!parser.json_output()) {
            std::print("{}", parser.help_text("mne_rename_channels"));
        }
        return parser.fail("usage", "Both --fif and --alias are required.");
    }

    Log::info("fif file   : {}", fifName);
    Log::info("alias file : {}", aliasName);
    if (reverse)
        Log::info("Exchange the roles of old and new channel names in the alias file");

    std::optional<Error> error;
    const auto aliases = readAliases(aliasName, reverse, &error);
    if (error) {
        return parser.fail(*error);
    }
    if (aliases.empty()) {
        return parser.fail("format", "No aliases read.", "Provide at least one old:new mapping in the alias file.");
    }
    Log::info("{} aliases read from {}", static_cast<long long>(aliases.size()), aliasName);

    // Fixed-size edits do not move tags. Preserve the directory, even when no aliases match.
    auto bytes = FileByteStream::open(path_from_utf8(fifName), FileByteStream::Mode::ReadWrite);
    if (!bytes) {
        return parser.fail("io", std::format("Cannot open file for update: {}", fifName));
    }
    auto& file = *bytes;
    FIFFStream stream(std::move(bytes), fifName);
    if (!stream.open()) {
        return parser.fail("format", std::format("Cannot read FIFF directory: {}", fifName));
    }

    // Validate all affected records before writing the first one.
    std::vector<std::pair<fiff_long_t, ChannelInfo>> edits;
    std::unordered_map<std::string, std::string> originalNames;
    JSONArray changes;
    for (const auto& entry : stream.dir()) {
        if (entry.kind != FIFF_CH_INFO) {
            continue;
        }
        const auto tag = stream.read_tag(entry.pos);
        if (!tag || tag->kind != FIFF_CH_INFO || tag->type != FIFFT_CH_INFO_STRUCT || tag->size() != FIFFTag::ch_info_struct_size) {
            return parser.fail("format", std::format("Invalid FIFF channel record at byte {}.", entry.pos));
        }
        auto ch = tag->to_ch_info();
        const auto alias = std::ranges::find(aliases, ch.ch_name, &ChannelAlias::from);
        const auto& finalName = alias == aliases.end() ? ch.ch_name : alias->to;
        const auto [previous, inserted] = originalNames.try_emplace(finalName, ch.ch_name);
        if (!inserted && previous->second != ch.ch_name) {
            return parser.fail("format", std::format("Both {} and {} would be named {}.", previous->second, ch.ch_name, finalName),
                               "Choose unique destination names within the 15-byte FIFF limit.");
        }
        if (alias == aliases.end()) {
            continue;
        }
        if (tag->next != FIFFV_NEXT_SEQ) {
            return parser.fail("unsupported", std::format("Cannot replace a nonsequential channel record for {} in place.", ch.ch_name));
        }
        const int newKind = alias->toKind > 0 ? alias->toKind : ch.kind;
        if (parser.json_output()) {
            changes.append(JSONObject{{"from", ch.ch_name}, {"to", alias->to}, {"from_kind", ch.kind}, {"to_kind", newKind}});
        } else if (alias->toKind > 0) {
            Log::info("{} -> {} ({} -> {})", ch.ch_name, alias->to, explainKind(ch.kind), explainKind(newKind));
        } else {
            Log::info("{} -> {}", ch.ch_name, alias->to);
        }
        ch.ch_name = alias->to;
        ch.kind = newKind;
        edits.emplace_back(entry.pos, std::move(ch));
    }
    for (const auto& [pos, ch] : edits) {
        if (!file.seek(pos) || stream.write_ch_info(ch) != pos || file.pos() != static_cast<std::uint64_t>(pos) + FIFFTag::storage_size() + FIFFTag::ch_info_struct_size) {
            return parser.fail("io", std::format("Cannot update channel {} in {}.", ch.ch_name, fifName));
        }
    }
    if (!edits.empty() && !file.flush()) {
        return parser.fail("io", std::format("Cannot save channel changes in {}.", fifName));
    }
    stream.close();
    Log::info("{} changes done", edits.size());
    Log::info("{} processed.", fifName);
    parser.print_result(JSONObject{{"file", fifName}, {"alias", aliasName}, {"reverse", reverse}, {"alias_count", static_cast<std::int64_t>(aliases.size())}, {"change_count", static_cast<std::int64_t>(edits.size())}, {"changes", std::move(changes)}});
    return 0;
}
