//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     channel_derivation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    ChannelDerivation class implementation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channel_derivation.h"
#include "ieeg/ieeg_implantation.h"

#include <mne/base/log.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <utility>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <format>
#include <fstream>
#include <istream>
#include <optional>
#include <string_view>
#include <unordered_map>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// STATIC HELPERS
//=============================================================================================================

/**
 * @brief Extract the shaft prefix from a channel name.
 *
 * Collects all leading characters before the first digit.
 * E.g. "LH1" → "LH", "RA12" → "RA", "A'1" → "A'".
 */
static std::string_view extractShaftPrefix(std::string_view name)
{
    const std::size_t digit = name.find_first_of("0123456789");
    return name.substr(0, digit);
}

namespace
{

// Coefficients smaller than this are zero (MNE-C ZERO_THRESH and the mne_make_derivations default).
constexpr double kZero = 1e-6;

// iEEG contacts further apart than this (in metres) are not paired: they are not neighbours on one lead.
constexpr float kMaxNeighbourDistance = 0.015f;

//=============================================================================================================
/**
 * Splits MNE-C derivation text into tokens: white space separates, a token starting with a
 * double quote runs to the next double quote, and a line starting with # is skipped.
 */
StringList tokenize(std::istream& in)
{
    StringList tokens;
    const auto isSpace = [](char c) {
        return std::isspace(static_cast<unsigned char>(c)) != 0;
    };
    std::string line;
    while (std::getline(in, line)) {
        if (mne::trimmed(line).starts_with('#')) {
            continue;
        }
        std::size_t k = 0;
        while (k < line.size()) {
            if (isSpace(line[k])) {
                ++k;
                continue;
            }
            if (line[k] == '"') {
                const std::size_t end = std::min(line.find('"', k + 1), line.size());
                tokens.emplace_back(line, k + 1, end - k - 1);
                k = end + 1;
                continue;
            }
            std::size_t end = k + 1;
            while (end < line.size() && !isSpace(line[end])) {
                ++end;
            }
            tokens.emplace_back(line, k, end - k);
            k = end;
        }
    }
    return tokens;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::vector<DerivationRule> ChannelDerivation::buildBipolar(const StringList& channelNames)
{
    // Group channels by shaft prefix, keeping the first-seen group order and the channel order within groups
    std::vector<std::vector<const std::string*>> groups;
    std::unordered_map<std::string_view, std::size_t> groupIndex;
    for (const std::string& name : channelNames) {
        const auto [it, inserted] = groupIndex.try_emplace(extractShaftPrefix(name), groups.size());
        if (inserted) {
            groups.emplace_back();
        }
        groups[it->second].push_back(&name);
    }

    // Build bipolar pairs within each group
    std::vector<DerivationRule> rules;
    for (const auto& group : groups) {
        for (std::size_t i = 0; i + 1 < group.size(); ++i) {
            const std::string& a = *group[i];
            const std::string& b = *group[i + 1];
            rules.push_back({std::format("{}-{}", a, b), {{a, 1.0}, {b, -1.0}}});
        }
    }

    return rules;
}

//=============================================================================================================

std::vector<DerivationRule> ChannelDerivation::buildBipolar(const IEEGImplantation& implantation)
{
    const std::vector<IEEGContact>& contacts = implantation.contacts();
    std::vector<DerivationRule> rules;
    auto add = [&](int anode, int cathode) {
        const IEEGContact& a = contacts[static_cast<std::size_t>(anode)];
        const IEEGContact& c = contacts[static_cast<std::size_t>(cathode)];
        if ((a.position - c.position).norm() > kMaxNeighbourDistance) {
            return;
        }
        rules.push_back({a.name + '-' + c.name, {{a.name, 1.0}, {c.name, -1.0}}});
    };
    for (const IEEGLead& lead : implantation.leads()) {
        const std::vector<int>& order = lead.contacts;
        const int count = static_cast<int>(order.size());
        const bool grid = lead.type == IEEGLeadType::Grid && std::int64_t{lead.rows} * lead.cols == count && lead.cols > 0;
        const int cols = grid ? lead.cols : count;
        // Along each row (the whole lead for depth leads and strips)
        for (int k = 0; k + 1 < count; ++k) {
            if ((k + 1) % cols != 0) {
                add(order[static_cast<std::size_t>(k)], order[static_cast<std::size_t>(k) + 1]);
            }
        }
        // Down each column of a grid
        if (grid) {
            for (int k = 0; k + cols < count; ++k) {
                add(order[static_cast<std::size_t>(k)], order[static_cast<std::size_t>(k) + static_cast<std::size_t>(cols)]);
            }
        }
    }
    return rules;
}

//=============================================================================================================

std::vector<DerivationRule> ChannelDerivation::buildCommonAverage(const StringList& channelNames)
{
    if (channelNames.empty()) {
        return {};
    }

    const double invN = 1.0 / static_cast<double>(channelNames.size());

    std::map<std::string, double> average;
    for (const std::string& ch : channelNames) {
        average.emplace(ch, -invN);
    }

    std::vector<DerivationRule> rules;
    rules.reserve(channelNames.size());
    for (const std::string& target : channelNames) {
        DerivationRule rule{target, average};
        // Override target channel: weight = 1.0 - 1/N
        rule.inputWeights[target] = 1.0 - invN;
        rules.push_back(std::move(rule));
    }

    return rules;
}

//=============================================================================================================

std::pair<MatrixXd, StringList> ChannelDerivation::apply(
    const MatrixXd& matData,
    const StringList& channelNames,
    const std::vector<DerivationRule>& rules)
{
    // Build channel name → row index lookup
    std::unordered_map<std::string_view, Eigen::Index> chIndex;
    chIndex.reserve(channelNames.size());
    for (std::size_t i = 0; i < channelNames.size(); ++i) {
        chIndex.emplace(channelNames[i], static_cast<Eigen::Index>(i));
    }

    MatrixXd matResult = MatrixXd::Zero(static_cast<Eigen::Index>(rules.size()), matData.cols());
    StringList outputNames;
    outputNames.reserve(rules.size());

    for (std::size_t r = 0; r < rules.size(); ++r) {
        const DerivationRule& rule = rules[r];
        outputNames.push_back(rule.outputName);

        for (const auto& [input, weight] : rule.inputWeights) {
            const auto idxIt = chIndex.find(input);
            if (idxIt == chIndex.end()) {
                Log::warning("ChannelDerivation::apply - channel not found: {} in rule: {}", input, rule.outputName);
                continue;
            }
            matResult.row(static_cast<Eigen::Index>(r)) += weight * matData.row(idxIt->second);
        }
    }

    return {std::move(matResult), std::move(outputNames)};
}

//=============================================================================================================

std::vector<DerivationRule> ChannelDerivation::readDefinitionFile(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) {
        Log::warning("ChannelDerivation::readDefinitionFile - Cannot open {}", utf8_from_path(path));
        return {};
    }
    const StringList tokens = tokenize(file);

    // A channel token right after another channel token (or first) names a new derivation, any other channel
    // token is an input whose weight comes from the preceding =, +, - or number
    enum class Kind
    {
        Channel,
        Equal,
        Plus,
        Minus,
        Mult,
        Number
    };
    std::vector<DerivationRule> parsed;
    Kind prev = Kind::Channel;
    bool havePrev = false;
    double number = 0.0;
    for (const std::string& token : tokens) {
        const std::optional<double> value = to_double(token);
        const Kind kind = token == "=" ? Kind::Equal : token == "+" ? Kind::Plus
            : token == "-"                                          ? Kind::Minus
            : token == "*"                                          ? Kind::Mult
            : value.has_value()                                     ? Kind::Number
                                                                    : Kind::Channel;
        if (kind == Kind::Mult) {
            continue;
        }
        if (kind == Kind::Channel && (!havePrev || prev == Kind::Channel)) {
            parsed.push_back({token, {}});
        } else if (kind == Kind::Equal) {
            if (parsed.empty() || !parsed.back().inputWeights.empty()) {
                Log::warning("ChannelDerivation::readDefinitionFile - Misplaced equal sign in {}", utf8_from_path(path));
                return {};
            }
        } else if (kind == Kind::Channel) {
            const double weight = prev == Kind::Minus ? -1.0 : prev == Kind::Number ? number
                                                                                    : 1.0;
            if (parsed.empty()) {
                Log::warning("ChannelDerivation::readDefinitionFile - Misplaced channel name in {}", utf8_from_path(path));
                return {};
            }
            parsed.back().inputWeights[token] += weight;
        } else if (kind == Kind::Number) {
            number = prev == Kind::Minus ? -value.value_or(0.0) : value.value_or(0.0);
        }
        prev = kind;
        havePrev = true;
    }
    if (parsed.empty()) {
        Log::warning("ChannelDerivation::readDefinitionFile - No derivations in {}", utf8_from_path(path));
        return {};
    }

    // As MNE-C, coefficients that are zero are dropped, and so are the derivations left without inputs.
    std::vector<DerivationRule> rules;
    rules.reserve(parsed.size());
    for (DerivationRule& rule : parsed) {
        std::erase_if(rule.inputWeights, [](const auto& input) { return std::fabs(input.second) <= kZero; });
        if (rule.inputWeights.empty()) {
            Log::info("ChannelDerivation::readDefinitionFile - Empty derivation \"{}\" omitted", rule.outputName);
            continue;
        }
        rules.push_back(std::move(rule));
    }
    return rules;
}

//=============================================================================================================

bool ChannelDerivation::writeDefinitionFile(const std::filesystem::path& path, const std::vector<DerivationRule>& rules)
{
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        Log::warning("ChannelDerivation::writeDefinitionFile - cannot open: {}", utf8_from_path(path));
        return false;
    }
    // MNE-C mne_make_derivations syntax; names are quoted because they may contain spaces.
    out << "# Channel derivations: \"name\" = weight * \"input\" + ...\n";
    for (const DerivationRule& rule : rules) {
        out << '"' << rule.outputName << "\" =";
        for (const auto& [input, weight] : rule.inputWeights) {
            out << std::format(" {} {:.17g} * \"{}\"", weight < 0.0 ? '-' : '+', std::fabs(weight), input);
        }
        out << '\n';
    }
    return static_cast<bool>(out);
}
