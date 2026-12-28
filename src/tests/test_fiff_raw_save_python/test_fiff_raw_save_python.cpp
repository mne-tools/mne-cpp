//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fiff_raw_save_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Cross validates write_raw_fif (sub-ranges, picks, decimation) against mne-python.
 *
 * write_raw_fif writes a sub-range of a recording, optionally picking
 * channels and decimating. The saved files must read back with the right
 * first sample, sampling frequency, channel set and data. Expected values come
 * from mne-python on sample_audvis_trunc_raw.fif (first_samp 12900):
 *
 *   d = read_raw_fif(f, preload=True).get_data()
 *   seg = d[:, 1000:3000]                 # samples 13900 ... 15899
 *   np.abs(seg[data_picks]).sum(), np.abs(seg[:, ::3][data_picks]).sum()
 *
 * with data_picks = MEG 0113, MEG 0112, MEG 0111, EEG 001, EOG 061 and
 * STI 014 carried along as a trigger channel.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/temporary_directory.h>
#include <mne/core/raw.h>
#include <mne/base/string_utils.h>
#include <mne/core/info.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <format>
#include <string>
#include <vector>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * Cross validates write_raw_fif against mne-python.
 */
class TestFiffRawSavePython
{
public:
    void initTestCase();
    void savesSubRange_data();
    void savesSubRange();
    void rejectsInvalidRange();

private:
    RowVectorXi picks() const;

    std::string m_rawPath;
    const mne::TemporaryDirectory m_dir{"test_fiff_raw_save_python"};
    Raw m_raw;
};

//=============================================================================================================

void TestFiffRawSavePython::initTestCase()
{
    m_rawPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(m_rawPath)), "test data missing");
    MNE_VERIFY(m_dir.is_valid());
    m_raw = read_raw_fif(m_rawPath).value();
    MNE_COMPARE(m_raw.first_samp, 12900);
    MNE_COMPARE(m_raw.last_samp, 12900 + 6007 - 1);
}

//=============================================================================================================

RowVectorXi TestFiffRawSavePython::picks() const
{
    // FIFF readers store channel names without spaces.
    const std::vector<std::string> names{"MEG 0113", "MEG 0112", "MEG 0111", "EEG 001", "STI 014", "EOG 061"};
    RowVectorXi sel(std::ssize(names));
    for (int k = 0; k < std::ssize(names); ++k)
        sel[k] = static_cast<int>(mne::index_of(m_raw.info.ch_names, names[k]));
    return sel;
}

//=============================================================================================================

void TestFiffRawSavePython::savesSubRange_data()
{
    mne::test::add_column<int>("decim");
    mne::test::add_column<int>("nsamp");
    mne::test::add_column<double>("dataAbsSum");
    mne::test::add_column<int>("stimNonZero");

    mne::test::new_row("full rate") << 1 << 2000 << 0.04324626235296161 << -1;
    mne::test::new_row("decim 3") << 3 << 667 << 0.014424178782531188 << 15;
}

void TestFiffRawSavePython::savesSubRange()
{
    MNE_FETCH(int, decim);
    MNE_FETCH(int, nsamp);
    MNE_FETCH(double, dataAbsSum);
    MNE_FETCH(int, stimNonZero);

    const RowVectorXi sel = picks();
    MNE_VERIFY(sel.minCoeff() >= 0);
    const std::string path = mne::utf8_from_path(m_dir.file_path(std::format("save-decim{}-raw.fif", decim)));
    {
        MNE_VERIFY(write_raw_fif(path, m_raw, sel, decim, 13900, 15899));
    }

    Raw back = read_raw_fif(path).value();
    MNE_COMPARE(back.info.nchan, 6);
    MNE_COMPARE(back.info.ch_names[4], std::string("STI 014"));
    MNE_COMPARE(back.first_samp, decim == 1 ? 13900 : 13900 / decim);
    MNE_COMPARE(back.last_samp - back.first_samp + 1, nsamp);
    MNE_VERIFY(std::abs(back.info.sfreq - 300.3074951171875 / decim) < 1e-3);

    MatrixXd data;
    MatrixXd times;
    MNE_VERIFY(back.read_raw_segment(data, times, back.first_samp, back.last_samp));
    MNE_COMPARE(static_cast<int>(data.cols()), nsamp);

    double sum = 0.0;
    for (int c : {0, 1, 2, 3, 5})
        sum += data.row(c).cwiseAbs().sum();
    MNE_VERIFY2(std::abs(sum - dataAbsSum) < 1e-5 * dataAbsSum, std::format("data abs sum {:.12g}", sum));

    // The trigger keeps its integer codes.
    MNE_VERIFY((data.row(4).array() == data.row(4).array().round()).all());
    if (stimNonZero >= 0)
        MNE_COMPARE(static_cast<int>((data.row(4).array() != 0.0).count()), stimNonZero);

    // Times start at the first written sample.
    MNE_COMPARE(times(0, 0), static_cast<double>(back.first_samp) / back.info.sfreq);
}

//=============================================================================================================

void TestFiffRawSavePython::rejectsInvalidRange()
{
    MNE_VERIFY(!write_raw_fif(m_dir.file_path("invalid-raw.fif"), m_raw, picks(), 1, 15000, 14000));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestFiffRawSavePython, MNE_TEST_DATA(savesSubRange), MNE_TEST(rejectsInvalidRange))
