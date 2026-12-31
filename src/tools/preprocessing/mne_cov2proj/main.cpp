//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2005
 * @brief    Convert noise covariance matrix eigenvectors to SSP projection operators.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>
#include <mne/math/math.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <algorithm>
#include <cstddef>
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

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Convert noise covariance eigenvectors to SSP projection operators.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"cov"}, "Input noise covariance FIFF file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"raw"}, "Raw FIFF file (for channel info).", "file", {}, CommandLineValueInfo::input_file()});
    parser.add_option({{"nproj"}, "Number of projectors to create.", "n", "5", CommandLineValueInfo::integer(1)});
    parser.add_option({{"out"}, "Output projection FIFF file.", "file", {}, CommandLineValueInfo::output_file(true)});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"file", JSONObject{{"type", "string"}}},
                                                  {"channels", JSONObject{{"type", "integer"}}},
                                                  {"projectors", JSONObject{{"type", "integer"}}},
                                                  {"fiff_kind", JSONObject{{"type", "integer"}}},
                                                  {"eigenvalues", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "number"}}}, {"minItems", 1}}}}},
                                      {"required", JSONArray{"file", "channels", "projectors", "fiff_kind", "eigenvalues"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_cov2proj", PROGRAM_VERSION);

    const std::string covFile = parser.value("cov");
    const std::string rawFile = parser.value("raw");
    const std::string outFile = parser.value("out");
    int nProj = to_int(parser.value("nproj")).value_or(0);

    if (covFile.empty()) {
        return parser.fail("usage", "--cov is required.");
    }
    if (outFile.empty()) {
        return parser.fail("usage", "--out is required.");
    }

    if (nProj <= 0) {
        return parser.fail("usage", "--nproj must be a positive integer.");
    }
    const auto read = read_cov(path_from_utf8(covFile));
    if (!read) {
        return parser.fail(read.error());
    }
    const Covariance& cov = *read;
    if (cov.dim <= 0 || cov.data.rows() != cov.dim || cov.data.cols() != (cov.diag ? 1 : cov.dim) || !cov.data.allFinite()) {
        return parser.fail("format", "Invalid covariance dimensions or non-finite entries.");
    }
    Log::info("Read covariance: {} x {} channels", cov.dim, cov.dim);

    StringList chNames = cov.names;
    if (chNames.empty() && !rawFile.empty()) {
        const auto raw = read_raw_fif(path_from_utf8(rawFile));
        if (!raw) {
            return parser.fail(raw.error());
        }
        chNames = raw->info.ch_names;
    }
    if (std::ssize(chNames) != cov.dim) {
        return parser.fail("format", "Each covariance row needs one channel name in covariance order.");
    }

    // FIFF stores diagonal covariances as a column. Expand only this case.
    const auto n = static_cast<std::size_t>(cov.dim);
    Matrix<double> diagonal;
    if (cov.diag) {
        diagonal = Matrix<double>(n, n);
        for (std::size_t i = 0; i < n; ++i)
            diagonal[i, i] = cov.data.data()[i];
    }
    const MatrixView<const double> matrix(cov.diag ? diagonal.data_handle() : cov.data.data(), n, n);
    Vector<double> eigenvalues(n);
    Matrix<double> eigenvectors(n, n);
    if (!linalg::eigh(matrix, eigenvalues.view(), eigenvectors.view())) {
        return parser.fail("computation", "Eigendecomposition failed.");
    }
    Log::info("Eigenvalue range: {:g} .. {:g}", eigenvalues[0], eigenvalues[n - 1]);
    nProj = std::min(nProj, static_cast<int>(cov.dim));
    JSONArray selected;

    // Eigenvectors are in ascending order; take from the end
    std::vector<Projection> projs;
    for (int p = 0; p < nProj; ++p) {
        const auto idx = n - 1 - static_cast<std::size_t>(p);
        selected.append(eigenvalues[idx]);
        Projection proj;
        proj.kind = FIFFV_PROJ_ITEM_FIELD;
        proj.active = false;
        proj.desc = std::format("Cov eigenvector #{} (eigenvalue={:.6g})", p + 1, eigenvalues[idx]);

        // Build the named matrix for this projector
        proj.data.nrow = 1;
        proj.data.ncol = cov.dim;
        proj.data.col_names = chNames;
        proj.data.data.resize(1, cov.dim);
        std::copy_n(eigenvectors.data_handle() + idx * n, n, proj.data.data.data());

        projs.push_back(proj);

        Log::info("  Projector {}: eigenvalue = {:g}", p + 1, eigenvalues[idx]);
    }

    // Write projectors to file
    auto stream = FIFFStream::start_file(path_from_utf8(outFile));
    if (!stream) {
        return parser.fail("io", std::format("Cannot open output file: {}", outFile));
    }

    stream->start_block(FIFFB_MNE);
    stream->write_proj(projs);
    stream->end_block(FIFFB_MNE);
    stream->end_file();

    Log::info("Written {} projectors to: {}", nProj, outFile);
    parser.print_result(JSONObject{{"file", outFile},
                                   {"channels", cov.dim},
                                   {"projectors", nProj},
                                   {"fiff_kind", FIFFV_PROJ_ITEM_FIELD},
                                   {"eigenvalues", selected}});
    return 0;
}
