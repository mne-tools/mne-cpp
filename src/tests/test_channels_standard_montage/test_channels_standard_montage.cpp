//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_channels_standard_montage.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for the standard montages of make_standard_montage().
 */

#include <mne/channels/dig_montage.h>
#include <mne/core/constants.h>

#include <QtTest>
#include <QObject>
#include <Eigen/Core>
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

using namespace mne;
using namespace Eigen;

namespace
{

// The montage of a kind, which must exist.
DigMontage montage(std::string_view kind)
{
    const Expected<DigMontage> result = make_standard_montage(kind);
    return result ? *result : DigMontage{};
}

// The position of an electrode or fiducial of the standard_1005 montage; Nz, LPA and RPA are its cardinal points.
std::optional<Vector3d> find(std::string_view name)
{
    const DigMontage m = montage("standard_1005");
    const auto fiducial = std::to_array<std::pair<std::string_view, int>>({{"Nz", FIFFV_POINT_NASION}, {"LPA", FIFFV_POINT_LPA}, {"RPA", FIFFV_POINT_RPA}});
    for (const auto& [fiducialName, ident] : fiducial) {
        if (name != fiducialName)
            continue;
        for (std::size_t k = 0; k < m.dig.size(); ++k) {
            if (m.dig[k].kind == FIFFV_POINT_CARDINAL && m.dig[k].ident == ident)
                return Vector3d(m.dig[k].r[0], m.dig[k].r[1], m.dig[k].r[2]);
        }
    }
    const auto it = std::ranges::find(m.ch_names, name);
    if (it == m.ch_names.end())
        return std::nullopt;
    return electrode_positions(m)[static_cast<std::size_t>(it - m.ch_names.begin())];
}

} // namespace

class TestStandardMontage : public QObject
{
    Q_OBJECT

private slots:
    void testMontage1020Count()
    {
        QCOMPARE(montage("standard_1020").ch_names.size(), std::size_t(21));
    }

    void testMontage1010Count()
    {
        QCOMPARE(montage("standard_1010").ch_names.size(), std::size_t(73));
    }

    void testElectrodeNames1020()
    {
        const StringList names = montage("standard_1020").ch_names;
        QCOMPARE(names.front(), std::string("Fp1"));
        QVERIFY(std::ranges::find(names, "Cz") != names.end());
        QVERIFY(std::ranges::find(names, "A2") != names.end());
    }

    void testFiducialsAreCardinalPoints()
    {
        // Every standard montage has the nasion, LPA and RPA of the table as its first points
        for (const std::string_view kind : {"standard_1020", "standard_1010", "standard_1005"}) {
            const DigMontage m = montage(kind);
            QCOMPARE(m.dig.size(), m.ch_names.size() + 3);
            for (std::size_t k = 0; k < 3; ++k)
                QCOMPARE(m.dig[k].kind, FIFFV_POINT_CARDINAL);
        }
        QVERIFY(find("Nz") && find("LPA") && find("RPA"));
        QVERIFY(find("LPA")->x() < 0.0 && find("RPA")->x() > 0.0);
        // In standard_1005 the fiducials are not electrodes
        const StringList names = montage("standard_1005").ch_names;
        QVERIFY(std::ranges::find(names, "LPA") == names.end());
        QVERIFY(std::ranges::find(names, "Nz") == names.end());
    }

    void testPositionsReasonableRange()
    {
        // All electrodes should be within ~12 cm of origin
        const DigMontage m = montage("standard_1020");
        const std::vector<Vector3d> positions = electrode_positions(m);
        for (std::size_t k = 0; k < positions.size(); ++k) {
            const double r = positions[k].norm();
            QVERIFY2(r > 0.01 && r < 0.15, m.ch_names[k].c_str());
        }
    }

    void testSymmetry()
    {
        // Fp1 and Fp2 should be symmetric about midline
        const auto fp1 = find("Fp1");
        const auto fp2 = find("Fp2");
        QVERIFY(fp1 && fp2);
        QVERIFY(std::abs(fp1->x() + fp2->x()) < 0.005);
        QVERIFY(std::abs(fp1->y() - fp2->y()) < 0.005);
        QVERIFY(std::abs(fp1->z() - fp2->z()) < 0.005);
    }

    void testPositionsMatchPython()
    {
        // Reference values produced by mne.channels.make_standard_montage("standard_1005")
        // (mne 1.11.0): 343 electrodes from Fp1 to A2, without the fiducials; dig points are single precision.
        const DigMontage m = montage("standard_1005");
        QCOMPARE(m.ch_names.size(), std::size_t(343));
        QCOMPARE(m.ch_names.front(), std::string("Fp1"));
        QCOMPARE(m.ch_names.back(), std::string("A2"));
        Vector3d sum = Vector3d::Zero();
        for (const Vector3d& position : electrode_positions(m))
            sum += position;
        QVERIFY((sum - Vector3d(0.23258589999999968, -5.762538499999998, 7.280988999999997)).norm() < 1e-6);

        const std::vector<std::pair<std::string, Vector3d>> expected{{"Cz", {0.0004009, -0.009167, 0.100244}},
                                                                     {"A1", {-0.0860761, -0.0249897, -0.067986}},
                                                                     {"Fp1", {-0.0294367, 0.0839171, -0.00699}},
                                                                     {"O2", {0.0298426, -0.112156, 0.0088}}};
        for (const auto& [name, position] : expected) {
            const auto pos = find(name);
            QVERIFY(pos);
            QVERIFY2((*pos - position).norm() < 1e-7, name.c_str());
        }
        // The smaller systems are subsets of the same table
        for (const std::string_view kind : {"standard_1020", "standard_1010"}) {
            const DigMontage subset = montage(kind);
            const std::vector<Vector3d> positions = electrode_positions(subset);
            for (std::size_t k = 0; k < subset.ch_names.size(); ++k) {
                const auto pos = find(subset.ch_names[k]);
                QVERIFY(pos);
                QCOMPARE(positions[k], *pos);
            }
        }
    }

    void testUnknownKind()
    {
        // A kind that names no system gives an error, not an empty montage
        const Expected<DigMontage> unknown = make_standard_montage("standard_9999");
        QVERIFY(!unknown);
        QCOMPARE(unknown.error().code, ErrorCode::NotFound);
    }

    void testUniqueNames()
    {
        const StringList names = montage("standard_1010").ch_names;
        QCOMPARE(std::set<std::string>(names.begin(), names.end()).size(), names.size());
    }

    void testMakeDigMontage()
    {
        // Named positions with fiducials, as mne.channels.make_dig_montage; a repeated name keeps its last position
        const std::vector<std::string> names{"EEG 001", "EEG 002", "EEG 001"};
        const std::vector<Vector3d> positions{Vector3d(0.0, 0.0, 0.1), Vector3d(0.1, 0.0, 0.0), Vector3d(0.0, 0.1, 0.0)};
        const DigMontage m = make_dig_montage(names, positions, Vector3d(0.0, 0.1, 0.0), Vector3d(-0.08, 0.0, 0.0), Vector3d(0.08, 0.0, 0.0));
        QCOMPARE(m.ch_names, StringList({"EEG 001", "EEG 002"}));
        QCOMPARE(m.dig.size(), std::size_t(5));
        QCOMPARE(m.dig[3].ident, 1);
        QVERIFY((electrode_positions(m)[0] - Vector3d(0.0, 0.1, 0.0)).norm() < 1e-7);
        // Positions without a name are left out
        QCOMPARE(make_dig_montage(std::vector<std::string>{"Cz"}, positions).ch_names.size(), std::size_t(1));
    }
};

QTEST_GUILESS_MAIN(TestStandardMontage)
#include "test_channels_standard_montage.moc"
