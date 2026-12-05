//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_latest_value.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of LatestValue: one writer publishes without waiting, readers on other threads see only whole values.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/latest_value.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest/QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
/**
 * DECLARE CLASS TestBaseLatestValue
 */
class TestBaseLatestValue : public QObject
{
    Q_OBJECT

private slots:
    void readsTheNewest();
    void concurrentReadersSeeWholeValues();
};

//=============================================================================================================

void TestBaseLatestValue::readsTheNewest()
{
    LatestValue<std::vector<int>> slot(std::vector<int>(4, 0));
    std::vector<int> value;
    QCOMPARE(slot.read(value), std::uint64_t{0});
    QVERIFY(value.empty());
    QCOMPARE(slot.visit([](const std::vector<int>&, std::uint64_t, std::uint64_t) { QFAIL("nothing is published"); }), std::uint64_t{0});

    // Three publications without a reader: the reader gets the last one, with its tag
    for (int k = 1; k <= 3; ++k) {
        std::ranges::fill(slot.back(), k);
        slot.publish(100U * static_cast<std::uint64_t>(k));
    }
    QCOMPARE(slot.version(), std::uint64_t{3});
    std::uint64_t tag = 0;
    QCOMPARE(slot.read(value, &tag), std::uint64_t{3});
    QCOMPARE(value, std::vector<int>(4, 3));
    QCOMPARE(tag, std::uint64_t{300});
    // Reading again without a publication gives the same value
    QCOMPARE(slot.read(value), std::uint64_t{3});
    std::ranges::fill(slot.back(), 4);
    slot.publish(400);
    QCOMPARE(slot.visit([](const std::vector<int>& v, std::uint64_t version, std::uint64_t t) {
        QCOMPARE(v.front(), 4);
        QCOMPARE(version, std::uint64_t{4});
        QCOMPARE(t, std::uint64_t{400});
    }),
             std::uint64_t{4});
}

//=============================================================================================================

void TestBaseLatestValue::concurrentReadersSeeWholeValues()
{
    // The writer fills a whole matrix with its version; a torn read would mix two versions
    constexpr std::uint64_t kPublications = 20000;
    LatestValue<Eigen::MatrixXd> slot(Eigen::MatrixXd::Zero(16, 16));
    std::atomic<bool> done{false};
    std::thread writer([&] {
        for (std::uint64_t k = 1; k <= kPublications; ++k) {
            slot.back().setConstant(static_cast<double>(k));
            slot.publish(k);
        }
        done.store(true);
    });
    std::atomic<bool> whole{true};
    std::vector<std::thread> readers;
    readers.reserve(3);
    for (int r = 0; r < 3; ++r) {
        readers.emplace_back([&] {
            Eigen::MatrixXd value;
            std::uint64_t last = 0;
            while (!done.load()) {
                std::uint64_t tag = 0;
                const std::uint64_t version = slot.read(value, &tag);
                if (version == 0) {
                    continue;
                }
                const bool ok = version >= last && tag == version && value.minCoeff() == value.maxCoeff() && value(0, 0) == static_cast<double>(version);
                if (!ok) {
                    whole.store(false);
                }
                last = version;
            }
        });
    }
    writer.join();
    for (std::thread& reader : readers) {
        reader.join();
    }
    QVERIFY(whole.load());
    Eigen::MatrixXd last;
    QCOMPARE(slot.read(last), kPublications);
    QCOMPARE(last(15, 15), static_cast<double>(kPublications));
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestBaseLatestValue)
#include "test_base_latest_value.moc"
