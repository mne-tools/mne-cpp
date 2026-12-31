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

#include <mne/base/base.h>
#include <mne/channels/channels.h>
#include <mne/core/core.h>
#include <mne/io/io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <format>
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
 * @param[out] inputs  Columns of the written matrix.
 * @param[out] outputs Rows of the written matrix.
 * @return Whether the file was written.
 */
bool write_derivations(const std::filesystem::path& path, const std::vector<DerivationRule>& rules, StringList& inputs, StringList& outputs)
{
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
    parser.add_option({{"in"}, "Input text derivation file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output FIFF file.", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"inputs", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"minItems", 1}}},
                                                  {"outputs", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"minItems", 1}}}}},
                                      {"required", JSONArray{"file", "inputs", "outputs"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_make_derivations", PROGRAM_VERSION);

    const std::string inFile = parser.value("in");
    const std::string outFile = parser.value("out");

    if (inFile.empty()) {
        return parser.fail("usage", "--in is required.");
    }
    if (outFile.empty()) {
        return parser.fail("usage", "--out is required.");
    }

    const std::vector<DerivationRule> derivations = ChannelDerivation::readDefinitionFile(path_from_utf8(inFile));
    if (derivations.empty()) {
        return parser.fail("format", std::format("No derivations read from: {}", inFile));
    }
    Log::info("Read {} derivation(s) from {}", derivations.size(), inFile);
    StringList inputs, outputs;
    if (!write_derivations(path_from_utf8(outFile), derivations, inputs, outputs)) {
        return parser.fail("io", std::format("Cannot write output file: {}", outFile));
    }
    Log::info("Written derivations to: {}", outFile);
    JSONArray inputNames, outputNames;
    for (const auto& channel : inputs)
        inputNames.append(channel);
    for (const auto& channel : outputs)
        outputNames.append(channel);
    parser.print_result(JSONObject{{"file", outFile},
                                   {"inputs", inputNames},
                                   {"outputs", outputNames}});
    return 0;
}
