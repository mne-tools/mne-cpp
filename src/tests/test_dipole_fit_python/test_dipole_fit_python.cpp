//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dipole_fit_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Cross validates the sphere-model dipole fit against mne-python.
 *
 * The existing dipole-fit test compares MNE-CPP against a file MNE-CPP once
 * wrote, so it cannot tell a correct fit from a consistently wrong one. Here
 * the expected locations, moments and goodness of fit come from mne-python's
 * fit_dipole on the same synthetic data:
 *
 *   ev = mne.read_evokeds('sample_audvis-ave.fif', 0, baseline=None)
 *            .pick('meg', exclude='bads')                       # 305 channels
 *   sphere = mne.make_sphere_model(r0=(0, 0, 0.04), head_radius=None)
 *   sensors = dict(meg=_prep_meg_channels(ev.info, accuracy='normal'))
 *   F = _compute_forwards_meeg(pos, sensors=sensors,
 *           fwd_data=_prep_field_computation(sensors=sensors, bem=sphere))
 *   G[:, k] = F['meg'].T[:, 3k:3k+3] @ (amp[k] * ori[k])        # truth below
 *   data = np.c_[G, G[:, 0] + G[:, 1], G[:, 0] + G[:, 1]]
 *   cov = mne.make_ad_hoc_cov(ev.info, std=dict(grad=5e-13, mag=20e-15))
 *   mne.fit_dipole(mne.EvokedArray(data, ev.info, tmin=0, nave=1), cov,
 *                  sphere, min_dist=0.)
 *
 * The three single-dipole samples must be recovered at the truth; the
 * superposition of two dipoles yields a compromise location that only a
 * correct forward model, projector, whitener and optimiser reproduce. The
 * field MNE-CPP computes for each true dipole is checked against the norm of
 * mne-python's projected field before it is used to build the data.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/scoped_log_capture.h"
#include <mne/inv/dipole_fit/dipole_fit.h>
#include <mne/base/log.h>
#include <mne/inv/dipole_fit/dipole_fit_data.h>
#include <mne/inv/dipole_fit/dipole_fit_settings.h>
#include <mne/inv/dipole_fit/dipole.h>
#include <mne/inv/dipole_fit/dipole_guess_grid.h>
#include <mne/fwd/bem/eeg_sphere_model.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <sstream>
#include <memory>
#include <vector>
#include <format>
#include <string>
#include <cmath>
#include <algorithm>
#include <filesystem>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

//=============================================================================================================
/**
 * Truth dipoles in head coordinates (m) and their moments (A m).
 */
Vector3f truthPos(int k)
{
    static const float pos[3][3] = {{0.03f, 0.02f, 0.07f}, {-0.04f, 0.01f, 0.06f}, {0.0f, 0.05f, 0.05f}};
    return Vector3f(pos[k][0], pos[k][1], pos[k][2]);
}

Vector3f truthMoment(int k)
{
    static const double ori[3][3] = {{1.0, 0.0, 0.2}, {0.0, 1.0, -0.3}, {-0.7, 0.2, 0.7}};
    static const double amp[3] = {30e-9, 50e-9, 40e-9};
    Vector3d o(ori[k][0], ori[k][1], ori[k][2]);
    return (amp[k] * o.normalized()).cast<float>();
}

//=============================================================================================================
/**
 * Writes the five-sample synthetic evoked file and returns false on failure.
 */
bool writeSyntheticEvoked(const std::string& sourceFile, const std::string& outFile, const StringList& chNames, const MatrixXd& data)
{
    EvokedSet source = read_evokeds(sourceFile).value();
    if (source.evoked.empty())
        return false;

    Evoked evoked = source.evoked[0].pick_channels(chNames);
    evoked.info.bads.clear();
    if (evoked.info.nchan != data.rows())
        return false;

    const float sfreq = static_cast<float>(evoked.info.sfreq);
    evoked.data = data;
    evoked.first = 0;
    evoked.last = static_cast<fiff_int_t>(data.cols()) - 1;
    evoked.times = RowVectorXf::LinSpaced(data.cols(), 0.0f, static_cast<float>(data.cols() - 1) / sfreq);
    evoked.nave = 1;
    evoked.comment = std::string("synthetic");

    EvokedSet out;
    out.info = evoked.info;
    out.evoked.push_back(evoked);
    return write_evokeds(outFile, out).has_value();
}

//=============================================================================================================
/**
 * Writes a raw file whose MEG channels hold @p data (one column per sample).
 */
bool writeSyntheticRaw(const std::string& sourceFile, const std::string& outFile, const StringList& chNames, const MatrixXd& data)
{
    Raw source = read_raw_fif(sourceFile).value();
    const RowVectorXi sel = InfoBase::pick_channels(source.info.ch_names, chNames);
    if (sel.size() != data.rows())
        return false;
    Info info = source.info.pick_info(sel);
    info.bads.clear();

    RowVectorXd cals;
    auto stream = FIFFStream::start_writing_raw(outFile, info, cals);
    if (!stream)
        return false;
    constexpr int kBuffer = 100;
    for (int first = 0; first < data.cols(); first += kBuffer)
        stream->write_raw_buffer(data.middleCols(first, std::min<int>(kBuffer, static_cast<int>(data.cols()) - first)), cals);
    stream->finish_writing_raw();
    return true;
}

} // namespace

//=============================================================================================================
/**
 * Cross validates the sphere-model dipole fit against mne-python.
 */
class TestDipoleFitPython
{
public:
    void initTestCase();
    void forwardFieldMatches_data();
    void forwardFieldMatches();
    void bemForwardMatches_data();
    void bemForwardMatches();
    void compensatedFieldMatches_data();
    void compensatedFieldMatches();
    void readsNoiseCov_data();
    void readsNoiseCov();
    void fitMatches_data();
    void fitMatches();
    void rawFitMatches_data();
    void rawFitMatches();
    void surfaceGuessesFitMatches();
    void sphereGuessGrid_data();
    void sphereGuessGrid();
    void guessesFromFile();
    void fitsOneTimePoint();
    void fitsMagneticDipole();
    void printsFields();
    void commandLine();
    void commandLineRejects_data();
    void commandLineRejects();
    void selectsNoiseCov_data();
    void selectsNoiseCov();
    void rejectsMissingInput();

private:
    std::string m_sampleAve;
    std::string m_synthAve;
    std::unique_ptr<DipoleFitData> m_fitData;
    Dipole m_rawFit;
    mne::TemporaryDirectory m_dir;
    StringList m_chNames;
    MatrixXf m_fields; /**< 305 x 3 projected fields of the true dipoles. */
    Dipole m_fit;
};

//=============================================================================================================

void TestDipoleFitPython::initTestCase()
{
    m_sampleAve = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(m_sampleAve)), "test data missing");
    MNE_VERIFY(m_dir.is_valid());

    // Fields of the true dipoles, from the very forward model the fit uses.
    std::vector<std::string> projnames{m_sampleAve};
    Vector3f r0(0.0f, 0.0f, 0.04f);
    std::unique_ptr<DipoleFitData> fwdData(DipoleFitData::setup_dipole_fit_data(
        {}, m_sampleAve, {}, &r0, nullptr, false, {}, {},
        5e-13f, 20e-15f, 0.2e-6f, 0.1f, 0.1f, 0.1f, false, projnames, true, false));
    MNE_VERIFY(fwdData);
    MNE_COMPARE(fwdData->nmeg, 305);
    MNE_COMPARE(fwdData->neeg, 0);
    fwdData->funcs = fwdData->sphere_funcs.get();
    m_chNames = StringList(fwdData->ch_names.begin() + 0, fwdData->ch_names.begin() + 0 + fwdData->nmeg);
    m_fitData.reset(DipoleFitData::setup_dipole_fit_data(
        {}, m_sampleAve, {}, &r0, nullptr, false, {}, {},
        5e-13f, 20e-15f, 0.2e-6f, 0.1f, 0.1f, 0.1f, false, projnames, true, false));
    MNE_VERIFY(m_fitData);

    m_fields.resize(fwdData->nmeg, 3);
    for (int k = 0; k < 3; ++k) {
        MatrixXf g(fwdData->nmeg, 3);
        MNE_COMPARE(DipoleFitData::compute_dipole_field(*fwdData, truthPos(k), false, g), 0);
        m_fields.col(k) = g * truthMoment(k);
    }

    MatrixXd data(fwdData->nmeg, 5);
    data.leftCols(3) = m_fields.cast<double>();
    data.col(3) = (m_fields.col(0) + m_fields.col(1)).cast<double>();
    data.col(4) = data.col(3);
    m_synthAve = mne::utf8_from_path(m_dir.file_path("synthetic-ave.fif"));
    MNE_VERIFY(writeSyntheticEvoked(m_sampleAve, m_synthAve, m_chNames, data));

    DipoleFitSettings settings;
    settings.measname = m_synthAve;
    settings.include_meg = true;
    settings.include_eeg = false;
    settings.guess_mindist = 0.0f;
    settings.tmin = 0.0f;
    settings.dipname = mne::utf8_from_path(m_dir.file_path("fit.dat"));
    settings.checkIntegrity();

    DipoleFit fit(&settings);
    m_fit = fit.calculateFit();
    // The time loop stops before the last sample, which only pads the data.
    MNE_COMPARE(m_fit.size(), 4);

    // A raw recording holding each true field for kBlock samples, longer than
    // the fitter's 10 s segment so the fit has to reload data part way.
    const std::string sampleRaw = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    constexpr int kBlock = 1500;
    MatrixXd rawData(fwdData->nmeg, 3 * kBlock);
    for (int k = 0; k < 3; ++k)
        rawData.middleCols(k * kBlock, kBlock) = m_fields.col(k).cast<double>().replicate(1, kBlock);
    const std::string synthRaw = mne::utf8_from_path(m_dir.file_path("synthetic_raw.fif"));
    MNE_VERIFY(writeSyntheticRaw(sampleRaw, synthRaw, m_chNames, rawData));

    DipoleFitSettings rawSettings;
    rawSettings.measname = synthRaw;
    rawSettings.is_raw = true;
    rawSettings.filter.filter_on = false;
    rawSettings.include_meg = true;
    rawSettings.include_eeg = false;
    rawSettings.guess_mindist = 0.0f;
    rawSettings.tmin = 2.0f;
    rawSettings.tmax = 13.0f;
    rawSettings.tstep = 5.0f;
    rawSettings.dipname = mne::utf8_from_path(m_dir.file_path("raw-fit.dat"));
    rawSettings.checkIntegrity();
    DipoleFit rawFit(&rawSettings);
    m_rawFit = rawFit.calculateFit();
}

//=============================================================================================================

void TestDipoleFitPython::forwardFieldMatches_data()
{
    mne::test::add_column<int>("dipole");
    mne::test::add_column<double>("pythonNorm");

    // np.linalg.norm(make_projector(projs, ch_names)[0] @ G[:, k])
    mne::test::new_row("dipole 1") << 0 << 7.861945130117361e-12;
    mne::test::new_row("dipole 2") << 1 << 1.8537999803835052e-11;
    mne::test::new_row("dipole 3") << 2 << 1.1855243720505123e-11;
}

void TestDipoleFitPython::forwardFieldMatches()
{
    MNE_FETCH(int, dipole);
    MNE_FETCH(double, pythonNorm);

    const double norm = m_fields.col(dipole).cast<double>().norm();
    MNE_VERIFY2(std::abs(norm - pythonNorm) < 1e-4 * pythonNorm,
                std::format("field norm {:.12g} vs mne-python {:.12g}", norm, pythonNorm));
}

//=============================================================================================================

void TestDipoleFitPython::bemForwardMatches_data()
{
    mne::test::add_column<int>("dipole");
    mne::test::add_column<double>("megNorm");
    mne::test::add_column<double>("eegNorm");

    // mne-python on the three-layer sample-1280-1280-1280 BEM solution:
    //   fwd = mne.make_forward_dipole(mne.Dipole(t, pos, amp, ori, gof), bem, ev.info, trans)
    //   P = make_projector(ev.info['projs'], fwd['sol']['row_names'])[0]
    //   np.linalg.norm((P @ fwd['sol']['data'][:, k] * amp[k])[meg or eeg])
    mne::test::new_row("dipole 1") << 0 << 2.1842782649138175e-12 << 1.0707594849960882e-05;
    mne::test::new_row("dipole 2") << 1 << 1.7820900035529597e-11 << 1.6207656369250373e-05;
    mne::test::new_row("dipole 3") << 2 << 6.618196100881725e-12 << 9.877867103888988e-06;
}

void TestDipoleFitPython::bemForwardMatches()
{
    MNE_FETCH(int, dipole);
    MNE_FETCH(double, megNorm);
    MNE_FETCH(double, eegNorm);

    const std::string data = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/";
    std::vector<std::string> projnames{m_sampleAve};
    std::unique_ptr<EEGSphereModel> eegModel = EEGSphereModel::setup_eeg_sphere_model(std::string(), std::string(), 0.09f);
    MNE_VERIFY(eegModel);
    // MEG and EEG through the BEM, with only the diagonal of the noise covariance.
    std::unique_ptr<DipoleFitData> fitData(DipoleFitData::setup_dipole_fit_data(
        (data + "MEG/sample/all-trans.fif"), m_sampleAve, (data + "subjects/sample/bem/sample-1280-1280-1280-bem.fif"),
        nullptr, eegModel.release(), true, {}, {},
        5e-13f, 20e-15f, 0.2e-6f, 0.1f, 0.1f, 0.1f, true, projnames, true, true));
    MNE_VERIFY(fitData);
    MNE_COMPARE(fitData->nmeg, 305);
    MNE_COMPARE(fitData->neeg, 59);
    MNE_VERIFY(fitData->funcs == fitData->bem_funcs.get());
    MNE_VERIFY(fitData->noise && fitData->noise->diag && fitData->noise->dim == 364);

    MatrixXf g(fitData->nmeg + fitData->neeg, 3);
    MNE_COMPARE(DipoleFitData::compute_dipole_field(*fitData, truthPos(dipole), false, g), 0);
    const VectorXd field = (g * truthMoment(dipole)).cast<double>();
    const double meg = field.head(fitData->nmeg).norm();
    const double eeg = field.tail(fitData->neeg).norm();
    MNE_VERIFY2(std::abs(meg - megNorm) < 5e-3 * megNorm, std::format("MEG {:.10g} vs {:.10g}", meg, megNorm));
    MNE_VERIFY2(std::abs(eeg - eegNorm) < 5e-3 * eegNorm, std::format("EEG {:.10g} vs {:.10g}", eeg, eegNorm));

    // print_fields lists the prediction in fT for MEG and in uV for EEG, after the same projection
    if (dipole == 0) {
        const Evoked ave = read_evoked(m_sampleAve, 0, {}, false).value();
        std::ostringstream out;
        MNE_VERIFY(DipoleFitData::print_fields(truthPos(0), truthMoment(0), 0.1f, 0.0f, *fitData, ave, out));
        const mne::StringList lines = mne::split(out.str(), '\n', true);
        MNE_COMPARE(lines.size(), 364);
        MNE_COMPARE(fitData->proj.rows(), 364);
        const VectorXf projected = (fitData->proj * (g * truthMoment(0)).cast<double>()).cast<float>();
        for (const int k : {0, 304, 305, 363}) {
            const mne::StringList cols = mne::split(lines[k], '\t');
            MNE_COMPARE(cols[0], fitData->ch_names[k]);
            const double expected = (k < 305 ? 1e15 : 1e6) * projected[k];
            MNE_VERIFY2(std::abs(mne::to_double(cols[2]).value_or(0.0) - expected) <= 1e-4 * std::abs(expected) + 1e-6,
                        std::format("{}: {} vs {}", cols[0], cols[2], expected));
        }
    }

    // EEG needs a layered model; a homogeneous BEM is refused.
    ScopedLogCapture capture;
    MNE_VERIFY(!DipoleFitData::setup_dipole_fit_data(
        (data + "MEG/sample/all-trans.fif"), m_sampleAve, (data + "subjects/sample/bem/sample-5120-bem.fif"),
        nullptr, EEGSphereModel::setup_eeg_sphere_model({}, {}, 0.09f).release(), false, {}, {},
        5e-13f, 20e-15f, 0.2e-6f, 0.1f, 0.1f, 0.1f, false, projnames, false, true));
    MNE_VERIFY2(capture.contains(mne::Log::Level::Critical, "Cannot use a homogeneous model in EEG calculations."), capture.dump().c_str());
}

//=============================================================================================================

void TestDipoleFitPython::compensatedFieldMatches_data()
{
    mne::test::add_column<int>("grade");
    mne::test::add_column<VectorXd>("expected");

    // mne-python make_forward_dipole on the CTF fixture (7 MEG + 29 reference channels),
    // sphere r0 (0, 0, 40) mm, dipole at (30, 20, 70) mm with 30 nAm along (1, 0, 0.2);
    // grade 0 after raw.apply_gradient_compensation(0).
    VectorXd grade3(7), grade0(7);
    grade3 << 3.802754463322344e-14, 4.391023139760363e-14, -3.361109406796458e-14, -3.158846539008664e-14,
        3.0834929702905355e-14, -6.115886208135634e-14, -5.516961095963779e-14;
    grade0 << 2.115518000778138e-15, 1.1527947663125814e-14, -2.053172522664681e-14, -9.44117743983952e-16,
        3.760080630854645e-14, -8.011838019683636e-15, -2.3102320483303626e-14;
    mne::test::new_row("third-order gradiometer") << 3 << grade3;
    mne::test::new_row("uncompensated") << 0 << grade0;
}

void TestDipoleFitPython::compensatedFieldMatches()
{
    MNE_FETCH(int, grade);
    MNE_FETCH(VectorXd, expected);

    // The reference channels must be read and their coils built to compensate the field.
    const std::string meas = std::format(MNE_CTF_COMP_DATA_DIR "/ctf_grade{}_raw.fif", grade);
    Vector3f r0(0.0f, 0.0f, 0.04f);
    std::unique_ptr<DipoleFitData> fitData(DipoleFitData::setup_dipole_fit_data(
        {}, meas, {}, &r0, nullptr, false, {}, {},
        5e-13f, 20e-15f, 0.2e-6f, 0.1f, 0.1f, 0.1f, false, {}, true, false));
    MNE_VERIFY(fitData);
    MNE_COMPARE(fitData->nmeg, 7);
    MatrixXf g(7, 3);
    const Vector3f q = 30e-9f * Vector3f(1.0f, 0.0f, 0.2f).normalized();
    MNE_COMPARE(DipoleFitData::compute_dipole_field(*fitData, Vector3f(0.03f, 0.02f, 0.07f), false, g), 0);
    const VectorXd field = (g * q).cast<double>();
    const double err = (field - expected).norm() / expected.norm();
    MNE_VERIFY2(err < 1e-3, std::format("relative error {}", err));
}

//=============================================================================================================

void TestDipoleFitPython::readsNoiseCov_data()
{
    mne::test::add_column<bool>("diagonal");
    mne::test::add_column<float>("reg");
    // Diagonal covariances are never regularized; a zero regularization leaves a full one as read.
    mne::test::new_row("diagonal only") << true << 0.1f;
    mne::test::new_row("full, unregularized") << false << 0.0f;
}

void TestDipoleFitPython::readsNoiseCov()
{
    MNE_FETCH(bool, diagonal);
    MNE_FETCH(float, reg);

    const std::string cov = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif";
    std::vector<std::string> projnames{m_sampleAve};
    Vector3f r0(0.0f, 0.0f, 0.04f);
    std::unique_ptr<DipoleFitData> fitData(DipoleFitData::setup_dipole_fit_data(
        {}, m_sampleAve, {}, &r0, nullptr, false, {}, cov,
        5e-13f, 20e-15f, 0.2e-6f, reg, reg, reg, diagonal, projnames, true, false));
    MNE_VERIFY(fitData);
    MNE_VERIFY(fitData->noise);
    const Covariance& noise = *fitData->noise;
    MNE_COMPARE(noise.dim, 305);
    VectorXd diag(noise.dim);
    MNE_COMPARE(noise.diag, diagonal);
    if (diagonal) {
        diag = noise.data.col(0);
    } else {
        MNE_COMPARE(noise.data.rows(), 305);
        MNE_COMPARE(noise.eig.size(), 305);
        diag = noise.data.diagonal();
    }
    MNE_COMPARE(fitData->whitener.cols(), 305);
    // mne-python: np.diag(P @ C @ P.T) for the 305 good MEG channels of sample_audvis-cov.fif,
    // with P = make_projector(ev.info['projs'], ch_names)[0]; checked by its sum, a
    // position-weighted sum and channels 0, 150 and 304.
    const double sum = diag.sum();
    const double weighted = diag.dot(VectorXd::LinSpaced(305, 1.0, 305.0));
    MNE_VERIFY2(std::abs(sum - 3.3566836756795968e-21) < 1e-5 * sum, std::format("{:.12g}", sum));
    MNE_VERIFY2(std::abs(weighted - 5.147342638653126e-19) < 1e-5 * weighted, std::format("{:.12g}", weighted));
    MNE_VERIFY(std::abs(diag[0] - 2.272355891906954e-23) < 1e-5 * 2.272355891906954e-23);
    MNE_VERIFY(std::abs(diag[150] - 2.132513211616573e-23) < 1e-5 * 2.132513211616573e-23);
    MNE_VERIFY(std::abs(diag[304] - 2.8726580451278425e-26) < 1e-5 * 2.8726580451278425e-26);
}

//=============================================================================================================

void TestDipoleFitPython::fitMatches_data()
{
    mne::test::add_column<int>("sample");
    mne::test::add_column<Vector3d>("posMm");
    mne::test::add_column<Vector3d>("qNAm");
    mne::test::add_column<double>("gofPercent");
    mne::test::add_column<double>("posTolMm");
    mne::test::add_column<double>("gofTolPercent");
    mne::test::add_column<double>("qRelTol");

    mne::test::new_row("dipole 1") << 0
                                   << Vector3d(30.00945623584166, 19.97976658598626, 69.98608396579458)
                                   << Vector3d(14.972583573738602, -9.63296316190587, -8.565797930810295)
                                   << 99.99996959113513 << 1.0 << 0.01 << 0.02;
    mne::test::new_row("dipole 2") << 1
                                   << Vector3d(-40.04982335185104, 9.973564340711066, 60.01200905231966)
                                   << Vector3d(3.614398707811369, 46.89498330567209, -16.138015060874316)
                                   << 99.99989203262074 << 1.0 << 0.01 << 0.02;
    mne::test::new_row("dipole 3") << 2
                                   << Vector3d(0.013850544237364313, 50.038161447483645, 50.01443183488143)
                                   << Vector3d(-27.691677758850794, -5.0170025269134575, 25.10627975480261)
                                   << 99.99993293714775 << 1.0 << 0.01 << 0.02;
    mne::test::new_row("dipoles 1+2") << 3
                                      << Vector3d(-32.30062022182863, 4.3154411809000095, 59.22459604438498)
                                      << Vector3d(4.550472894389616, 74.13165002776464, -8.995126771310593)
                                      << 90.35942573873831 << 2.0 << 0.2 << 0.06;
    // The two-dipole sample has a shallow residual: like MNE-C (fit_dipoles.c)
    // the simplex stops at ftol = 1e-2 of the residual, mne-python's COBYLA at
    // rhoend = 5e-5. mne-python's fixed-position fit at MNE-CPP's optimum
    // (-33.49, 4.48, 58.82) mm gives 90.23 % against 90.36 % at its own, and
    // a moment of (4.30, 71.35, -9.35) nAm, within 0.05 nAm of MNE-CPP's.
}

void TestDipoleFitPython::fitMatches()
{
    MNE_FETCH(int, sample);
    MNE_FETCH(Vector3d, posMm);
    MNE_FETCH(Vector3d, qNAm);
    MNE_FETCH(double, gofPercent);
    MNE_FETCH(double, posTolMm);
    MNE_FETCH(double, gofTolPercent);
    MNE_FETCH(double, qRelTol);

    const ECD& dip = m_fit[sample];
    MNE_VERIFY(dip.valid);

    const Vector3d pos = 1e3 * dip.rd.cast<double>();
    const Vector3d q = 1e9 * dip.Q.cast<double>();
    MNE_VERIFY2((pos - posMm).norm() < posTolMm,
                std::format("position ({}, {}, {}) mm", pos[0], pos[1], pos[2]));
    MNE_VERIFY2((q - qNAm).norm() < qRelTol * qNAm.norm(),
                std::format("moment ({}, {}, {}) nAm", q[0], q[1], q[2]));
    MNE_VERIFY2(std::abs(100.0 * dip.good - gofPercent) < gofTolPercent,
                std::format("goodness of fit {} %", 100.0 * dip.good));

    // MNE-C convention (fit_dipoles.c): nchan - 3 - ncomp - nproj = 305 - 3 - 2 - 3.
    // mne-python reports rank - ncomp = 300 for the same fit.
    MNE_COMPARE(dip.nfree, 297);
}

//=============================================================================================================

void TestDipoleFitPython::rawFitMatches_data()
{
    mne::test::add_column<int>("sample");
    mne::test::add_column<int>("dipole");
    // At 300.3 Hz the blocks start at 0, 4.99 and 9.99 s.
    mne::test::new_row("2 s") << 0 << 0;
    mne::test::new_row("7 s") << 1 << 1;
    mne::test::new_row("12 s, second segment") << 2 << 2;
}

void TestDipoleFitPython::rawFitMatches()
{
    MNE_FETCH(int, sample);
    MNE_FETCH(int, dipole);
    MNE_COMPARE(m_rawFit.size(), 3);
    // Same data and model as the evoked fit, so the same fits come out.
    const ECD& dip = m_rawFit[sample];
    const ECD& ref = m_fit[dipole];
    MNE_VERIFY(dip.valid);
    MNE_VERIFY2((dip.rd - ref.rd).norm() < 1e-4f, std::format("{} mm off", 1e3 * (dip.rd - ref.rd).norm()));
    MNE_VERIFY((dip.Q - ref.Q).norm() < 1e-3f * ref.Q.norm());
    MNE_VERIFY(std::abs(dip.good - ref.good) < 1e-5f);
    MNE_VERIFY((dip.rd - truthPos(dipole)).norm() < 1e-3f);
}

//=============================================================================================================

void TestDipoleFitPython::surfaceGuessesFitMatches()
{
    // Guesses inside the inner skull (MRI coordinates, moved to head with the
    // MRI transform) instead of the default 80 mm sphere.
    const std::string data = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/";
    DipoleFitSettings settings;
    settings.measname = m_synthAve;
    settings.mriname = (data + "MEG/sample/all-trans.fif");
    settings.guess_surfname = (data + "subjects/sample/bem/sample-5120-bem.fif");
    settings.include_meg = true;
    settings.include_eeg = false;
    settings.guess_mindist = 0.0f;
    settings.tmin = 0.0f;
    settings.dipname = mne::utf8_from_path(m_dir.file_path("surf-fit.dat"));
    settings.checkIntegrity();
    DipoleFit fit(&settings);
    const Dipole set = fit.calculateFit();
    MNE_COMPARE(set.size(), 4);
    for (int k = 0; k < 3; ++k) {
        MNE_VERIFY(set[k].valid);
        MNE_VERIFY2((set[k].rd - truthPos(k)).norm() < 1e-3f, std::format("dipole {}: {} mm off", k + 1, 1e3 * (set[k].rd - truthPos(k)).norm()));
        // Other start points: the simplex ends within 0.2 mm of the sphere-guess fit.
        MNE_VERIFY((set[k].rd - m_fit[k].rd).norm() < 5e-4f);
        MNE_VERIFY(set[k].good > 0.9999f);
    }

    // A guess surface that cannot be read must stop the fit, not run it without guesses.
    settings.guess_surfname = (data + "subjects/sample/bem/sample-inner_skull-5120.surf");
    DipoleFit badFit(&settings);
    ScopedLogCapture capture;
    MNE_COMPARE(badFit.calculateFit().size(), 0);
    MNE_VERIFY2(capture.contains(mne::Log::Level::Critical, "Could not create the initial guesses."), capture.dump().c_str());
}

//=============================================================================================================

void TestDipoleFitPython::sphereGuessGrid_data()
{
    mne::test::add_column<double>("radius");
    mne::test::add_column<double>("grid");
    mne::test::add_column<int>("nguess");
    mne::test::add_column<double>("rrSum");

    // mne-python _make_volume_source_space(surf, grid, exclude=0.02, mindist=0) with surf
    // the 642-vertex sphere of icos.fif (id 9003) scaled to the radius around (0, 0, 40) mm,
    // MNE-C's guess boundary. (mne-python's own exact-sphere guesses give 2081 / 892 / 628.)
    mne::test::new_row("80 mm, 10 mm grid") << 0.08 << 0.010 << 2073 << 82.9;
    mne::test::new_row("60 mm, 10 mm grid") << 0.06 << 0.010 << 865 << 34.58;
    mne::test::new_row("80 mm, 15 mm grid") << 0.08 << 0.015 << 627 << 24.84;
}

void TestDipoleFitPython::sphereGuessGrid()
{
    MNE_FETCH(double, radius);
    MNE_FETCH(double, grid);
    MNE_FETCH(int, nguess);
    MNE_FETCH(double, rrSum);

    DipoleGuessGrid guess({}, {}, 0.0f, 0.02f, static_cast<float>(grid), m_fitData.get(), static_cast<float>(radius));
    MNE_COMPARE(guess.nguess, nguess);
    MNE_VERIFY(std::abs(guess.rr.cast<double>().sum() - rrSum) < 1e-3);
}

//=============================================================================================================

void TestDipoleFitPython::fitsMagneticDipole()
{
    // The field of a magnetic dipole (e.g. a marker coil), fitted with magnetic dipoles (mne_dipole_fit --mag)
    std::vector<std::string> projnames{m_sampleAve};
    Vector3f r0(0.0f, 0.0f, 0.04f);
    std::unique_ptr<DipoleFitData> fwdData(DipoleFitData::setup_dipole_fit_data(
        {}, m_sampleAve, {}, &r0, nullptr, false, {}, {},
        5e-13f, 20e-15f, 0.2e-6f, 0.1f, 0.1f, 0.1f, false, projnames, true, false));
    MNE_VERIFY(fwdData);
    fwdData->funcs = fwdData->mag_dipole_funcs.get();
    const Vector3f pos(0.02f, -0.01f, 0.07f);
    const Vector3f moment(0.0f, 2e-9f, -1e-9f);
    MatrixXf g(fwdData->nmeg, 3);
    MNE_COMPARE(DipoleFitData::compute_dipole_field(*fwdData, pos, false, g), 0);
    VectorXf B = g * moment;

    dipoleFitFuncs funcs = m_fitData->funcs;
    m_fitData->fit_mag_dipoles = true;
    DipoleGuessGrid guess({}, {}, 0.0f, 0.02f, 0.015f, m_fitData.get(), 0.08f);
    ECD dip;
    const bool fitted = DipoleFitData::fit_one(m_fitData.get(), &guess, 0.0f, B, false, dip);
    m_fitData->fit_mag_dipoles = false;
    m_fitData->funcs = funcs;
    MNE_VERIFY(fitted && dip.valid);
    MNE_VERIFY2((dip.rd - pos).norm() < 1e-3f, std::format("{} mm off", 1e3 * (dip.rd - pos).norm()));
    MNE_VERIFY2((dip.Q - moment).norm() < 0.01f * moment.norm(), std::format("moment ({}, {}, {})", dip.Q[0], dip.Q[1], dip.Q[2]));
    MNE_VERIFY(dip.good > 0.9999f);
}

//=============================================================================================================

void TestDipoleFitPython::fitsOneTimePoint()
{
    DipoleGuessGrid guess({}, {}, 0.0f, 0.02f, 0.015f, m_fitData.get(), 0.08f);
    MNE_COMPARE(guess.nguess, 627);

    VectorXf B = m_fields.col(0);
    ECD dip;
    MNE_VERIFY(DipoleFitData::fit_one(m_fitData.get(), &guess, 0.0f, B, false, dip));
    MNE_VERIFY(dip.valid);
    MNE_VERIFY2((dip.rd - truthPos(0)).norm() < 1e-3f, std::format("{}", 1e3 * (dip.rd - truthPos(0)).norm()));
    // The radial part is silent in a sphere: mne-python's fit_dipole moment (fitMatches, dipole 1).
    const Vector3d momentPython(14.972583573738602, -9.63296316190587, -8.565797930810295);
    MNE_VERIFY2((1e9 * dip.Q.cast<double>() - momentPython).norm() < 0.02 * momentPython.norm(),
                std::format("moment ({}, {}, {}) nAm", 1e9 * dip.Q[0], 1e9 * dip.Q[1], 1e9 * dip.Q[2]));
    MNE_VERIFY(dip.good > 0.9999f);

    // A flat field fits no guess better than another, as in MNE-C's find_best_guess.
    VectorXf flat = VectorXf::Zero(m_fitData->nmeg);
    ECD none;
    ScopedLogCapture capture;
    MNE_VERIFY(!DipoleFitData::fit_one(m_fitData.get(), &guess, 0.0f, flat, false, none));
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "No reasonable initial guess found."), capture.dump().c_str());
    MNE_VERIFY(!none.valid);
}

//=============================================================================================================

void TestDipoleFitPython::printsFields()
{
    // Sample 0 of the synthetic data is exactly the field of truth dipole 1.
    const Evoked data = read_evoked(m_synthAve, 0, {}, false).value();
    std::ostringstream out;
    MNE_VERIFY(DipoleFitData::print_fields(truthPos(0), truthMoment(0), 0.0f, 0.0f, *m_fitData, data, out));
    const mne::StringList lines = mne::split(out.str(), '\n', true);
    MNE_COMPARE(lines.size(), 305);
    double worst = 0.0;
    for (int k = 0; k < static_cast<int>(lines.size()); ++k) {
        const mne::StringList cols = mne::split(lines[k], '\t');
        MNE_COMPARE(cols.size(), 3);
        MNE_COMPARE(cols[0], m_chNames[k]);
        MNE_VERIFY(std::abs(mne::to_double(cols[1]).value_or(0.0) - 1e15 * m_fields(k, 0)) <= 1e-3 * std::abs(1e15 * m_fields(k, 0)) + 1e-3);
        worst = std::max(worst, std::abs(mne::to_double(cols[2]).value_or(0.0) - mne::to_double(cols[1]).value_or(0.0)));
    }
    MNE_VERIFY2(worst < 1e-2 * 1e15 * m_fields.col(0).cwiseAbs().maxCoeff(), std::format("{}", worst));

    ScopedLogCapture capture;
    MNE_VERIFY(!DipoleFitData::print_fields(truthPos(0), truthMoment(0), 10.0f, 0.0f, *m_fitData, data, out));
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "Cannot pick time"), capture.dump().c_str());

    // Data without all fit channels cannot be compared channel by channel
    const Evoked fewer = data.pick_channels(StringList(m_fitData->ch_names.begin(), m_fitData->ch_names.begin() + 10));
    const std::string before = out.str();
    capture.clear();
    MNE_VERIFY(!DipoleFitData::print_fields(truthPos(0), truthMoment(0), 0.0f, 0.0f, *m_fitData, fewer, out));
    MNE_VERIFY2(capture.contains(mne::Log::Level::Warning, "do not hold the 305 fit channels"), capture.dump().c_str());
    MNE_COMPARE(out.str(), before);
}

//=============================================================================================================

void TestDipoleFitPython::guessesFromFile()
{
    // A volume source space as --guess file, moved to head coordinates with the MRI transform.
    const std::string data = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/";
    const std::string guessFile = std::string(MNE_VOL_SRC_DATA_DIR "/sample-vol25-src.fif");
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(guessFile)));
    std::vector<std::string> projnames{m_sampleAve};
    Vector3f r0(0.0f, 0.0f, 0.04f);
    std::unique_ptr<DipoleFitData> fitData(DipoleFitData::setup_dipole_fit_data(
        (data + "MEG/sample/all-trans.fif"), m_sampleAve, {}, &r0, nullptr, false, {}, {},
        5e-13f, 20e-15f, 0.2e-6f, 0.1f, 0.1f, 0.1f, false, projnames, true, false));
    MNE_VERIFY(fitData);
    fitData->funcs = fitData->sphere_funcs.get();

    DipoleGuessGrid guess(guessFile, {}, 0.0f, 0.0f, 0.01f, fitData.get());
    // mne-python: apply_trans(mri_head_t, src[0]['rr'][src[0]['vertno']])
    MNE_COMPARE(guess.nguess, 87);
    MNE_VERIFY2(std::abs(guess.rr.cast<double>().sum() - 6.483795735946459) < 1e-5, std::format("{:.12g}", guess.rr.cast<double>().sum()));
    MNE_VERIFY((guess.rr.row(0).transpose() - Vector3f(-0.02775475f, -0.04865797f, 0.0368692f)).norm() < 1e-6f);
    MNE_COMPARE(static_cast<int>(guess.guess_fwd.size()), 87);
    // The guess forward solution is the field of the sphere model at that location.
    MatrixXf g(fitData->nmeg, 3);
    MNE_COMPARE(DipoleFitData::compute_dipole_field(*fitData, Vector3f(guess.rr.row(5).transpose()), false, g), 0);
    MNE_VERIFY(guess.guess_fwd[5]);
    MNE_VERIFY(guess.guess_fwd[5]->sing.size() == 3 && guess.guess_fwd[5]->sing[0] > 0.0f);

    // A file that is not a source space gives no guesses.
    ScopedLogCapture capture;
    DipoleGuessGrid none(m_sampleAve, {}, 0.0f, 0.0f, 0.01f, fitData.get());
    MNE_VERIFY2(capture.contains(mne::Log::Level::Critical, "No source spaces available here"), capture.dump().c_str());
    MNE_COMPARE(none.nguess, 0);

    // Fields need the noise covariance that whitens them.
    fitData->noise.reset();
    capture.clear();
    MNE_VERIFY(!guess.compute_guess_fields(fitData.get()));
    MNE_VERIFY2(capture.contains(mne::Log::Level::Critical, "Noise covariance missing in compute_guess_fields"), capture.dump().c_str());
    capture.clear();
    MNE_VERIFY(!guess.compute_guess_fields(nullptr));
    MNE_VERIFY2(capture.contains(mne::Log::Level::Critical, "Data missing in compute_guess_fields"), capture.dump().c_str());
}

//=============================================================================================================

void TestDipoleFitPython::commandLine()
{
    mne::StringList args{"mne_dipole_fit", "--meas", "a-ave.fif", "--meg", "--eeg", "--dip", "out.dip",
                         "--grid", "15", "--guessrad", "70", "--mindist", "5", "--exclude", "25",
                         "--origin", "1:2:45", "--tmin", "10", "--tmax", "250", "--tstep", "5", "--integ", "2",
                         "--gradnoise", "8", "--magnoise", "30", "--eegnoise", "0.5", "--reg", "0.2",
                         "--filtersize", "3000", "--lowpass", "30", "--set", "2", "--noproj", "--verbose"};
    std::vector<char*> argv;
    for (std::string& a : args)
        argv.push_back(a.data());
    int argc = static_cast<int>(argv.size());
    DipoleFitSettings s(&argc, argv.data());

    MNE_COMPARE(argc, 1);
    MNE_COMPARE(s.measname, std::string("a-ave.fif"));
    MNE_VERIFY(s.include_meg && s.include_eeg && !s.is_raw && s.verbose && s.omit_data_proj);
    MNE_COMPARE(s.dipname, std::string("out.dip"));
    MNE_COMPARE(s.guess_grid, 0.015f);
    MNE_COMPARE(s.guess_rad, 0.07f);
    MNE_COMPARE(s.guess_mindist, 0.005f);
    MNE_COMPARE(s.guess_exclude, 0.025f);
    MNE_VERIFY((s.r0 - Vector3f(0.001f, 0.002f, 0.045f)).norm() < 1e-7f);
    MNE_COMPARE(s.tmin, 0.01f);
    MNE_COMPARE(s.tmax, 0.25f);
    MNE_COMPARE(s.tstep, 0.005f);
    MNE_COMPARE(s.integ, 0.002f);
    MNE_VERIFY(mne::test::fuzzy_compare(s.grad_std, 8e-13f));
    MNE_VERIFY(mne::test::fuzzy_compare(s.mag_std, 30e-15f));
    MNE_VERIFY(mne::test::fuzzy_compare(s.eeg_std, 0.5e-6f));
    MNE_COMPARE(s.grad_reg, 0.2f);
    MNE_COMPARE(s.mag_reg, 0.2f);
    MNE_COMPARE(s.eeg_reg, 0.2f);
    MNE_COMPARE(s.filter.size, 4096);
    MNE_COMPARE(s.filter.lowpass, 30.0f);
    MNE_COMPARE(s.setno, 2);
    MNE_VERIFY(s.projnames.empty());

    // Invalid values stop parsing and leave the default in place.
    mne::StringList bad{"mne_dipole_fit", "--grid", "-3"};
    std::vector<char*> badArgv;
    for (std::string& a : bad)
        badArgv.push_back(a.data());
    int badArgc = static_cast<int>(badArgv.size());
    ScopedLogCapture capture;
    DipoleFitSettings rejected(&badArgc, badArgv.data());
    MNE_VERIFY2(capture.contains(mne::Log::Level::Critical, "Grid spacing should be positive"), capture.dump().c_str());
    MNE_COMPARE(rejected.guess_grid, 0.010f);

    // The remaining options, in MNE-C's units (mm, fT/cm, fT, uV, ms).
    mne::StringList more{"mne_dipole_fit", "--raw", "r_raw.fif", "--eeg", "--bdip", "out.bdip", "--guess", "g.fif",
                         "--gsurf", "s.fif", "--guesssurf", "inner.fif", "--mri", "t.fif", "--bem", "b.fif", "--accurate",
                         "--eegrad", "95", "--eegmodels", "m.txt", "--eegmodel", "Three", "--eegscalp", "--proj", "p.fif",
                         "--bad", "bad.txt", "--noise", "n-cov.fif", "--diagnoise", "--eegreg", "0.3", "--magreg", "0.4",
                         "--gradreg", "0.5", "--bmin", "-100", "--bmax", "0", "--filteroff", "--lowpassw", "7",
                         "--highpass", "0.5", "--magdip", "--tol", "0.05", "--mindist", "-2", "--exclude", "-1"};
    std::vector<char*> moreArgv;
    for (std::string& a : more)
        moreArgv.push_back(a.data());
    int moreArgc = static_cast<int>(moreArgv.size());
    DipoleFitSettings m(&moreArgc, moreArgv.data());
    MNE_COMPARE(moreArgc, 1);
    MNE_VERIFY(m.is_raw && m.include_eeg && !m.include_meg && m.accurate && m.scale_eeg_pos && m.diagnoise && m.fit_mag_dipoles && m.fit_tol == 0.05f / 1000.0f);
    MNE_COMPARE(m.measname, std::string("r_raw.fif"));
    MNE_COMPARE(m.bdipname, std::string("out.bdip"));
    MNE_COMPARE(m.guessname, std::string("g.fif"));
    MNE_COMPARE(m.guess_surfname, std::string("inner.fif"));
    MNE_COMPARE(m.mriname, std::string("t.fif"));
    MNE_COMPARE(m.bemname, std::string("b.fif"));
    MNE_COMPARE(m.eeg_sphere_rad, 0.095f);
    MNE_COMPARE(m.eeg_model_file, std::string("m.txt"));
    MNE_COMPARE(m.eeg_model_name, std::string("Three"));
    // checkIntegrity puts the measurement file first unless --noproj.
    MNE_COMPARE(m.projnames, (std::vector<std::string>{"r_raw.fif", "p.fif"}));
    MNE_COMPARE(m.badname, std::string("bad.txt"));
    MNE_COMPARE(m.noisename, std::string("n-cov.fif"));
    MNE_COMPARE(m.eeg_reg, 0.3f);
    MNE_COMPARE(m.mag_reg, 0.4f);
    MNE_COMPARE(m.grad_reg, 0.5f);
    MNE_COMPARE(m.bmin, -0.1f);
    MNE_COMPARE(m.bmax, 0.0f);
    MNE_VERIFY(m.do_baseline);
    MNE_VERIFY(!m.filter.filter_on);
    MNE_COMPARE(m.filter.lowpass_width, 7.0f);
    MNE_COMPARE(m.filter.highpass, 0.5f);
    // Negative guess distances are clamped to zero rather than rejected.
    MNE_COMPARE(m.guess_mindist, 0.0f);
    MNE_COMPARE(m.guess_exclude, 0.0f);
}

//=============================================================================================================

void TestDipoleFitPython::commandLineRejects_data()
{
    mne::test::add_column<mne::StringList>("args");
    mne::test::add_column<std::string>("message");

    auto row = [](const std::string& name, mne::StringList args, const std::string& message) {
        args.insert(args.begin(), "mne_dipole_fit");
        mne::test::new_row(name) << args << message;
    };
    for (const char* opt : {"--guess", "--gsurf", "--guesssurf", "--guessrad", "--mindist", "--exclude", "--grid", "--mri", "--bem",
                            "--origin", "--eegrad", "--eegmodels", "--eegmodel", "--meas", "--raw", "--proj", "--bad", "--noise",
                            "--gradnoise", "--magnoise", "--eegnoise", "--eegreg", "--magreg", "--gradreg", "--reg", "--tstep",
                            "--integ", "--tmin", "--tmax", "--bmin", "--bmax", "--set", "--lowpass", "--lowpassw", "--highpass",
                            "--filtersize", "--tol", "--dip", "--bdip"})
        row(opt, {opt}, std::string(opt) + ": argument required.");

    // A numeric prefix is not enough: units are implicit and integer options must not truncate fractions.
    row("origin with units", {"--origin", "1:2:45mm"}, "Could not interpret the origin.");
    row("eegrad with units", {"--eegrad", "95mm"}, "Incomprehensible radius: 95mm");
    for (const char* opt : {"--gradnoise", "--magnoise", "--eegnoise", "--eegreg", "--magreg", "--gradreg", "--reg"})
        row(std::string(opt) + " percentage", {opt, "0.5%"}, "Incomprehensible value: 0.5%");
    row("tstep with units", {"--tstep", "5ms"}, "Incomprehensible tstep: 5ms");
    row("integ with units", {"--integ", "2ms"}, "Incomprehensible integration time: 2ms");
    row("tmin with units", {"--tmin", "-10ms"}, "Incomprehensible tmin: -10ms");
    row("tmax with units", {"--tmax", "250ms"}, "Incomprehensible tmax: 250ms");
    row("bmin with units", {"--bmin", "-100ms"}, "Incomprehensible bmin: -100ms");
    row("bmax with units", {"--bmax", "0ms"}, "Incomprehensible bmax: 0ms");
    for (const char* opt : {"--lowpass", "--lowpassw", "--highpass"})
        row(std::string(opt) + " with units", {opt, "5Hz"}, "Illegal number: 5Hz");
    row("fractional set", {"--set", "1.5"}, "Incomprehensible data set number: 1.5");
    row("fractional filtersize", {"--filtersize", "1024.5"}, "Illegal number: 1024.5");
    row("tol with units", {"--tol", "0.05mm"}, "The position accuracy should be a positive distance in mm.");
    row("tol zero", {"--tol", "0"}, "The position accuracy should be a positive distance in mm.");

    row("guessrad not a number", {"--guessrad", "x"}, "Could not interpret the radius.");
    row("guessrad zero", {"--guessrad", "0"}, "Radius should be positive");
    row("mindist not a number", {"--mindist", "x"}, "Could not interpret the distance.");
    row("exclude not a number", {"--exclude", "x"}, "Could not interpret the distance.");
    row("grid not a number", {"--grid", "x"}, "Could not interpret the distance.");
    row("origin malformed", {"--origin", "1:2"}, "Could not interpret the origin.");
    row("eegrad zero", {"--eegrad", "0"}, "Radius must be positive");
    row("gradnoise negative", {"--gradnoise", "-1"}, "Value should be positive");
    row("magnoise negative", {"--magnoise", "-1"}, "Value should be positive");
    row("eegnoise negative", {"--eegnoise", "-1"}, "Value should be positive");
    row("eegreg above one", {"--eegreg", "1.5"}, "Regularization value should be positive and smaller than one.");
    row("magreg negative", {"--magreg", "-0.1"}, "Regularization value should be positive and smaller than one.");
    row("gradreg above one", {"--gradreg", "2"}, "Regularization value should be positive and smaller than one.");
    row("reg above one", {"--reg", "2"}, "Regularization value should be positive and smaller than one.");
    row("tstep negative", {"--tstep", "-1"}, "Time step should be positive");
    row("integ zero", {"--integ", "0"}, "Integration time should be positive.");
    row("set zero", {"--set", "0"}, "Data set number must be > 0");
    row("lowpass zero", {"--lowpass", "0"}, "Lowpass corner must be positive");
    row("lowpassw zero", {"--lowpassw", "0"}, "Lowpass width must be positive");
    row("highpass negative", {"--highpass", "-1"}, "Highpass corner must be positive");
    row("filtersize too small", {"--filtersize", "512"}, "Filtersize should be at least 1024.");
    row("unrecognized", {"--meg", "--bogus", "x"}, "Unrecognized arguments : --bogus x");
}

void TestDipoleFitPython::commandLineRejects()
{
    MNE_FETCH(mne::StringList, args);
    MNE_FETCH(std::string, message);
    mne::StringList arguments = args;
    std::vector<char*> argv;
    for (std::string& a : arguments)
        argv.push_back(a.data());
    int argc = static_cast<int>(argv.size());
    ScopedLogCapture capture;
    // Parsing stops at the error, before checkIntegrity would also complain about the missing --meas.
    DipoleFitSettings s(&argc, argv.data());
    MNE_VERIFY(argc > 1); // The rejected option must not be consumed.
    MNE_VERIFY2(capture.contains(mne::Log::Level::Critical, message), capture.dump().c_str());
}

//=============================================================================================================

void TestDipoleFitPython::selectsNoiseCov_data()
{
    mne::test::add_column<bool>("dense");
    mne::test::add_column<int>("nUnselected");
    mne::test::add_column<int>("nave");
    mne::test::add_column<bool>("ok");
    // MNE-C (dipole_fit_setup.c): unselected channels get weight 30, the covariance scales
    // by noise nave / data nave, and fewer than 20 remaining channels of a kind is an error.
    mne::test::new_row("diag, all selected") << false << 0 << 4 << true;
    mne::test::new_row("diag, 3 unselected") << false << 3 << 4 << true;
    mne::test::new_row("dense, 3 unselected") << true << 3 << 2 << true;
    mne::test::new_row("dense, too few left") << true << 10 << 1 << false;
}

void TestDipoleFitPython::selectsNoiseCov()
{
    MNE_FETCH(bool, dense);
    MNE_FETCH(int, nUnselected);
    MNE_FETCH(int, nave);
    MNE_FETCH(bool, ok);

    constexpr int kN = 25;
    StringList names;
    Evoked meas;
    for (int k = 0; k < kN; ++k) {
        names.push_back(std::format("MEG{:04}", k));
        ChannelInfo ch;
        ch.ch_name = names.back();
        meas.info.chs.push_back(ch);
    }
    meas.info.nchan = kN;
    meas.nave = nave;

    VectorXd diag = VectorXd::LinSpaced(kN, 1.0, 2.0);
    DipoleFitData fit;
    fit.nave = 1;
    Covariance noiseOrig;
    noiseOrig.kind = FIFFV_MNE_NOISE_COV;
    noiseOrig.dim = kN;
    noiseOrig.names = names;
    if (dense) {
        MatrixXd full = 0.1 * MatrixXd::Ones(kN, kN);
        full.diagonal() += diag;
        noiseOrig.data = full;
    } else {
        noiseOrig.diag = true;
        noiseOrig.data = diag;
    }
    noiseOrig.chClass = VectorXi::Constant(kN, FIFFV_MNE_COV_CH_MEG_GRAD);
    fit.noise_orig = noiseOrig;

    std::vector<int> sels(kN, 1);
    for (int k = 0; k < nUnselected; ++k)
        sels[kN - 1 - k] = 0;
    ScopedLogCapture capture;
    MNE_COMPARE(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, -1, sels.data()) == 0, ok);
    if (!ok) {
        MNE_VERIFY2(capture.contains(mne::Log::Level::Critical, "Too few MEG channels remaining"), capture.dump().c_str());
        return;
    }
    MNE_COMPARE(fit.nave, nave);

    VectorXd w = VectorXd::Ones(kN);
    w.tail(nUnselected).setConstant(30.0);
    const double ratio = 1.0 / nave;
    if (dense) {
        for (int j = 0; j < kN; ++j)
            for (int k = 0; k <= j; ++k) {
                const double expected = ratio * w[j] * w[k] * ((j == k ? diag[j] : 0.0) + 0.1);
                // condition() rebuilds the matrix from its float eigen decomposition, as MNE-C does.
                MNE_VERIFY(std::abs(fit.noise->data(j, k) - expected) < 1e-5 * expected);
                MNE_COMPARE(fit.noise->data(k, j), fit.noise->data(j, k));
            }
        MNE_COMPARE(fit.noise->eig.size(), kN);
        MNE_VERIFY(fit.noise->eig.minCoeff() > 0.0);
    } else {
        const VectorXd expected = ratio * w.cwiseProduct(w).cwiseProduct(diag);
        MNE_VERIFY((fit.noise->data.col(0) - expected).cwiseAbs().maxCoeff() < 1e-12);
        MNE_VERIFY((fit.whitener.diagonal() - expected.cwiseSqrt().cwiseInverse()).cwiseAbs().maxCoeff() < 1e-9);
    }
    // The original stays untouched for the next selection.
    MNE_COMPARE(fit.noise_orig->dim, kN);
    MNE_VERIFY(dense || (fit.noise_orig->data.col(0) - diag).cwiseAbs().maxCoeff() == 0.0);

    // Without a selection, nave alone rescales the original.
    MNE_COMPARE(DipoleFitData::select_dipole_fit_noise_cov(&fit, &meas, 2 * nave, nullptr), 0);
    MNE_COMPARE(fit.nave, 2 * nave);
}

//=============================================================================================================

void TestDipoleFitPython::rejectsMissingInput()
{
    DipoleFitSettings settings;
    settings.measname = mne::utf8_from_path(m_dir.file_path("does-not-exist-ave.fif"));
    settings.include_meg = true;
    settings.dipname = mne::utf8_from_path(m_dir.file_path("none.dat"));
    settings.checkIntegrity();
    DipoleFit fit(&settings);
    MNE_COMPARE(fit.calculateFit().size(), 0);

    // A library caller needs no output file: the fit, SSP of the data included, is returned
    DipoleFitSettings noOutput;
    noOutput.measname = m_synthAve;
    noOutput.include_meg = true;
    noOutput.guess_mindist = 0.0f;
    noOutput.tmin = 0.0f;
    noOutput.checkIntegrity();
    MNE_COMPARE(noOutput.projnames, std::vector<std::string>{m_synthAve});
    DipoleFit noOutputFit(&noOutput);
    const Dipole set = noOutputFit.calculateFit();
    MNE_COMPARE(set.size(), m_fit.size());
    for (int i = 0; i < set.size(); ++i)
        MNE_COMPARE(set[i].rd, m_fit[i].rd);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestDipoleFitPython, MNE_TEST_DATA(forwardFieldMatches), MNE_TEST_DATA(bemForwardMatches), MNE_TEST_DATA(compensatedFieldMatches), MNE_TEST_DATA(readsNoiseCov), MNE_TEST_DATA(fitMatches), MNE_TEST_DATA(rawFitMatches), MNE_TEST(surfaceGuessesFitMatches), MNE_TEST_DATA(sphereGuessGrid), MNE_TEST(guessesFromFile), MNE_TEST(fitsOneTimePoint), MNE_TEST(fitsMagneticDipole), MNE_TEST(printsFields), MNE_TEST(commandLine), MNE_TEST_DATA(commandLineRejects), MNE_TEST_DATA(selectsNoiseCov), MNE_TEST(rejectsMissingInput))
