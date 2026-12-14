//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fine_calibration.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for FineCalibration class.
 */

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/temporary_directory.h>
#include <mne/dsp/sss/fine_calibration.h>

#include <Eigen/Core>
#include <cmath>
#include <filesystem>
#include <string>

using namespace mne;
using namespace Eigen;

class TestFineCalibration
{
public:
    void initTestCase()
    {
        MNE_VERIFY(m_dir.is_valid());
        m_path = m_dir.file_path("sss_cal.dat");
    }

    void testReadMatchesMne()
    {
        // First lines of MNE-sample-data/SSS/sss_cal_mgh.dat, plus a 3-term gradiometer line
        MNE_VERIFY(write_text_file(
            m_path,
            "# comment\n"
            "113\t-0.106600 0.046400 -0.060400 -0.012700 0.005700 -0.999903 -0.186801 -0.982403 -0.003300 -0.981020 0.192489 0.022924 -0.008282\n"
            "111 -0.106600 0.046400 -0.060400 -0.012700 0.005700 -0.999903 -0.186801 -0.982403 -0.003300 -0.981020 0.192489 0.022924 0.996645\n"
            "MEG2643 0.101700 -0.036100 -0.027800 0.341491 0.939874 -0.004500 0.027699 -0.005300 0.999573 0.942189 -0.333982 -0.026877 0.001 -0.002 0.003\n"));

        // mne.preprocessing.read_fine_calibration: locs[:3] position, locs[9:12] coil normal, imb_cals
        const auto cal = FineCalibration::read(m_path);
        MNE_VERIFY(cal);
        MNE_COMPARE(cal->size(), 3);
        const FineCalibrationEntry* grad = cal->find(113);
        MNE_VERIFY(grad);
        MNE_VERIFY((grad->position - Vector3d(-0.1066, 0.0464, -0.0604)).norm() < 1e-12);
        MNE_VERIFY((grad->orientation.row(2).transpose() - Vector3d(-0.98102, 0.192489, 0.022924)).norm() < 1e-12);
        MNE_COMPARE(grad->imbalance.size(), static_cast<Index>(1));
        MNE_VERIFY(std::abs(grad->imbalance(0) + 0.008282) < 1e-12);
        MNE_COMPARE(cal->find(2643)->imbalance.size(), static_cast<Index>(3));
        MNE_VERIFY(!cal->find(2642));

        // Magnetometers (numbers ending in 1) contribute their calibration, gradiometers their imbalance
        MNE_VERIFY((cal->gain_vector() - Vector3d(1.0, 0.996645, 1.0)).norm() < 1e-12);
        const MatrixXd imb = cal->imbalance_matrix();
        MNE_VERIFY(std::abs(imb(0, 0) + 0.008282) < 1e-12 && (imb.row(1).array() == 0.0).all() && std::abs(imb(2, 2) - 0.003) < 1e-12);
    }

    void testWriteAndRead()
    {
        FineCalibration cal;
        FineCalibrationEntry e;
        e.chNumber = 113;
        e.position = Vector3d(-0.1066, 0.0464, -0.0604);
        e.orientation.row(2) = Vector3d(-0.98102, 0.192489, 0.022924).transpose();
        e.imbalance = Vector3d(0.001, -0.002, 0.003);
        cal.push_back(e);
        MNE_VERIFY(cal.write(m_path));

        // Like mne.preprocessing.write_fine_calibration (MNE-Python >= 1.13) and MaxFilter: the bare channel number, values
        // %0.6f (reading accepts the name MEG0113 as well)
        MNE_COMPARE(read_text_file(m_path).value(),
                    std::string("113 -0.106600 0.046400 -0.060400 1.000000 0.000000 0.000000 0.000000 1.000000 0.000000 -0.981020 0.192489 0.022924 0.001000 -0.002000 0.003000\n"));

        const FineCalibration back = FineCalibration::read(m_path).value();
        const FineCalibrationEntry* found = back.find(113);
        MNE_VERIFY(found);
        MNE_VERIFY((found->position - e.position).norm() < 1e-9 && (found->imbalance - e.imbalance).norm() < 1e-9 && (found->orientation - e.orientation).norm() < 1e-9);
    }

    void testReadRejectsWhatMneRejects()
    {
        MNE_VERIFY(write_text_file(m_path, "# comment only\n\n"));
        MNE_VERIFY(FineCalibration::read(m_path).value().empty());
        MNE_VERIFY(write_text_file(m_path, "211 1.0 0.0 0.0 0.0\n"));
        MNE_VERIFY(!FineCalibration::read(m_path));
        MNE_VERIFY(!FineCalibration::read("/nonexistent/path/file.dat"));
        MNE_VERIFY(!FineCalibration().write("/nonexistent/dir/file.dat"));
    }

private:
    mne::TemporaryDirectory m_dir;
    std::filesystem::path m_path;
};

MNE_TEST_MAIN(TestFineCalibration, MNE_TEST(testReadMatchesMne), MNE_TEST(testWriteAndRead), MNE_TEST(testReadRejectsWhatMneRejects))
