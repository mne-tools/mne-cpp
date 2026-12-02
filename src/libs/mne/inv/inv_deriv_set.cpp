//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     inv_deriv_set.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Implementation of @ref mne::InvDerivSet (MNE-C mne_derivations.c and mne_make_derivations/interpret.c).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_deriv_set.h"

#include <mne/channels/channel_derivation.h>
#include <mne/core/channel_name.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/io/fiff/fiff_stream.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <vector>
#include <utility>
#include <algorithm>
#include <cmath>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

// Coefficients smaller than this are zero (MNE-C ZERO_THRESH and the mne_make_derivations default).
constexpr double kZero = 1e-6;

//=============================================================================================================

std::unique_ptr<InvDeriv> makeDeriv(const std::vector<InvDerivSet::Definition>& definitions, std::string filename, std::string shortname)
{
    StringList inputs;
    StringList outputs;
    std::vector<Eigen::Triplet<float>> triplets;
    for (const InvDerivSet::Definition& definition : definitions) {
        std::vector<std::pair<int, double>> row;
        for (auto it = definition.second.cbegin(); it != definition.second.cend(); ++it) {
            if (std::fabs(it->second) <= kZero) {
                continue;
            }
            if (!mne::has_channel(inputs, it->first)) {
                inputs.push_back(it->first);
            }
            row.push_back({static_cast<int>(mne::channel_index(inputs, it->first)), it->second});
        }
        if (row.empty()) {
            mne::Log::info("InvDerivSet - Empty derivation \"{}\" omitted", definition.first);
            continue;
        }
        for (const auto& [column, weight] : row) {
            triplets.emplace_back(static_cast<int>(outputs.size()), column, static_cast<float>(weight));
        }
        outputs.push_back(definition.first);
    }
    Eigen::SparseMatrix<float> data(outputs.size(), inputs.size());
    data.setFromTriplets(triplets.begin(), triplets.end());
    auto deriv = std::make_unique<InvDeriv>();
    deriv->filename = std::move(filename);
    deriv->shortname = std::move(shortname);
    deriv->deriv_data = std::make_unique<InvSparseNamedMatrix>();
    deriv->deriv_data->rowlist = outputs;
    deriv->deriv_data->collist = inputs;
    deriv->deriv_data->data = FIFFSparseMatrix(std::move(data));
    return deriv;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::optional<InvDerivSet> InvDerivSet::read(const std::filesystem::path& path)
{
    FIFFStream stream(path);
    if (!stream.open()) {
        return std::nullopt;
    }
    InvDerivSet set;
    for (const std::shared_ptr<FIFFDirNode>& block : stream.dirtree()->dir_tree_find(FIFFB_MNE_DERIVATIONS)) {
        for (const std::shared_ptr<FIFFDirNode>& matrix : block->dir_tree_find(FIFFB_MNE_NAMED_MATRIX)) {
            auto data = InvSparseNamedMatrix::read(stream, matrix, FIFF_MNE_DERIVATION_DATA);
            if (!data) {
                mne::Log::warning("InvDerivSet::read - Bad derivation data in {}", mne::utf8_from_path(path));
                return std::nullopt;
            }
            auto deriv = std::make_unique<InvDeriv>();
            deriv->filename = utf8_from_path(path);
            deriv->deriv_data = std::move(data);
            set.derivs.push_back(std::move(deriv));
        }
    }
    return set;
}

//=============================================================================================================

std::optional<InvDerivSet> InvDerivSet::readText(const std::filesystem::path& path)
{
    std::vector<DerivationRule> rules = ChannelDerivation::readDefinitionFile(path);
    if (rules.empty()) {
        return std::nullopt;
    }
    std::vector<Definition> definitions;
    definitions.reserve(rules.size());
    for (DerivationRule& rule : rules) {
        definitions.emplace_back(std::move(rule.outputName), std::move(rule.inputWeights));
    }
    InvDerivSet set;
    set.derivs.push_back(makeDeriv(definitions, mne::utf8_from_path(path), {}));
    return set;
}

//=============================================================================================================

InvDerivSet InvDerivSet::fromDefinitions(const std::vector<Definition>& definitions, const std::string& name)
{
    InvDerivSet set;
    set.derivs.push_back(makeDeriv(definitions, {}, name));
    return set;
}

//=============================================================================================================

bool InvDerivSet::write(const std::filesystem::path& path) const
{
    if (derivs.empty()) {
        mne::Log::warning("InvDerivSet::write - No derivations to write");
        return false;
    }
    auto stream = FIFFStream::start_file(path);
    if (!stream) {
        return false;
    }
    stream->start_block(FIFFB_MNE_DERIVATIONS);
    for (const auto& deriv : derivs) {
        deriv->deriv_data->write(*stream, FIFF_MNE_DERIVATION_DATA);
    }
    stream->end_block(FIFFB_MNE_DERIVATIONS);
    stream->end_file();
    return true;
}

//=============================================================================================================

std::vector<InvDerivSet::Definition> InvDerivSet::definitions() const
{
    std::vector<Definition> result;
    for (const auto& deriv : derivs) {
        const InvSparseNamedMatrix& m = *deriv->deriv_data;
        const Eigen::SparseMatrix<float, Eigen::RowMajor> rows = m.data.eigen();
        for (int j = 0; j < m.nrow(); ++j) {
            Definition definition{m.rowlist[j], {}};
            for (Eigen::SparseMatrix<float, Eigen::RowMajor>::InnerIterator it(rows, j); it; ++it) {
                definition.second.emplace(m.collist[static_cast<std::size_t>(it.col())], it.value());
            }
            result.push_back(std::move(definition));
        }
    }
    return result;
}

//=============================================================================================================

void InvDerivSet::append(const InvDerivSet& other)
{
    for (const auto& deriv : other.derivs) {
        derivs.push_back(std::make_unique<InvDeriv>(*deriv));
    }
}

//=============================================================================================================

std::unique_ptr<InvDeriv> InvDerivSet::match(const StringList& chNames) const
{
    std::vector<Eigen::Triplet<float>> triplets;
    StringList outputs;
    int ntot = 0;
    for (const Definition& definition : definitions()) {
        ++ntot;
        bool available = true;
        for (auto it = definition.second.cbegin(); it != definition.second.cend() && available; ++it) {
            available = std::fabs(it->second) <= kZero || mne::has_channel(chNames, it->first);
        }
        if (!available) {
            continue;
        }
        for (auto it = definition.second.cbegin(); it != definition.second.cend(); ++it) {
            if (std::fabs(it->second) > kZero) {
                triplets.emplace_back(static_cast<int>(outputs.size()), static_cast<int>(mne::channel_index(chNames, it->first)), static_cast<float>(it->second));
            }
        }
        outputs.push_back(definition.first);
    }
    if (outputs.empty()) {
        return nullptr;
    }
    mne::Log::info("InvDerivSet::match - {} of {} derivations were matched.", outputs.size(), ntot);
    Eigen::SparseMatrix<float> data(outputs.size(), chNames.size());
    data.setFromTriplets(triplets.begin(), triplets.end());

    auto matched = std::make_unique<InvDeriv>();
    matched->shortname = "Matched derivations";
    // in_use counts, per recorded channel, the derived channels it enters (MNE-C convention).
    matched->in_use = Eigen::VectorXi::Zero(chNames.size());
    for (int k = 0; k < data.outerSize(); ++k) {
        for (Eigen::SparseMatrix<float>::InnerIterator it(data, k); it; ++it) {
            ++matched->in_use[it.col()];
        }
    }
    matched->deriv_data = std::make_unique<InvSparseNamedMatrix>();
    matched->deriv_data->rowlist = outputs;
    matched->deriv_data->collist = chNames;
    matched->deriv_data->data = FIFFSparseMatrix(std::move(data));
    return matched;
}

//=============================================================================================================

int InvDerivSet::count() const
{
    int total = 0;
    for (const auto& deriv : derivs) {
        total += deriv->deriv_data ? deriv->deriv_data->nrow() : 0;
    }
    return total;
}
