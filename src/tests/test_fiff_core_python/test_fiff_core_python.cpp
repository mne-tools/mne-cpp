//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fiff_core_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Cross validates FIFF averaging, rejection, SSP, compensation and transforms against mne-python.
 *
 * These are the FIFF routines whose mistakes look like data: an average built
 * from the wrong epochs, an SSP vector spanning the wrong subspace or a
 * compensator with its reference columns swapped all produce plausible output.
 * Every expected value here comes from mne-python (1.x, ../mne-python) run on
 * the same files, never from MNE-CPP itself.
 *
 * Averages and rejection (sample_audvis_trunc_raw.fif, events from
 * mne.find_events(raw, 'STI 014'), tmin -0.1 s, tmax 0.2 s, proj=False):
 *
 *   e = mne.Epochs(raw, ev, event_id=code, tmin=-0.1, tmax=0.2, proj=False,
 *                  baseline=bl, reject=rej, flat=flat, preload=True)
 *   d = e.get_data();  d = np.abs(d) if do_abs else d
 *   [np.abs(d.mean(0)[types == t]).sum() for t in (grad, mag, eeg, eog)]
 *
 * SSP vectors (same epochs, raw.del_proj()):
 *
 *   mne.compute_proj_epochs(e, n_grad=2, n_mag=1, n_eeg=1)
 *
 * Compensators: mne._fiff.compensator.make_compensator on a synthetic
 * two-MEG / two-reference info whose compensation columns are listed in the
 * opposite order to the channels, so a reader that ignores column names fails.
 *
 * Evoked reading: mne.read_evokeds(sample_audvis-ave.fif, condition=...,
 * baseline=..., proj=...). Transforms: the FIFF_COORD_TRANS tags of
 * all-trans.fif read with mne._fiff.tag.read_tag.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/temporary_directory.h>
#include <mne/base/log.h>
#include <mne/core/channel_name.h>
#include <mne/core/raw.h>
#include <mne/base/string_utils.h>
#include <mne/core/evoked.h>
#include <mne/core/average_description.h>
#include <mne/core/evoked_set.h>
#include <mne/core/projection.h>
#include <mne/core/info.h>
#include <mne/core/compensation.h>
#include <mne/core/transform.h>
#include <mne/core/transform_set.h>
#include <mne/math/linalg_kernels.h>
#include <mne/math/matrix.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_sparse_matrix.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/events.h>
#include <mne/io/fiff/fiff_events_io.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <iterator>
#include <string>
#include <cstdint>
#include <format>
#include <array>
#include <clocale>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <cstring>
#include <fstream>
#include <map>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================

namespace
{

enum class ChType
{
    Grad,
    Mag,
    Eeg,
    Eog,
    Other
};

ChType chType(const ChannelInfo& ch)
{
    if (ch.kind == FIFFV_MEG_CH) {
        return ch.unit == FIFF_UNIT_T ? ChType::Mag : ChType::Grad;
    }
    if (ch.kind == FIFFV_EEG_CH) {
        return ChType::Eeg;
    }
    if (ch.kind == FIFFV_EOG_CH) {
        return ChType::Eog;
    }
    return ChType::Other;
}

double absSum(const MatrixXd& data, const Info& info, ChType type)
{
    double sum = 0.0;
    for (int c = 0; c < info.nchan; ++c) {
        if (chType(info.chs[c]) == type) {
            sum += data.row(c).cwiseAbs().sum();
        }
    }
    return sum;
}

bool relClose(double actual, double expected, double tol)
{
    return std::fabs(actual - expected) <= tol * std::fabs(expected);
}

std::string mismatch(const std::string& what, double actual, double expected)
{
    return std::format("{} is {:.17g}, mne-python says {:.17g}", what, actual, expected);
}

/** @p a followed by @p b. */
std::vector<double> joined(std::vector<double> a, const std::vector<double>& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

Evoked::Condition condition(const Evoked::Condition& setno)
{
    return setno;
}

// A rejection setting with every limit off; each test row switches one on.
RejectionParams noRejection()
{
    RejectionParams rej;
    rej.megGradReject = 0.0f;
    rej.megMagReject = 0.0f;
    rej.eegReject = 0.0f;
    rej.eogReject = 0.0f;
    rej.ecgReject = 0.0f;
    return rej;
}

ChannelInfo makeChannel(const std::string& name, int kind, int unit)
{
    ChannelInfo ch;
    ch.ch_name = name;
    ch.kind = kind;
    ch.unit = unit;
    return ch;
}

Info makeInfo(const std::vector<ChannelInfo>& chs)
{
    Info info;
    info.chs = chs;
    for (const ChannelInfo& ch : chs) {
        info.ch_names.push_back(ch.ch_name);
    }
    info.nchan = static_cast<int>(chs.size());
    return info;
}

Compensation makeComp(int kind, const MatrixXd& data)
{
    // Column order deliberately reversed relative to the channel list.
    Compensation comp;
    comp.kind = kind;
    comp.ctfkind = kind;
    comp.data = NamedMatrix(2, 2, {"MEG1", "MEG2"}, {"REF2", "REF1"}, data);
    return comp;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestFiffCorePython
 *
 * @brief Checks FIFF averaging, rejection, SSP, compensation and transforms against mne-python.
 */
class TestFiffCorePython
{
public:
    TestFiffCorePython() = default;

private:
    static std::string dataPath(const std::string& file);
    MatrixXi events(bool withBoundaryEvents) const;

    std::unique_ptr<Raw> m_raw;

public:
    void initTestCase();

    void computeAverages_matchPython_data();
    void computeAverages_matchPython();
    void computeAverages_rejection_data();
    void computeAverages_rejection();
    void computeAverages_noMatchingEvents();
    void checkArtifacts_reason_data();
    void checkArtifacts_reason();
    void checkArtifacts_skipsBadChannels();

    void computeFromRaw_matchesPython();
    void computeFromRaw_withRejection();
    void computeFromRaw_invalidInput();
    void computeFromEvoked_matchesPython();

    void makeCompensator_matchesPython_data();
    void makeCompensator_matchesPython();
    void makeCompensator_errors();

    void readEvoked_selection_data();
    void readEvoked_selection();
    void readEvoked_invalidSelector_data();
    void readEvoked_invalidSelector();

    void readTransformFromNode_data();
    void readTransformFromNode();
    void readTransform_fromFile();
    void readTransformAscii_errors_data();
    void readTransformAscii_errors();
    void combine_orientations_data();
    void combine_orientations();
    void applyTrans_withoutMove();
    void transSet_headToMniMatchesPython();
    void events_matchPython();
    void eventUtilities_matchPython();
    void channelTypes_matchPython();

    void sparse_createAndConvert();
};

//=============================================================================================================
// DEFINE METHODS
//=============================================================================================================

std::string TestFiffCorePython::dataPath(const std::string& file)
{
    return mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/" + file;
}

//=============================================================================================================

MatrixXi TestFiffCorePython::events(bool withBoundaryEvents) const
{
    // mne.find_events(raw, stim_channel='STI 014') on the truncated file.
    static const int ev[][3] = {
        {13988, 0, 2}, {14172, 0, 3}, {14385, 0, 1}, {14609, 0, 4}, {14826, 0, 2}, {15012, 0, 3}, {15225, 0, 1}, {15419, 0, 4}, {15620, 0, 2}, {15832, 0, 3}, {16050, 0, 1}, {16259, 0, 4}, {16467, 0, 2}, {16662, 0, 3}, {16856, 0, 1}, {17044, 0, 5}, {17266, 0, 2}, {17324, 0, 32}, {17478, 0, 3}, {17714, 0, 1}, {17925, 0, 4}, {18105, 0, 2}, {18288, 0, 3}, {18503, 0, 1}, {18730, 0, 4}};
    const int n = static_cast<int>(sizeof(ev) / sizeof(ev[0]));
    const int extra = withBoundaryEvents ? 3 : 0;

    MatrixXi m(n + extra, 3);
    for (int k = 0; k < n; ++k) {
        m.row(k) << ev[k][0], ev[k][1], ev[k][2];
    }
    if (withBoundaryEvents) {
        // Matching code but the epoch would start before the first sample or
        // end after the last; mne-python drops these as well. The third has a
        // non-zero "from" value and must not match code 1.
        m.row(n) << m_raw->first_samp + 5, 0, 1;
        m.row(n + 1) << m_raw->last_samp - 5, 0, 1;
        m.row(n + 2) << 16000, 4, 1;
    }
    return m;
}

//=============================================================================================================

void TestFiffCorePython::initTestCase()
{
    if (!std::filesystem::exists(mne::path_from_utf8(dataPath("sample_audvis_trunc_raw.fif")))) {
        MNE_SKIP("Sample test data not found");
    }
    m_raw = std::make_unique<Raw>(read_raw_fif(dataPath("sample_audvis_trunc_raw.fif")).value());

    MNE_COMPARE(m_raw->info.nchan, 376);
    MNE_COMPARE(static_cast<int>(m_raw->first_samp), 12900);
    MNE_COMPARE(static_cast<int>(m_raw->last_samp), 18906);
    // No projector or compensator is installed, which is what proj=False means.
    MNE_COMPARE(static_cast<int>(m_raw->proj.size()), 0);
}

//=============================================================================================================

void TestFiffCorePython::computeAverages_matchPython_data()
{
    mne::test::add_column<int>("code");
    mne::test::add_column<bool>("baseline");
    mne::test::add_column<bool>("doAbs");
    mne::test::add_column<double>("grad");
    mne::test::add_column<double>("mag");
    mne::test::add_column<double>("eeg");
    mne::test::add_column<double>("eog");

    mne::test::new_row("aud-l plain") << 1 << false << false << 1.0071375322971006e-07 << 4.419943890863303e-09 << 0.039009357816091036 << 0.000689015327040032;
    mne::test::new_row("aud-l baseline") << 1 << true << false << 3.625796094836916e-08 << 1.1246665139056523e-09 << 0.01710476364130062 << 0.00022118756323667127;
    mne::test::new_row("aud-l baseline abs") << 1 << true << true << 7.872563806447826e-08 << 2.3966434954395303e-09 << 0.034932056143893435 << 0.00038425695284339574;
    mne::test::new_row("vis-l plain") << 3 << false << false << 1.0443307473480142e-07 << 4.186355765602038e-09 << 0.03786550526292529 << 0.0006912953418145514;
    mne::test::new_row("vis-l baseline") << 3 << true << false << 3.7188938399722607e-08 << 9.740110443119243e-10 << 0.019395336274731452 << 0.00015702868829346048;
    mne::test::new_row("vis-l baseline abs") << 3 << true << true << 7.83372167252829e-08 << 2.259103426938715e-09 << 0.03685752241140259 << 0.0003283812231836086;
}

//=============================================================================================================

void TestFiffCorePython::computeAverages_matchPython()
{
    MNE_FETCH(int, code);
    MNE_FETCH(bool, baseline);
    MNE_FETCH(bool, doAbs);
    MNE_FETCH(double, grad);
    MNE_FETCH(double, mag);
    MNE_FETCH(double, eeg);
    MNE_FETCH(double, eog);

    AverageCategory cat;
    cat.comment = std::format("code {}", code);
    cat.events = {static_cast<unsigned int>(code)};
    cat.tmin = -0.1f;
    cat.tmax = 0.2f;
    cat.doBaseline = baseline;
    cat.bmin = -0.1f;
    cat.bmax = 0.0f;
    cat.doAbs = doAbs;

    AverageDescription desc;
    desc.comment = "oracle";
    desc.categories.push_back(cat);
    desc.rej = noRejection();

    std::string log;
    const EvokedSet set = EvokedSet::computeAverages(*m_raw, desc, events(true), log);
    MNE_COMPARE(set.evoked.size(), 1);
    const Evoked& e = set.evoked.front();

    // Six epochs: the two out-of-range events and the one with a non-zero
    // "from" value are dropped, exactly as mne-python drops them.
    MNE_COMPARE(static_cast<int>(e.nave), 6);
    MNE_COMPARE(e.first, -30);
    MNE_COMPARE(e.last, 60);
    MNE_COMPARE(static_cast<int>(e.data.cols()), 91);
    MNE_COMPARE(static_cast<int>(e.times.size()), 91);

    // The log once printed the literal text "%.1f" because printf
    // placeholders were handed to std::string::arg.
    MNE_VERIFY2(log.contains("t = -100.0 ... 200.0 ms"), log.substr(0, 200).c_str());
    MNE_VERIFY(!log.contains("%."));

    // Both sides average the same float32 samples in double precision, so the
    // only difference is summation order: they agree to ~1e-15 relative. 1e-9
    // leaves room for platform BLAS differences while a single misplaced
    // epoch or a one-sample window shift moves these sums by more than 1e-3.
    const double tol = 1e-9;
    MNE_VERIFY2(relClose(absSum(e.data, e.info, ChType::Grad), grad, tol), mismatch("grad", absSum(e.data, e.info, ChType::Grad), grad));
    MNE_VERIFY2(relClose(absSum(e.data, e.info, ChType::Mag), mag, tol), mismatch("mag", absSum(e.data, e.info, ChType::Mag), mag));
    MNE_VERIFY2(relClose(absSum(e.data, e.info, ChType::Eeg), eeg, tol), mismatch("eeg", absSum(e.data, e.info, ChType::Eeg), eeg));
    MNE_VERIFY2(relClose(absSum(e.data, e.info, ChType::Eog), eog, tol), mismatch("eog", absSum(e.data, e.info, ChType::Eog), eog));
}

//=============================================================================================================

void TestFiffCorePython::computeAverages_rejection_data()
{
    // Thresholds were chosen between the per-epoch peak-to-peak values that
    // mne-python reports for the six code-1 epochs, at least 0.2% away from
    // any of them, so each row keeps a different subset: grad 35.4 to 62.7 pT/m, mag 1.83 to 2.97 pT, EEG 43.6 to
    // 53.4 uV, EOG 11.2 to 23.3 uV (largest per epoch; the smallest for the flat rows). mne-python keeps epochs
    // [10, 19], [10, 14, 19], [2, 10, 14, 23], [6, 10, 23], [2, 6, 23], [2, 6, 10, 23], [2, 6, 14, 19, 23] and
    // [2, 6, 14, 19] of the events from mne.find_events.
    mne::test::add_column<std::string>("field");
    mne::test::add_column<float>("limit");
    mne::test::add_column<int>("nave");
    mne::test::add_column<double>("eeg");

    mne::test::new_row("grad reject") << "megGradReject" << 4e-11f << 2 << 0.04116207980578388;
    mne::test::new_row("mag reject") << "megMagReject" << 2.3e-12f << 3 << 0.040429499658958985;
    mne::test::new_row("eeg reject") << "eegReject" << 5.24e-5f << 4 << 0.038918953205795956;
    mne::test::new_row("eog reject") << "eogReject" << 1.7e-5f << 3 << 0.04839169606471716;
    mne::test::new_row("grad flat") << "megGradFlat" << 1.05e-11f << 3 << 0.0477672394289019;
    mne::test::new_row("mag flat") << "megMagFlat" << 8.2e-13f << 4 << 0.039483591884803916;
    mne::test::new_row("eeg flat") << "eegFlat" << 1.6e-5f << 5 << 0.043256573602036406;
    mne::test::new_row("eog flat") << "eogFlat" << 1.4e-5f << 4 << 0.03922663824980609;
}

//=============================================================================================================

void TestFiffCorePython::computeAverages_rejection()
{
    MNE_FETCH(std::string, field);
    MNE_FETCH(float, limit);
    MNE_FETCH(int, nave);
    MNE_FETCH(double, eeg);

    RejectionParams rej = noRejection();
    const std::map<std::string, float*> fields{
        {"megGradReject", &rej.megGradReject}, {"megMagReject", &rej.megMagReject}, {"eegReject", &rej.eegReject}, {"eogReject", &rej.eogReject}, {"megGradFlat", &rej.megGradFlat}, {"megMagFlat", &rej.megMagFlat}, {"eegFlat", &rej.eegFlat}, {"eogFlat", &rej.eogFlat}};
    MNE_VERIFY(fields.contains(field));
    *fields.at(field) = limit;

    AverageCategory cat;
    cat.comment = "aud-l";
    cat.events = {1u};
    cat.tmin = -0.1f;
    cat.tmax = 0.2f;

    AverageDescription desc;
    desc.categories.push_back(cat);
    desc.rej = rej;

    std::string log;
    const EvokedSet set = EvokedSet::computeAverages(*m_raw, desc, events(false), log);
    const Evoked& e = set.evoked.front();

    MNE_COMPARE(static_cast<int>(e.nave), nave);
    int omitted = 0;
    for (auto at = log.find("[omit]"); at != std::string::npos; at = log.find("[omit]", at + 1)) {
        ++omitted;
    }
    MNE_COMPARE(omitted, 6 - nave);
    MNE_VERIFY(!log.contains("%."));

    const double sum = absSum(e.data, e.info, ChType::Eeg);
    MNE_VERIFY2(relClose(sum, eeg, 1e-9), mismatch("eeg", sum, eeg));
}

//=============================================================================================================

void TestFiffCorePython::computeAverages_noMatchingEvents()
{
    // A category nothing matches still yields an evoked entry, with nave 0 and
    // zero data, rather than a division by zero.
    AverageCategory cat;
    cat.events = {99u};
    cat.tmin = -0.1f;
    cat.tmax = 0.2f;

    AverageDescription desc;
    desc.categories.push_back(cat);

    std::string log;
    const EvokedSet set = EvokedSet::computeAverages(*m_raw, desc, events(false), log);
    MNE_COMPARE(set.evoked.size(), 1);
    MNE_COMPARE(static_cast<int>(set.evoked.front().nave), 0);
    MNE_COMPARE(set.evoked.front().data.cwiseAbs().sum(), 0.0);
    MNE_VERIFY(log.contains("nave = 0"));
}

//=============================================================================================================

void TestFiffCorePython::checkArtifacts_reason_data()
{
    mne::test::add_column<int>("kind");
    mne::test::add_column<int>("unit");
    mne::test::add_column<double>("pp");
    mne::test::add_column<std::string>("field");
    mne::test::add_column<float>("limit");
    mne::test::add_column<std::string>("reason");

    mne::test::new_row("mag reject") << FIFFV_MEG_CH << FIFF_UNIT_T << 5e-12 << "megMagReject" << 4e-12f << "X : 5000.0 fT > 4000.0 fT";
    mne::test::new_row("mag flat") << FIFFV_MEG_CH << FIFF_UNIT_T << 1e-15 << "megMagFlat" << 2e-15f << "X : 1.0 fT < 2.0 fT (flat)";
    mne::test::new_row("grad reject") << FIFFV_MEG_CH << FIFF_UNIT_T_M << 3e-10 << "megGradReject" << 2e-10f << "X : 3000.0 fT/cm > 2000.0 fT/cm";
    mne::test::new_row("grad flat") << FIFFV_MEG_CH << FIFF_UNIT_T_M << 1e-14 << "megGradFlat" << 2e-14f << "X : 0.1 fT/cm < 0.2 fT/cm (flat)";
    mne::test::new_row("eeg reject") << FIFFV_EEG_CH << FIFF_UNIT_V << 2e-4 << "eegReject" << 1e-4f << "X : 200.0 uV > 100.0 uV";
    mne::test::new_row("eeg flat") << FIFFV_EEG_CH << FIFF_UNIT_V << 1e-7 << "eegFlat" << 1e-6f << "X : 0.1 uV < 1.0 uV (flat)";
    mne::test::new_row("eog reject") << FIFFV_EOG_CH << FIFF_UNIT_V << 3e-4 << "eogReject" << 1.5e-4f << "X : 300.0 uV > 150.0 uV (EOG)";
    mne::test::new_row("eog flat") << FIFFV_EOG_CH << FIFF_UNIT_V << 1e-7 << "eogFlat" << 1e-6f << "X : EOG flat";
    mne::test::new_row("ecg reject") << FIFFV_ECG_CH << FIFF_UNIT_V << 2e-3 << "ecgReject" << 1e-3f << "X : 2.00 mV > 1.00 mV (ECG)";
    mne::test::new_row("ecg flat") << FIFFV_ECG_CH << FIFF_UNIT_V << 1e-7 << "ecgFlat" << 1e-6f << "X : ECG flat";
    mne::test::new_row("stim ignored") << FIFFV_STIM_CH << FIFF_UNIT_V << 5.0 << "eegReject" << 1e-6f << "";
}

//=============================================================================================================

void TestFiffCorePython::checkArtifacts_reason()
{
    MNE_FETCH(int, kind);
    MNE_FETCH(int, unit);
    MNE_FETCH(double, pp);
    MNE_FETCH(std::string, field);
    MNE_FETCH(float, limit);
    MNE_FETCH(std::string, reason);

    const Info info = makeInfo({makeChannel("X", kind, unit)});
    mne::Matrix<double> epoch(1, 10);
    epoch[0, 3] = pp;

    RejectionParams rej = noRejection();
    const std::map<std::string, float*> fields{
        {"megGradReject", &rej.megGradReject}, {"megMagReject", &rej.megMagReject}, {"eegReject", &rej.eegReject}, {"eogReject", &rej.eogReject}, {"ecgReject", &rej.ecgReject}, {"megGradFlat", &rej.megGradFlat}, {"megMagFlat", &rej.megMagFlat}, {"eegFlat", &rej.eegFlat}, {"eogFlat", &rej.eogFlat}, {"ecgFlat", &rej.ecgFlat}};
    MNE_VERIFY(fields.contains(field));
    *fields.at(field) = limit;

    std::string actual;
    const bool clean = EvokedSet::checkArtifacts(epoch, info, {}, rej, actual);
    MNE_COMPARE(clean, reason.empty());
    MNE_COMPARE(actual, reason);
}

//=============================================================================================================

void TestFiffCorePython::checkArtifacts_skipsBadChannels()
{
    const Info info = makeInfo({makeChannel("EEG1", FIFFV_EEG_CH, FIFF_UNIT_V), makeChannel("EEG2", FIFFV_EEG_CH, FIFF_UNIT_V)});
    mne::Matrix<double> epoch(2, 10);
    epoch[0, 2] = 1.0; // far beyond any limit, but on a bad channel
    epoch[1, 2] = 1e-6;

    RejectionParams rej = noRejection();
    rej.eegReject = 1e-4f;

    std::string reason;
    MNE_VERIFY(EvokedSet::checkArtifacts(epoch, info, {"EEG1"}, rej, reason));
    MNE_VERIFY(!EvokedSet::checkArtifacts(epoch, info, {}, rej, reason));
    MNE_VERIFY(reason.starts_with("EEG1 : "));
}

//=============================================================================================================

void TestFiffCorePython::computeFromRaw_matchesPython()
{
    const std::vector<Projection> projs = Projection::compute_from_raw(*m_raw, events(true), 1, -0.1f, 0.2f, 2, 1, 1);
    MNE_COMPARE(projs.size(), 4);

    // mne.compute_proj_epochs(e, n_grad=2, n_mag=1, n_eeg=1): absolute sum of
    // each vector, its peak channel and the peak magnitude. Sign is arbitrary
    // for an SVD, so only magnitudes are compared. Bad channels are excluded
    // on both sides (203 gradiometers, 59 EEG).
    struct Expected
    {
        const char* desc;
        double absSum;
        const char* peakName;
        double peak;
    };
    const Expected expected[] = {
        {"PCA-grad-v1", 10.091097564301108, "MEG 1823", 0.2501957576044427},
        {"PCA-grad-v2", 10.190314393972283, "MEG 1032", 0.48101060726726025},
        {"PCA-mag-v1", 8.580154535344956, "MEG 2011", 0.19903630986928558},
        {"PCA-eeg-v1", 6.735075674238848, "EEG 008", 0.30820096830837057},
    };

    // The smallest singular-value gap mne-python reports for these vectors is
    // 1.06 (second gradiometer component), so float-level noise in the data
    // moves a vector by ~1e-12. 1e-6 is far above that and far below the 1.3%
    // change that centring the data before the SVD used to cause.
    for (int i = 0; i < 4; ++i) {
        const Projection& p = projs.at(i);
        MNE_COMPARE(p.desc, std::string(expected[i].desc));
        MNE_COMPARE(p.kind, FIFFV_PROJ_ITEM_FIELD);
        MNE_VERIFY(!p.active);

        // As mne-python: the vector over the good channels of its type only (204 - 1 gradiometers, 102
        // magnetometers, 60 - 1 EEG channels)
        const RowVectorXd v = p.data.data.row(0);
        MNE_COMPARE(static_cast<int>(v.size()), i < 2 ? 203 : i == 2 ? 102
                                                                     : 59);
        MNE_COMPARE(static_cast<int>(p.data.col_names.size()), static_cast<int>(v.size()));
        MNE_VERIFY2(std::fabs(v.norm() - 1.0) < 1e-12, "projection vector is not unit length");

        Index peakIdx = 0;
        const double peak = v.cwiseAbs().maxCoeff(&peakIdx);
        MNE_COMPARE(p.data.col_names.at(static_cast<std::size_t>(peakIdx)), std::string(expected[i].peakName));
        MNE_VERIFY2(relClose(v.cwiseAbs().sum(), expected[i].absSum, 1e-6), mismatch(p.desc + " abs sum", v.cwiseAbs().sum(), expected[i].absSum));
        MNE_VERIFY2(relClose(peak, expected[i].peak, 1e-6), mismatch(p.desc + " peak", peak, expected[i].peak));

        // Bad channels must not take part in the projection.
        for (const std::string& bad : m_raw->info.bads) {
            MNE_VERIFY(!mne::has_channel(p.data.col_names, bad));
        }
    }

    // The two gradiometer vectors span a two dimensional subspace.
    MNE_VERIFY(std::fabs(projs[0].data.data.row(0).dot(projs[1].data.data.row(0))) < 1e-12);
}

//=============================================================================================================

void TestFiffCorePython::computeFromRaw_withRejection()
{
    // mne-python with reject=dict(eeg=5.24e-5) keeps four of the six epochs (EEG peak-to-peak 43.6 to 53.4 uV):
    // mne.compute_proj_epochs(e, n_grad=0, n_mag=0, n_eeg=1)
    const std::vector<Projection> projs = Projection::compute_from_raw(*m_raw, events(false), 1, -0.1f, 0.2f, 0, 0, 1, {{"eeg", 5.24e-5}});
    MNE_COMPARE(projs.size(), 1);

    const RowVectorXd v = projs.front().data.data.row(0);
    Index peakIdx = 0;
    const double peak = v.cwiseAbs().maxCoeff(&peakIdx);
    MNE_COMPARE(projs.front().data.col_names.at(static_cast<std::size_t>(peakIdx)), std::string("EEG 008"));
    MNE_VERIFY2(relClose(v.cwiseAbs().sum(), 6.897932646721715, 1e-6), mismatch("abs sum", v.cwiseAbs().sum(), 6.897932646721715));
    MNE_VERIFY2(relClose(peak, 0.30228902469573343, 1e-6), mismatch("peak", peak, 0.30228902469573343));
}

//=============================================================================================================

void TestFiffCorePython::computeFromRaw_invalidInput()
{
    // Reversed window.
    MNE_VERIFY(Projection::compute_from_raw(*m_raw, events(false), 1, 0.2f, -0.1f, 1, 1, 1).empty());
    // No epoch matches.
    MNE_VERIFY(Projection::compute_from_raw(*m_raw, events(false), 99, -0.1f, 0.2f, 1, 1, 1).empty());
    // Every epoch rejected.
    MNE_VERIFY(Projection::compute_from_raw(*m_raw, events(false), 1, -0.1f, 0.2f, 1, 1, 1, {{"mag", 1e-18}}).empty());
    // Nothing requested.
    MNE_VERIFY(Projection::compute_from_raw(*m_raw, events(false), 1, -0.1f, 0.2f, 0, 0, 0).empty());
}

//=============================================================================================================

void TestFiffCorePython::computeFromEvoked_matchesPython()
{
    // Reference values produced by mne.compute_proj_evoked(ev, n_grad=2, n_mag=1, n_eeg=2) on
    // condition 0 of sample_audvis-ave.fif read with proj=False: peak channel, |peak| and |first
    // good channel of the type|; signs are arbitrary for an SVD.
    const Evoked evoked = read_evoked(mne::path_from_utf8(dataPath("sample_audvis-ave.fif")), 0, {}, false).value();
    const std::vector<Projection> projs = Projection::compute_from_evoked(evoked, 2, 1, 2);
    MNE_COMPARE(projs.size(), 5);

    struct Expected
    {
        const char* desc;
        const char* peakName;
        double peak;
        const char* firstName;
        double first;
    };
    const Expected expected[] = {
        {"planar--0.200-0.499-PCA-01", "MEG 1823", 0.247146315570, "MEG 0113", 0.115274939637},
        {"planar--0.200-0.499-PCA-02", "MEG 1332", 0.288624288516, "MEG 0113", 0.052683115472},
        {"axial--0.200-0.499-PCA-01", "MEG 0321", 0.238183090399, "MEG 0111", 0.143120360319},
        {"eeg--0.200-0.499-PCA-01", "EEG 008", 0.405921365810, "EEG 001", 0.152191442197},
        {"eeg--0.200-0.499-PCA-02", "EEG 060", 0.255398662153, "EEG 001", 0.061448154221},
    };
    for (int i = 0; i < 5; ++i) {
        const Projection& p = projs.at(i);
        MNE_COMPARE(p.desc, std::string(expected[i].desc));
        MNE_VERIFY(!p.active);
        const RowVectorXd v = p.data.data.row(0);
        Index peakIdx = 0;
        const double peak = v.cwiseAbs().maxCoeff(&peakIdx);
        MNE_COMPARE(p.data.col_names.at(static_cast<std::size_t>(peakIdx)), std::string(expected[i].peakName));
        MNE_VERIFY2(relClose(peak, expected[i].peak, 1e-6), mismatch(p.desc + " peak", peak, expected[i].peak));
        const double first = std::fabs(v(mne::index_of(p.data.col_names, expected[i].firstName)));
        MNE_VERIFY2(relClose(first, expected[i].first, 1e-6), mismatch(p.desc + " first", first, expected[i].first));
        for (const std::string& bad : evoked.info.bads) {
            MNE_VERIFY(!mne::has_channel(p.data.col_names, bad));
        }
    }
}

//=============================================================================================================

void TestFiffCorePython::makeCompensator_matchesPython_data()
{
    mne::test::add_column<int>("from");
    mne::test::add_column<int>("to");
    mne::test::add_column<bool>("exclude");
    mne::test::add_column<std::vector<double>>("expected");

    // Rows of mne._fiff.compensator.make_compensator(info, from_, to, exclude).
    // The reference rows of C are zero, so mne-python's inv(I - C1) equals
    // MNE-CPP's (I + C1) exactly; 1e-15 absolute only absorbs rounding.
    const std::vector<double> refRows{0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0};
    mne::test::new_row("0 -> 1") << 0 << 1 << false << joined({1.0, 0.0, -0.2, -0.1, 0.0, 1.0, -0.4, -0.3}, refRows);
    mne::test::new_row("0 -> 3") << 0 << 3 << false << joined({1.0, 0.0, 0.1, -0.5, 0.0, 1.0, -0.05, -0.2}, refRows);
    mne::test::new_row("1 -> 0") << 1 << 0 << false << joined({1.0, 0.0, 0.2, 0.1, 0.0, 1.0, 0.4, 0.3}, refRows);
    mne::test::new_row("3 -> 0") << 3 << 0 << false << joined({1.0, 0.0, -0.1, 0.5, 0.0, 1.0, 0.05, 0.2}, refRows);
    mne::test::new_row("1 -> 3") << 1 << 3 << false << joined({1.0, 0.0, 0.30000000000000004, -0.4, 0.0, 1.0, 0.35000000000000003, 0.09999999999999998}, refRows);
    mne::test::new_row("3 -> 1") << 3 << 1 << false << joined({1.0, 0.0, -0.30000000000000004, 0.4, 0.0, 1.0, -0.35000000000000003, -0.09999999999999998}, refRows);
    mne::test::new_row("1 -> 3 exclude refs") << 1 << 3 << true << std::vector<double>{1.0, 0.0, 0.30000000000000004, -0.4, 0.0, 1.0, 0.35000000000000003, 0.09999999999999998};
}

//=============================================================================================================

void TestFiffCorePython::makeCompensator_matchesPython()
{
    MNE_FETCH(int, from);
    MNE_FETCH(int, to);
    MNE_FETCH(bool, exclude);
    MNE_FETCH(std::vector<double>, expected);

    Info info = makeInfo({makeChannel("MEG1", FIFFV_MEG_CH, FIFF_UNIT_T), makeChannel("MEG2", FIFFV_MEG_CH, FIFF_UNIT_T), makeChannel("REF1", FIFFV_REF_MEG_CH, FIFF_UNIT_T), makeChannel("REF2", FIFFV_REF_MEG_CH, FIFF_UNIT_T)});
    info.comps.push_back(makeComp(1, (MatrixXd(2, 2) << 0.1, 0.2, 0.3, 0.4).finished()));
    info.comps.push_back(makeComp(3, (MatrixXd(2, 2) << 0.5, -0.1, 0.2, 0.05).finished()));

    Compensation comp;
    MNE_VERIFY(info.make_compensator(from, to, comp, exclude));

    const MatrixXd& m = comp.data.data;
    MNE_COMPARE(static_cast<int>(m.rows()), static_cast<int>(expected.size() / 4));
    MNE_COMPARE(static_cast<int>(m.cols()), 4);
    for (int r = 0; r < m.rows(); ++r) {
        for (int c = 0; c < 4; ++c) {
            MNE_VERIFY2(std::fabs(m(r, c) - expected.at(r * 4 + c)) < 1e-15, std::format("({},{}) is {:.17g}, mne-python says {:.17g}", r, c, m(r, c), expected.at(r * 4 + c)));
        }
    }
}

//=============================================================================================================

void TestFiffCorePython::makeCompensator_errors()
{
    const std::vector<ChannelInfo> chs{makeChannel("MEG1", FIFFV_MEG_CH, FIFF_UNIT_T), makeChannel("MEG2", FIFFV_MEG_CH, FIFF_UNIT_T), makeChannel("REF1", FIFFV_REF_MEG_CH, FIFF_UNIT_T), makeChannel("REF2", FIFFV_REF_MEG_CH, FIFF_UNIT_T)};
    Info info = makeInfo(chs);
    info.comps.push_back(makeComp(1, MatrixXd::Ones(2, 2)));

    Compensation comp;
    // Grade not present, on either side.
    MNE_VERIFY(!info.make_compensator(0, 2, comp));
    MNE_VERIFY(!info.make_compensator(2, 0, comp));

    // A compensation column naming a channel that is not in the data.
    Info missing = makeInfo({chs.begin(), chs.begin() + 3});
    missing.comps.push_back(makeComp(1, MatrixXd::Ones(2, 2)));
    MNE_VERIFY(!missing.make_compensator(0, 1, comp));

    // Two channels with the same name make the column ambiguous.
    std::vector<ChannelInfo> duplicated = chs;
    duplicated.push_back(makeChannel("REF1", FIFFV_REF_MEG_CH, FIFF_UNIT_T));
    Info ambiguous = makeInfo(duplicated);
    ambiguous.comps.push_back(makeComp(1, MatrixXd::Ones(2, 2)));
    MNE_VERIFY(!ambiguous.make_compensator(0, 1, comp));

    // Excluding the reference channels from a reference-only info leaves nothing.
    Info refsOnly = makeInfo({makeChannel("REF1", FIFFV_REF_MEG_CH, FIFF_UNIT_T), makeChannel("REF2", FIFFV_REF_MEG_CH, FIFF_UNIT_T)});
    Compensation refComp;
    refComp.kind = 1;
    refComp.data = NamedMatrix(1, 2, {"REF1"}, {"REF2", "REF1"}, MatrixXd::Ones(1, 2));
    refsOnly.comps.push_back(refComp);
    MNE_VERIFY(refsOnly.make_compensator(0, 1, comp, false));
    MNE_VERIFY(!refsOnly.make_compensator(0, 1, comp, true));
}

//=============================================================================================================

void TestFiffCorePython::readEvoked_selection_data()
{
    mne::test::add_column<Evoked::Condition>("setno");
    mne::test::add_column<float>("bmin");
    mne::test::add_column<float>("bmax");
    mne::test::add_column<bool>("proj");
    mne::test::add_column<int>("nave");
    mne::test::add_column<double>("sum");
    mne::test::add_column<double>("absSum");

    // mne.read_evokeds(f, condition=..., baseline=..., proj=...).
    // The file's projectors are already applied to the stored data, so
    // proj=True must leave it unchanged: projectors are idempotent.
    mne::test::new_row("by name") << Evoked::Condition(std::string("Right Auditory")) << -1.0f << -1.0f << false << 61 << 79.10733502294158 << 79.26608239688679;
    mne::test::new_row("by index") << Evoked::Condition(1) << -1.0f << -1.0f << false << 61 << 79.10733502294158 << 79.26608239688679;
    mne::test::new_row("projected") << Evoked::Condition(std::string("Right Auditory")) << -1.0f << -1.0f << true << 61 << 79.10733502294158 << 79.26608239688679;
    mne::test::new_row("baseline") << Evoked::Condition(std::string("Right Auditory")) << -0.2f << 0.0f << false << 61 << 4.109845103910902 << 142.4768634370533;
}

//=============================================================================================================

void TestFiffCorePython::readEvoked_selection()
{
    MNE_FETCH(Evoked::Condition, setno);
    MNE_FETCH(float, bmin);
    MNE_FETCH(float, bmax);
    MNE_FETCH(bool, proj);
    MNE_FETCH(int, nave);
    MNE_FETCH(double, sum);
    MNE_FETCH(double, absSum);

    const Evoked e = read_evoked(mne::path_from_utf8(dataPath("sample_audvis-ave.fif")), condition(setno), {{bmin, bmax}}, proj).value();

    MNE_COMPARE(e.comment, std::string("Right Auditory"));
    MNE_COMPARE(static_cast<int>(e.nave), nave);
    MNE_COMPARE(proj, e.proj.rows() > 0);

    // The epoch tags are float32 (relative precision ~1.2e-7); the two
    // libraries agree to ~1e-9 relative on these sums, see
    // test_core_evoked_python. The baseline row sums a signed quantity that
    // nearly cancels, so it gets the same tolerance on the abs sum but a
    // looser one on the signed sum.
    MNE_VERIFY2(relClose(e.data.cwiseAbs().sum(), absSum, 1e-7), mismatch("abs sum", e.data.cwiseAbs().sum(), absSum));
    MNE_VERIFY2(relClose(e.data.sum(), sum, 1e-6), mismatch("sum", e.data.sum(), sum));
}

//=============================================================================================================

void TestFiffCorePython::readEvoked_invalidSelector_data()
{
    mne::test::add_column<Evoked::Condition>("setno");
    mne::test::add_column<int>("aspectKind");

    mne::test::new_row("unknown name") << Evoked::Condition(std::string("No such condition")) << static_cast<int>(FIFFV_ASPECT_AVERAGE);
    mne::test::new_row("wrong aspect") << Evoked::Condition(std::string("Right Auditory")) << static_cast<int>(FIFFV_ASPECT_STD_ERR);
    mne::test::new_row("bad aspect kind") << Evoked::Condition(std::string("Right Auditory")) << 12345;
    mne::test::new_row("index too large") << Evoked::Condition(4) << static_cast<int>(FIFFV_ASPECT_AVERAGE);
    mne::test::new_row("negative index") << Evoked::Condition(-1) << static_cast<int>(FIFFV_ASPECT_AVERAGE);
}

//=============================================================================================================

void TestFiffCorePython::readEvoked_invalidSelector()
{
    MNE_FETCH(Evoked::Condition, setno);
    MNE_FETCH(int, aspectKind);

    const auto e = read_evoked(mne::path_from_utf8(dataPath("sample_audvis-ave.fif")), condition(setno), {}, false, aspectKind);
    MNE_VERIFY(!e);
    MNE_COMPARE(e.error().code, mne::ErrorCode::NotFound);
}

//=============================================================================================================

void TestFiffCorePython::readTransformFromNode_data()
{
    mne::test::add_column<int>("from");
    mne::test::add_column<int>("to");
    mne::test::add_column<bool>("found");
    mne::test::add_column<float>("tx");
    mne::test::add_column<float>("tz");

    // all-trans.fif holds device->head (1 -> 4) and MRI->head (5 -> 4).
    // Translations from read_tag; float32 on disk, so compared exactly.
    mne::test::new_row("stored direction") << FIFFV_COORD_DEVICE << FIFFV_COORD_HEAD << true << -0.006129309069365263f << 0.06474152207374573f;
    mne::test::new_row("inverse direction") << FIFFV_COORD_HEAD << FIFFV_COORD_MRI << true << -0.0031674494966864586f << 0.02888404205441475f;
    mne::test::new_row("not stored") << FIFFV_COORD_DEVICE << FIFFV_COORD_MRI << false << 0.0f << 0.0f;
}

//=============================================================================================================

void TestFiffCorePython::readTransformFromNode()
{
    MNE_FETCH(int, from);
    MNE_FETCH(int, to);
    MNE_FETCH(bool, found);
    MNE_FETCH(float, tx);
    MNE_FETCH(float, tz);

    FIFFStream stream(mne::path_from_utf8(dataPath("all-trans.fif")));
    MNE_VERIFY(stream.open());

    const auto read = read_trans(stream, stream.dirtree(), from, to);
    stream.close();

    MNE_COMPARE(read.has_value(), found);
    if (!found) {
        MNE_COMPARE(read.error().code, mne::ErrorCode::NotFound);
        return;
    }
    const mne::Transform& t = *read;
    MNE_COMPARE(t.from, from);
    MNE_COMPARE(t.to, to);

    // For the inverted case the stored matrix becomes the inverse.
    const bool stored = (from == FIFFV_COORD_DEVICE);
    const auto& m = stored ? t.trans : t.invtrans;
    MNE_COMPARE(m(0, 3), tx);
    MNE_COMPARE(m(2, 3), tz);
    MNE_VERIFY((t.trans * t.invtrans - Matrix4f::Identity()).cwiseAbs().maxCoeff() < 1e-6f);
}

//=============================================================================================================

void TestFiffCorePython::readTransform_fromFile()
{
    const std::string path = dataPath("all-trans.fif");

    // Stored as 1 -> 4; asking for 4 -> 1 must invert it.
    const mne::Transform fwd = read_trans(path, FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD).value();
    const mne::Transform inv = read_trans(path, FIFFV_COORD_HEAD, FIFFV_COORD_DEVICE).value();
    MNE_COMPARE(fwd.trans(0, 3), -0.006129309069365263f);
    MNE_COMPARE(inv.from, FIFFV_COORD_HEAD);
    MNE_COMPARE(inv.to, FIFFV_COORD_DEVICE);
    MNE_VERIFY((inv.trans - fwd.invtrans).cwiseAbs().maxCoeff() < 1e-6f);

    MNE_VERIFY(!read_trans(path, FIFFV_COORD_DEVICE, FIFFV_COORD_MRI));
    MNE_VERIFY(!read_trans(dataPath("does-not-exist.fif"), FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD));
}

//=============================================================================================================

void TestFiffCorePython::readTransformAscii_errors_data()
{
    mne::test::add_column<std::string>("content");
    mne::test::add_column<bool>("valid");

    mne::test::new_row("valid with comments") << "# head to MRI\n1 0 0 10\n0 1 0 20 # mm\n\n0 0 1 30\n0 0 0 1\n"
                                              << true;
    mne::test::new_row("three columns") << "1 0 0\n0 1 0 0\n0 0 1 0\n0 0 0 1\n"
                                        << false;
    mne::test::new_row("not a number") << "1 0 0 x\n0 1 0 0\n0 0 1 0\n0 0 0 1\n"
                                       << false;
    mne::test::new_row("only three rows") << "1 0 0 0\n0 1 0 0\n0 0 1 0\n"
                                          << false;
    mne::test::new_row("empty") << "" << false;
}

//=============================================================================================================

void TestFiffCorePython::readTransformAscii_errors()
{
    MNE_FETCH(std::string, content);
    MNE_FETCH(bool, valid);

    const mne::TemporaryDirectory dir{"test_fiff_core_python"};
    MNE_VERIFY(dir.is_valid());
    const std::string path = mne::utf8_from_path(dir.file_path("head2mri.txt"));
    {
        std::ofstream f(mne::path_from_utf8(path));
        MNE_VERIFY(f.is_open());
        f << content;
    }

    const auto read = read_trans_ascii(path, FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    MNE_COMPARE(read.has_value(), valid);
    if (valid) {
        const mne::Transform& t = *read;
        MNE_COMPARE(t.from, FIFFV_COORD_HEAD);
        MNE_COMPARE(t.to, FIFFV_COORD_MRI);
        // Translations are given in millimetres and stored in metres.
        MNE_COMPARE(t.trans(0, 3), 0.01f);
        MNE_COMPARE(t.trans(1, 3), 0.02f);
        MNE_COMPARE(t.trans(2, 3), 0.03f);
    }
}

//=============================================================================================================

void TestFiffCorePython::combine_orientations_data()
{
    mne::test::add_column<bool>("invertFirst");
    mne::test::add_column<bool>("invertSecond");
    mne::test::add_column<bool>("swap");

    for (int i = 0; i < 8; ++i) {
        const bool a = i & 1, b = i & 2, s = i & 4;
        mne::test::new_row(std::format("inv1={} inv2={} swap={}", a, b, s)) << a << b << s;
    }
}

//=============================================================================================================

void TestFiffCorePython::combine_orientations()
{
    MNE_FETCH(bool, invertFirst);
    MNE_FETCH(bool, invertSecond);
    MNE_FETCH(bool, swap);

    // device -> head and MRI -> head; whichever way round they are stored or
    // passed, device -> MRI must come out the same.
    const Matrix3f r1 = AngleAxisf(0.3f, Vector3f(0.0f, 0.0f, 1.0f)).toRotationMatrix();
    const Matrix3f r2 = AngleAxisf(-0.2f, Vector3f(1.0f, 0.0f, 0.0f)).toRotationMatrix();
    const mne::Transform devHead(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, r1, Vector3f(0.01f, -0.02f, 0.04f));
    const mne::Transform mriHead(FIFFV_COORD_MRI, FIFFV_COORD_HEAD, r2, Vector3f(-0.003f, 0.005f, 0.02f));

    const mne::Transform t1 = invertFirst ? devHead.inverted() : devHead;
    const mne::Transform t2 = invertSecond ? mriHead.inverted() : mriHead;
    const mne::Transform res = swap ? mne::Transform::combine(FIFFV_COORD_DEVICE, FIFFV_COORD_MRI, t2, t1)
                                    : mne::Transform::combine(FIFFV_COORD_DEVICE, FIFFV_COORD_MRI, t1, t2);

    MNE_COMPARE(res.from, FIFFV_COORD_DEVICE);
    MNE_COMPARE(res.to, FIFFV_COORD_MRI);

    MatrixX3f p(2, 3);
    p << 0.05f, 0.01f, -0.02f, -0.03f, 0.07f, 0.04f;
    const MatrixX3f viaHead = mriHead.apply_inverse_trans(devHead.apply_trans(p));
    MNE_VERIFY((res.apply_trans(p) - viaHead).cwiseAbs().maxCoeff() < 1e-6f);

    // Frames that cannot be chained.
    MNE_VERIFY(mne::Transform::combine(FIFFV_COORD_DEVICE, FIFFV_MNE_COORD_MNI_TAL, t1, t2).empty());
}

//=============================================================================================================

void TestFiffCorePython::applyTrans_withoutMove()
{
    // do_move = false transforms directions: rotation only, no translation.
    const Matrix3f r = AngleAxisf(0.5f, Vector3f(0.0f, 1.0f, 0.0f)).toRotationMatrix();
    const mne::Transform t(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, r, Vector3f(1.0f, 2.0f, 3.0f));

    MatrixX3f v(1, 3);
    v << 0.0f, 0.0f, 1.0f;
    const MatrixX3f rotated = t.apply_trans(v, false);
    MNE_VERIFY((rotated.row(0).transpose() - r * Vector3f(0.0f, 0.0f, 1.0f)).norm() < 1e-6f);
    MNE_VERIFY((t.apply_inverse_trans(rotated, false) - v).norm() < 1e-6f);
}

//=============================================================================================================

void TestFiffCorePython::transSet_headToMniMatchesPython()
{
    // Sample subject: COR.fif carries surface RAS -> RAS, all-trans.fif the coregistration and
    // data/sample-talairach.xfm is the subject's mri/transforms/talairach.xfm.
    const std::string corFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/mri/brain-neuromag/sets/COR.fif";
    TransformSet chain;
    MNE_COMPARE(read_trans_chain(mne::path_from_utf8(corFile), chain), 2); // head -> MRI (identity) and surface RAS -> RAS
    mne::Matrix<float> head(3, 3);
    MNE_COMPARE(chain.headToMni(head).extent(0), std::size_t{0});
    MNE_COMPARE(read_trans_chain(mne::path_from_utf8(dataPath("all-trans.fif")), chain), 1);
    const auto path = mne::path_from_utf8(FIFF_CORE_DATA_DIR "/sample-talairach.xfm");
    const auto xfm = read_xfm(path);
    MNE_VERIFY(xfm);
    // mne.transforms._read_fs_xfm (1.13.2) applied to a scanner RAS point, before conversion to metres.
    constexpr std::array<double, 4> scannerMm{30, -20, 120, 1};
    constexpr std::array<double, 4> expectedMm{32.094917, 12.751476, 130.763337, 1};
    std::array<double, 4> mniMm{};
    MNE_VERIFY(mne::linalg::matrix_vector_product<double>(mne::MatrixView<const double>(xfm->data(), 4, 4), scannerMm, mniMm));
    for (std::size_t axis = 0; axis < mniMm.size(); ++axis) {
        MNE_VERIFY(std::abs(mniMm[axis] - expectedMm[axis]) < 1e-12);
    }
    MNE_VERIFY(chain.addTalairach(read_mni_transform(path)));
    MNE_VERIFY(!chain.addTalairach(read_mni_transform(mne::path_from_utf8(corFile))));

    head[1, 0] = 0.03f;
    head[1, 1] = -0.02f;
    head[1, 2] = 0.12f;
    head[2, 0] = -0.04f;
    head[2, 1] = 0.01f;
    head[2, 2] = -0.03f;
    // mne.head_to_mni(head, "sample", mri_head_t) / 1000 and M. Brett's Talairach matrices on top
    constexpr float expectedMni[3][3] = {{0.004136082f, -0.023704993f, -0.066782980f},
                                         {0.036469229f, -0.065504959f, 0.057827104f},
                                         {-0.037269056f, -0.010483342f, -0.095647763f}};
    constexpr float expectedTalairach[3][3] = {{0.004094721f, -0.025770282f, -0.054881228f},
                                               {0.036104536f, -0.060801158f, 0.056314317f},
                                               {-0.036896366f, -0.014173468f, -0.079740031f}};
    const auto mni = chain.headToMni(head);
    const auto talairach = chain.mniToTalairach(mni);
    MNE_VERIFY(mni.extent(0) == 3 && mni.extent(1) == 3);
    MNE_VERIFY(talairach.extent(0) == 3 && talairach.extent(1) == 3);
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            MNE_VERIFY(std::abs(mni[row, axis] - expectedMni[row][axis]) < 1e-6f);
            MNE_VERIFY(std::abs(talairach[row, axis] - expectedTalairach[row][axis]) < 1e-6f);
        }
    }

    // Written in MNE-C mne_collect_transforms order and read back, also through an inverted transform.
    const mne::TemporaryDirectory dir{"test_fiff_core_python"};
    const std::string file = mne::utf8_from_path(dir.file_path("chain-trans.fif"));
    {
        auto stream = FIFFStream::start_file(mne::path_from_utf8(file));
        write_trans_chain(*stream, chain);
        stream->write_coord_trans(chain.RAS_MNI_tal_t.inverted());
        stream->end_file();
    }
    TransformSet reread;
    MNE_COMPARE(read_trans_chain(mne::path_from_utf8(file), reread), 6);
    MNE_VERIFY((reread.headToMni(head) - mni).norm() < 1e-6f);
}

//=============================================================================================================

void TestFiffCorePython::events_matchPython()
{
    const MatrixXi onsets = events(false);

    const Events found = Events::find_events(*m_raw).value();
    MNE_VERIFY(found.events == onsets);

    // find_events(output='step', consecutive=True): each pulse returns to 0 after this many samples.
    const std::string widths = "5555455545555545554445554";
    const Events steps = Events::find_events(*m_raw, "STI 014", 0xFFFFFFFF, false).value();
    MNE_COMPARE(static_cast<int>(steps.events.rows()), 2 * static_cast<int>(onsets.rows()));
    for (int k = 0; k < onsets.rows(); ++k) {
        MNE_VERIFY(steps.events.row(2 * k) == onsets.row(k));
        MNE_COMPARE(steps.events(2 * k + 1, 0), onsets(k, 0) + (widths[k] - '0'));
        MNE_COMPARE(steps.events(2 * k + 1, 1), onsets(k, 2));
        MNE_COMPARE(steps.events(2 * k + 1, 2), 0);
    }

    // find_events(mask=3, mask_type='and'): codes 4 and 32 vanish, 5 becomes 1.
    const Events masked = Events::find_events(*m_raw, "STI 014", 3).value();
    const std::vector<int> maskedCodes{2, 3, 1, 2, 3, 1, 2, 3, 1, 2, 3, 1, 1, 2, 3, 1, 2, 3, 1};
    MNE_COMPARE(static_cast<int>(masked.events.rows()), static_cast<int>(maskedCodes.size()));
    for (int k = 0; k < std::ssize(maskedCodes); ++k)
        MNE_COMPARE(masked.events(k, 2), maskedCodes[k]);

    MNE_COMPARE(Events::find_events(*m_raw, "STI 999").error().code, mne::ErrorCode::NotFound);

    // FIF and ASCII round trips; read_events() picks the format by the ".fif" in the name, as mne.read_events.
    const mne::TemporaryDirectory dir{"test_fiff_core_python"};
    const auto path = [&dir](const char* name) {
        return dir.file_path(name);
    };
    MNE_VERIFY(write_events(path("run-eve.fif"), found).has_value());
    MNE_COMPARE(write_events_fif(path("empty-eve.fif"), Events()).error().code, mne::ErrorCode::Format);
    MNE_VERIFY(!std::filesystem::exists(dir.file_path("empty-eve.fif")));
    MNE_VERIFY(read_events(path("run-eve.fif")).value().events == onsets);
    MNE_COMPARE(read_events(path("missing-eve.fif")).error().code, mne::ErrorCode::Io);
    MNE_VERIFY_THROWS_EXCEPTION(mne::Error, read_events(path("missing-eve.fif")).value());
    MNE_COMPARE(read_events_fif(dataPath("sample_audvis_trunc_raw.fif")).error().code, mne::ErrorCode::NotFound);

    // The text file keeps the layout MNE-C writes, also under a locale with a decimal comma.
    const float sfreq = static_cast<float>(m_raw->info.sfreq);
    std::string expected;
    for (int k = 0; k < found.events.rows(); ++k)
        expected += std::format("{:>6} {:<10.3f} {:>3} {:>3}\n", found.events(k, 0), static_cast<float>(found.events(k, 0)) / sfreq, found.events(k, 1), found.events(k, 2));
    const bool comma = std::setlocale(LC_NUMERIC, "de_DE.UTF-8") != nullptr;
    MNE_VERIFY(write_events(path("run.eve"), found, sfreq).has_value());
    std::setlocale(LC_NUMERIC, "C");
    std::ifstream eveFile(dir.file_path("run.eve"));
    MNE_VERIFY(eveFile.is_open());
    MNE_COMPARE(std::string(std::istreambuf_iterator<char>(eveFile), std::istreambuf_iterator<char>()), expected);
    Log::info("decimal comma locale {}", comma ? "tested" : "not installed");
    MNE_COMPARE(write_events_ascii(path("no/dir/run.eve"), found, sfreq).error().code, mne::ErrorCode::Io);
    const Events ascii = read_events(path("run.eve")).value();
    MNE_VERIFY(ascii.events == onsets);
    MNE_VERIFY(read_events_ascii(path("run.eve")).value().events == onsets);
    MNE_COMPARE(read_events_ascii(path("missing.eve")).error().code, mne::ErrorCode::Io);

    // Comment lines are skipped; a line that does not start with a sample is an error rather than event 0
    std::ofstream(path("commented.eve")) << "% sample time before after\n  100 0.166 0 5\n# trailer\n";
    MNE_VERIFY(read_events_ascii(path("commented.eve")).value().events == (Eigen::RowVector3i(100, 0, 5)));
    std::ofstream(path("broken.eve")) << "100 0 5\nonset 0 5\n";
    MNE_COMPARE(read_events_ascii(path("broken.eve")).error().code, mne::ErrorCode::Format);
}

//=============================================================================================================

void TestFiffCorePython::eventUtilities_matchPython()
{
    // Reference values produced by mne.pick_events, merge_events, count_events, concatenate_events,
    // event._find_stim_steps and make_fixed_length_events (mne-python 1.11)
    const auto rows = [](std::initializer_list<std::array<int, 3>> list) {
        MatrixXi m(static_cast<Index>(list.size()), 3);
        Index r = 0;
        for (const auto& row : list) {
            m.row(r++) << row[0], row[1], row[2];
        }
        return m;
    };
    Events ev;
    ev.events = rows({{10, 0, 1}, {20, 1, 0}, {35, 0, 2}, {40, 2, 3}, {52, 3, 0}, {60, 0, 1}, {75, 0, 4}, {80, 4, 0}});

    MNE_COMPARE(ev.pick({1, 3}).events, rows({{10, 0, 1}, {40, 2, 3}, {60, 0, 1}}));
    MNE_COMPARE(ev.pick({1, 3}, {}, true).events, rows({{10, 0, 1}, {20, 1, 0}, {40, 2, 3}, {52, 3, 0}, {60, 0, 1}}));
    MNE_COMPARE(ev.pick({}, {0}).events, rows({{10, 0, 1}, {35, 0, 2}, {40, 2, 3}, {60, 0, 1}, {75, 0, 4}}));
    MNE_COMPARE(ev.pick({}, {0, 1}, true).events, rows({{40, 2, 3}}));

    MNE_COMPARE(ev.merge({1, 2}, 9).events, rows({{10, 0, 9}, {20, 9, 0}, {35, 0, 9}, {40, 9, 3}, {52, 3, 0}, {60, 0, 9}, {75, 0, 4}, {80, 4, 0}}));
    MNE_COMPARE(ev.merge({1, 2}, 9, false).events,
                rows({{10, 0, 1}, {10, 0, 9}, {20, 1, 0}, {20, 9, 0}, {35, 0, 2}, {35, 0, 9}, {40, 2, 3}, {40, 9, 3}, {52, 3, 0}, {60, 0, 1}, {60, 0, 9}, {75, 0, 4}, {80, 4, 0}}));

    MNE_COMPARE(ev.count(), (std::map<int, int>{{0, 3}, {1, 2}, {2, 1}, {3, 1}, {4, 1}}));
    MNE_COMPARE(ev.count({1, 5}), (std::map<int, int>{{1, 2}, {5, 0}}));

    Events second;
    second.events = rows({{105, 0, 7}, {130, 7, 0}});
    MNE_COMPARE(Events::concatenate({ev, second}, {5, 100}, {99, 199}).events,
                rows({{10, 0, 1}, {20, 1, 0}, {35, 0, 2}, {40, 2, 3}, {52, 3, 0}, {60, 0, 1}, {75, 0, 4}, {80, 4, 0}, {105, 0, 7}, {130, 7, 0}}));
    MNE_VERIFY(Events::concatenate({ev, second}, {5}, {99, 199}).empty());

    MatrixXi stim(1, 16);
    stim << 0, 0, 1, 1, 1, 3, 3, 0, 0, 2, 2, 2, 0, 0, 0, 5;
    const MatrixXi plain = rows({{102, 0, 1}, {105, 1, 3}, {107, 3, 0}, {109, 0, 2}, {112, 2, 0}, {115, 0, 5}});
    MNE_COMPARE(Events::find_stim_steps(stim, 100).events, plain);
    MNE_COMPARE(Events::find_stim_steps(stim, 100, 4, 6).events,
                rows({{0, 4, 0}, {102, 0, 1}, {105, 1, 3}, {107, 3, 0}, {109, 0, 2}, {112, 2, 0}, {115, 0, 5}, {116, 5, 6}}));
    MNE_COMPARE(Events::find_stim_steps(stim, 100, std::nullopt, std::nullopt, 1).events, plain);
    MNE_COMPARE(Events::find_stim_steps(stim, 100, std::nullopt, std::nullopt, 2).events, rows({{102, 0, 1}, {109, 3, 2}, {112, 2, 0}, {115, 0, 5}}));
    MNE_COMPARE(Events::find_stim_steps(stim, 100, std::nullopt, std::nullopt, -2).events, rows({{102, 0, 1}, {105, 1, 0}, {112, 2, 0}, {115, 0, 5}}));
    MNE_COMPARE(Events::find_stim_steps(stim, 100, std::nullopt, std::nullopt, -3).events, rows({{102, 0, 3}}));
    MNE_COMPARE(Events::find_stim_steps(stim, 100, std::nullopt, std::nullopt, 3).events, rows({{115, 2, 5}}));
    MatrixXi twoChannels(2, 6);
    twoChannels << 0, 0, 1, 1, 2, 2, 0, 5, 5, 6, 7, 7;
    MNE_COMPARE(Events::find_stim_steps(twoChannels, 0).events, rows({{4, 1, 2}}));

    Events fixed = Events::make_fixed_length(*m_raw);
    MNE_COMPARE(fixed.num_events(), 20);
    MNE_COMPARE(fixed.events.topRows(2), rows({{12900, 0, 1}, {13200, 0, 1}}));
    MNE_COMPARE(fixed.events.bottomRows(1), rows({{18605, 0, 1}}));
    fixed = Events::make_fixed_length(*m_raw, 7, 1.5, 10.25, 2.0, true, 0.5);
    MNE_COMPARE(fixed.num_events(), 5);
    MNE_COMPARE(fixed.events.topRows(2), rows({{13350, 0, 7}, {13800, 0, 7}}));
    MNE_COMPARE(fixed.events.bottomRows(1), rows({{15151, 0, 7}}));
    fixed = Events::make_fixed_length(*m_raw, 1, 0.0, -1.0, 3.3, false);
    MNE_COMPARE(fixed.num_events(), 6);
    MNE_COMPARE(fixed.events.topRows(2), rows({{0, 0, 1}, {991, 0, 1}}));
    MNE_COMPARE(fixed.events.bottomRows(1), rows({{4955, 0, 1}}));
    MNE_VERIFY(Events::make_fixed_length(*m_raw, 1, 0.0, -1.0, 1.0, true, 1.0).empty());
}

//=============================================================================================================

void TestFiffCorePython::channelTypes_matchPython()
{
    // data/channel-types-raw.fif: one channel of every type mne.create_info knows; reference values produced by
    // mne.channel_type (make_channel_types_fixture.py)
    const StringList expected{"grad", "mag", "ref_meg", "eeg", "seeg", "dbs", "ecog", "eog", "emg", "ecg", "resp", "bio",
                              "misc", "stim", "exci", "syst", "ias", "gof", "dipole", "chpi", "fnirs_cw_amplitude",
                              "fnirs_fd_ac_amplitude", "fnirs_fd_phase", "fnirs_td_gated_amplitude", "fnirs_td_moments_intensity",
                              "fnirs_td_moments_mean", "fnirs_td_moments_variance", "fnirs_od", "hbo", "hbr", "csd", "temperature",
                              "gsr", "eyegaze", "pupil"};
    const Raw raw = read_raw_fif(std::string(FIFF_CORE_DATA_DIR "/channel-types-raw.fif")).value();
    MNE_COMPARE(raw.info.chs.size(), expected.size());
    for (int k = 0; k < static_cast<int>(expected.size()); ++k) {
        MNE_COMPARE(raw.info.channel_type(k), expected[k]);
    }
    Info info = raw.info;
    MNE_COMPARE(info.get_channel_types(), expected);
    // The intracranial kinds MNE-CPP writes are the FIFF ones mne-python reads
    MNE_COMPARE(raw.info.chs[4].kind, FIFFV_SEEG_CH);
    MNE_COMPARE(raw.info.chs[5].kind, FIFFV_DBS_CH);
    MNE_COMPARE(raw.info.chs[6].kind, FIFFV_ECOG_CH);

    // mne.channel_indices_by_type: every type with its channel indices, empty types included
    const auto byType = raw.info.channel_indices_by_type();
    MNE_COMPARE(byType.at("seeg"), std::vector<int>{4});
    MNE_COMPARE(byType.at("hbr"), std::vector<int>{29});
    MNE_VERIFY(byType.contains("mag"));
    const auto megOnly = raw.info.channel_indices_by_type({0, 1, 2});
    MNE_COMPARE(megOnly.at("grad"), std::vector<int>{0});
    MNE_COMPARE(megOnly.at("ref_meg"), std::vector<int>{2});
    MNE_VERIFY(megOnly.at("eeg").empty());

    // mne _picks_to_idx(info, "data") (mne 1.14.dev; 1.11 cannot read the time-domain fNIRS kinds)
    std::vector<int> data{0, 1, 2, 3, 4, 5, 6};
    for (int k = 20; k <= 30; ++k)
        data.push_back(k);
    const RowVectorXi dataPicks = raw.info.pick_data_channels();
    MNE_COMPARE(std::vector<int>(dataPicks.data(), dataPicks.data() + dataPicks.size()), data);
    data.erase(std::ranges::find(data, 0));
    data.erase(std::ranges::find(data, 3));
    const RowVectorXi goodPicks = raw.info.pick_data_channels({"CH00", "CH03"});
    MNE_COMPARE(std::vector<int>(goodPicks.data(), goodPicks.data() + goodPicks.size()), data);

    // mne.pick_channels_regexp matches from the start of the name
    MNE_COMPARE(InfoBase::pick_channels_regexp(raw.info.ch_names, std::string("CH1[0-2]")), RowVectorXi::LinSpaced(3, 10, 12));
    MNE_COMPARE(InfoBase::pick_channels_regexp(raw.info.ch_names, std::string("H0")).size(), Index(0));
    MNE_COMPARE(InfoBase::pick_channels_regexp(m_raw->info.ch_names, std::string("MEG ?01[1-2]")), RowVectorXi::LinSpaced(6, 0, 5));
}

//=============================================================================================================

void TestFiffCorePython::sparse_createAndConvert()
{
    // create_sparse_rcs: row 0 -> (0, 2), row 1 -> (1)
    int nnz[2] = {2, 1};
    int row0[2] = {0, 2};
    int row1[1] = {1};
    float val0[2] = {1.5f, -2.0f};
    float val1[1] = {4.0f};
    int* cols[2] = {row0, row1};
    float* vals[2] = {val0, val1};

    const std::unique_ptr<FIFFSparseMatrix> m = FIFFSparseMatrix::create_sparse_rcs(2, 3, nnz, cols, vals);
    MNE_VERIFY(m != nullptr);
    MNE_COMPARE(m->nonZeros(), 3);
    const MatrixXf dense = MatrixXf(m->eigen());
    MNE_COMPARE(dense(0, 2), -2.0f);
    MNE_COMPARE(dense(1, 1), 4.0f);

    // Column out of range, and no non-zeros at all.
    int badRow[1] = {3};
    int* badCols[2] = {row0, badRow};
    MNE_VERIFY(FIFFSparseMatrix::create_sparse_rcs(2, 3, nnz, badCols, vals) == nullptr);
    int none[2] = {0, 0};
    MNE_VERIFY(FIFFSparseMatrix::create_sparse_rcs(2, 3, none, cols, vals) == nullptr);

    // Upper triangle only makes sense for a square matrix.
    MNE_VERIFY(m->mne_add_upper_triangle_rcs() == nullptr);

    Eigen::SparseMatrix<double> d(3, 3);
    d.insert(2, 0) = 0.25;
    d.insert(1, 1) = 3.0;
    FIFFSparseMatrix fromD = FIFFSparseMatrix::fromEigenSparse(d);
    MNE_COMPARE(fromD.nonZeros(), 2);
    MNE_COMPARE(fromD.coding, FIFFTS_MC_RCS);
    MNE_COMPARE(MatrixXf(fromD.eigen())(2, 0), 0.25f);

    // The full symmetric matrix keeps the diagonal once.
    const std::unique_ptr<FIFFSparseMatrix> full = fromD.mne_add_upper_triangle_rcs();
    MNE_VERIFY(full != nullptr);
    const MatrixXf f = MatrixXf(full->eigen());
    MNE_COMPARE(f(0, 2), 0.25f);
    MNE_COMPARE(f(2, 0), 0.25f);
    MNE_COMPARE(f(1, 1), 3.0f);

    Eigen::SparseMatrix<float> s(2, 2);
    s.insert(0, 1) = 7.0f;
    MNE_COMPARE(MatrixXf(FIFFSparseMatrix::fromEigenSparse(s).eigen())(0, 1), 7.0f);

    MNE_VERIFY(FIFFSparseMatrix::fromEigenSparse(Eigen::SparseMatrix<double>(4, 4)).empty());
    MNE_VERIFY(FIFFSparseMatrix::fromEigenSparse(Eigen::SparseMatrix<float>(4, 4)).empty());

    // From a tag (values, indices, pointers, then nz, rows, cols, ndim): the same matrix in row and
    // column storage; a tag of another type or size, or with indices or pointers outside the matrix
    // (a corrupt file) gives no matrix instead of writing outside it
    const auto sparseTag = [](fiff_int_t type, const std::vector<float>& v, const std::vector<int>& inds, const std::vector<int>& ptrs, int ndim = 2) {
        FIFFTag tag;
        tag.type = type;
        std::vector<int> tail = inds;
        tail.insert(tail.end(), ptrs.begin(), ptrs.end());
        tail.insert(tail.end(), {static_cast<int>(v.size()), 2, 3, ndim});
        tag.resize(v.size() * sizeof(float) + tail.size() * sizeof(int));
        std::memcpy(tag.data(), v.data(), v.size() * sizeof(float));
        std::memcpy(tag.data() + v.size() * sizeof(float), tail.data(), tail.size() * sizeof(int));
        return tag;
    };
    const std::vector<float> values{1.5f, -2.0f, 4.0f};
    const std::unique_ptr<FIFFSparseMatrix> rcs = FIFFSparseMatrix::fiff_get_float_sparse_matrix(sparseTag(FIFFT_RCS_MATRIX_FLOAT, values, {0, 2, 1}, {0, 2, 3}));
    MNE_VERIFY(rcs && MatrixXf(rcs->eigen()) == dense);
    const std::unique_ptr<FIFFSparseMatrix> ccs = FIFFSparseMatrix::fiff_get_float_sparse_matrix(sparseTag(FIFFT_CCS_MATRIX_FLOAT, {1.5f, 4.0f, -2.0f}, {0, 1, 0}, {0, 1, 2, 3}));
    MNE_VERIFY(ccs && MatrixXf(ccs->eigen()) == dense);
    MNE_VERIFY(!FIFFSparseMatrix::fiff_get_float_sparse_matrix(sparseTag(FIFFT_MATRIX_FLOAT, values, {0, 2, 1}, {0, 2, 3})));
    MNE_VERIFY(!FIFFSparseMatrix::fiff_get_float_sparse_matrix(sparseTag(FIFFT_RCS_MATRIX_FLOAT, values, {0, 2, 1}, {0, 2})));
    MNE_VERIFY(!FIFFSparseMatrix::fiff_get_float_sparse_matrix(sparseTag(FIFFT_RCS_MATRIX_FLOAT, values, {0, 2, 1}, {0, 2, 3}, 3)));
    MNE_VERIFY(!FIFFSparseMatrix::fiff_get_float_sparse_matrix(sparseTag(FIFFT_RCS_MATRIX_FLOAT, values, {0, 3, 1}, {0, 2, 3})));
    MNE_VERIFY(!FIFFSparseMatrix::fiff_get_float_sparse_matrix(sparseTag(FIFFT_RCS_MATRIX_FLOAT, values, {0, -1, 1}, {0, 2, 3})));
    MNE_VERIFY(!FIFFSparseMatrix::fiff_get_float_sparse_matrix(sparseTag(FIFFT_RCS_MATRIX_FLOAT, values, {0, 2, 1}, {0, 2, 9})));
    MNE_VERIFY(!FIFFSparseMatrix::fiff_get_float_sparse_matrix(sparseTag(FIFFT_RCS_MATRIX_FLOAT, values, {0, 2, 1}, {2, 0, 3})));
    MNE_VERIFY(!FIFFSparseMatrix::fiff_get_float_sparse_matrix(sparseTag(FIFFT_CCS_MATRIX_FLOAT, {1.5f, 4.0f, -2.0f}, {0, 2, 0}, {0, 1, 2, 3})));
    MNE_COMPARE(MatrixXf(rcs->eigen()), MatrixXf(sparseTag(FIFFT_RCS_MATRIX_FLOAT, values, {0, 2, 1}, {0, 2, 3}).to_sparse_float_matrix().cast<float>()));

    // Dense tags (data, then dims and ndim) whose dimensions do not fit the data, or that are too short
    // to hold them, have none
    const auto denseTag = [](fiff_int_t type, int nValues, const std::vector<int>& tail) {
        FIFFTag tag;
        tag.type = type;
        tag.resize(nValues * 4 + tail.size() * sizeof(int));
        std::memcpy(tag.data() + nValues * 4, tail.data(), tail.size() * sizeof(int));
        return tag;
    };
    std::int32_t ndim = -1;
    std::vector<std::int32_t> dims;
    MNE_VERIFY(denseTag(FIFFT_MATRIX_FLOAT, 6, {2, 3, 2}).matrix_dimensions(ndim, dims));
    MNE_COMPARE(dims, std::vector<std::int32_t>({2, 3}));
    MNE_COMPARE(denseTag(FIFFT_MATRIX_FLOAT, 6, {2, 3, 2}).to_float_matrix().size(), Index(6));
    MNE_COMPARE(denseTag(FIFFT_MATRIX_FLOAT, 6, {20, 30, 2}).to_float_matrix().size(), Index(0));
    MNE_COMPARE(denseTag(FIFFT_MATRIX_INT, 6, {-2, -3, 2}).to_int_matrix().size(), Index(0));
    MNE_VERIFY(!denseTag(FIFFT_MATRIX_FLOAT, 0, {1000}).matrix_dimensions(ndim, dims));
    MNE_COMPARE(ndim, 0);
    MNE_VERIFY(!denseTag(FIFFT_MATRIX_FLOAT, 0, {-5}).matrix_dimensions(ndim, dims));
    MNE_VERIFY(!sparseTag(FIFFT_RCS_MATRIX_FLOAT, {}, {}, {}, 9).matrix_dimensions(ndim, dims));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestFiffCorePython, MNE_TEST_DATA(computeAverages_matchPython), MNE_TEST_DATA(computeAverages_rejection), MNE_TEST(computeAverages_noMatchingEvents), MNE_TEST_DATA(checkArtifacts_reason), MNE_TEST(checkArtifacts_skipsBadChannels), MNE_TEST(computeFromRaw_matchesPython), MNE_TEST(computeFromRaw_withRejection), MNE_TEST(computeFromRaw_invalidInput), MNE_TEST(computeFromEvoked_matchesPython), MNE_TEST_DATA(makeCompensator_matchesPython), MNE_TEST(makeCompensator_errors), MNE_TEST_DATA(readEvoked_selection), MNE_TEST_DATA(readEvoked_invalidSelector), MNE_TEST_DATA(readTransformFromNode), MNE_TEST(readTransform_fromFile), MNE_TEST_DATA(readTransformAscii_errors), MNE_TEST_DATA(combine_orientations), MNE_TEST(applyTrans_withoutMove), MNE_TEST(transSet_headToMniMatchesPython), MNE_TEST(events_matchPython), MNE_TEST(eventUtilities_matchPython), MNE_TEST(channelTypes_matchPython), MNE_TEST(sparse_createAndConvert))

#include <vector>
