//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_core_evoked_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     July, 2026
 * @brief    Cross validates the evoked set reader against mne-python.
 *
 * An averaged file holds several conditions side by side, and the thing most
 * likely to go wrong is not the numbers but the bookkeeping: returning the
 * conditions in a different order, or attaching one condition's nave to
 * another's data. Neither shows up as a crash. Both produce a result that
 * looks entirely ordinary and is attributed to the wrong stimulus.
 *
 * Reference values below come from mne.read_evokeds on the same file. The four
 * conditions have distinct nave values and distinct data sums, so pairing them
 * up wrongly is detectable:
 *
 *   Left Auditory   nave 55   sum 5.710164498347e+01
 *   Right Auditory  nave 61   sum 7.910733502294e+01
 *   Left visual     nave 67   sum 1.142761471304e+02
 *   Right visual    nave 58   sum 9.442361010079e+01
 *
 * All four share 376 channels, 421 samples, aspect kind 100 (average) and run
 * from -0.19979521315838786 s to 0.49948803289596966 s.
 *
 * data/old_style-ave.fif (make_old_style_evoked_fixture.py) holds an older
 * layout: channel information inside the evoked block and one FIFF_EPOCH tag
 * per channel. data/old_pack-ave.fif (make_old_pack_evoked_fixture.py) holds
 * the Elekta averager's: one FIFF_EPOCH tag per channel in Neuromag's 16-bit
 * packing (FIFFT_OLD_PACK), on which MNE Inspect crashed (IN-001). Their
 * expected values were generated with MNE-Python (mne.read_evokeds).
 *
 * Files written tag by tag here check the rest in closed form: old style epochs
 * of every sample type, and every malformed evoked block refused with the item
 * that is wrong.
 *
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/core/evoked_set.h>
#include <mne/core/evoked.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_info_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/core/channel_info.h>
#include <mne/core/info.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <format>
#include <vector>
#include <string>
#include <string_view>
#include <filesystem>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestCoreEvokedPython
 *
 * @brief The TestCoreEvokedPython class checks the evoked reader against mne-python.
 */
class TestCoreEvokedPython
{
public:
    TestCoreEvokedPython() = default;

private:
    static std::string avePath();

    EvokedSet m_set;

public:
    void initTestCase();
    void conditions_matchPython_data();
    void conditions_matchPython();
    void times_matchPython();
    void conditionOrder_matchesPython();
    void dataSumsAreDistinct();
    void oldStyleEvoked_matchesPython();
    void oldPackEvoked_matchesPython();
    void readSelectors_matchPython();
    void readsAndSavesByPath();
    void readsOldStyleEpochsOfEverySampleType();
    void refusesMalformedEvokedData();
};

//=============================================================================================================
// DEFINE METHODS
//=============================================================================================================

//=============================================================================================================

namespace
{

/**
 * A tag of any type with the given values, as the file holds it after conversion to big-endian by write_tag.
 */
template<typename T>
FIFFTag tag_of(fiff_int_t kind, fiff_int_t type, const std::vector<T>& values)
{
    FIFFTag tag;
    tag.kind = kind;
    tag.type = type;
    tag.next = FIFFV_NEXT_SEQ;
    tag.resize(values.size() * sizeof(T));
    if (!values.empty()) {
        std::memcpy(tag.data(), values.data(), tag.size());
    }
    return tag;
}

/**
 * An old pack epoch tag: offset and scale as floats, then the shorts; a sample is offset + scale * short.
 */
FIFFTag old_pack_of(float offset, float scale, const std::vector<std::int16_t>& shorts)
{
    FIFFTag tag;
    tag.kind = FIFF_EPOCH;
    tag.type = FIFFT_OLD_PACK;
    tag.next = FIFFV_NEXT_SEQ;
    tag.resize(2 * sizeof(float) + shorts.size() * sizeof(std::int16_t));
    std::memcpy(tag.data(), &offset, sizeof(float));
    std::memcpy(tag.data() + sizeof(float), &scale, sizeof(float));
    std::memcpy(tag.data() + 2 * sizeof(float), shorts.data(), shorts.size() * sizeof(std::int16_t));
    return tag;
}

/** Two EEG channels of unit calibration at 100 Hz, so the samples read are the values written. */
Info two_channels()
{
    Info info;
    info.sfreq = 100.0f;
    for (const char* name : {"EEG 001", "EEG 002"}) {
        ChannelInfo ch;
        ch.kind = FIFFV_EEG_CH;
        ch.cal = 1.0f;
        ch.range = 1.0f;
        ch.unit = FIFF_UNIT_V;
        ch.ch_name = name;
        info.chs.push_back(ch);
        info.ch_names.push_back(name);
    }
    info.nchan = 2;
    return info;
}

/** The tags of one block; nothing writes none. */
using Tags = std::function<void(FIFFStream&)>;

void first_and_last(FIFFStream& stream, fiff_int_t first, fiff_int_t last)
{
    stream.write_int(FIFF_FIRST_SAMPLE, &first);
    stream.write_int(FIFF_LAST_SAMPLE, &last);
}

void average_of(FIFFStream& stream, const MatrixXf& data)
{
    const fiff_int_t kind = FIFFV_ASPECT_AVERAGE;
    const fiff_int_t nave = 5;
    stream.write_int(FIFF_ASPECT_KIND, &kind);
    stream.write_int(FIFF_NAVE, &nave);
    if (data.size() > 0) {
        stream.write_float_matrix(FIFF_EPOCH, data);
    }
}

/**
 * Writes the measurement info of two_channels() and one evoked block with the given tags and aspects, as
 * write_evokeds lays them out.
 */
std::filesystem::path write_evoked(const TemporaryDirectory& dir, const std::string& name, const Tags& evoked, const std::vector<Tags>& aspects)
{
    const std::filesystem::path path = dir.file_path(name);
    auto stream = FIFFStream::start_file(path);
    write_meas_info(*stream, two_channels());
    stream->start_block(FIFFB_PROCESSED_DATA);
    stream->start_block(FIFFB_EVOKED);
    if (evoked) {
        evoked(*stream);
    }
    for (const Tags& aspect : aspects) {
        stream->start_block(FIFFB_ASPECT);
        if (aspect) {
            aspect(*stream);
        }
        stream->end_block(FIFFB_ASPECT);
    }
    stream->end_block(FIFFB_EVOKED);
    stream->end_block(FIFFB_PROCESSED_DATA);
    stream->end_block(FIFFB_MEAS);
    stream->end_file();
    stream->close();
    return path;
}

} // namespace

std::string TestCoreEvokedPython::avePath()
{
    return mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif";
}

//=============================================================================================================

void TestCoreEvokedPython::initTestCase()
{
    if (!std::filesystem::exists(mne::path_from_utf8(avePath()))) {
        MNE_SKIP("Averaged test data not found");
    }

    m_set = read_evokeds(avePath()).value();

    MNE_COMPARE(m_set.evoked.size(), 4);
}

//=============================================================================================================

void TestCoreEvokedPython::conditions_matchPython_data()
{
    mne::test::add_column<int>("index");
    mne::test::add_column<std::string>("comment");
    mne::test::add_column<int>("nave");
    mne::test::add_column<double>("dataSum");

    // nave and the data sum are checked together on the same row, which is what
    // makes a mismatched pairing visible. Checking them in separate tests would
    // let a set with swapped naves pass both.
    mne::test::new_row("left auditory") << 0 << "Left Auditory" << 55 << 5.710164498347e+01;
    mne::test::new_row("right auditory") << 1 << "Right Auditory" << 61 << 7.910733502294e+01;
    mne::test::new_row("left visual") << 2 << "Left visual" << 67 << 1.142761471304e+02;
    mne::test::new_row("right visual") << 3 << "Right visual" << 58 << 9.442361010079e+01;
}

//=============================================================================================================

void TestCoreEvokedPython::conditions_matchPython()
{
    MNE_FETCH(int, index);
    MNE_FETCH(std::string, comment);
    MNE_FETCH(int, nave);
    MNE_FETCH(double, dataSum);

    const Evoked& e = m_set.evoked.at(index);

    MNE_COMPARE(e.comment, comment);
    MNE_COMPARE(static_cast<int>(e.nave), nave);
    MNE_COMPARE(static_cast<int>(e.aspect_kind), static_cast<int>(FIFFV_ASPECT_AVERAGE));

    MNE_COMPARE(static_cast<int>(e.data.rows()), 376);
    MNE_COMPARE(static_cast<int>(e.data.cols()), 421);

    // Summing the whole 376 by 421 block pins every sample rather than a few
    // spot values, so a channel read at the wrong offset shows up here.
    //
    // The tolerance is set by the data, not by taste. The epoch tags are float32
    // on disk, whose relative precision is about 1.2e-7, so asking the two
    // libraries to agree more closely than that is asking for better than the
    // file can represent. They actually agree to about 1.9e-9 relative, roughly
    // sixty times tighter than float32 precision, the residual being arithmetic
    // ordering over 158296 elements rather than any difference in meaning. 1e-7
    // keeps a wide margin over that while staying far below the size of any
    // real error: a single misread channel moves this sum by orders more.
    const double sum = e.data.sum();
    MNE_VERIFY2(std::fabs(sum - dataSum) / std::fabs(dataSum) < 1.0e-7,
                std::format("{} data sums to {:.12e}, mne-python says {:.12e}", comment, sum, dataSum));
}

//=============================================================================================================

void TestCoreEvokedPython::readSelectors_matchPython()
{
    const auto path = avePath();

    // mne.read_evokeds(..., condition="Right visual", proj=False / True, baseline=None): the file's
    // projectors are already active, so both give 94.42361010079253.
    for (const bool proj : {false, true}) {
        const Evoked e = read_evoked(path, "Right visual", {}, proj).value();
        MNE_COMPARE(static_cast<int>(e.nave), 58);
        MNE_VERIFY(std::fabs(e.data.sum() - 94.42361010079253) < 1e-7 * 94.42361010079253);
        MNE_COMPARE(e.proj.rows() > 0, proj);
    }

    // condition=1, baseline=(-0.2, 0.0): sum 4.109845103910902, data[0, 0] 4.086686400793876e-13.
    const Evoked e = read_evoked(path, 1, {{-0.2f, 0.0f}}).value();
    MNE_COMPARE(e.comment, std::string("Right Auditory"));
    MNE_COMPARE(e.baseline, std::pair(-0.2f, 0.0f));
    MNE_VERIFY2(std::fabs(e.data.sum() - 4.109845103910902) < 1e-6 * 4.109845103910902, std::format("{:.17g}", e.data.sum()));
    MNE_VERIFY(std::fabs(e.data(0, 0) - 4.086686400793876e-13) < 1e-6 * 4.086686400793876e-13);

    // Selectors that mne-python rejects too.
    for (const auto& bad : {read_evoked(path, "Left Auditory", {}, true, FIFFV_ASPECT_STD_ERR),
                            read_evoked(path, "Left Auditory", {}, true, 99),
                            read_evoked(path, 4),
                            read_evoked(path, -1)}) {
        MNE_VERIFY(!bad);
        MNE_COMPARE(bad.error().code, mne::ErrorCode::NotFound);
    }
    MNE_VERIFY_THROWS_EXCEPTION(mne::Error, std::ignore = read_evoked(path, "No such condition").value());
}

//=============================================================================================================

void TestCoreEvokedPython::times_matchPython()
{
    // Every condition shares one time axis. If it were off, the whole response
    // would be shifted in time while still looking like a clean evoked field.
    for (const Evoked& e : m_set.evoked) {
        MNE_COMPARE(static_cast<int>(e.times.size()), 421);

        const double tmin = static_cast<double>(e.times(0));
        const double tmax = static_cast<double>(e.times(e.times.size() - 1));

        // times is stored as float, so these are compared at float precision
        // rather than as exact doubles.
        MNE_VERIFY2(std::fabs(tmin - (-0.19979521315838786)) < 1.0e-7,
                    std::format("{} starts at {:.17g}, mne-python says -0.19979521315838786", e.comment, tmin));
        MNE_VERIFY2(std::fabs(tmax - 0.49948803289596966) < 1.0e-7,
                    std::format("{} ends at {:.17g}, mne-python says 0.49948803289596966", e.comment, tmax));

        // The time axis has to line up with the data it labels.
        MNE_COMPARE(static_cast<int>(e.times.size()), static_cast<int>(e.data.cols()));
    }
}

//=============================================================================================================

void TestCoreEvokedPython::conditionOrder_matchesPython()
{
    // Order matters because callers index into this list. mne-python returns
    // the conditions in file order and so must this.
    const mne::StringList expected{"Left Auditory", "Right Auditory", "Left visual", "Right visual"};

    mne::StringList actual;
    for (const Evoked& e : m_set.evoked) {
        actual.push_back(e.comment);
    }

    MNE_COMPARE(actual, expected);
}

//=============================================================================================================

void TestCoreEvokedPython::dataSumsAreDistinct()
{
    // This guards the test above rather than the code. The pairing check is
    // only meaningful while the four sums differ from one another, so if new
    // data ever made two conditions identical the check would quietly weaken
    // and this states that assumption out loud.
    std::vector<double> sums;
    for (const Evoked& e : m_set.evoked) {
        sums.push_back(e.data.sum());
    }

    for (std::size_t i = 0; i < sums.size(); ++i) {
        for (std::size_t j = i + 1; j < sums.size(); ++j) {
            MNE_VERIFY2(std::fabs(sums.at(i) - sums.at(j)) > 1.0,
                        std::format("conditions {} and {} have near identical data sums, which makes the pairing check meaningless", i, j));
        }
    }
}

//=============================================================================================================

void TestCoreEvokedPython::oldStyleEvoked_matchesPython()
{
    const Evoked e = read_evoked(MNE_FIFF_EVOKED_DATA_DIR "/old_style-ave.fif", 0, {}, false).value();

    // mne.read_evokeds(..., baseline=None, proj=False): the local 200 Hz channel
    // definitions and calibrations replace the measurement info's.
    MNE_COMPARE(e.info.nchan, 6);
    MNE_COMPARE(e.info.sfreq, 200.0);
    MNE_COMPARE(e.info.chs[5].ch_name, std::string("EEG 3"));
    MNE_COMPARE(e.nave, 1);
    MNE_COMPARE(e.aspect_kind, FIFFV_ASPECT_STD_ERR);
    MNE_COMPARE(e.comment, std::string("aspect comment"));
    MNE_COMPARE(static_cast<int>(e.data.rows()), 6);
    MNE_COMPARE(static_cast<int>(e.data.cols()), 20);
    MNE_VERIFY(std::fabs(e.times[0] + 0.02f) < 1e-7f);
    MNE_VERIFY(std::fabs(e.data(0, 0) - 0.2766302824020386) < 1e-12);
    MNE_VERIFY(std::fabs(e.data(5, 19) + 0.12329661194235086) < 1e-12);
    MNE_VERIFY2(std::fabs(e.data.cwiseAbs().sum() - 304.2275329530239) < 1e-9,
                std::format("abs sum {:.17g}", e.data.cwiseAbs().sum()));
}

void TestCoreEvokedPython::oldPackEvoked_matchesPython()
{
    // mne.read_evokeds(..., baseline=None, proj=False): offset + scale * short, times the channel's calibration
    const EvokedSet set = read_evokeds(MNE_FIFF_EVOKED_DATA_DIR "/old_pack-ave.fif", {}, {}, false).value();
    MNE_COMPARE(set.evoked.size(), std::size_t(2));
    const std::array<double, 2> first = {41.885718503501266, 44.477614069357514};
    const std::array<double, 2> last = {297.19633684353903, 86.025058418978};
    const std::array<double, 2> sums = {8780.445383284008, 12176.069823616417};
    const std::array<int, 2> naves = {26, 17};
    for (std::size_t i = 0; i < set.evoked.size(); ++i) {
        const Evoked& e = set.evoked[i];
        MNE_COMPARE(e.nave, naves[i]);
        MNE_COMPARE(e.aspect_kind, FIFFV_ASPECT_AVERAGE);
        MNE_COMPARE(static_cast<int>(e.data.rows()), 4);
        MNE_COMPARE(static_cast<int>(e.data.cols()), 20);
        MNE_VERIFY(std::fabs(e.times[0] + 0.005f) < 1e-7f);
        // The shorts are exact; offset and scale are floats, the calibration a float
        MNE_VERIFY2(std::fabs(e.data(0, 0) - first[i]) < 1e-9 * std::fabs(first[i]), std::format("{:.17g}", e.data(0, 0)));
        MNE_VERIFY2(std::fabs(e.data(3, 19) - last[i]) < 1e-9 * std::fabs(last[i]), std::format("{:.17g}", e.data(3, 19)));
        MNE_VERIFY2(std::fabs(e.data.cwiseAbs().sum() - sums[i]) < 1e-9 * sums[i], std::format("abs sum {:.17g}", e.data.cwiseAbs().sum()));
    }
    MNE_COMPARE(set.evoked[1].comment, std::string("Test event 3"));
}

void TestCoreEvokedPython::readsAndSavesByPath()
{
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::filesystem::path out = dir.file_path("set-ave.fif");

    MNE_VERIFY(write_evokeds(out, m_set));
    const EvokedSet back = read_evokeds(out).value();
    MNE_COMPARE(back.evoked.size(), m_set.evoked.size());
    for (std::ptrdiff_t i = 0; i < std::ssize(back.evoked); ++i) {
        MNE_COMPARE(back.evoked[i].comment, m_set.evoked[i].comment);
        MNE_VERIFY(back.evoked[i].data.isApprox(m_set.evoked[i].data, 1e-6));
    }

    MNE_COMPARE(read_evoked(out, 2).value().comment, m_set.evoked[2].comment);

    // The baseline reaches every condition of the set.
    const EvokedSet corrected = read_evokeds(out, {}, {{-0.2f, 0.0f}}).value();
    MNE_COMPARE(corrected.evoked[3].baseline, std::pair(-0.2f, 0.0f));
    MNE_VERIFY(corrected.evoked[3].data.isApprox(read_evoked(out, 3, {{-0.2f, 0.0f}}).value().data));

    // mne.read_evokeds(fname, condition=["Right visual", 0]) keeps the requested order.
    const EvokedSet picked = read_evokeds(out, {"Right visual", 0}).value();
    MNE_COMPARE(picked.evoked.size(), 2);
    MNE_COMPARE(picked.evoked[0].comment, std::string("Right visual"));
    MNE_COMPARE(picked.evoked[1].comment, m_set.evoked[0].comment);
    MNE_VERIFY(picked.evoked[1].data.isApprox(back.evoked[0].data));
    MNE_COMPARE(read_evokeds(out, {0, 4}).error().code, mne::ErrorCode::NotFound);

    const std::filesystem::path missing = dir.file_path("missing-ave.fif");
    MNE_COMPARE(read_evokeds(missing).error().code, mne::ErrorCode::Io);
    MNE_COMPARE(read_evoked(missing).error().code, mne::ErrorCode::Io);
    MNE_VERIFY_THROWS_EXCEPTION(mne::Error, read_evokeds(missing).value());
    std::string covariancePath = avePath();
    covariancePath.replace(covariancePath.find("-ave.fif"), 8, "-cov.fif");
    const auto covariance = read_evokeds(covariancePath);
    MNE_COMPARE(covariance.error().code, mne::ErrorCode::NotFound);
    MNE_COMPARE(write_evokeds(dir.file_path("no/dir/set-ave.fif"), m_set).error().code, mne::ErrorCode::Io);
}

//=============================================================================================================

void TestCoreEvokedPython::readsOldStyleEpochsOfEverySampleType()
{
    // One FIFF_EPOCH tag per channel, as MNE-Python's read_tag decodes them: floats, doubles, integers, shorts
    // (also 16-bit DAU packing) and the old packing offset + scale * short; the channels have unit calibration
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::vector<double> expected = {1.5, 1.75, 2.0, 2.25};
    const std::vector<std::pair<std::string, FIFFTag>> epochs = {
        {"float", tag_of<float>(FIFF_EPOCH, FIFFT_FLOAT, {1.5f, 1.75f, 2.0f, 2.25f})},
        {"double", tag_of<double>(FIFF_EPOCH, FIFFT_DOUBLE, {1.5, 1.75, 2.0, 2.25})},
        {"int", tag_of<std::int32_t>(FIFF_EPOCH, FIFFT_INT, {-3, 0, 7, 2147483647})},
        {"short", tag_of<std::int16_t>(FIFF_EPOCH, FIFFT_SHORT, {-32768, -1, 0, 32767})},
        {"dau_pack16", tag_of<std::int16_t>(FIFF_EPOCH, FIFFT_DAU_PACK16, {4, 3, 2, 1})},
        {"old_pack", old_pack_of(1.5f, 0.25f, {0, 1, 2, 3})},
    };
    const std::vector<std::vector<double>> values = {expected, expected, {-3.0, 0.0, 7.0, 2147483647.0}, {-32768.0, -1.0, 0.0, 32767.0}, {4.0, 3.0, 2.0, 1.0}, expected};
    for (std::size_t i = 0; i < epochs.size(); ++i) {
        const FIFFTag& tag = epochs[i].second;
        const std::filesystem::path path = write_evoked(dir, epochs[i].first + "-ave.fif", [](FIFFStream& s) { first_and_last(s, -1, 2); },
                                                        {[&](FIFFStream& s) {
                                                            average_of(s, {});
                                                            s.write_tag(tag);
                                                            s.write_tag(tag);
                                                        }});
        const auto read = read_evoked(path, 0, {}, false);
        MNE_VERIFY2(read.has_value(), read ? "" : read.error().what());
        MNE_COMPARE(read->data.rows(), Index(2));
        MNE_COMPARE(read->data.cols(), Index(4));
        MNE_COMPARE(read->first, -1);
        MNE_COMPARE(read->last, 2);
        MNE_COMPARE(read->nave, 5);
        for (Index c = 0; c < 4; ++c) {
            MNE_VERIFY2(read->data(0, c) == values[i][static_cast<std::size_t>(c)] && read->data(1, c) == values[i][static_cast<std::size_t>(c)],
                        std::format("{} sample {}: {}", epochs[i].first, c, read->data(0, c)).c_str());
        }
        // The time axis runs from first / sfreq in steps of 1 / sfreq
        MNE_VERIFY(std::fabs(read->times[0] + 0.01f) < 1e-7f && std::fabs(read->times[3] - 0.02f) < 1e-7f);
    }

    // Of several aspects the first is taken, as MNE-Python does
    const std::filesystem::path two = write_evoked(dir, "aspects-ave.fif", [](FIFFStream& s) { first_and_last(s, 0, 1); },
                                                   {[](FIFFStream& s) { average_of(s, MatrixXf::Constant(2, 2, 3.0f)); }, [](FIFFStream& s) { average_of(s, MatrixXf::Constant(2, 2, 9.0f)); }});
    const auto first = read_evoked(two, 0, {}, false);
    MNE_VERIFY(first.has_value());
    MNE_VERIFY(first->data.isApprox(MatrixXd::Constant(2, 2, 3.0)));
}

//=============================================================================================================

void TestCoreEvokedPython::refusesMalformedEvokedData()
{
    // A tag of another type than FIFF prescribes, or items that do not fit together, make the evoked data set
    // invalid: read_evoked names what is wrong instead of reading past it
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const MatrixXf good = MatrixXf::Ones(2, 4);
    const auto average = [&good](FIFFStream& s) {
        average_of(s, good);
    };
    const auto four = [](FIFFStream& s) {
        first_and_last(s, 0, 3);
    };
    const float aFloat = 1.0f;
    const fiff_int_t anInt = 1;
    const fiff_int_t two = 2;
    const fiff_int_t three = 3;
    const auto chs = [](FIFFStream& s) {
        for (const ChannelInfo& ch : two_channels().chs) {
            s.write_ch_info(ch);
        }
    };
    struct Case
    {
        std::string name;
        Tags evoked;
        std::vector<Tags> aspects;
        std::string message;
    };
    const std::vector<Case> cases = {
        {"no aspect", four, {}, "Evoked data set 0 without data"},
        {"float first sample", [&](FIFFStream& s) { s.write_float(FIFF_FIRST_SAMPLE, &aFloat); }, {average}, "Invalid first sample"},
        {"float last sample", [&](FIFFStream& s) { s.write_float(FIFF_LAST_SAMPLE, &aFloat); }, {average}, "Invalid last sample"},
        {"int first time", [&](FIFFStream& s) { s.write_int(FIFF_FIRST_TIME, &anInt); }, {average}, "Invalid first time"},
        {"float number of samples", [&](FIFFStream& s) { s.write_float(FIFF_NO_SAMPLES, &aFloat); }, {average}, "Invalid number of samples"},
        {"negative number of channels", [&](FIFFStream& s) {
             const fiff_int_t negative = -1;
             s.write_int(FIFF_NCHAN, &negative);
         },
         {average},
         "Invalid number of channels"},
        {"int sampling frequency", [&](FIFFStream& s) { s.write_int(FIFF_SFREQ, &anInt); }, {average}, "Invalid sampling frequency"},
        {"int channel information", [&](FIFFStream& s) { s.write_int(FIFF_CH_INFO, &anInt); }, {average}, "Invalid channel information"},
        {"no local channels", [&](FIFFStream& s) {
             s.write_int(FIFF_NCHAN, &two);
             first_and_last(s, 0, 3);
         },
         {average},
         "Local channel information missing"},
        {"more channels than definitions", [&](FIFFStream& s) {
             s.write_int(FIFF_NCHAN, &three);
             chs(s);
             first_and_last(s, 0, 3);
         },
         {average},
         "3 channels but 2 channel definitions"},
        {"no time axis", [&](FIFFStream& s) { s.write_int(FIFF_FIRST_SAMPLE, &anInt); }, {average}, "Invalid time axis"},
        {"no samples", [&](FIFFStream& s) {
             const fiff_int_t none = 0;
             s.write_float(FIFF_FIRST_TIME, &aFloat);
             s.write_int(FIFF_NO_SAMPLES, &none);
         },
         {average},
         "Invalid time axis"},
        {"last before first", [&](FIFFStream& s) { first_and_last(s, 5, 2); }, {average}, "Invalid time axis"},
        {"float aspect kind", four, {[&](FIFFStream& s) {
             s.write_float(FIFF_ASPECT_KIND, &aFloat);
             s.write_float_matrix(FIFF_EPOCH, good);
         }},
         "Invalid aspect kind"},
        {"float number of averages", four, {[&](FIFFStream& s) {
             s.write_float(FIFF_NAVE, &aFloat);
             s.write_float_matrix(FIFF_EPOCH, good);
         }},
         "Invalid number of averages"},
        {"no epoch", four, {[](FIFFStream& s) { average_of(s, {}); }}, "0 epoch tags for 2 channels"},
        {"three epochs for two channels", four, {[&](FIFFStream& s) {
             for (int i = 0; i < 3; ++i) {
                 s.write_float(FIFF_EPOCH, &aFloat);
             }
         }},
         "3 epoch tags for 2 channels"},
        {"string epochs", four, {[](FIFFStream& s) {
             s.write_string(FIFF_EPOCH, "abcd");
             s.write_string(FIFF_EPOCH, "abcd");
         }},
         "Invalid epoch"},
        {"short old pack", four, {[](FIFFStream& s) {
             const std::vector<float> half = {1.0f};
             s.write_tag(tag_of<float>(FIFF_EPOCH, FIFFT_OLD_PACK, half));
             s.write_tag(tag_of<float>(FIFF_EPOCH, FIFFT_OLD_PACK, half));
         }},
         "Invalid epoch"},
        {"epochs of different lengths", four, {[](FIFFStream& s) {
             s.write_tag(tag_of<float>(FIFF_EPOCH, FIFFT_FLOAT, {1.0f, 2.0f, 3.0f, 4.0f}));
             s.write_tag(tag_of<float>(FIFF_EPOCH, FIFFT_FLOAT, {1.0f, 2.0f, 3.0f}));
         }},
         "Old style epochs of lengths 3 and 4"},
        {"three channels of data", four, {[](FIFFStream& s) { average_of(s, MatrixXf::Ones(3, 4)); }}, "3 channels of data instead of 2"},
        {"five samples of data", four, {[](FIFFStream& s) { average_of(s, MatrixXf::Ones(2, 5)); }}, "5 samples instead of 4"},
    };
    for (const Case& c : cases) {
        const std::filesystem::path path = write_evoked(dir, "malformed-ave.fif", c.evoked, c.aspects);
        const auto read = read_evoked(path, 0, {}, false);
        MNE_VERIFY2(!read.has_value(), c.name.c_str());
        MNE_COMPARE(read.error().code, mne::ErrorCode::Format);
        MNE_VERIFY2(std::string_view(read.error().what()).find(c.message) != std::string::npos, std::format("{}: {}", c.name, read.error().what()).c_str());
    }

    // A measurement without its info, and processed data without an evoked block
    const std::filesystem::path noInfo = dir.file_path("no-info-ave.fif");
    {
        auto stream = FIFFStream::start_file(noInfo);
        stream->start_block(FIFFB_MEAS);
        stream->write_id(FIFF_BLOCK_ID);
        stream->end_block(FIFFB_MEAS);
        stream->end_file();
        stream->close();
    }
    MNE_COMPARE(read_evokeds(noInfo).error().code, mne::ErrorCode::Format);
    MNE_VERIFY(std::string_view(read_evokeds(noInfo).error().what()).starts_with("No measurement info"));
    const std::filesystem::path noEvoked = dir.file_path("no-evoked-ave.fif");
    {
        auto stream = FIFFStream::start_file(noEvoked);
        write_meas_info(*stream, two_channels());
        stream->start_block(FIFFB_PROCESSED_DATA);
        stream->end_block(FIFFB_PROCESSED_DATA);
        stream->end_block(FIFFB_MEAS);
        stream->end_file();
        stream->close();
    }
    MNE_COMPARE(read_evokeds(noEvoked).error().code, mne::ErrorCode::NotFound);
    MNE_VERIFY(std::string_view(read_evokeds(noEvoked).error().what()).starts_with("No evoked data"));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestCoreEvokedPython, MNE_TEST_DATA(conditions_matchPython), MNE_TEST(times_matchPython), MNE_TEST(conditionOrder_matchesPython), MNE_TEST(dataSumsAreDistinct), MNE_TEST(oldStyleEvoked_matchesPython), MNE_TEST(oldPackEvoked_matchesPython), MNE_TEST(readSelectors_matchPython), MNE_TEST(readsAndSavesByPath), MNE_TEST(readsOldStyleEpochsOfEverySampleType), MNE_TEST(refusesMalformedEvokedData))
