// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

//=============================================================================================================
// test_inv_rt_library.cpp -- Tests for the Inverse and RT Processing libraries
//
// Covers: DipoleFitSettings, RAPMUSIC, MUSICDipole, MUSICDipolePair,
//         ConnectivityStream, HeadPositionStream, SourceEstimateStream, EvokedStream, NoisePSDStream, filter_file
//=============================================================================================================

#include "../common/mne_test.h"
#include <deque>
#include <memory>
#include <random>
#include <span>
#include <Eigen/Dense>

#include <mne/base/log.h>

#include <mne/core/channel_name.h>
#include <mne/io/io.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>

#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/fwd/forward.h>
#include <mne/inv/inverse_operator.h>
#include <mne/fwd/source_space/source_spaces.h>

#include <mne/inv/dipole_fit/dipole_fit_settings.h>
#include <mne/inv/dipole_fit/ecd.h>
#include <mne/inv/dipole_fit/dipole.h>
#include <mne/inv/rap_music/rap_music.h>
#include <mne/inv/rap_music/music_dipole.h>
#include <mne/inv/minimum_norm/minimum_norm.h>
#include <mne/inv/hpi/hpi_model_parameters.h>
#include <mne/inv/hpi/hpi_sensor_set.h>
#include <mne/inv/hpi/hpi_data_updater.h>
#include <mne/inv/hpi/hpi_fit.h>
#include <mne/inv/hpi/hpi_dipole_fitter.h>
#include <mne/inv/hpi/hpi_signal_model.h>

#include <mne/engine/nodes/connectivity_stream.h>
#include <mne/engine/nodes/covariance_stream.h>
#include <mne/engine/nodes/head_position_stream.h>
#include <mne/engine/nodes/source_estimate_stream.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/noise_psd_stream.h>
#include <mne/dsp/filter/overlap_add_filter.h>
#include <mne/dsp/filter/filter_kernel.h>

#include <mne/connectivity/compute_connectivity.h>
#include <mne/connectivity/connectivity_data.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <cmath>
#include <numbers>
#include <format>
#include <string>
#include <algorithm>
#include <filesystem>
#include <optional>

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestInvRtLibrary
{
private:
    std::string m_sDataPath;
    bool hasData() const
    {
        return !m_sDataPath.empty();
    }

    std::string rawPath() const
    {
        return m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }
    std::string fwdPath() const
    {
        return m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    }

public:
    void initTestCase();
    void cleanupTestCase();

    // ---- Inverse: DipoleFitSettings ----
    void dipoleFitSettings_defaultCtor();
    void dipoleFitSettings_cliParsing();

    // ---- Inverse: RAPMUSIC ----
    void rapMusic_defaultCtorAndBasics();
    void rapMusic_mathHelpers();

    // ---- Inverse: MUSICDipole ----
    void dipole_fullExercise();

    // ---- RT Processing: ConnectivityStream ----
    void rtConnectivity_slidesOverTheNewestTrials();

    // ---- RT Processing: HeadPositionStream ----
    void rtHpi_fitsTheNewestWindowFromTheLastPose();

    // ---- RT Processing: SourceEstimateStream ----
    void rtInvOp_matchesTheBatchInverse();

    // ---- RT Processing: EvokedStream ----
    void rtAveraging_averagesTheNewestEpochs();

    // ---- RT Processing: NoisePSDStream ----
    void rtNoise_hanningWindow();
    void rtNoise_lifecycle();

    // ---- RT Processing: filter_file ----
    void rtprocessing_filterFile();

    // ---- HPI Fit (from boost) ----
    void hpiFit_constructWithSensorSet();
    void hpiFit_storeHeadPosition();
    void hpiFit_fitWithSyntheticData();
    void hpiFitData_defaultConstruction();

    // ---- HPIModelParameters (from boost) ----
    void hpiModelParams_construction();
    void hpiModelParams_copyAndCompare();

    // ---- HPISignalModel (from boost) ----
    void signalModel_construction();

    // ---- FilterKernel (from boost) ----
    void filterKernel_design_lpf();
    void filterKernel_design_hpf();
    void filterKernel_design_bpf();

    // ---- Filter apply (from boost) ----
    void filter_applyToRawData();
    void filter_applyWithChannelSelection();

    // ---- NoisePSDStream extras (from coverage_push) ----

    // ---- OverlapAddFilter (from coverage_push) ----
    void filterOverlapAdd_calculate();
    void filterData_paramOverload();
};

//=============================================================================================================

void TestInvRtLibrary::initTestCase()
{
    std::string base = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
    if (std::filesystem::exists(mne::path_from_utf8(base + "/MEG/sample/sample_audvis_trunc_raw.fif")))
        m_sDataPath = base;
}

void TestInvRtLibrary::cleanupTestCase()
{
}

//=============================================================================================================
// Inverse: DipoleFitSettings
//=============================================================================================================

void TestInvRtLibrary::dipoleFitSettings_defaultCtor()
{
    DipoleFitSettings settings;
    MNE_VERIFY(settings.measname.empty());
    MNE_VERIFY(!settings.include_meg);
    MNE_VERIFY(!settings.include_eeg);
    MNE_VERIFY(!settings.accurate);
    MNE_VERIFY(settings.filter.filter_on);
    settings.checkIntegrity();
}

void TestInvRtLibrary::dipoleFitSettings_cliParsing()
{
    // Full comprehensive parsing
    {
        const char* args[] = {"dipole_fit",
                              "--meg", "--eeg", "--accurate",
                              "--meas", "test_meas.fif",
                              "--dip", "test_output.dip",
                              "--set", "2",
                              "--noise", "noise.fif",
                              "--bem", "bem.fif",
                              "--mri", "mri.fif",
                              "--tmin", "0.050",
                              "--tmax", "0.150",
                              "--tstep", "0.005",
                              "--bmin", "0.000",
                              "--bmax", "0.050",
                              "--integ", "0.005",
                              "--guess", "guess.fif",
                              "--guessrad", "80.0",
                              "--exclude", "20.0",
                              "--mindist", "10.0",
                              "--grid", "10.0",
                              "--gradnoise", "5.0",
                              "--magnoise", "20.0",
                              "--eegnoise", "0.2",
                              "--diagnoise",
                              "--reg", "0.1",
                              "--gradreg", "0.15",
                              "--magreg", "0.12",
                              "--eegreg", "0.08",
                              "--proj", "proj.fif",
                              "--noproj",
                              "--eegrad", "90.0",
                              "--eegmodel", "Default",
                              "--eegscalp",
                              "--magdip",
                              "--bdip", "bdip_output.bdip",
                              "--tol", "0.05",
                              "--filtersize", "2048",
                              "--highpass", "1.0",
                              "--lowpass", "30.0",
                              "--lowpassw", "3.0",
                              "--filteroff",
                              "--verbose"};
        int argc = sizeof(args) / sizeof(args[0]);
        char** argv = const_cast<char**>(args);
        DipoleFitSettings settings(&argc, argv);
        MNE_VERIFY(settings.include_meg);
        MNE_VERIFY(settings.include_eeg);
        MNE_VERIFY(settings.accurate);
        MNE_COMPARE(settings.measname, std::string("test_meas.fif"));
    }

    // Fewer args (bad channels, raw mode)
    {
        const char* args[] = {"dipole_fit", "--meg",
                              "--meas", "raw.fif", "--dip", "out.dip",
                              "--bad", "bad.txt",
                              "--guesssurf", "inner_skull.fif"};
        int argc = sizeof(args) / sizeof(args[0]);
        char** argv = const_cast<char**>(args);
        DipoleFitSettings settings(&argc, argv);
        MNE_VERIFY(settings.include_meg);
    }
}

//=============================================================================================================
// Inverse: RAPMUSIC
//=============================================================================================================

void TestInvRtLibrary::rapMusic_defaultCtorAndBasics()
{
    RAPMUSIC rap;
    const char* name = rap.getName();
    MNE_VERIFY(std::string(name).contains("RAP"));

    rap.setStcAttr(100, 0.5f);
    const SourceSpaces& src = rap.getSourceSpace();
    static_cast<void>(src);
}

void TestInvRtLibrary::rapMusic_mathHelpers()
{
    if (!hasData())
        MNE_SKIP("No test data");
    if (!std::filesystem::exists(mne::path_from_utf8(fwdPath())))
        MNE_SKIP("Forward file not found");

    Forward fwd(fwdPath());
    if (fwd.empty())
        MNE_SKIP("Could not read forward");

    RAPMUSIC rap;
    bool initOk = rap.init(fwd, false, 2, 0.5);
    MNE_VERIFY(initOk);
    MNE_VERIFY(std::string(rap.getName()).contains("RAP"));
}

//=============================================================================================================
// Inverse: MUSICDipole
//=============================================================================================================

void TestInvRtLibrary::dipole_fullExercise()
{
    // Default constructor
    MUSICDipole<double> dip;
    MNE_COMPARE(dip.x(), 0.0);
    MNE_COMPARE(dip.y(), 0.0);
    MNE_COMPARE(dip.z(), 0.0);
    MNE_COMPARE(dip.phi_x(), 0.0);
    MNE_COMPARE(dip.phi_y(), 0.0);
    MNE_COMPARE(dip.phi_z(), 0.0);

    dip.x() = 1.0;
    dip.y() = 2.0;
    dip.z() = 3.0;
    dip.phi_x() = 0.5;
    dip.phi_y() = 0.6;
    dip.phi_z() = 0.7;
    MNE_COMPARE(dip.x(), 1.0);
    MNE_COMPARE(dip.y(), 2.0);
    MNE_COMPARE(dip.z(), 3.0);
    MNE_COMPARE(dip.phi_x(), 0.5);

    MUSICDipolePair<double> pair;
    pair.m_iIdx1 = 0;
    pair.m_iIdx2 = 5;
    pair.m_vCorrelation = 0.95;

    MUSICDipole<float> dipF;
    dipF.x() = 1.0f;
    MNE_COMPARE(dipF.x(), 1.0f);

    MUSICDipole<int> dipI;
    dipI.x() = 42;
    MNE_COMPARE(dipI.x(), 42);
}

//=============================================================================================================
// RT Processing: ConnectivityStream
//=============================================================================================================

void TestInvRtLibrary::rtConnectivity_slidesOverTheNewestTrials()
{
    // Two channels share a 10 Hz rhythm with a random phase per trial, a third is noise
    std::seed_seq seed{5};
    std::mt19937 rng(seed);
    std::normal_distribution<double> noise(0.0, 0.3);
    std::uniform_real_distribution<double> phase(0.0, 2.0 * std::numbers::pi);
    std::vector<MatrixXd> trials;
    for (int t = 0; t < 12; ++t) {
        const double phi = phase(rng);
        MatrixXd trial(3, 128);
        for (int k = 0; k < trial.cols(); ++k) {
            const double w = 2.0 * std::numbers::pi * 10.0 * k / 128.0;
            trial(0, k) = std::sin(w + phi) + noise(rng);
            trial(1, k) = std::sin(w + phi - 0.7) + noise(rng);
            trial(2, k) = noise(rng);
        }
        trials.push_back(trial);
    }
    const std::vector<std::string> methods = {"COH", "IMAGCOH", "PLI", "WPLI", "USPLI", "DSWPLI", "PLV", "COR"};
    ConnectivityData settings;
    settings.setSamplingFrequency(128);
    settings.setFFTSize(128);
    settings.setWindowType("hanning");
    settings.set_frequency_bins(8, 5);
    settings.setNodePositions(PositionSet(MatrixX3f::Zero(3, 3), FIFFV_COORD_HEAD));
    settings.setConnectivityMethods(methods);

    // Each update gives what compute_connectivity gives for the five newest trials
    const int window = 5;
    ConnectivityStream rtConnectivity(settings, window);
    for (std::size_t t = 0; t < trials.size(); ++t) {
        const std::vector<ConnectivityNetwork> streamed = rtConnectivity.update(trials[t]);
        ConnectivityData batch = settings;
        const std::size_t first = t + 1 > window ? t + 1 - window : 0;
        batch.append(std::span(trials).subspan(first, t + 1 - first));
        const std::vector<ConnectivityNetwork> expected = compute_connectivity(batch);
        MNE_COMPARE(streamed.size(), methods.size());
        MNE_COMPARE(rtConnectivity.settings().size(), static_cast<int>(t + 1 - first));
        for (std::size_t m = 0; m < methods.size(); ++m) {
            // The unbiased estimators are undefined, NaN, for a single trial
            const MatrixXd a = streamed[m].connectivity_matrix();
            const MatrixXd b = expected[m].connectivity_matrix();
            MNE_COMPARE(streamed[m].method(), expected[m].method());
            MNE_VERIFY((a.array().isNaN() == b.array().isNaN()).all());
            const double error = (a - b).array().isNaN().select(0.0, (a - b).cwiseAbs()).maxCoeff();
            MNE_VERIFY2(error < 1e-9, std::format("{} after trial {}: {}", streamed[m].method(), t, error));
        }
    }

    // A longer trial starts the window over
    MatrixXd longer = MatrixXd::Random(3, 256);
    MNE_COMPARE(rtConnectivity.update(longer).size(), methods.size());
    MNE_COMPARE(rtConnectivity.settings().size(), 1);
    rtConnectivity.reset();
    MNE_VERIFY(rtConnectivity.networks().empty());
}

//=============================================================================================================
// RT Processing: HeadPositionStream
//=============================================================================================================

void TestInvRtLibrary::rtHpi_fitsTheNewestWindowFromTheLastPose()
{
    if (!hasData())
        MNE_SKIP("Sample test data not found");
    Raw raw = read_raw_fif((m_sDataPath + "/MEG/sample/test_hpiFit_raw.fif")).value();
    MatrixXd data;
    MatrixXd times;
    MNE_VERIFY(raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + 1999));
    auto info = std::make_shared<Info>(raw.info);
    const std::vector<int> freqs = {166, 154, 161, 158};
    const HPIModelParameters model(freqs, info->sfreq, info->linefreq, false);

    // The batch fit of each window, started from the last accepted fit
    const auto reference = [&](Index end, HPIFit start) {
        HPIDataUpdater updater(info);
        updater.prepareDataAndProjectors(data.middleCols(end - 400, 400), MatrixXd::Identity(info->nchan, info->nchan));
        start.checkForUpdate(updater.getSensors());
        start.fit(updater.getProjectedData(), updater.getProjectors(), model, updater.getHpiDigitizer(), false);
        return start;
    };
    HPIFit initial;
    initial.devHeadTrans = info->dev_head_t;
    initial.devHeadTrans.from = FIFFV_COORD_DEVICE;
    initial.devHeadTrans.to = FIFFV_COORD_HEAD;
    initial.errorDistances.assign(freqs.size(), 0.0);

    for (const double maxError : {0.01, 0.0}) {
        // 100-sample blocks; a 400-sample window fitted every 200 samples
        HeadPositionStream rtHpi(info, {.coil_frequencies = freqs, .window = 400, .hop = 200, .max_error = maxError});
        HPIFit last = initial;
        int fits = 0;
        for (Index start = 0; start < data.cols(); start += 100) {
            const std::optional<HPIFit> fit = rtHpi.update(data.middleCols(start, 100));
            const Index end = start + 100;
            MNE_COMPARE(fit.has_value(), end >= 400 && end % 200 == 0);
            if (!fit) {
                continue;
            }
            ++fits;
            const HPIFit expected = reference(end, last);
            MNE_VERIFY(fit->devHeadTrans.trans.isApprox(expected.devHeadTrans.trans, 1e-5f));
            MNE_VERIFY(fit->GoF.isApprox(expected.GoF, 1e-6));
            MNE_COMPARE(rtHpi.accepted(*fit), maxError > 0.0);
            if (rtHpi.accepted(*fit)) {
                last = *fit;
            }
            // A rejected fit leaves the head where it was
            MNE_VERIFY(rtHpi.head_transform().trans.isApprox(last.devHeadTrans.trans));
        }
        MNE_COMPARE(fits, 9);
        MNE_VERIFY(last.GoF.size() == 0 || last.GoF.minCoeff() > 0.98);
    }

    // A block longer than the window fits its newest samples; fewer than three coils fit nothing
    HeadPositionStream longBlock(info, {.coil_frequencies = freqs, .window = 400, .hop = 200});
    const std::optional<HPIFit> fit = longBlock.update(data.leftCols(1000));
    MNE_VERIFY(fit && fit->devHeadTrans.trans.isApprox(reference(1000, initial).devHeadTrans.trans, 1e-5f));
    HeadPositionStream twoCoils(info, {.coil_frequencies = {166, 154}, .window = 400, .hop = 200});
    MNE_VERIFY(!twoCoils.update(data.leftCols(400)));
    MNE_VERIFY(!twoCoils.update(data.topRows(3)));

    // On request the coil frequencies are assigned to the digitized coils (the permutation whose coils lie closest to
    // the digitized ones, within 10 mm): the order of the recording's coils, the one the fits above use, is kept
    HeadPositionStream confirmed(info, {.coil_frequencies = freqs, .window = 400, .hop = 200});
    confirmed.order_coil_frequencies();
    MNE_VERIFY(confirmed.update(data.leftCols(400)).has_value());
    MNE_VERIFY(confirmed.coil_frequencies() == freqs);
    // Changes while it runs: the same measurement info and the identity projector fit as before; no fit is accepted
    // above an error of 0; frequencies set again are used as given
    HeadPositionStream live(info, {.coil_frequencies = freqs, .window = 400, .hop = 200, .max_error = 0.01});
    live.set_info(info);
    live.set_projectors(MatrixXd::Identity(info->nchan, info->nchan));
    const std::optional<HPIFit> before = live.update(data.leftCols(400));
    MNE_VERIFY(before && live.accepted(*before));
    MNE_VERIFY(before->devHeadTrans.trans.isApprox(reference(400, initial).devHeadTrans.trans, 1e-5f));
    live.set_max_error(0.0);
    MNE_VERIFY(!live.accepted(*before));
    live.set_coil_frequencies({166, 154, 161});
    MNE_VERIFY(live.coil_frequencies() == std::vector<int>({166, 154, 161}));
}

//=============================================================================================================
// RT Processing: SourceEstimateStream
//=============================================================================================================

void TestInvRtLibrary::rtInvOp_matchesTheBatchInverse()
{
    if (!hasData())
        MNE_SKIP("Sample test data not found");

    Raw raw = read_raw_fif(rawPath()).value();
    MatrixXd data;
    MatrixXd times;
    MNE_VERIFY(raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + 2999));
    const Forward fwd = Forward(fwdPath()).pick_types(true, false);
    const float lambda2 = 1.0f / 9.0f;
    struct Case
    {
        InverseMethod method;
        const char* name;
        int nave;
        bool pickNormal;
    };
    const Case cases[] = {{InverseMethod::MNE, "MNE", 1, true}, {InverseMethod::dSPM, "dSPM", 1, true}, {InverseMethod::sLORETA, "sLORETA", 1, true}, {InverseMethod::dSPM, "dSPM", 4, true}, {InverseMethod::dSPM, "dSPM", 4, false}};
    // A node keeps a side thread, so it is not moved: a deque constructs its elements in place
    std::deque<SourceEstimateStream> streaming;
    for (const Case& c : cases) {
        streaming.emplace_back(raw.info, fwd, SourceEstimateStream::Settings{.method = c.method, .lambda2 = lambda2, .pick_normal = c.pickNormal});
        MNE_VERIFY(!streaming.back().ready());
    }
    // Before an operator, nothing to inspect
    MNE_COMPARE(streaming.front().noise_covariance().data.size(), Index{0});
    MNE_COMPARE(streaming.front().gain().size(), Index{0});
    MNE_COMPARE(streaming.front().source_covariance().size(), Index{0});

    // The stored covariance, then one estimated from the data: the operator follows each
    CovarianceStream estimate(raw.info);
    estimate.update(data);
    // The covariance needs all samples; the comparison holds on any block
    const MatrixXd block = data.leftCols(300);
    const Covariance covariances[] = {read_cov((m_sDataPath + "/MEG/sample/sample_audvis-cov.fif")).value(), estimate.covariance().value()};
    for (const Covariance& cov : covariances) {
        const InverseOperator inverse(raw.info, fwd, cov, 0.2f, 0.8f);
        for (std::size_t i = 0; i < std::size(cases); ++i) {
            MNE_VERIFY(streaming[i].update(cov));
            MNE_VERIFY(streaming[i].ready());

            MinimumNorm batch(inverse, lambda2, cases[i].name);
            batch.doInverseSetup(cases[i].nave, cases[i].pickNormal);
            const StringList& names = batch.getPreparedInverseOperator().noise_cov.names;
            if (i == 0) {
                // The parts of the operator: the noise covariance of its channels, decomposed as MNE-Python's; the
                // source covariance of make_inverse_operator() (depth and orientation priors, scaled); and the gain,
                // which with them whitens to a trace of the rank (MNE-Python's scaling of the source covariance)
                const Covariance& noise = streaming[i].noise_covariance();
                MNE_VERIFY(noise.names == names);
                const double eigError = (noise.eig - inverse.noise_cov.eig).cwiseAbs().maxCoeff() / inverse.noise_cov.eig.cwiseAbs().maxCoeff();
                MNE_VERIFY2(eigError < 1e-9, std::format("noise covariance eigenvalues differ by {}", eigError));
                const VectorXd sourceCov = streaming[i].source_covariance();
                const VectorXd expectedSourceCov = inverse.source_cov.data.reshaped();
                MNE_COMPARE(sourceCov.size(), expectedSourceCov.size());
                const double sourceError = (sourceCov - expectedSourceCov).cwiseAbs().maxCoeff() / expectedSourceCov.cwiseAbs().maxCoeff();
                MNE_VERIFY2(sourceError < 1e-6, std::format("source covariance differs by {} of the batch operator's", sourceError));
                const MatrixXd& gain = streaming[i].gain();
                MNE_COMPARE(gain.rows(), static_cast<Index>(names.size()));
                MNE_COMPARE(gain.cols(), sourceCov.size());
                VectorXd scale = VectorXd::Zero(noise.eig.size());
                Index rank = 0;
                for (Index k = 0; k < scale.size(); ++k) {
                    if (noise.eig(k) > 0.0) {
                        scale(k) = 1.0 / std::sqrt(noise.eig(k));
                        ++rank;
                    }
                }
                const MatrixXd whitened = scale.asDiagonal() * noise.eigvec * gain * sourceCov.cwiseSqrt().asDiagonal();
                MNE_VERIFY2(std::abs(whitened.squaredNorm() / static_cast<double>(rank) - 1.0) < 1e-9, std::format("whitened trace {} for rank {}", whitened.squaredNorm(), rank));
            }
            MatrixXd picked(std::ssize(names), block.cols());
            for (Index row = 0; row < picked.rows(); ++row) {
                picked.row(row) = block.row(channel_index(raw.info.ch_names, names[static_cast<std::size_t>(row)]));
            }
            const MatrixXd expected = batch.calculateInverse(picked, 0.0f, 1.0f / raw.info.sfreq, cases[i].pickNormal).data;

            const MatrixXd result = streaming[i].apply(block, cases[i].nave);
            MNE_COMPARE(result.rows(), expected.rows());
            MNE_COMPARE(result.cols(), expected.cols());
            const double error = (result - expected).cwiseAbs().maxCoeff() / expected.cwiseAbs().maxCoeff();
            MNE_VERIFY2(error < 1e-6, std::format("{}, nave {}: relative error {}", cases[i].name, cases[i].nave, error));
        }
    }
}

//=============================================================================================================
// RT Processing: EvokedStream
//=============================================================================================================

void TestInvRtLibrary::rtAveraging_averagesTheNewestEpochs()
{
    std::shared_ptr<Info> pInfo(new Info());
    pInfo->sfreq = 1000.0;
    ChannelInfo chData;
    chData.ch_name = "MEG 0111";
    chData.kind = FIFFV_MEG_CH;
    chData.unit = FIFF_UNIT_T;
    chData.range = 1.0;
    chData.cal = 1.0;
    ChannelInfo chTrig;
    chTrig.ch_name = "STI 014";
    chTrig.kind = FIFFV_STIM_CH;
    chTrig.range = 1.0;
    chTrig.cal = 1.0;
    pInfo->chs.push_back(chData);
    pInfo->chs.push_back(chTrig);
    pInfo->nchan = 2;
    pInfo->ch_names.push_back("MEG 0111");
    pInfo->ch_names.push_back("STI 014");
    EvokedStream averaging(pInfo, {.pre_stim = 50, .post_stim = 100, .trigger_channel = 1, .averages = 2});
    int updates = 0;
    for (int block = 0; block < 5; ++block) {
        MatrixXd data = MatrixXd::Zero(2, 200);
        for (int j = 0; j < 200; ++j)
            data(0, j) = std::sin(2.0 * std::numbers::pi * 10.0 * j / 1000.0);
        if (block % 2 == 0)
            data(1, 100) = 5.0;
        updates += static_cast<int>(averaging.update(data).size());
    }
    // Three epochs, two averaged: the epoch of the stationary sine is samples 50..199 of any block
    MNE_COMPARE(updates, 3);
    const Evoked& evoked = averaging.evoked().evoked.front();
    MNE_COMPARE(evoked.comment, "5");
    MNE_COMPARE(evoked.nave, 2);
    for (int k = 0; k < 150; ++k)
        MNE_VERIFY(std::fabs(evoked.data(0, k) - std::sin(2.0 * std::numbers::pi * 10.0 * (50 + k) / 1000.0)) < 1e-12);
}

//=============================================================================================================
// RT Processing: NoisePSDStream
//=============================================================================================================

void TestInvRtLibrary::rtNoise_hanningWindow()
{
    // A unit tone at an exact bin: PSD density times bin width (fs / nfft) recovers its power 1/2 within the Hann leakage
    NoisePSDStream noise(256, 1000.0, 4);
    std::optional<MatrixXd> psdDb;
    for (int b = 0; b < 4; ++b) {
        MatrixXd block(5, 256);
        for (int t = 0; t < 256; ++t) {
            block.col(t).setConstant(std::sin(2.0 * std::numbers::pi * 125.0 * (256 * b + t) / 1000.0));
        }
        MNE_VERIFY(!psdDb);
        psdDb = noise.estimate_spectrum(block);
    }
    MNE_VERIFY(psdDb);
    MNE_COMPARE(psdDb->rows(), static_cast<Index>(5));
    MNE_COMPARE(psdDb->cols(), static_cast<Index>(129));
    VectorXd power = psdDb->row(0).unaryExpr([](double db) { return std::pow(10.0, db / 10.0); }).transpose();
    const double tonePower = power.segment(30, 5).sum() * 1000.0 / 256.0;
    MNE_VERIFY2(std::abs(tonePower - 0.5) < 0.02, std::format("tone power {}, expected 0.5", tonePower));
}

//=============================================================================================================

void TestInvRtLibrary::rtNoise_lifecycle()
{
    // Blocks of any length: the spectrum of three blocks is the spectrum of their concatenation
    MatrixXd data(3, 600);
    for (int t = 0; t < data.cols(); ++t) {
        data.col(t) << std::sin(0.3 * t), std::cos(0.05 * t * t / 600.0), 0.01 * t;
    }
    NoisePSDStream whole(128, 600.0, 1);
    const MatrixXd expected = whole.estimate_spectrum(data).value();
    NoisePSDStream blocks(128, 600.0, 3);
    MNE_VERIFY(!blocks.estimate_spectrum(data.leftCols(50)));
    MNE_VERIFY(!blocks.estimate_spectrum(data.middleCols(50, 300)));
    const std::optional<MatrixXd> result = blocks.estimate_spectrum(data.rightCols(250));
    MNE_VERIFY(result);
    MNE_VERIFY((*result - expected).cwiseAbs().maxCoeff() < 1e-9);

    // After a spectrum the next one starts from nothing; a block with other channels starts over
    MNE_VERIFY(!blocks.estimate_spectrum(data.leftCols(200)));
    MNE_VERIFY(!blocks.estimate_spectrum(data.topRows(2)));
    MNE_VERIFY(!blocks.estimate_spectrum(data.topRows(2)));
    MNE_COMPARE(blocks.estimate_spectrum(data.topRows(2)).value().rows(), static_cast<Index>(2));
}

//=============================================================================================================
// RT Processing: filter_file
//=============================================================================================================

void TestInvRtLibrary::rtprocessing_filterFile()
{
    if (!hasData())
        MNE_SKIP("No test data");
    auto pRaw = std::make_shared<Raw>(read_raw_fif(rawPath()).value());

    const mne::TemporaryDirectory tmpDir("test_inv_rt_library");
    MNE_VERIFY(tmpDir.is_valid());
    const std::filesystem::path tmpFile = tmpDir.file_path("filtered");

    bool ok = mne::filter_file(tmpFile, pRaw, 2, 10.0, 5.0, 2.0,
                               pRaw->info.sfreq, 512);
    MNE_VERIFY(ok);
    MNE_VERIFY(std::filesystem::file_size(tmpFile) > 0);
}

//=============================================================================================================
// HPI Fit (from boost)
//=============================================================================================================

void TestInvRtLibrary::hpiFit_constructWithSensorSet()
{
    if (!hasData())
        MNE_SKIP("No test data");
    Raw raw = read_raw_fif(rawPath()).value();
    HPISensorSetCreator creator;
    // Only MEG channels have coils: a list with EEG/stim channels gives no sensor set
    MNE_COMPARE(creator.updateSensorSet(raw.info.chs, CoilAccuracy::medium).ncoils(), 0);
    RowVectorXi megPicks = raw.info.pick_types(true, false, false);
    std::vector<ChannelInfo> megChs;
    megChs.reserve(static_cast<std::size_t>(megPicks.size()));
    for (int i = 0; i < megPicks.size(); ++i)
        megChs.push_back(raw.info.chs[megPicks(i)]);
    const HPISensorSet sensorSet = creator.updateSensorSet(megChs, CoilAccuracy::medium);
    MNE_COMPARE(sensorSet.ncoils(), static_cast<int>(megPicks.size()));
    MNE_VERIFY(sensorSet.np() > 0);
}

void TestInvRtLibrary::hpiFit_storeHeadPosition()
{
    MatrixXf matTransDevHead = MatrixXf::Identity(4, 4);
    matTransDevHead(0, 3) = 0.01f;
    matTransDevHead(1, 3) = -0.005f;
    MatrixXd matPosition = MatrixXd::Zero(1, 10);
    VectorXd vecGoF(4);
    vecGoF << 0.99, 0.98, 0.97, 0.96;
    std::vector<double> vecError = {0.001, 0.002, 0.001, 0.003};
    HPIFit::storeHeadPosition(0.5f, matTransDevHead, matPosition, vecGoF, vecError);
    // storeHeadPosition appends a new row; check the last row has data
    int lastRow = matPosition.rows() - 1;
    MNE_VERIFY(lastRow >= 0);
    MNE_VERIFY(matPosition(lastRow, 0) != 0.0 || matPosition(lastRow, 4) != 0.0);
}

void TestInvRtLibrary::hpiFit_fitWithSyntheticData()
{
    if (!hasData())
        MNE_SKIP("No test data");
    Raw raw = read_raw_fif(rawPath()).value();
    RowVectorXi megPicks = raw.info.pick_types(true, false, false);
    std::vector<ChannelInfo> megChs;
    megChs.reserve(static_cast<std::size_t>(megPicks.size()));
    for (int i = 0; i < megPicks.size(); ++i)
        megChs.push_back(raw.info.chs[megPicks(i)]);
    HPISensorSetCreator creator;
    HPISensorSet sensorSet = creator.updateSensorSet(megChs, CoilAccuracy::medium);
    HPIFit hpiFit(sensorSet);
    std::vector<int> hpiFreqs = {154, 158, 162, 166};
    HPIModelParameters modelParams(hpiFreqs, static_cast<int>(raw.info.sfreq), 60, false);
    const int nMeg = megPicks.size();
    MNE_COMPARE(nMeg, sensorSet.ncoils());
    const int nSamples = static_cast<int>(raw.info.sfreq);

    // Four coils at known head positions; the device -> head transform is a 10 degree
    // rotation about z plus a 5 mm shift. Coil k oscillates at hpiFreqs[perm[k]].
    MatrixXd matCoilsHead(4, 3);
    matCoilsHead << 0.07, 0.0, 0.05, -0.07, 0.0, 0.05, 0.0, 0.08, 0.04, 0.0, -0.06, 0.07;
    const double angle = 10.0 * std::numbers::pi / 180.0;
    Matrix4f devHead = Matrix4f::Identity();
    devHead.topLeftCorner<3, 3>() << std::cos(angle), -std::sin(angle), 0, std::sin(angle), std::cos(angle), 0, 0, 0, 1;
    devHead.topRightCorner<3, 1>() << 0.003f, -0.002f, 0.004f;
    const mne::Transform trueDevHead(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, devHead);
    const MatrixXd matCoilsDev = trueDevHead.apply_inverse_trans(matCoilsHead.cast<float>()).cast<double>();
    const std::vector<int> perm{2, 0, 3, 1};

    // Field of a magnetic dipole in vacuum, averaged over each sensor's integration points.
    auto field = [&](const Vector3d& pos, const Vector3d& moment) {
        VectorXd b(nMeg);
        const int np = sensorSet.np();
        for (int ch = 0; ch < nMeg; ++ch) {
            const MatrixXd rmag = sensorSet.rmag(ch);
            const MatrixXd cosmag = sensorSet.cosmag(ch);
            const RowVectorXd w = sensorSet.w(ch);
            double sum = 0.0;
            for (int p = 0; p < np; ++p) {
                const Vector3d r = rmag.row(p).transpose() - pos;
                const double rn = r.norm();
                const Vector3d bp = 1e-7 * (3.0 * r * r.dot(moment) - moment * rn * rn) / std::pow(rn, 5);
                sum += w(p) * bp.dot(cosmag.row(p).transpose());
            }
            b(ch) = sum;
        }
        return b;
    };
    const RowVectorXd t = RowVectorXd::LinSpaced(nSamples, 0.0, (nSamples - 1) / static_cast<double>(modelParams.iSampleFreq()));
    MatrixXd matData = MatrixXd::Zero(nMeg, nSamples);
    const Vector3d moments[4] = {{0.0, 0.0, 1.0}, {0.3, 0.0, 0.95}, {0.0, -0.4, 0.9}, {0.2, 0.2, 0.95}};
    for (int k = 0; k < 4; ++k) {
        const double f = hpiFreqs[perm[k]];
        // Coil 1 carries cosine, the others sine, so both amplitude branches are used.
        const RowVectorXd phase = 2.0 * std::numbers::pi * f * t;
        const RowVectorXd wave = k == 1 ? RowVectorXd(phase.array().cos()) : RowVectorXd(phase.array().sin());
        matData += field(matCoilsDev.row(k).transpose(), 1e-8 * moments[k]) * wave;
    }
    const MatrixXd matProjectors = MatrixXd::Identity(nMeg, nMeg);

    // Digitised coils listed in frequency order: data channel j is the coil at head position perm^-1(j).
    MatrixXd matDigitized(4, 3);
    for (int k = 0; k < 4; ++k)
        matDigitized.row(perm[k]) = matCoilsHead.row(k);

    hpiFit.fit(matData, matProjectors, modelParams, matDigitized, true);
    const HPIFit& result = hpiFit;
    MNE_COMPARE(result.hpiFreqs, hpiFreqs);
    MNE_COMPARE(result.GoF.size(), 4);
    for (int k = 0; k < 4; ++k) {
        MNE_VERIFY2(result.GoF(k) > 1.0 - 1e-6, std::format("GoF {}", result.GoF(k)));
        MNE_VERIFY2(result.errorDistances[k] < 1e-4, std::format("coil {} error {} m", k, result.errorDistances[k]));
    }
    MNE_VERIFY((result.devHeadTrans.trans - devHead).cwiseAbs().maxCoeff() < 1e-4f);

    // Warm start: a good previous transform seeds the fit from the digitised coils.
    hpiFit.fit(matData, matProjectors, modelParams, matDigitized, false);
    MNE_VERIFY((result.devHeadTrans.trans - devHead).cwiseAbs().maxCoeff() < 1e-4f);

    // Each guard leaves the result untouched.
    HPIFit untouched = hpiFit;
    untouched.GoF.resize(0);
    untouched.fit(matData, MatrixXd::Identity(3, 3), modelParams, matDigitized);
    untouched.fit(matData, matProjectors, modelParams, matDigitized.topRows(3));
    untouched.fit(MatrixXd(), MatrixXd(), modelParams, matDigitized);
    untouched.fit(matData.topRows(10), MatrixXd::Identity(10, 10), modelParams, matDigitized);
    MNE_VERIFY(untouched.GoF.size() == 0);
}

void TestInvRtLibrary::hpiFitData_defaultConstruction()
{
    // HPIFit's documented defaults: 500 iterations, abort at an error of 1e-9
    HPIDipoleFitter data;
    MNE_COMPARE(data.m_iMaxIterations, 500);
    MNE_VERIFY(mne::test::fuzzy_compare(data.m_fAbortError, 1e-9f));
    MNE_COMPARE(data.m_errorInfo.numIterations, 0);
}

//=============================================================================================================
// HPIModelParameters (from boost)
//=============================================================================================================

void TestInvRtLibrary::hpiModelParams_construction()
{
    std::vector<int> freqs = {154, 158, 162, 166};
    HPIModelParameters params(freqs, 1000, 60, false);
    MNE_COMPARE(params.vecHpiFreqs(), freqs);
    MNE_COMPARE(params.iSampleFreq(), 1000);
    MNE_COMPARE(params.iLineFreq(), 60);
    MNE_COMPARE(params.iNHpiCoils(), 4);
    MNE_COMPARE(params.bBasic(), false);
}

void TestInvRtLibrary::hpiModelParams_copyAndCompare()
{
    std::vector<int> freqs = {154, 158, 162, 166};
    HPIModelParameters params1(freqs, 1000, 60, false);
    HPIModelParameters params2(params1);
    MNE_VERIFY(params1 == params2);
    MNE_VERIFY(!(params1 != params2));
    HPIModelParameters params3(freqs, 2000, 50, true);
    MNE_VERIFY(params1 != params3);
}

//=============================================================================================================
// HPISignalModel (from boost)
//=============================================================================================================

void TestInvRtLibrary::signalModel_construction()
{
    std::vector<int> freqs = {154, 158, 162, 166};
    HPIModelParameters params(freqs, 1000, 60, false);
    HPISignalModel model;
    int nSamples = 200;
    MatrixXd matData = MatrixXd::Random(1, nSamples);
    MatrixXd matFitted = model.fitData(params, matData);
    MNE_VERIFY(matFitted.rows() > 0 && matFitted.cols() > 0);
}

//=============================================================================================================
// FilterKernel (from boost)
//=============================================================================================================

void TestInvRtLibrary::filterKernel_design_lpf()
{
    FilterKernel kernel("lpf_test", 0, 256, 40.0, 0.0, 0.0, 1000.0, 0);
    MNE_VERIFY(kernel.coefficients().size() > 0);
}

void TestInvRtLibrary::filterKernel_design_hpf()
{
    FilterKernel kernel("hpf_test", 1, 256, 0.0, 1.0, 0.0, 1000.0, 0);
    MNE_VERIFY(kernel.coefficients().size() > 0);
}

void TestInvRtLibrary::filterKernel_design_bpf()
{
    FilterKernel kernel("bpf_test", 2, 256, 40.0, 1.0, 0.0, 1000.0, 0);
    MNE_VERIFY(kernel.coefficients().size() > 0);
}

//=============================================================================================================
// Filter apply (from boost)
//=============================================================================================================

void TestInvRtLibrary::filter_applyToRawData()
{
    if (!hasData())
        MNE_SKIP("No test data");
    Raw raw = read_raw_fif(rawPath()).value();
    MatrixXd data, times;
    raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + 4000);
    FilterKernel kernel("test_lp", 0, 256, 40.0, 0.0, 0.0, raw.info.sfreq, 0);
    MatrixXd subData = data.block(0, 0, std::min(5, static_cast<int>(data.rows())), data.cols());
    MatrixXd filtered = mne::filter_data(subData, kernel);
    MNE_VERIFY(filtered.rows() > 0);
    MNE_VERIFY(filtered.cols() > 0);
}

void TestInvRtLibrary::filter_applyWithChannelSelection()
{
    if (!hasData())
        MNE_SKIP("No test data");
    Raw raw = read_raw_fif(rawPath()).value();
    MatrixXd data, times;
    raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + 2000);
    FilterKernel kernel("test_hp", 1, 128, 0.0, 1.0, 0.0, raw.info.sfreq, 0);
    MatrixXd subData = data.block(0, 0, std::min(3, static_cast<int>(data.rows())), data.cols());
    MatrixXd filtered = mne::filter_data(subData, kernel);
    MNE_VERIFY(filtered.rows() > 0);
}

//=============================================================================================================
// NoisePSDStream extras (from coverage_push)
//=============================================================================================================

//=============================================================================================================
// OverlapAddFilter (from coverage_push)
//=============================================================================================================

void TestInvRtLibrary::filterOverlapAdd_calculate()
{
    MatrixXd data = MatrixXd::Random(2, 2048);
    RowVectorXi picks(2);
    picks << 0, 1;
    mne::OverlapAddFilter filterOA;
    MatrixXd result = filterOA.calculate(data, 0, 40.0, 0.0, 5.0, 1000.0, 128, 0,
                                         picks, true, false, false);
    MNE_VERIFY(result.rows() == data.rows());
    MNE_VERIFY(result.cols() > 0);
    filterOA.reset();
}

void TestInvRtLibrary::filterData_paramOverload()
{
    MatrixXd data = MatrixXd::Random(3, 1024);
    RowVectorXi picks(3);
    picks << 0, 1, 2;
    MatrixXd result = mne::filter_data(data, 0, 40.0, 0.0, 5.0, 1000.0, 128, 0,
                                       picks, false, false);
    MNE_VERIFY(result.rows() == data.rows());
    MNE_VERIFY(result.cols() > 0);
}

//=============================================================================================================

MNE_TEST_MAIN(TestInvRtLibrary, MNE_TEST(dipoleFitSettings_defaultCtor), MNE_TEST(dipoleFitSettings_cliParsing), MNE_TEST(rapMusic_defaultCtorAndBasics), MNE_TEST(rapMusic_mathHelpers), MNE_TEST(dipole_fullExercise), MNE_TEST(rtConnectivity_slidesOverTheNewestTrials), MNE_TEST(rtHpi_fitsTheNewestWindowFromTheLastPose), MNE_TEST(rtInvOp_matchesTheBatchInverse), MNE_TEST(rtAveraging_averagesTheNewestEpochs), MNE_TEST(rtNoise_hanningWindow), MNE_TEST(rtNoise_lifecycle), MNE_TEST(rtprocessing_filterFile), MNE_TEST(hpiFit_constructWithSensorSet), MNE_TEST(hpiFit_storeHeadPosition), MNE_TEST(hpiFit_fitWithSyntheticData), MNE_TEST(hpiFitData_defaultConstruction), MNE_TEST(hpiModelParams_construction), MNE_TEST(hpiModelParams_copyAndCompare), MNE_TEST(signalModel_construction), MNE_TEST(filterKernel_design_lpf), MNE_TEST(filterKernel_design_hpf), MNE_TEST(filterKernel_design_bpf), MNE_TEST(filter_applyToRawData), MNE_TEST(filter_applyWithChannelSelection), MNE_TEST(filterOverlapAdd_calculate), MNE_TEST(filterData_paramOverload))


#include <vector>
