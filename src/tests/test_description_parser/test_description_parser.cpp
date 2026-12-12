//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_description_parser.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Checks the averaging / covariance description parser against MNE-C interpret.c.
 *
 * The reference is MNE-C mne_browse_raw/interpret.c (interpret_ave_desc,
 * interpret_cov_desc), which the parser ports: every accepted file must yield
 * the values MNE-C would store, and every input MNE-C rejects must be
 * rejected here, not silently accepted with a default.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../../tools/preprocessing/mne_process_raw/description_parser.h"
#include <mne/core/evoked_set.h>
#include <mne/base/string_utils.h>
#include <mne/base/byte_stream.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <vector>
#include <string>
#include <filesystem>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEPROCESSRAWAPP;
using namespace mne;

//=============================================================================================================
/**
 * DECLARE CLASS TestDescriptionParser
 *
 * @brief Checks DescriptionParser against the MNE-C description-file rules.
 */
class TestDescriptionParser
{
private:
    std::string write(const std::string& content);

    mne::TemporaryDirectory m_dir;
    int m_count = 0;

public:
    void initTestCase();

    void average_full();
    void average_masks();
    void average_rejected_data();
    void average_rejected();

    void covariance_full();
    void covariance_rejected_data();
    void covariance_rejected();

    void average_sample_file();
    void covariance_sample_file();
    void covariance_sample_file_ernoise();
    void average_missing_file();
    void covariance_missing_file();
};

//=============================================================================================================
// DEFINE METHODS
//=============================================================================================================

std::string TestDescriptionParser::write(const std::string& content)
{
    const std::filesystem::path path = m_dir.file_path(std::format("desc{}.txt", ++m_count));
    static_cast<void>(mne::write_text_file(path, content));
    return mne::utf8_from_path(path);
}

//=============================================================================================================

void TestDescriptionParser::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
}

//=============================================================================================================

void TestDescriptionParser::average_full()
{
    // Layout of MNE-sample-data/MEG/sample/audvis.ave plus every optional keyword.
    const std::string path = write(R"(# comment
average {
    name        "Audio visual"
    outfile     out-ave.fif
    logfile     out-ave.log   # trailing comment
    eventfile   out.eve
    fixskew
    gradReject  2000e-13
    magReject   4e-12
    eegReject   0e-6
    eogReject   150e-6
    ecgReject   1e-3
    gradFlat    1e-13
    magFlat     1e-15
    eegFlat     1e-7
    eogFlat     2e-7
    ecgFlat     3e-7
    stimIgnore  -0.05
    category {
        name    "Left Auditory"
        event   1
        event   5
        tmin    -0.2
        tmax    0.5
        bmin    -0.2
        bmax    0
        delay   0.012
        nextevent 3
        prevevent 4
        ignore  64
        stderr
        abs
        color   1 0.5 0
    }
    CONDITION {
        name    second
        event   2# comment right after a word
        tmin    -0.1
        tmax    0.3
        basemin -0.1
    }
    condition {
        name    third
        event   3
        tmin    -0.1
        tmax    0.3
        basemin -0.1
        basemax 0
    }
}
)");

    const std::optional<AverageDescription> parsed = DescriptionParser::read_average(path);
    MNE_VERIFY(parsed);
    const AverageDescription& d = *parsed;

    MNE_COMPARE(d.comment, std::string("Audio visual"));
    MNE_COMPARE(d.filename, std::string("out-ave.fif"));
    MNE_COMPARE(d.logFile, std::string("out-ave.log"));
    MNE_COMPARE(d.eventFile, std::string("out.eve"));
    MNE_VERIFY(d.fixSkew);

    MNE_VERIFY(mne::test::fuzzy_compare(d.rej.megGradReject, 2000e-13f));
    MNE_VERIFY(mne::test::fuzzy_compare(d.rej.megMagReject, 4e-12f));
    MNE_COMPARE(d.rej.eegReject, 0.0f);
    MNE_COMPARE(d.rej.eogReject, 150e-6f);
    MNE_COMPARE(d.rej.ecgReject, 1e-3f);
    MNE_VERIFY(mne::test::fuzzy_compare(d.rej.megGradFlat, 1e-13f));
    MNE_VERIFY(mne::test::fuzzy_compare(d.rej.megMagFlat, 1e-15f));
    MNE_VERIFY(mne::test::fuzzy_compare(d.rej.eegFlat, 1e-7f));
    MNE_VERIFY(mne::test::fuzzy_compare(d.rej.eogFlat, 2e-7f));
    MNE_VERIFY(mne::test::fuzzy_compare(d.rej.ecgFlat, 3e-7f));
    MNE_COMPARE(d.rej.stimIgnore, 0.05f);

    MNE_COMPARE(d.categories.size(), 3);
    const AverageCategory& a = d.categories[0];
    MNE_COMPARE(a.comment, std::string("Left Auditory"));
    MNE_COMPARE(a.events, (std::vector<unsigned int>{1, 5}));
    MNE_COMPARE(a.tmin, -0.2f);
    MNE_COMPARE(a.tmax, 0.5f);
    MNE_VERIFY(a.doBaseline);
    MNE_COMPARE(a.bmin, -0.2f);
    MNE_COMPARE(a.bmax, 0.0f);
    MNE_COMPARE(a.delay, 0.012f);
    MNE_COMPARE(a.nextEvent, 3u);
    MNE_COMPARE(a.prevEvent, 4u);
    MNE_COMPARE(a.ignore, 64u);
    // check_cat: unset prev/next ignore masks inherit "ignore".
    MNE_COMPARE(a.prevIgnore, 64u);
    MNE_COMPARE(a.nextIgnore, 64u);
    MNE_VERIFY(a.doStdErr);
    MNE_VERIFY(a.doAbs);
    MNE_COMPARE(a.color[1], 0.5f);

    // Only one baseline limit given: no baseline correction.
    const AverageCategory& b = d.categories[1];
    MNE_COMPARE(b.comment, std::string("second"));
    MNE_VERIFY(!b.doBaseline);
    MNE_VERIFY(!b.doStdErr);
    MNE_COMPARE(b.ignore, 0u);
    MNE_COMPARE(b.events, std::vector<unsigned int>{2});
    const AverageCategory& c = d.categories[2];
    MNE_VERIFY(c.doBaseline);
    MNE_COMPARE(c.bmin, -0.1f);
    MNE_COMPARE(c.bmax, 0.0f);
}

//=============================================================================================================

void TestDescriptionParser::average_masks()
{
    const std::string path = write(R"(average {
    category {
        name c
        event 1
        tmin -0.1
        tmax 0.1
        mask 255
        prevmask 15
        nextignore 7
        prevignore 3
    }
})");

    const std::optional<AverageDescription> parsed = DescriptionParser::read_average(path);
    MNE_VERIFY(parsed);
    const AverageDescription& d = *parsed;
    const AverageCategory& c = d.categories[0];
    // A mask keeps the given trigger lines, i.e. ignores the complement.
    MNE_COMPARE(c.ignore, ~255u);
    // Later keywords overwrite earlier ones, as in interpret.c.
    MNE_COMPARE(c.prevIgnore, 3u);
    MNE_COMPARE(c.nextIgnore, 7u);
    // Without a name the average gets the default comment.
    MNE_COMPARE(d.comment, std::string("Average"));
}

//=============================================================================================================

void TestDescriptionParser::average_rejected_data()
{
    mne::test::add_column<std::string>("content");

    const auto cat = [](const std::string& s) {
        return std::format("category {{ name c event 1 tmin -0.1 tmax 0.1 {} }}", s);
    };
    const auto inCat = [&](const std::string& s) {
        return std::format("average {{ {} }}", cat(s));
    };

    mne::test::new_row("no categories") << "average { name x }";
    mne::test::new_row("empty file") << "# nothing";
    mne::test::new_row("missing brace") << "average name x";
    mne::test::new_row("stray brace") << "{ average { }";
    mne::test::new_row("nested average") << "average { average { } }";
    mne::test::new_row("category outside average") << "category { name c event 1 }";
    mne::test::new_row("nested category") << std::format("average {{ category {{ {} }} }}", cat(""));
    mne::test::new_row("category without name") << "average { category { event 1 tmin -0.1 tmax 0.1 } }";
    mne::test::new_row("category without event") << "average { category { name c tmin -0.1 tmax 0.1 } }";
    mne::test::new_row("empty time range") << "average { category { name c event 1 tmin 0.1 tmax 0.1 } }";
    mne::test::new_row("reversed baseline") << inCat("bmin 0.05 bmax -0.05");
    mne::test::new_row("zero event") << inCat("event 0");
    mne::test::new_row("negative nextevent") << inCat("nextevent -1");
    mne::test::new_row("zero prevevent") << inCat("prevevent 0");
    mne::test::new_row("negative ignore") << inCat("ignore -1");
    mne::test::new_row("negative prevignore") << inCat("prevignore -2");
    mne::test::new_row("negative nextignore") << inCat("nextignore -3");
    mne::test::new_row("zero mask") << inCat("mask 0");
    mne::test::new_row("negative prevmask") << inCat("prevmask -1");
    mne::test::new_row("zero nextmask") << inCat("nextmask 0");
    mne::test::new_row("color above one") << inCat("color 1 2 0");
    mne::test::new_row("color below zero") << inCat("color 0 -0.5 0");
    mne::test::new_row("bad float") << inCat("tmin abc");
    mne::test::new_row("bad integer") << inCat("event x");
    mne::test::new_row("truncated value") << "average { category { name c event";
    mne::test::new_row("rejection in category") << inCat("gradReject 1e-10");
    mne::test::new_row("rejection outside average") << std::format("gradReject 1e-10 average {{ {} }}", cat(""));
    mne::test::new_row("bad rejection value") << std::format("average {{ eegReject much {} }}", cat(""));
    mne::test::new_row("outfile in category") << inCat("outfile x.fif");
    mne::test::new_row("tmin outside category") << std::format("average {{ tmin 0 {} }}", cat(""));
    mne::test::new_row("stderr outside category") << std::format("average {{ stderr {} }}", cat(""));
    mne::test::new_row("name outside average") << "name x";
    mne::test::new_row("fixskew in category") << inCat("fixskew");
    mne::test::new_row("name without value") << "average { name";
    mne::test::new_row("logfile without value") << "average { logfile";
    mne::test::new_row("eventfile without value") << "average { eventfile";
    mne::test::new_row("outfile without value") << "average { outfile";
    mne::test::new_row("logfile in category") << inCat("logfile x.log");
    mne::test::new_row("eventfile in category") << inCat("eventfile x.eve");
    mne::test::new_row("bad tmax") << inCat("tmax ?");
    mne::test::new_row("bad basemin") << inCat("basemin ?");
    mne::test::new_row("bad basemax") << inCat("basemax ?");
    mne::test::new_row("bad delay") << inCat("delay ?");
    mne::test::new_row("bad color") << inCat("color 1 ?");
    for (const char* keyword : {"event", "nextevent", "prevevent", "ignore", "prevignore", "nextignore", "mask", "prevmask", "nextmask"}) {
        mne::test::new_row(std::format("{} outside category", keyword)) << std::format("average {{ {} 1 {} }}", keyword, cat(""));
        mne::test::new_row(std::format("bad {}", keyword)) << inCat(std::format("{} ?", keyword));
    }
    for (const char* keyword : {"delay 0", "abs", "color 0 0 0", "bmin 0", "bmax 0"})
        mne::test::new_row(std::format("{} outside category", keyword)) << std::format("average {{ {} {} }}", keyword, cat(""));
}

//=============================================================================================================

void TestDescriptionParser::average_rejected()
{
    MNE_FETCH(std::string, content);

    MNE_VERIFY(!DescriptionParser::read_average(write(content)));
}

//=============================================================================================================

void TestDescriptionParser::covariance_full()
{
    // Layout of MNE-sample-data/MEG/sample/audvis.cov plus every optional keyword.
    const std::string path = write(R"(cov {
    outfile         audvis-cov.fif
    logfile         audvis-cov.log
    eventfile       audvis.eve
    keepsamplemean
    fixskew
    gradReject      4000e-13
    magReject       4e-12
    eegReject       80e-6
    eogReject       150e-6
    def {
        event   1
        event   2
        ignore  0
        tmin    -0.2
        tmax    0
        bmin    -0.2
        bmax    0
        delay   0.01
    }
    def {
        event   3
        mask    15
        tmin    -0.15
        tmax    0.1
    }
})");

    const std::optional<CovDescription> parsed = DescriptionParser::read_covariance(path);
    MNE_VERIFY(parsed);
    const CovDescription& d = *parsed;

    MNE_COMPARE(d.filename, std::string("audvis-cov.fif"));
    MNE_COMPARE(d.logFile, std::string("audvis-cov.log"));
    MNE_COMPARE(d.eventFile, std::string("audvis.eve"));
    MNE_VERIFY(!d.removeSampleMean);
    MNE_VERIFY(d.fixSkew);
    MNE_VERIFY(mne::test::fuzzy_compare(d.rej.megGradReject, 4000e-13f));
    MNE_COMPARE(d.rej.eegReject, 80e-6f);

    MNE_COMPARE(d.defs.size(), 2);
    MNE_COMPARE(d.defs[0].events, (std::vector<unsigned int>{1, 2}));
    MNE_VERIFY(d.defs[0].doBaseline);
    MNE_COMPARE(d.defs[0].delay, 0.01f);
    MNE_COMPARE(d.defs[1].ignore, ~15u);
    MNE_VERIFY(!d.defs[1].doBaseline);
}

//=============================================================================================================

void TestDescriptionParser::covariance_rejected_data()
{
    mne::test::add_column<std::string>("content");

    const auto inDef = [](const std::string& s) {
        return std::format("cov {{ def {{ event 1 tmin -0.1 tmax 0 {} }} }}", s);
    };

    mne::test::new_row("no cov block") << "# only a comment";
    mne::test::new_row("nested cov") << "cov { cov { } }";
    mne::test::new_row("def outside cov") << "def { event 1 }";
    mne::test::new_row("missing brace") << "cov def";
    mne::test::new_row("empty time range") << "cov { def { event 1 tmin 0 tmax 0 } }";
    mne::test::new_row("reversed baseline") << inDef("bmin 0 bmax -0.1");
    mne::test::new_row("zero event") << inDef("event 0");
    mne::test::new_row("negative ignore") << inDef("ignore -1");
    mne::test::new_row("zero mask") << inDef("mask 0");
    mne::test::new_row("outfile without value") << "cov { outfile";
    mne::test::new_row("outfile in def") << inDef("outfile x.fif");
    mne::test::new_row("keepsamplemean in def") << inDef("keepsamplemean");
    mne::test::new_row("rejection in def") << inDef("eegReject 1e-4");
    mne::test::new_row("tmin outside def") << "cov { tmin 0 }";
    mne::test::new_row("bad float") << inDef("delay x");
    mne::test::new_row("logfile without value") << "cov { logfile";
    mne::test::new_row("eventfile without value") << "cov { eventfile";
    mne::test::new_row("logfile in def") << inDef("logfile x.log");
    mne::test::new_row("eventfile in def") << inDef("eventfile x.eve");
    mne::test::new_row("fixskew in def") << inDef("fixskew");
    mne::test::new_row("def in def") << inDef("def {");
    mne::test::new_row("reversed basemin/basemax") << inDef("basemin 0 basemax -0.1");
    for (const char* keyword : {"tmin", "tmax", "bmin", "bmax", "basemin", "basemax"})
        mne::test::new_row(std::format("bad {}", keyword)) << inDef(std::format("{} ?", keyword));
    for (const char* keyword : {"event", "ignore", "mask"}) {
        mne::test::new_row(std::format("{} outside def", keyword)) << std::format("cov {{ {} 1 def {{ event 1 tmin -0.1 tmax 0 }} }}", keyword);
        mne::test::new_row(std::format("bad {}", keyword)) << inDef(std::format("{} ?", keyword));
    }
    for (const char* keyword : {"delay 0", "bmin 0", "bmax 0"})
        mne::test::new_row(std::format("{} outside def", keyword)) << std::format("cov {{ {} def {{ event 1 tmin -0.1 tmax 0 }} }}", keyword);
}

//=============================================================================================================

void TestDescriptionParser::covariance_rejected()
{
    MNE_FETCH(std::string, content);

    MNE_VERIFY(!DescriptionParser::read_covariance(write(content)));
}

//=============================================================================================================

void TestDescriptionParser::average_sample_file()
{
    std::string avePath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/audvis.ave";
    if (!std::filesystem::exists(mne::path_from_utf8(avePath)))
        MNE_SKIP("audvis.ave not found");

    const std::optional<AverageDescription> desc = DescriptionParser::read_average(avePath);
    MNE_VERIFY(desc);

    // audvis.ave has 4 categories: Left Auditory, Right Auditory, Left Visual, Right Visual
    MNE_VERIFY(desc->categories.size() >= 4);

    // Check first category
    MNE_VERIFY(!desc->categories[0].comment.empty());
    MNE_VERIFY(desc->categories[0].events.size() > 0);
    MNE_VERIFY(desc->categories[0].tmin < 0.0f);
    MNE_VERIFY(desc->categories[0].tmax > 0.0f);

    // Check rejection params were parsed
    MNE_VERIFY(desc->rej.megGradReject > 0.0f);
    MNE_VERIFY(desc->rej.megMagReject > 0.0f);
    MNE_VERIFY(desc->rej.eogReject > 0.0f);
}

//=============================================================================================================

void TestDescriptionParser::covariance_sample_file()
{
    std::string covPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/audvis.cov";
    if (!std::filesystem::exists(mne::path_from_utf8(covPath)))
        MNE_SKIP("audvis.cov not found");

    const std::optional<CovDescription> desc = DescriptionParser::read_covariance(covPath);
    MNE_VERIFY(desc);

    // audvis.cov has def sections for each category
    MNE_VERIFY(desc->defs.size() >= 4);

    // Check first def
    MNE_VERIFY(desc->defs[0].events.size() > 0);
    MNE_VERIFY(desc->defs[0].tmin < 0.0f);

    // Check output filename was parsed
    MNE_VERIFY(!desc->filename.empty());

    // Check rejection params
    MNE_VERIFY(desc->rej.megGradReject > 0.0f);
    MNE_VERIFY(desc->rej.megMagReject > 0.0f);
    MNE_VERIFY(desc->rej.eegReject > 0.0f);
    MNE_VERIFY(desc->rej.eogReject > 0.0f);
}

//=============================================================================================================

void TestDescriptionParser::covariance_sample_file_ernoise()
{
    std::string covPath = mne::test::home_path() + "/mne_data/MNE-sample-data/MEG/sample/ernoise.cov";
    if (!std::filesystem::exists(mne::path_from_utf8(covPath)))
        MNE_SKIP("ernoise.cov not found");

    const std::optional<CovDescription> desc = DescriptionParser::read_covariance(covPath);
    MNE_VERIFY(desc);
    MNE_VERIFY(desc->defs.size() > 0);
}

//=============================================================================================================

void TestDescriptionParser::average_missing_file()
{
    const std::optional<AverageDescription> desc = DescriptionParser::read_average("/nonexistent/file.ave");
    MNE_VERIFY(!desc);
}

//=============================================================================================================

void TestDescriptionParser::covariance_missing_file()
{
    const std::optional<CovDescription> desc = DescriptionParser::read_covariance("/nonexistent/file.cov");
    MNE_VERIFY(!desc);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestDescriptionParser, MNE_TEST(average_full), MNE_TEST(average_masks), MNE_TEST_DATA(average_rejected), MNE_TEST(covariance_full), MNE_TEST_DATA(covariance_rejected), MNE_TEST(average_sample_file), MNE_TEST(covariance_sample_file), MNE_TEST(covariance_sample_file_ernoise), MNE_TEST(average_missing_file), MNE_TEST(covariance_missing_file))
