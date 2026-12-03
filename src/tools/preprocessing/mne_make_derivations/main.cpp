//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2006
 * @brief    Convert an MNE-C channel derivation text file into a FIFF derivation file.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/command_line.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/channels/channel_derivation.h>
#include <mne/core/channel_name.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_stream.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

namespace
{

//=============================================================================================================
/**
 * Writes the derivations as MNE-C does: one FIFFB_MNE_DERIVATIONS block holding a named sparse matrix
 * with one row per derived channel and one column per input channel, in the order of first use.
 *
 * @param[in] path    The FIFF file.
 * @param[in] rules   The derivations.
 *
 * @return Whether the file was written.
 */
bool write_derivations(const std::filesystem::path& path, const std::vector<DerivationRule>& rules)
{
    StringList outputs;
    StringList inputs;
    std::vector<Eigen::Triplet<float>> triplets;
    outputs.reserve(rules.size());
    for (const DerivationRule& rule : rules) {
        for (const auto& [input, weight] : rule.inputWeights) {
            if (!mne::has_channel(inputs, input))
                inputs.push_back(input);
            triplets.emplace_back(static_cast<int>(outputs.size()), static_cast<int>(mne::channel_index(inputs, input)), static_cast<float>(weight));
        }
        outputs.push_back(rule.outputName);
    }
    Eigen::SparseMatrix<float> data(static_cast<Eigen::Index>(outputs.size()), static_cast<Eigen::Index>(inputs.size()));
    data.setFromTriplets(triplets.begin(), triplets.end());

    auto stream = FIFFStream::start_file(path);
    if (!stream)
        return false;
    stream->start_block(FIFFB_MNE_DERIVATIONS);
    stream->start_block(FIFFB_MNE_NAMED_MATRIX);
    const fiff_int_t nrow = static_cast<fiff_int_t>(data.rows());
    const fiff_int_t ncol = static_cast<fiff_int_t>(data.cols());
    stream->write_int(FIFF_MNE_NROW, &nrow);
    stream->write_int(FIFF_MNE_NCOL, &ncol);
    stream->write_name_list(FIFF_MNE_ROW_NAMES, outputs);
    stream->write_name_list(FIFF_MNE_COL_NAMES, inputs);
    stream->write_float_sparse_rcs(FIFF_MNE_DERIVATION_DATA, data);
    stream->end_block(FIFFB_MNE_NAMED_MATRIX);
    stream->end_block(FIFFB_MNE_DERIVATIONS);
    stream->end_file();
    return true;
}

} // namespace

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Parse text channel derivation file and write as FIFF.\n\n"
                             "Text format (MNE-C mne_make_derivations):\n"
                             "  \"derived name\" = coeff1 * \"ch name1\" + coeff2 * \"ch name2\" - \"ch name3\" ...");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"in"}, "Input text derivation file.", "file", {}});
    parser.add_option({{"out"}, "Output FIFF file.", "file", {}});
    parser.process(argc, argv, "mne_make_derivations", PROGRAM_VERSION);

    const std::string inFile = parser.value("in");
    const std::string outFile = parser.value("out");

    if (inFile.empty()) {
        Log::critical("--in is required.");
        return 1;
    }
    if (outFile.empty()) {
        Log::critical("--out is required.");
        return 1;
    }

    const std::vector<DerivationRule> derivations = ChannelDerivation::readDefinitionFile(path_from_utf8(inFile));
    if (derivations.empty()) {
        Log::critical("No derivations read from: {}", inFile);
        return 1;
    }
    Log::info("Read {} derivation(s) from {}", derivations.size(), inFile);
    if (!write_derivations(path_from_utf8(outFile), derivations)) {
        Log::critical("Cannot write output file: {}", outFile);
        return 1;
    }
    Log::info("Written derivations to: {}", outFile);
    return 0;
}
