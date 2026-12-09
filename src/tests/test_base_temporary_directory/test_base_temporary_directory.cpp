//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_temporary_directory.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests TemporaryDirectory: a new, unique directory under the temporary directory, removed with its
 *           contents unless asked to stay.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/temporary_directory.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <fstream>
#include <set>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
/**
 * Tests TemporaryDirectory.
 */
class TestBaseTemporaryDirectory : public QObject
{
    Q_OBJECT

private slots:
    void makesAnEmptyDirectoryUnderTheTemporaryDirectory();
    void namesAreUnique();
    void removesTheDirectoryWithItsContents();
    void keepsTheDirectoryWithoutAutoRemove();
};

//=============================================================================================================

void TestBaseTemporaryDirectory::makesAnEmptyDirectoryUnderTheTemporaryDirectory()
{
    const TemporaryDirectory dir("test_base_temporary_directory");
    QVERIFY(dir.is_valid());
    QVERIFY(std::filesystem::is_directory(dir.path()));
    QVERIFY(std::filesystem::is_empty(dir.path()));
    QVERIFY(std::filesystem::equivalent(dir.path().parent_path(), std::filesystem::temp_directory_path()));
    QVERIFY(dir.path().filename().string().starts_with("test_base_temporary_directory-"));
    QCOMPARE(dir.file_path("a_raw.fif"), dir.path() / "a_raw.fif");
}

//=============================================================================================================

void TestBaseTemporaryDirectory::namesAreUnique()
{
    std::set<std::filesystem::path> paths;
    for (int i = 0; i < 20; ++i) {
        const TemporaryDirectory dir("test_base_temporary_directory");
        QVERIFY(dir.is_valid());
        paths.insert(dir.path());
    }
    QCOMPARE(paths.size(), std::size_t{20});
    const TemporaryDirectory first("test_base_temporary_directory");
    const TemporaryDirectory second("test_base_temporary_directory");
    QVERIFY(first.path() != second.path());
    QVERIFY(std::filesystem::is_directory(first.path()) && std::filesystem::is_directory(second.path()));
}

//=============================================================================================================

void TestBaseTemporaryDirectory::removesTheDirectoryWithItsContents()
{
    std::filesystem::path path;
    {
        const TemporaryDirectory dir("test_base_temporary_directory");
        path = dir.path();
        std::filesystem::create_directories(dir.file_path("sub/deeper"));
        std::ofstream(dir.file_path("sub/deeper/data.txt")) << "samples";
        QVERIFY(std::filesystem::exists(dir.file_path("sub/deeper/data.txt")));
    }
    QVERIFY(!path.empty());
    QVERIFY(!std::filesystem::exists(path));
}

//=============================================================================================================

void TestBaseTemporaryDirectory::keepsTheDirectoryWithoutAutoRemove()
{
    std::filesystem::path path;
    {
        TemporaryDirectory dir("test_base_temporary_directory");
        dir.set_auto_remove(false);
        path = dir.path();
    }
    QVERIFY(std::filesystem::is_directory(path));
    std::filesystem::remove_all(path);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestBaseTemporaryDirectory)
#include "test_base_temporary_directory.moc"
