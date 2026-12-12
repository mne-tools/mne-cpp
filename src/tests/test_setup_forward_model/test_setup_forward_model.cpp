// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

// test_setup_forward_model.cpp - Pattern 2 test for mne_setup_forward_model

#include "../common/mne_test.h"
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include "../../tools/forward/mne_setup_forward_model/mne_setup_forward_model_settings.h"
#include "../../tools/forward/mne_setup_forward_model/setupforwardmodel.h"
#include <algorithm>
#include <format>
#include <fstream>
#include <string_view>
#include <string>
#include <filesystem>


using namespace MNESETUPFORWARDMODEL;

class TestSetupForwardModel
{
public:
    TestSetupForwardModel()
    {
    }

private:
    bool createSyntheticTriFile(const std::string& filePath, float scale = 100.0f)
    {
        std::ofstream out(mne::path_from_utf8(filePath));
        if (!out)
            return false;
        out << "4\n";
        out << std::format("{} {} {}\n", 0.0 * scale, 0.0 * scale, 1.0 * scale);
        out << std::format("{} {} {}\n", 1.0 * scale, 0.0 * scale, 0.0 * scale);
        out << std::format("{} {} {}\n", 0.0 * scale, 1.0 * scale, 0.0 * scale);
        out << std::format("{} {} {}\n", 0.0 * scale, 0.0 * scale, 0.0 * scale);
        out << "4\n";
        out << "1 2 3\n";
        out << "1 2 4\n";
        out << "1 3 4\n";
        out << "2 3 4\n";
        return static_cast<bool>(out);
    }

    /** The names of the files in @p dir ending with @p suffix, sorted, as QDir::entryList({"*" + suffix}, QDir::Files). */
    static mne::StringList filesEndingWith(const std::string& dir, std::string_view suffix)
    {
        mne::StringList names;
        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(mne::path_from_utf8(dir))) {
            const std::string name = mne::utf8_from_path(entry.path().filename());
            if (entry.is_regular_file() && name.ends_with(suffix)) {
                names.push_back(name);
            }
        }
        std::ranges::sort(names);
        return names;
    }

    void createBemDirectory(const std::string& subjectsDir, const std::string& subject, bool homogeneous = false)
    {
        std::string bemDir = subjectsDir + "/" + subject + "/bem";
        std::filesystem::create_directories(mne::path_from_utf8(bemDir));
        createSyntheticTriFile(bemDir + "/inner_skull.tri");
        if (!homogeneous) {
            createSyntheticTriFile(bemDir + "/outer_skull.tri", 110.0f);
            createSyntheticTriFile(bemDir + "/outer_skin.tri", 120.0f);
        }
    }

public:
    void testSettingsDefaults()
    {
        const char* argv[] = {"test"};
        int argc = 1;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.scalpConductivity(), 0.3f);
        MNE_COMPARE(settings.skullConductivity(), 0.006f);
        MNE_COMPARE(settings.brainConductivity(), 0.3f);
        MNE_COMPARE(settings.homogeneous(), false);
        MNE_COMPARE(settings.useSurfFormat(), false);
        MNE_COMPARE(settings.icoLevel(), -1);
        MNE_COMPARE(settings.noSolution(), false);
        MNE_COMPARE(settings.swap(), true);
        MNE_COMPARE(settings.meters(), false);
        MNE_COMPARE(settings.innerShift(), 0.0f);
        MNE_COMPARE(settings.outerShift(), 0.0f);
        MNE_COMPARE(settings.scalpShift(), 0.0f);
        MNE_COMPARE(settings.overwrite(), false);
        MNE_VERIFY(settings.modelName().empty());
    }

    void testSettingsSubject()
    {
        const char* argv[] = {"test", "--subject", "sample"};
        int argc = 3;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.subject(), std::string("sample"));
    }

    void testSettingsSubjectsDir()
    {
        const char* argv[] = {"test", "--subjects-dir", "/tmp/subjects"};
        int argc = 3;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.subjectsDir(), std::string("/tmp/subjects"));
    }

    void testSettingsConductivities()
    {
        const char* argv[] = {"test", "--scalpc", "0.5", "--skullc", "0.01", "--brainc", "0.4"};
        int argc = 7;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.scalpConductivity(), 0.5f);
        MNE_COMPARE(settings.skullConductivity(), 0.01f);
        MNE_COMPARE(settings.brainConductivity(), 0.4f);
    }

    void testSettingsModelName()
    {
        const char* argv[] = {"test", "--model", "mymodel"};
        int argc = 3;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.modelName(), std::string("mymodel"));
    }

    void testSettingsHomog()
    {
        const char* argv[] = {"test", "--homog"};
        int argc = 2;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.homogeneous(), true);
    }

    void testSettingsSurf()
    {
        const char* argv[] = {"test", "--surf"};
        int argc = 2;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.useSurfFormat(), true);
    }

    void testSettingsIco()
    {
        const char* argv[] = {"test", "--ico", "4"};
        int argc = 3;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.icoLevel(), 4);
    }

    void testSettingsNosol()
    {
        const char* argv[] = {"test", "--nosol"};
        int argc = 2;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.noSolution(), true);
    }

    void testSettingsNoswap()
    {
        const char* argv[] = {"test", "--noswap"};
        int argc = 2;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.swap(), false);
    }

    void testSettingsMeters()
    {
        const char* argv[] = {"test", "--meters"};
        int argc = 2;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.meters(), true);
    }

    void testSettingsShifts()
    {
        const char* argv[] = {"test", "--innershift", "2.5", "--outershift", "3.0", "--scalpshift", "1.5"};
        int argc = 7;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.innerShift(), 2.5f);
        MNE_COMPARE(settings.outerShift(), 3.0f);
        MNE_COMPARE(settings.scalpShift(), 1.5f);
    }

    void testSettingsOverwrite()
    {
        const char* argv[] = {"test", "--overwrite"};
        int argc = 2;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.overwrite(), true);
    }

    void testSettingsCombined()
    {
        const char* argv[] = {"test",
                              "--subject", "sample", "--subjects-dir", "/tmp/sub",
                              "--homog", "--nosol", "--noswap", "--meters", "--overwrite",
                              "--scalpc", "0.5", "--skullc", "0.01", "--brainc", "0.4",
                              "--model", "mymodel",
                              "--innershift", "2.0", "--outershift", "3.0", "--scalpshift", "1.0",
                              "--ico", "5", "--surf"};
        int argc = 27;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        MNE_COMPARE(settings.subject(), std::string("sample"));
        MNE_COMPARE(settings.subjectsDir(), std::string("/tmp/sub"));
        MNE_COMPARE(settings.homogeneous(), true);
        MNE_COMPARE(settings.noSolution(), true);
        MNE_COMPARE(settings.swap(), false);
        MNE_COMPARE(settings.meters(), true);
        MNE_COMPARE(settings.overwrite(), true);
        MNE_COMPARE(settings.scalpConductivity(), 0.5f);
        MNE_COMPARE(settings.skullConductivity(), 0.01f);
        MNE_COMPARE(settings.brainConductivity(), 0.4f);
        MNE_COMPARE(settings.modelName(), std::string("mymodel"));
        MNE_COMPARE(settings.innerShift(), 2.0f);
        MNE_COMPARE(settings.outerShift(), 3.0f);
        MNE_COMPARE(settings.scalpShift(), 1.0f);
        MNE_COMPARE(settings.icoLevel(), 5);
        MNE_COMPARE(settings.useSurfFormat(), true);
    }

    void testRunNoSubjectsDir()
    {
        const char* argv[] = {"test", "--subject", "sample"};
        int argc = 3;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 1);
    }

    void testRunNoSubject()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str()};
        int argc = 3;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 1);
    }

    void testRunMissingSubjectDir()
    {
        const char* argv[] = {"test", "--subjects-dir", "/nonexistent/path", "--subject", "sample"};
        int argc = 5;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 1);
    }

    void testRunMissingBemDir()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        std::filesystem::create_directories(tmpDir.file_path("sample"));
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(), "--subject", "sample"};
        int argc = 5;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 1);
    }

    void testRunMissingInnerSkull()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        std::filesystem::create_directories(tmpDir.file_path("sample/bem"));
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(), "--subject", "sample"};
        int argc = 5;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 1);
    }

    void testRunMissingOuterSkull()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", true);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(), "--subject", "sample"};
        int argc = 5;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 1);
    }

    void testRunHomogNoSol()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", true);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--homog", "--nosol", "--overwrite"};
        int argc = 8;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
        std::string bemDir = mne::utf8_from_path(tmpDir.file_path("sample/bem"));
        MNE_VERIFY(!filesEndingWith(bemDir, "-bem.fif").empty());
        MNE_VERIFY(!filesEndingWith(bemDir, ".pnt").empty());
        MNE_VERIFY(!filesEndingWith(bemDir, ".surf").empty());
    }

    void testRunThreeLayerNoSol()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", false);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--nosol", "--overwrite"};
        int argc = 7;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
        std::string bemDir = mne::utf8_from_path(tmpDir.file_path("sample/bem"));
        MNE_COMPARE(filesEndingWith(bemDir, ".pnt").size(), std::size_t(3));
        MNE_COMPARE(filesEndingWith(bemDir, ".surf").size(), std::size_t(3));
    }

    void testRunWithModelName()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", true);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--homog", "--nosol", "--overwrite", "--model", "test_model"};
        int argc = 10;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(mne::utf8_from_path(tmpDir.file_path("sample/bem/test_model-bem.fif")))));
    }

    void testRunOverwriteProtection()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", true);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        {
            const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                                  "--subject", "sample", "--homog", "--nosol", "--overwrite", "--model", "ow_test"};
            int argc = 10;
            MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
            SetupForwardModel model(settings);
            MNE_COMPARE(model.run(), 0);
        }
        {
            const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                                  "--subject", "sample", "--homog", "--nosol", "--model", "ow_test"};
            int argc = 9;
            MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
            SetupForwardModel model(settings);
            MNE_COMPARE(model.run(), 1);
        }
    }

    void testRunWithShift()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", true);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--homog", "--nosol", "--overwrite", "--innershift", "2.0"};
        int argc = 10;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
    }

    void testRunNoswap()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", true);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--homog", "--nosol", "--overwrite", "--noswap"};
        int argc = 9;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
    }

    void testRunWithMeters()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        std::string bemDir = mne::utf8_from_path(tmpDir.file_path("sample/bem"));
        std::filesystem::create_directories(mne::path_from_utf8(bemDir));
        createSyntheticTriFile(bemDir + "/inner_skull.tri", 0.1f);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--homog", "--nosol", "--overwrite", "--meters"};
        int argc = 9;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
    }

    void testRunWithCustomConductivities()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", false);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--nosol", "--overwrite",
                              "--scalpc", "0.5", "--skullc", "0.01", "--brainc", "0.4"};
        int argc = 13;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
    }

    void testRunThreeLayerWithShifts()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", false);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--nosol", "--overwrite",
                              "--innershift", "1.0", "--outershift", "2.0", "--scalpshift", "3.0"};
        int argc = 13;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
    }

    void testRunSubjectNamedSurface()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        std::string bemDir = mne::utf8_from_path(tmpDir.file_path("sample/bem"));
        std::filesystem::create_directories(mne::path_from_utf8(bemDir));
        createSyntheticTriFile(bemDir + "/sample-inner_skull.tri");
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--homog", "--nosol", "--overwrite"};
        int argc = 8;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
    }

    void testPntFileContents()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", true);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--homog", "--nosol", "--overwrite"};
        int argc = 8;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
        std::string bemDir = mne::utf8_from_path(tmpDir.file_path("sample/bem"));
        mne::StringList pntFiles = filesEndingWith(bemDir, ".pnt");
        MNE_VERIFY(!pntFiles.empty());
        std::ifstream in(mne::path_from_utf8(bemDir + "/" + pntFiles.front()));
        MNE_VERIFY(in.is_open());
        int nVerts = 0;
        in >> nVerts;
        MNE_COMPARE(nVerts, 4);
    }

    void testRunHomogWithSolution()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", true);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--homog", "--overwrite"};
        int argc = 7;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
        std::string bemDir = mne::utf8_from_path(tmpDir.file_path("sample/bem"));
        MNE_VERIFY(!filesEndingWith(bemDir, "-sol.fif").empty());
    }

    void testRunThreeLayerWithSolution()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        createBemDirectory(mne::utf8_from_path(tmpDir.path()), "sample", false);
        const std::string dirBytes = mne::utf8_from_path(tmpDir.path());
        const char* argv[] = {"test", "--subjects-dir", dirBytes.c_str(),
                              "--subject", "sample", "--overwrite"};
        int argc = 5;
        MNESetupForwardModelSettings settings(&argc, const_cast<char**>(argv));
        SetupForwardModel model(settings);
        MNE_COMPARE(model.run(), 0);
        std::string bemDir = mne::utf8_from_path(tmpDir.file_path("sample/bem"));
        MNE_VERIFY(!filesEndingWith(bemDir, "-sol.fif").empty());
    }
};

MNE_TEST_MAIN(TestSetupForwardModel, MNE_TEST(testSettingsDefaults), MNE_TEST(testSettingsSubject), MNE_TEST(testSettingsSubjectsDir), MNE_TEST(testSettingsConductivities), MNE_TEST(testSettingsModelName), MNE_TEST(testSettingsHomog), MNE_TEST(testSettingsSurf), MNE_TEST(testSettingsIco), MNE_TEST(testSettingsNosol), MNE_TEST(testSettingsNoswap), MNE_TEST(testSettingsMeters), MNE_TEST(testSettingsShifts), MNE_TEST(testSettingsOverwrite), MNE_TEST(testSettingsCombined), MNE_TEST(testRunNoSubjectsDir), MNE_TEST(testRunNoSubject), MNE_TEST(testRunMissingSubjectDir), MNE_TEST(testRunMissingBemDir), MNE_TEST(testRunMissingInnerSkull), MNE_TEST(testRunMissingOuterSkull), MNE_TEST(testRunHomogNoSol), MNE_TEST(testRunThreeLayerNoSol), MNE_TEST(testRunWithModelName), MNE_TEST(testRunOverwriteProtection), MNE_TEST(testRunWithShift), MNE_TEST(testRunNoswap), MNE_TEST(testRunWithMeters), MNE_TEST(testRunWithCustomConductivities), MNE_TEST(testRunThreeLayerWithShifts), MNE_TEST(testRunSubjectNamedSurface), MNE_TEST(testPntFileContents), MNE_TEST(testRunHomogWithSolution), MNE_TEST(testRunThreeLayerWithSolution))
