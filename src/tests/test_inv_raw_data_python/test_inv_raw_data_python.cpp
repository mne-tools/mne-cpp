//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_raw_data_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Cross validates detail::FilteredRawReader buffered reading and SSP projection against mne-python.
 *
 * detail::FilteredRawReader is the buffered raw reader behind the MNE-C style tools (raw
 * dipole fits, mne_browse_raw ports). It calibrates, picks across buffer
 * boundaries, pads outside the data and projects on the fly. Expected values
 * come from mne-python on sample_audvis_trunc_raw.fif (first_samp 12900,
 * 6007 samples, 376 channels):
 *
 *   d = read_raw_fif(f, preload=True).get_data()                 # calibrated
 *   d[picks, s0:s0+n] for (s0, n) in (0, 5), (2990, 25), (6000, 7)
 *   P = make_projector(info['projs'], ch_names, bads=[])[0]; P @ d[:, 2990:3015]
 *
 * with picks = MEG 0113, MEG 0112, MEG 0111, EEG 001, STI 014, EOG 061. reference_values.py prints them.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/inv/dipole_fit/detail/filtered_raw_reader.h>
#include <mne/base/string_utils.h>
#include <mne/channels/channel_selection.h>
#include <mne/inv/dipole_fit/detail/fit_projections.h>
#include <mne/core/projection.h>
#include <mne/inv/dipole_fit/dipole_fit_filter_settings.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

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
 * A channels x samples buffer prefilled with a sentinel, so samples detail::FilteredRawReader leaves untouched stand out.
 */
struct PickBuffer
{
    PickBuffer(int nchan, int ns)
    : values(nchan, ns)
    {
        values.setConstant(12345.0f);
    }

    detail::FilteredRawReader::RowMajorMatrixXf values;
};

bool closeTo(double actual, double expected, double rel)
{
    return std::abs(actual - expected) <= rel * std::abs(expected);
}

} // namespace

//=============================================================================================================
/**
 * Cross validates detail::FilteredRawReader against mne-python.
 */
class TestMneRawDataPython
{
public:
    void initTestCase();
    void readsLayout();
    void picksSegments_data();
    void picksSegments();
    void padsOutsideData();
    void projectsSegment();
    void filterIsTransparentWhenOff();
    void filtersSegments_data();
    void filtersSegments();
    void rejectsMissingFile();
    void padsBeforeDataWhenProjected();

private:
    VectorXi makeSelection() const;
    Eigen::MatrixXd fileProjector(const StringList& bads = {}, int* nvec = nullptr) const;

    std::string m_rawPath;
    std::unique_ptr<detail::FilteredRawReader> m_raw;
};

//=============================================================================================================

void TestMneRawDataPython::initTestCase()
{
    m_rawPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(m_rawPath)), "test data missing");
    m_raw.reset(detail::FilteredRawReader::open_file(m_rawPath, false, false, DipoleFitFilterSettings()));
    MNE_VERIFY(m_raw);
}

//=============================================================================================================

VectorXi TestMneRawDataPython::makeSelection() const
{
    const ChannelSelection sel{"picks", {"MEG 0113", "MEG 0112", "MEG 0111", "EEG 001", "STI 014", "EOG 061"}};
    return detail::FilteredRawReader::match_channels(sel, m_raw->info.chs);
}

//=============================================================================================================

Eigen::MatrixXd TestMneRawDataPython::fileProjector(const StringList& bads, int* nvec) const
{
    // The SSP of the file, switched on as the dipole fit reads them, over all channels
    const auto projs = detail::read_fit_projections({m_rawPath}, m_raw->info.chs);
    Eigen::MatrixXd proj;
    const int count = projs ? Projection::make_projector(*projs, m_raw->ch_names, proj, bads) : -1;
    if (nvec)
        *nvec = count;
    return proj;
}

//=============================================================================================================

void TestMneRawDataPython::readsLayout()
{
    MNE_COMPARE(m_raw->first_samp, 12900);
    MNE_COMPARE(m_raw->nsamp, 6007);
    MNE_COMPARE(m_raw->info.nchan, 376);
    MNE_VERIFY(std::abs(m_raw->info.sfreq - 300.3074951171875) < 1e-4);
    MNE_COMPARE(m_raw->badlist, (StringList{"MEG 2443", "EEG 053"}));
    MNE_COMPARE(m_raw->bad.sum(), 2);
    {
        mne::LogCapture log;
        std::unique_ptr<detail::FilteredRawReader> again(detail::FilteredRawReader::open_file(m_rawPath, false, false, DipoleFitFilterSettings()));
        MNE_VERIFY(again);
        MNE_COMPARE(log.count(mne::Log::Level::Info, ": MEG 2443 EEG 053"), 1);
    }
    MNE_COMPARE(makeSelection().minCoeff() >= 0, true);

    // Buffers tile the recording without gaps.
    int expected = m_raw->first_samp;
    int total = 0;
    for (const detail::FilteredRawReader::Buffer& buf : m_raw->bufs) {
        MNE_COMPARE(buf.firsts, expected);
        expected = buf.lasts + 1;
        total += buf.ns;
    }
    MNE_COMPARE(total, m_raw->nsamp);
    MNE_VERIFY(m_raw->bufs.size() > 1);
}

//=============================================================================================================

void TestMneRawDataPython::picksSegments_data()
{
    mne::test::add_column<int>("offset");
    mne::test::add_column<int>("ns");
    mne::test::add_column<double>("absSum");
    mne::test::add_column<double>("eegFirst");
    mne::test::add_column<double>("eogLast");

    mne::test::new_row("start") << 0 << 5 << 6.309401011122253e-05 << 1.47165705888896e-06 << -6.043096221777192e-07;
    mne::test::new_row("across buffers") << 2990 << 25 << 0.0005919103757887141 << -3.316885934051333e-06 << -1.3880233850505769e-05;
    mne::test::new_row("last samples") << 6000 << 7 << 0.00011019490083115733 << -1.0083963696629365e-05 << -1.633647075117246e-05;
}

void TestMneRawDataPython::picksSegments()
{
    MNE_FETCH(int, offset);
    MNE_FETCH(int, ns);
    MNE_FETCH(double, absSum);
    MNE_FETCH(double, eegFirst);
    MNE_FETCH(double, eogLast);

    const VectorXi sel = makeSelection();
    PickBuffer buf(static_cast<int>(sel.size()), ns);
    MNE_COMPARE(m_raw->pick_data(&sel, m_raw->first_samp + offset, buf.values), 0);

    MNE_VERIFY2(closeTo(buf.values.cast<double>().cwiseAbs().sum(), absSum, 1e-5),
                std::format("abs sum {:.12g}", buf.values.cast<double>().cwiseAbs().sum()));
    MNE_VERIFY(closeTo(buf.values(3, 0), eegFirst, 1e-5));
    MNE_VERIFY(closeTo(buf.values(5, ns - 1), eogLast, 1e-5));

    // The same data without a selection, every channel in file order.
    PickBuffer all(m_raw->info.nchan, ns);
    MNE_COMPARE(m_raw->pick_data(nullptr, m_raw->first_samp + offset, all.values), 0);
    for (int c = 0; c < static_cast<int>(sel.size()); ++c)
        MNE_COMPARE(all.values.row(sel[c]), buf.values.row(c));
}

//=============================================================================================================

void TestMneRawDataPython::padsOutsideData()
{
    // Before the first sample the data are zero; past the end the last sample repeats.
    const VectorXi sel = makeSelection();
    PickBuffer before(static_cast<int>(sel.size()), 8);
    MNE_COMPARE(m_raw->pick_data(&sel, m_raw->first_samp - 3, before.values), 0);
    MNE_VERIFY((before.values.leftCols(3).array() == 0.0f).all());
    MNE_VERIFY(closeTo(before.values(3, 3), 1.47165705888896e-06, 1e-5));

    PickBuffer after(static_cast<int>(sel.size()), 10);
    MNE_COMPARE(m_raw->pick_data(&sel, m_raw->first_samp + 6000, after.values), 0);
    for (int s = 7; s < 10; ++s)
        MNE_COMPARE(after.values.col(s), after.values.col(6));
    PickBuffer allAfter(m_raw->info.nchan, 10);
    MNE_COMPARE(m_raw->pick_data(nullptr, m_raw->first_samp + 6000, allAfter.values), 0);
    for (int s = 7; s < 10; ++s)
        MNE_COMPARE(allAfter.values.col(s), allAfter.values.col(6));
    // A request that starts past the end has no sample to repeat
    PickBuffer beyond(static_cast<int>(sel.size()), 4);
    beyond.values.setConstant(1.0f);
    MNE_COMPARE(m_raw->pick_data(&sel, m_raw->first_samp + 7000, beyond.values), 0);
    MNE_VERIFY((beyond.values.array() == 0.0f).all());

    // A buffer whose row count does not match the selection is refused, not overrun
    for (const int nrow : {static_cast<int>(sel.size()) - 1, static_cast<int>(sel.size()) + 1}) {
        PickBuffer wrong(nrow, 4);
        mne::LogCapture log;
        MNE_COMPARE(m_raw->pick_data(&sel, m_raw->first_samp, wrong.values), -1);
        MNE_COMPARE(log.count(mne::Log::Level::Warning, "rows"), 1);
        MNE_VERIFY((wrong.values.array() == 12345.0f).all());
    }

    // Projected reads pad the same way
    m_raw->proj = fileProjector();
    for (const VectorXi* picks : {&sel, static_cast<const VectorXi*>(nullptr)}) {
        const int nchan = picks ? static_cast<int>(sel.size()) : m_raw->info.nchan;
        PickBuffer projected(nchan, 10);
        MNE_COMPARE(m_raw->pick_data_proj(picks, m_raw->first_samp + 6000, projected.values), 0);
        for (int s = 7; s < 10; ++s)
            MNE_COMPARE(projected.values.col(s), projected.values.col(6));
        PickBuffer projectedBeyond(nchan, 4);
        projectedBeyond.values.setConstant(1.0f);
        MNE_COMPARE(m_raw->pick_data_proj(picks, m_raw->first_samp + 7000, projectedBeyond.values), 0);
        MNE_VERIFY((projectedBeyond.values.array() == 0.0f).all());
    }
    m_raw->proj.resize(0, 0);

    // A trigger channel is read uncalibrated: the first event (sample 13988) has code 2.
    PickBuffer stim(static_cast<int>(sel.size()), 3);
    MNE_COMPARE(m_raw->pick_data(&sel, 13987, stim.values), 0);
    MNE_COMPARE(stim.values(4, 0), 0.0f);
    MNE_COMPARE(stim.values(4, 1), 2.0f);
    MNE_COMPARE(stim.values(4, 2), 2.0f);
}

//=============================================================================================================

void TestMneRawDataPython::projectsSegment()
{
    const VectorXi sel = makeSelection();

    // Without an operator the projected read is the plain read.
    PickBuffer plain(static_cast<int>(sel.size()), 25);
    MNE_COMPARE(m_raw->pick_data_proj(&sel, m_raw->first_samp + 2990, plain.values), 0);
    MNE_VERIFY(closeTo(plain.values.cast<double>().cwiseAbs().sum(), 0.0005919103757887141, 1e-5));

    // The file stores its projectors as inactive; the dipole fit switches them on, as MNE-C does.
    MNE_COMPARE(m_raw->info.projs.size(), std::size_t{4});
    MNE_COMPARE(m_raw->info.projs[0].active, false);
    auto made = detail::read_fit_projections({m_rawPath}, m_raw->info.chs);
    MNE_VERIFY(made);
    MNE_COMPARE(made->size(), std::size_t{4});
    MNE_VERIFY(std::ranges::all_of(*made, [](const Projection& p) { return p.active; }));
    int nvec = 0;
    m_raw->proj = fileProjector({}, &nvec);
    MNE_COMPARE(nvec, 4);

    PickBuffer buf(static_cast<int>(sel.size()), 25);
    MNE_COMPARE(m_raw->pick_data_proj(&sel, m_raw->first_samp + 2990, buf.values), 0);
    MNE_VERIFY2(closeTo(buf.values.cast<double>().cwiseAbs().sum(), 0.0006105318737304555, 1e-4),
                std::format("projected abs sum {:.12g}", buf.values.cast<double>().cwiseAbs().sum()));
    MNE_VERIFY(closeTo(buf.values(2, 0), -4.619408668757524e-13, 1e-3));
    MNE_VERIFY(closeTo(buf.values(3, 0), -1.3460380214248178e-06, 1e-4));
    MNE_COMPARE(buf.values(4, 0), 0.0f);

    PickBuffer all(m_raw->info.nchan, 25);
    MNE_COMPARE(m_raw->pick_data_proj(nullptr, m_raw->first_samp + 2990, all.values), 0);
    MNE_VERIFY2(closeTo(all.values.cast<double>().cwiseAbs().sum(), 0.01319749526908761, 1e-4),
                std::format("all projected {:.12g}", all.values.cast<double>().cwiseAbs().sum()));
    m_raw->proj.resize(0, 0);

    // Without projection files EEG channels still get MNE-C's average reference; MEG alone needs nothing
    std::vector<ChannelInfo> eeg, meg, stim;
    for (const ChannelInfo& ch : std::as_const(m_raw->info.chs)) {
        (ch.kind == FIFFV_EEG_CH ? eeg : ch.kind == FIFFV_MEG_CH ? meg
                                                                 : stim)
            .push_back(ch);
    }
    made = detail::read_fit_projections({}, eeg);
    MNE_VERIFY(made);
    MNE_COMPARE(made->size(), std::size_t{1});
    const Projection& avref = made->front();
    MNE_COMPARE(avref.kind, FIFFV_MNE_PROJ_ITEM_EEG_AVREF);
    MNE_COMPARE(avref.data.data.cols(), static_cast<Eigen::Index>(eeg.size()));
    MNE_VERIFY(std::fabs(avref.data.data(0, 0) - 1.0 / std::sqrt(static_cast<double>(eeg.size()))) < 1e-7);
    const std::string listing = detail::report_projections(*made, "#", true, {eeg[1].ch_name});
    MNE_VERIFY2(listing.starts_with(std::format("#\n## 1 : Average EEG reference : 1 vecs : {} chs EEG active\n#\n", eeg.size())), listing);
    // MNE-C mne_proj_op_report_data: names "%-10s", weights "%10.5g "; the excluded channel's weight is zero
    MNE_VERIFY(listing.contains(std::format("{:<10} {:<10} ", eeg[0].ch_name, eeg[1].ch_name)));
    const std::string weight = std::format("{:10.5g}  ", 1.0 / std::sqrt(static_cast<double>(eeg.size())));
    MNE_VERIFY2(listing.contains(weight + "         0  " + weight), listing);
    made = detail::read_fit_projections({}, meg);
    MNE_VERIFY(made && made->empty());
    // Projectors that touch none of the channels are dropped, and an unreadable file fails
    made = detail::read_fit_projections({m_rawPath}, stim);
    MNE_VERIFY(made && made->empty());
    made = detail::read_fit_projections({(m_rawPath + std::string(".missing"))}, meg);
    MNE_VERIFY(!made);
    MNE_COMPARE(made.error().code, mne::ErrorCode::Io);

    // Bad channels are left out of the vectors before orthogonalisation (mne make_projector(projs, ch_names, bads)):
    // the average EEG reference then spans 59 channels, and with every EEG channel bad it disappears
    const auto projector = [&](const StringList& bads, int& count) {
        return fileProjector(bads, &count);
    };
    const int eeg1 = mne::index_of(m_raw->ch_names, "EEG 001");
    const int meg2443 = mne::index_of(m_raw->ch_names, "MEG 2443");
    MNE_VERIFY(eeg1 >= 0 && meg2443 >= 0);
    Eigen::MatrixXd p = projector({}, nvec);
    MNE_COMPARE(nvec, 4);
    MNE_VERIFY(std::fabs(p(eeg1, eeg1) - 0.9833333333333333) < 1e-6);
    p = projector({"MEG 2443", "EEG 053"}, nvec);
    MNE_COMPARE(nvec, 4);
    MNE_VERIFY(std::fabs(p.trace() - 372.0) < 1e-4);
    MNE_VERIFY2(std::fabs(p(eeg1, eeg1) - 0.9830508474576272) < 1e-6, std::format("{:.10g}", p(eeg1, eeg1)));
    MNE_VERIFY(std::fabs(p(meg2443, meg2443) - 1.0) < 1e-6);
    StringList allEeg;
    for (const std::string& name : m_raw->ch_names) {
        if (name.starts_with("EEG")) {
            allEeg.push_back(name);
        }
    }
    p = projector(allEeg, nvec);
    MNE_COMPARE(nvec, 3);
    MNE_VERIFY(std::fabs(p.trace() - 373.0) < 1e-4);
    MNE_VERIFY(std::fabs(p(eeg1, eeg1) - 1.0) < 1e-6);
}

//=============================================================================================================

void TestMneRawDataPython::filterIsTransparentWhenOff()
{
    // With the filter switched off pick_data_filt must return the raw data.
    const VectorXi sel = makeSelection();
    PickBuffer raw(static_cast<int>(sel.size()), 25);
    PickBuffer filt(static_cast<int>(sel.size()), 25);
    MNE_COMPARE(m_raw->pick_data(&sel, m_raw->first_samp + 2990, raw.values), 0);
    MNE_VERIFY(m_raw->filter);
    MNE_VERIFY(!m_raw->filter->filter_on);
    MNE_COMPARE(m_raw->pick_data_filt(&sel, m_raw->first_samp + 2990, filt.values), 0);
    MNE_COMPARE(filt.values, raw.values);
}

//=============================================================================================================

void TestMneRawDataPython::filtersSegments_data()
{
    mne::test::add_column<double>("highpass");
    mne::test::add_column<int>("offset");
    mne::test::add_column<int>("ns");
    mne::test::add_column<double>("absSum");
    mne::test::add_column<double>("eegFirst");
    mne::test::add_column<double>("eogLast");

    // numpy port of MNE-C's overlap-add filter (mne_apply_filter.c, mne_raw_routines.c):
    // 4096-sample blocks with 2048-sample zero tapers, the first sample's value removed,
    // rfft * cos^2-edged response (lowpass 40 Hz, width 5 Hz), stim channels unfiltered.
    // Like the reader, it repeats the last sample past the end. absSum excludes the stim channel. reference_values.py
    // holds the port and prints every expected value of this test.
    mne::test::new_row("lowpass, start") << 0.0 << 0 << 5 << 6.631980631580979e-05 << -4.925210803258524e-06 << 2.0269553388303797e-07;
    mne::test::new_row("lowpass, across buffers") << 0.0 << 2990 << 25 << 0.0005696236571713709 << -3.486588172987773e-06 << -1.284405598603364e-05;
    mne::test::new_row("lowpass, end") << 0.0 << 6000 << 7 << 0.00011439899153188149 << -1.2015836181805523e-05 << -1.5752037072020425e-05;
    mne::test::new_row("bandpass, start") << 1.0 << 0 << 5 << 5.0058961179948216e-05 << 7.85324097663298e-06 << -5.905270751127649e-06;
    mne::test::new_row("bandpass, across buffers") << 1.0 << 2990 << 25 << 0.00019467242139016626 << 5.751537312932533e-06 << 4.41777150043691e-07;
    mne::test::new_row("bandpass, end") << 1.0 << 6000 << 7 << 6.722403065331728e-05 << -2.3076585226294887e-06 << -4.200600605029322e-06;
}

void TestMneRawDataPython::filtersSegments()
{
    MNE_FETCH(double, highpass);
    MNE_FETCH(int, offset);
    MNE_FETCH(int, ns);
    MNE_FETCH(double, absSum);
    MNE_FETCH(double, eegFirst);
    MNE_FETCH(double, eogLast);

    DipoleFitFilterSettings filter;
    filter.filter_on = true;
    filter.size = 4096;
    filter.taper_size = 2048;
    filter.highpass = filter.eog_highpass = static_cast<float>(highpass);
    filter.lowpass = filter.eog_lowpass = 40.0f;
    filter.lowpass_width = filter.eog_lowpass_width = 5.0f;
    std::unique_ptr<detail::FilteredRawReader> raw(detail::FilteredRawReader::open_file(m_rawPath, false, false, filter));
    MNE_VERIFY(raw);

    const VectorXi sel = makeSelection();
    PickBuffer buf(static_cast<int>(sel.size()), ns);
    MNE_COMPARE(raw->pick_data_filt(&sel, raw->first_samp + offset, buf.values), 0);

    double sum = 0.0;
    for (int c = 0; c < static_cast<int>(sel.size()); ++c)
        if (c != 4)
            sum += buf.values.row(c).cast<double>().cwiseAbs().sum();
    MNE_VERIFY2(closeTo(sum, absSum, 1e-4), std::format("abs sum {:.12g}", sum));
    MNE_VERIFY2(closeTo(buf.values(3, 0), eegFirst, 1e-3), std::format("EEG {:.12g}", buf.values(3, 0)));
    MNE_VERIFY2(closeTo(buf.values(5, ns - 1), eogLast, 1e-3), std::format("EOG {:.12g}", buf.values(5, ns - 1)));

    // The stimulus channel passes through unfiltered.
    PickBuffer plain(static_cast<int>(sel.size()), ns);
    MNE_COMPARE(raw->pick_data(&sel, raw->first_samp + offset, plain.values), 0);
    MNE_COMPARE(buf.values.row(4), plain.values.row(4));

    // Without a selection every channel is filtered, in file order; a fresh reader has no cached buffers.
    std::unique_ptr<detail::FilteredRawReader> fresh(detail::FilteredRawReader::open_file(m_rawPath, false, false, filter));
    PickBuffer all(fresh->info.nchan, ns);
    MNE_COMPARE(fresh->pick_data_filt(nullptr, fresh->first_samp + offset, all.values), 0);
    for (int c = 0; c < static_cast<int>(sel.size()); ++c)
        MNE_COMPARE(all.values.row(sel[c]), buf.values.row(c));

    // Switching to this filter from another one, after data was filtered with that, gives the same data
    DipoleFitFilterSettings other = filter;
    other.highpass = other.eog_highpass = static_cast<float>(1.0 - highpass);
    std::unique_ptr<detail::FilteredRawReader> switched(detail::FilteredRawReader::open_file(m_rawPath, false, false, other));
    PickBuffer before(static_cast<int>(sel.size()), ns);
    MNE_COMPARE(switched->pick_data_filt(&sel, switched->first_samp + offset, before.values), 0);
    MNE_VERIFY(before.values != buf.values);
    MNE_VERIFY(switched->setFilter(filter));
    MNE_VERIFY(!switched->setFilter(filter));
    PickBuffer after(static_cast<int>(sel.size()), ns);
    MNE_COMPARE(switched->pick_data_filt(&sel, switched->first_samp + offset, after.values), 0);
    MNE_COMPARE(after.values, buf.values);
}

//=============================================================================================================

void TestMneRawDataPython::rejectsMissingFile()
{
    std::unique_ptr<detail::FilteredRawReader> missing(detail::FilteredRawReader::open_file((m_rawPath + ".missing"), false, false, DipoleFitFilterSettings()));
    MNE_VERIFY(!missing);
}

//=============================================================================================================

void TestMneRawDataPython::padsBeforeDataWhenProjected()
{
    // A projected read that starts before the data is zero there and continues with projected data.
    const VectorXi sel = makeSelection();
    m_raw->proj = fileProjector();
    PickBuffer padded(static_cast<int>(sel.size()), 28);
    MNE_COMPARE(m_raw->pick_data_proj(&sel, m_raw->first_samp - 3, padded.values), 0);
    PickBuffer unpadded(static_cast<int>(sel.size()), 25);
    MNE_COMPARE(m_raw->pick_data_proj(&sel, m_raw->first_samp, unpadded.values), 0);
    m_raw->proj.resize(0, 0);
    MNE_VERIFY((padded.values.leftCols(3).array() == 0.0f).all());
    MNE_VERIFY(padded.values.col(3).head(3).cwiseAbs().minCoeff() > 0.0f);
    MNE_COMPARE(padded.values.rightCols(25), unpadded.values);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneRawDataPython, MNE_TEST(readsLayout), MNE_TEST_DATA(picksSegments), MNE_TEST(padsOutsideData), MNE_TEST(projectsSegment), MNE_TEST(filterIsTransparentWhenOff), MNE_TEST_DATA(filtersSegments), MNE_TEST(rejectsMissingFile), MNE_TEST(padsBeforeDataWhenProjected))
