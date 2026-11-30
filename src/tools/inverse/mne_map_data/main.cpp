//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2004
 * @brief    Map evoked data between sensor arrays via forward/inverse operators.
 *
 *           Applies the inverse operator to source-localize the input evoked data,
 *           then multiplies by the forward solution (with target sensor geometry) to
 *           project back to a different sensor array.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/info.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/mne/mne.h>
#include <mne/inv/inv_cortical_map.h>
#include <mne/inv/inv_mne_data.h>
#include <mne/mne/mne_forward_solution.h>
#include <mne/inv/inv_operator.h>
#include <mne/inv/minimum_norm/inv_minimum_norm.h>
#include <mne/core/channel_name.h>
#include <mne/base/command_line.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <print>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser("Map evoked data between sensor arrays via forward/inverse.\n\n"
                             "Source-localizes the input evoked data using the inverse operator,\n"
                             "then projects the source estimate through the forward solution\n"
                             "(with target sensor geometry) to produce mapped evoked data.");
    parser.add_help_option();
    parser.add_version_option();

    parser.add_option({{"from"}, "Source evoked FIFF file.", "file", {}});
    parser.add_option({{"to"}, "Target measurement info FIFF file (for target sensor layout).", "file", {}});
    parser.add_option({{"fwd"}, "Forward solution FIFF file.", "file", {}});
    parser.add_option({{"inv"}, "Inverse operator FIFF file (optional; computed from fwd if omitted).", "file", {}});
    parser.add_option({{"out"}, "Output evoked FIFF file.", "file", {}});
    parser.add_option({{"snr"}, "SNR for regularization (default 3.0).", "value", "3.0"});

    parser.process(argc, argv, "mne_map_data", PROGRAM_VERSION);

    const std::string fromFile = parser.value("from");
    const std::string toFile = parser.value("to");
    const std::string fwdFile = parser.value("fwd");
    const std::string invFile = parser.value("inv");
    const std::string outFile = parser.value("out");
    float snr = static_cast<float>(to_double(parser.value("snr")).value_or(0.0));

    if (fromFile.empty() || toFile.empty() || fwdFile.empty() || outFile.empty()) {
        Log::critical("--from, --to, --fwd, and --out are required.");
        std::print("{}", parser.help_text("mne_map_data"));
        return 1;
    }

    float lambda2 = 1.0f / (snr * snr);

    // 1. Load source evoked data
    Log::info("Loading source evoked: {}", fromFile);
    auto read = read_evokeds(path_from_utf8(fromFile));
    if (!read) {
        Log::critical("{}", read.error().what());
        return 1;
    }
    EvokedSet& srcEvokedSet = *read;
    if (srcEvokedSet.evoked.empty()) {
        Log::critical("No evoked data sets found in: {}", fromFile);
        return 1;
    }
    Log::info("  {} evoked set(s), {} channels", static_cast<long long>(srcEvokedSet.evoked.size()), srcEvokedSet.info.nchan);

    // 2. Load target measurement info
    Log::info("Loading target info: {}", toFile);
    FiffStream toStream(path_from_utf8(toFile));
    if (!toStream.open()) {
        Log::critical("Cannot open target file: {}", toFile);
        return 1;
    }
    Info targetInfo;
    std::shared_ptr<FiffDirNode> targetNode;
    if (!toStream.read_meas_info(toStream.dirtree(), targetInfo, targetNode)) {
        Log::critical("Cannot read target measurement info: {}", toFile);
        return 1;
    }
    toStream.close();
    Log::info("  {} channels in target", targetInfo.nchan);

    // 3. Load forward solution
    Log::info("Loading forward solution: {}", fwdFile);
    auto fwdRead = MNEForwardSolution::read(path_from_utf8(fwdFile));
    if (!fwdRead) {
        Log::critical("{}", fwdRead.error().what());
        return 1;
    }
    MNEForwardSolution& fwd = *fwdRead;
    Log::info("  {} sources, {} channels", fwd.nsource, fwd.nchan);

    // 4. Load or compute inverse operator
    InvOperator invOp;
    if (!invFile.empty()) {
        Log::info("Loading inverse operator: {}", invFile);
        auto invRead = InvOperator::read(path_from_utf8(invFile));
        if (!invRead) {
            Log::critical("{}", invRead.error().what());
            return 1;
        }
        invOp = std::move(*invRead);
    } else {
        Log::info("Computing inverse operator from forward solution...");

        // We need a noise covariance; use identity as fallback
        Covariance noiseCov;
        noiseCov.kind = FIFFV_MNE_NOISE_COV;
        noiseCov.dim = srcEvokedSet.info.nchan;
        noiseCov.names = srcEvokedSet.info.ch_names;
        noiseCov.data = MatrixXd::Identity(noiseCov.dim, noiseCov.dim);
        noiseCov.nfree = 1;

        invOp = InvOperator::make_inverse_operator(
            srcEvokedSet.info, fwd, noiseCov);
    }

    // 5. Prepare the MNE kernel (all orientation components) for the first set's number of averages
    if (fwd.isFixedOrient() || invOp.nsource != fwd.nsource) {
        Log::critical("The forward solution must have free source orientations and the {} sources of the inverse operator.", invOp.nsource);
        return 1;
    }
    InvMinimumNorm minimumNorm(invOp, lambda2, "MNE");
    minimumNorm.doInverseSetup(srcEvokedSet.evoked[0].nave, false);
    const MatrixXd& kernel = minimumNorm.getKernel(); // nsource * ncomp x nchan_inv
    const MatrixXf& sourceNn = invOp.source_nn;       // the orientation of each kernel row
    const Index nComp = kernel.rows() / invOp.nsource;

    // The forward solution's channels, in its order, from the target measurement info
    RowVectorXi targetSel(static_cast<Index>(fwd.sol.row_names.size()));
    for (int c = 0; c < targetSel.size(); ++c) {
        targetSel(c) = mne::channel_index(targetInfo.ch_names, fwd.sol.row_names[static_cast<std::size_t>(c)]);
        if (targetSel(c) < 0) {
            Log::critical("The target measurement info has no channel {} of the forward solution.", fwd.sol.row_names[static_cast<std::size_t>(c)]);
            return 1;
        }
    }
    const Info outInfo = targetInfo.pick_info(targetSel);

    // 6. For each evoked set: the MNE estimate of the source moments, projected through the forward solution
    const MatrixXd& G = fwd.sol.data; // nchan_fwd x (nsource * 3), source moments in x, y, z

    EvokedSet outEvokedSet;
    outEvokedSet.info = outInfo;

    for (int i = 0; i < std::ssize(srcEvokedSet.evoked); ++i) {
        const Evoked& srcEvoked = srcEvokedSet.evoked[i];
        const Evoked picked = srcEvoked.pick_channels(invOp.noise_cov.names);
        if (picked.info.nchan != static_cast<int>(kernel.cols())) {
            Log::critical("Found {} of {} inverse-operator channels in set {}.", picked.info.nchan, static_cast<int>(kernel.cols()), i + 1);
            return 1;
        }

        // Rotate the components of each source from the orientations of the inverse operator to x, y, z
        const MatrixXd components = kernel * picked.data;
        MatrixXd moments = MatrixXd::Zero(3 * invOp.nsource, components.cols());
        for (Index row = 0; row < components.rows(); ++row) {
            const Index source = row / nComp;
            for (int axis = 0; axis < 3; ++axis)
                moments.row(3 * source + axis) += static_cast<double>(sourceNn(row, axis)) * components.row(row);
        }
        const MatrixXd mappedData = G * moments; // nchan_fwd x ntimes

        Evoked outEvoked;
        outEvoked.setInfo(outInfo, false);
        outEvoked.nave = srcEvoked.nave;
        outEvoked.aspect_kind = srcEvoked.aspect_kind;
        outEvoked.first = srcEvoked.first;
        outEvoked.last = srcEvoked.last;
        outEvoked.comment = srcEvoked.comment;
        outEvoked.times = srcEvoked.times;
        outEvoked.data = mappedData;

        outEvokedSet.evoked.push_back(outEvoked);

        Log::info("  Mapped set {}/{} ({}): {} sources, {} time points", i + 1, static_cast<long long>(srcEvokedSet.evoked.size()), srcEvoked.comment, invOp.nsource, static_cast<long long>(mappedData.cols()));
    }

    // 7. Write output
    Log::info("Writing output: {}", outFile);
    if (!write_evokeds(path_from_utf8(outFile), outEvokedSet)) {
        Log::critical("Cannot write output evoked: {}", outFile);
        return 1;
    }

    Log::info("Done. Mapped {} evoked set(s).", static_cast<long long>(outEvokedSet.evoked.size()));
    return 0;
}
