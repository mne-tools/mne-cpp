//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_eeg_reference.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for EEG re-referencing functions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/core/constants.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/dsp/eeg_reference.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <filesystem>
#include <vector>
#include <string>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

/**
 * @brief Test class for EEG re-referencing functions.
 */
class TestDspEegReference
{
private:
    /**
     * @brief Build a small Info with a mix of EEG and MEG channels.
     *
     * Layout: 5 channels total
     *   [0] EEG1 (EEG)
     *   [1] EEG2 (EEG)
     *   [2] EEG3 (EEG)
     *   [3] MEG1 (MEG)
     *   [4] MEG2 (MEG)
     */
    static Info makeTestInfo()
    {
        Info info;
        info.nchan = 5;
        info.sfreq = 1000.0;

        StringList names = {"EEG1", "EEG2", "EEG3", "MEG1", "MEG2"};
        std::vector<int> kinds = {FIFFV_EEG_CH, FIFFV_EEG_CH, FIFFV_EEG_CH,
                                  FIFFV_MEG_CH, FIFFV_MEG_CH};

        for (int i = 0; i < 5; ++i) {
            ChannelInfo ch;
            ch.scanNo = i + 1;
            ch.logNo = i + 1;
            ch.kind = kinds[i];
            ch.ch_name = names[i];
            ch.range = 1.0f;
            ch.cal = 1.0f;
            ch.unit = 107; // FIFF_UNIT_V
            ch.unit_mul = 0;
            ch.coord_frame = 0;
            info.chs.push_back(ch);
            info.ch_names.push_back(names[i]);
        }

        return info;
    }

    /**
     * @brief Build a 5x10 test data matrix with known values.
     *
     * Row 0 (EEG1): all 10.0
     * Row 1 (EEG2): all 20.0
     * Row 2 (EEG3): all 30.0
     * Row 3 (MEG1): all 100.0
     * Row 4 (MEG2): all 200.0
     */
    static MatrixXd makeTestData()
    {
        MatrixXd data(5, 10);
        data.row(0).setConstant(10.0);
        data.row(1).setConstant(20.0);
        data.row(2).setConstant(30.0);
        data.row(3).setConstant(100.0);
        data.row(4).setConstant(200.0);
        return data;
    }

public:
    //=========================================================================================================
    /**
     * @brief Average reference subtracts EEG mean from all EEG channels.
     */
    void testAverageReference()
    {
        Info info = makeTestInfo();
        MatrixXd data = makeTestData();

        // EEG mean = (10 + 20 + 30) / 3 = 20
        set_eeg_reference(data, info);

        // EEG1: 10 - 20 = -10
        MNE_VERIFY(data.row(0).isApprox(RowVectorXd::Constant(10, -10.0), 1e-10));
        // EEG2: 20 - 20 = 0
        MNE_VERIFY(data.row(1).isApprox(RowVectorXd::Constant(10, 0.0), 1e-10));
        // EEG3: 30 - 20 = 10
        MNE_VERIFY(data.row(2).isApprox(RowVectorXd::Constant(10, 10.0), 1e-10));
    }

    //=========================================================================================================
    /**
     * @brief Non-EEG channels are unchanged after average re-referencing.
     */
    void testAverageReferencePreservesNonEeg()
    {
        Info info = makeTestInfo();
        MatrixXd data = makeTestData();

        set_eeg_reference(data, info);

        // MEG channels unchanged
        MNE_VERIFY(data.row(3).isApprox(RowVectorXd::Constant(10, 100.0), 1e-10));
        MNE_VERIFY(data.row(4).isApprox(RowVectorXd::Constant(10, 200.0), 1e-10));
    }

    //=========================================================================================================
    /**
     * @brief Re-reference to a single named channel.
     */
    void testSpecificChannelReference()
    {
        Info info = makeTestInfo();
        MatrixXd data = makeTestData();

        // Re-reference to EEG2 (value 20)
        set_eeg_reference(data, info, StringList{"EEG2"});

        // EEG1: 10 - 20 = -10
        MNE_VERIFY(data.row(0).isApprox(RowVectorXd::Constant(10, -10.0), 1e-10));
        // EEG2: 20 - 20 = 0
        MNE_VERIFY(data.row(1).isApprox(RowVectorXd::Constant(10, 0.0), 1e-10));
        // EEG3: 30 - 20 = 10
        MNE_VERIFY(data.row(2).isApprox(RowVectorXd::Constant(10, 10.0), 1e-10));
        // MEG unchanged
        MNE_VERIFY(data.row(3).isApprox(RowVectorXd::Constant(10, 100.0), 1e-10));
    }

    //=========================================================================================================
    /**
     * @brief Re-reference to mean of multiple named channels.
     */
    void testMultipleChannelReference()
    {
        Info info = makeTestInfo();
        MatrixXd data = makeTestData();

        // Re-reference to mean of EEG1 and EEG3: (10+30)/2 = 20
        set_eeg_reference(data, info, StringList{"EEG1", "EEG3"});

        // EEG1: 10 - 20 = -10
        MNE_VERIFY(data.row(0).isApprox(RowVectorXd::Constant(10, -10.0), 1e-10));
        // EEG2: 20 - 20 = 0
        MNE_VERIFY(data.row(1).isApprox(RowVectorXd::Constant(10, 0.0), 1e-10));
        // EEG3: 30 - 20 = 10
        MNE_VERIFY(data.row(2).isApprox(RowVectorXd::Constant(10, 10.0), 1e-10));
    }

    //=========================================================================================================
    /**
     * @brief add_reference_channels adds zero rows and updates info.
     */
    void testAddReferenceChannels()
    {
        Info info = makeTestInfo();
        MatrixXd data = makeTestData();

        add_reference_channels(data, info, StringList{"REF1", "REF2"});

        // Data should have 7 rows now
        MNE_COMPARE(data.rows(), static_cast<Eigen::Index>(7));
        MNE_COMPARE(data.cols(), static_cast<Eigen::Index>(10));

        // Original rows unchanged
        MNE_VERIFY(data.row(0).isApprox(RowVectorXd::Constant(10, 10.0), 1e-10));
        MNE_VERIFY(data.row(4).isApprox(RowVectorXd::Constant(10, 200.0), 1e-10));

        // New rows are zeros
        MNE_VERIFY(data.row(5).isApprox(RowVectorXd::Zero(10), 1e-10));
        MNE_VERIFY(data.row(6).isApprox(RowVectorXd::Zero(10), 1e-10));

        // Info updated
        MNE_COMPARE(info.nchan, 7);
        MNE_COMPARE(info.chs.size(), 7);
        MNE_COMPARE(info.ch_names.size(), 7);
        MNE_COMPARE(info.ch_names[5], std::string("REF1"));
        MNE_COMPARE(info.ch_names[6], std::string("REF2"));
        MNE_COMPARE(info.chs[5].kind, static_cast<std::int32_t>(FIFFV_EEG_CH));
        MNE_COMPARE(info.chs[6].kind, static_cast<std::int32_t>(FIFFV_EEG_CH));
    }

    //=========================================================================================================
    /**
     * @brief set_bipolar_reference computes anode - cathode.
     */
    void testBipolarReference()
    {
        Info info = makeTestInfo();
        MatrixXd data = makeTestData();

        // EEG1 - EEG2: 10 - 20 = -10
        set_bipolar_reference(data, info,
                              StringList{"EEG1"},
                              StringList{"EEG2"},
                              false);

        // With dropOriginals=false, original rows are kept plus one bipolar row
        MNE_COMPARE(data.rows(), static_cast<Eigen::Index>(6));

        // Bipolar row at the end: 10 - 20 = -10
        MNE_VERIFY(data.row(5).isApprox(RowVectorXd::Constant(10, -10.0), 1e-10));

        // Bipolar channel name
        MNE_COMPARE(info.ch_names.back(), std::string("EEG1-EEG2"));
        MNE_COMPARE(info.nchan, 6);
    }

    //=========================================================================================================
    /**
     * @brief set_bipolar_reference with dropOriginals removes anode/cathode channels.
     */
    void testBipolarReferenceDropOriginals()
    {
        Info info = makeTestInfo();
        MatrixXd data = makeTestData();

        // EEG1 - EEG2 with drop originals
        set_bipolar_reference(data, info,
                              StringList{"EEG1"},
                              StringList{"EEG2"},
                              true);

        // 5 original - 2 dropped + 1 bipolar = 4 rows
        MNE_COMPARE(data.rows(), static_cast<Eigen::Index>(4));
        MNE_COMPARE(info.nchan, 4);

        // Remaining channels: EEG3, MEG1, MEG2, EEG1-EEG2
        MNE_COMPARE(info.ch_names[0], std::string("EEG3"));
        MNE_COMPARE(info.ch_names[1], std::string("MEG1"));
        MNE_COMPARE(info.ch_names[2], std::string("MEG2"));
        MNE_COMPARE(info.ch_names[3], std::string("EEG1-EEG2"));

        // Verify data values
        MNE_VERIFY(data.row(0).isApprox(RowVectorXd::Constant(10, 30.0), 1e-10));  // EEG3
        MNE_VERIFY(data.row(1).isApprox(RowVectorXd::Constant(10, 100.0), 1e-10)); // MEG1
        MNE_VERIFY(data.row(2).isApprox(RowVectorXd::Constant(10, 200.0), 1e-10)); // MEG2
        MNE_VERIFY(data.row(3).isApprox(RowVectorXd::Constant(10, -10.0), 1e-10)); // EEG1-EEG2
    }

    //=========================================================================================================
    /**
     * @brief set_bipolar_reference with dropOriginals=false keeps originals.
     */
    void testBipolarReferencekeepOriginals()
    {
        Info info = makeTestInfo();
        MatrixXd data = makeTestData();

        set_bipolar_reference(data, info,
                              StringList{"EEG2"},
                              StringList{"EEG3"},
                              false);

        // 5 original + 1 bipolar = 6 rows
        MNE_COMPARE(data.rows(), static_cast<Eigen::Index>(6));
        MNE_COMPARE(info.nchan, 6);

        // Original rows preserved
        MNE_VERIFY(data.row(0).isApprox(RowVectorXd::Constant(10, 10.0), 1e-10));
        MNE_VERIFY(data.row(1).isApprox(RowVectorXd::Constant(10, 20.0), 1e-10));
        MNE_VERIFY(data.row(2).isApprox(RowVectorXd::Constant(10, 30.0), 1e-10));

        // Bipolar row: EEG2 - EEG3 = 20 - 30 = -10
        MNE_VERIFY(data.row(5).isApprox(RowVectorXd::Constant(10, -10.0), 1e-10));
        MNE_COMPARE(info.ch_names[5], std::string("EEG2-EEG3"));
    }

    //=========================================================================================================
    /**
     * @brief Bad channels are excluded from average reference computation.
     */
    void testBadChannelsExcluded()
    {
        Info info = makeTestInfo();
        MatrixXd data = makeTestData();

        // Mark EEG3 as bad
        info.bads.push_back("EEG3");

        // Average ref should use only EEG1 and EEG2: (10 + 20) / 2 = 15
        set_eeg_reference(data, info);

        // EEG1: 10 - 15 = -5
        MNE_VERIFY(data.row(0).isApprox(RowVectorXd::Constant(10, -5.0), 1e-10));
        // EEG2: 20 - 15 = 5
        MNE_VERIFY(data.row(1).isApprox(RowVectorXd::Constant(10, 5.0), 1e-10));
        // EEG3 is bad and, as in mne.set_eeg_reference, left alone
        MNE_VERIFY(data.row(2).isApprox(RowVectorXd::Constant(10, 30.0), 1e-10));
        // MEG unchanged
        MNE_VERIFY(data.row(3).isApprox(RowVectorXd::Constant(10, 100.0), 1e-10));
    }

    //=========================================================================================================
    /**
     * @brief Re-referenced data equals MNE-Python's.
     *
     * Reference values produced by mne 1.11, column 2 of raw.get_data():
     *   X = np.vstack([np.sin(np.arange(6) + k) * (k + 1) for k in range(5)])
     *   info = mne.create_info(["E1", "E2", "E3", "E4", "M1"], 100.0, ["eeg"] * 4 + ["mag"]); info["bads"] = ["E3"]
     *   raw.set_eeg_reference(ref), mne.add_reference_channels(raw, ["REF"]),
     *   mne.set_bipolar_reference(raw, ["E1", "E2"], ["E2", "E4"]) and (..., ["E1"], ["E4"], drop_refs=False)
     */
    void testMatchesMnePython_data()
    {
        mne::test::add_column<std::string>("op");
        mne::test::add_column<mne::StringList>("names");
        mne::test::add_column<std::vector<double>>("expected");
        mne::test::new_row("average") << "average" << mne::StringList{"E1", "E2", "E3", "E4", "M1"}
                                      << std::vector<double>{1.790683979, 1.163626568, -2.270407486, -2.954310547, -1.397077491};
        mne::test::new_row("E2") << "E2" << mne::StringList{"E1", "E2", "E3", "E4", "M1"}
                                 << std::vector<double>{0.6270574107, 0.0, -2.270407486, -4.117937115, -1.397077491};
        mne::test::new_row("E1+E4") << "E1,E4" << mne::StringList{"E1", "E2", "E3", "E4", "M1"}
                                    << std::vector<double>{2.372497263, 1.745439852, -2.270407486, -2.372497263, -1.397077491};
        mne::test::new_row("add REF") << "addref" << mne::StringList{"E1", "E2", "E3", "E4", "M1", "REF"}
                                      << std::vector<double>{0.9092974268, 0.2822400161, -2.270407486, -3.835697099, -1.397077491, 0.0};
        mne::test::new_row("bipolar") << "bipolar" << mne::StringList{"E3", "M1", "E1-E2", "E2-E4"}
                                      << std::vector<double>{-2.270407486, -1.397077491, 0.6270574107, 4.117937115};
        mne::test::new_row("bipolar keep") << "bipolarkeep" << mne::StringList{"E1", "E2", "E3", "E4", "M1", "E1-E4"}
                                           << std::vector<double>{0.9092974268, 0.2822400161, -2.270407486, -3.835697099, -1.397077491, 4.744994525};
    }

    void testMatchesMnePython()
    {
        MNE_FETCH(std::string, op);
        MNE_FETCH(mne::StringList, names);
        MNE_FETCH(std::vector<double>, expected);

        Info info;
        info.sfreq = 100.0;
        const StringList chNames = {"E1", "E2", "E3", "E4", "M1"};
        for (int i = 0; i < static_cast<int>(chNames.size()); ++i) {
            ChannelInfo ch;
            ch.scanNo = ch.logNo = i + 1;
            ch.kind = i < 4 ? FIFFV_EEG_CH : FIFFV_MEG_CH;
            ch.ch_name = chNames[i];
            info.chs.push_back(ch);
            info.ch_names.push_back(chNames[i]);
        }
        info.nchan = static_cast<int>(chNames.size());
        info.bads = {"E3"};
        MatrixXd data(5, 6);
        for (int k = 0; k < 5; ++k)
            for (int t = 0; t < 6; ++t)
                data(k, t) = std::sin(t + k) * (k + 1);

        if (op == "addref")
            add_reference_channels(data, info, {"REF"});
        else if (op == "bipolar")
            set_bipolar_reference(data, info, {"E1", "E2"}, {"E2", "E4"});
        else if (op == "bipolarkeep")
            set_bipolar_reference(data, info, {"E1"}, {"E4"}, false);
        else
            set_eeg_reference(data, info, mne::split(op, ','));

        MNE_COMPARE(info.ch_names, names);
        MNE_COMPARE(data.rows(), static_cast<Eigen::Index>(expected.size()));
        for (int i = 0; i < static_cast<int>(expected.size()); ++i)
            MNE_VERIFY2(std::abs(data(i, 2) - expected[i]) <= 1e-9,
                        std::format("{}: {:.10g} vs mne {:.10g}", names[i], data(i, 2), expected[i]));
    }

    //=========================================================================================================
    /**
     * @brief projection=true adds the projector mne.set_eeg_reference("average", projection=True) adds:
     * desc "Average EEG reference", kind 10, inactive, good EEG columns at 1/sqrt(n). The data is unchanged,
     * a second call adds nothing and a channel reference is refused.
     */
    void testAverageProjector()
    {
        Info info = makeTestInfo();
        info.bads.push_back("EEG3");
        MatrixXd data = makeTestData();
        const MatrixXd orig = data;

        set_eeg_reference(data, info, {}, true);
        set_eeg_reference(data, info, {}, true);
        set_eeg_reference(data, info, {"EEG1"}, true);

        MNE_COMPARE(data, orig);
        MNE_COMPARE(info.projs.size(), 1);
        const Projection& proj = info.projs.front();
        MNE_COMPARE(proj.desc, std::string("Average EEG reference"));
        MNE_COMPARE(proj.kind, static_cast<std::int32_t>(FIFFV_PROJ_ITEM_EEG_AVREF));
        MNE_VERIFY(!proj.active);
        MNE_COMPARE(proj.data.col_names, StringList({"EEG1", "EEG2"}));
        MNE_VERIFY(proj.data.data.isApprox(MatrixXd::Constant(1, 2, 1.0 / std::sqrt(2.0))));
    }

    //=========================================================================================================
    /**
     * @brief Whether inverse modelling needs the average reference projector, as MNE-Python's
     * _needs_eeg_average_ref_proj and _has_eeg_average_ref_proj: good EEG without a projector covering them needs one;
     * the projector of set_eeg_reference(projection=True) covers them (inactive unless check_active); a projector of
     * some of them, or described otherwise and of another kind, does not; without good EEG none is needed.
     */
    void testAverageProjectorNeeded()
    {
        Info info = makeTestInfo();
        info.bads.push_back("EEG3");
        MNE_VERIFY(needs_eeg_average_ref_proj(info) && !has_eeg_average_ref_proj(info));
        MatrixXd data = makeTestData();
        set_eeg_reference(data, info, {}, true);
        MNE_VERIFY(!needs_eeg_average_ref_proj(info) && has_eeg_average_ref_proj(info) && !has_eeg_average_ref_proj(info, true));
        info.projs.front().active = true;
        MNE_VERIFY(has_eeg_average_ref_proj(info, true));

        // EEG3 good again: the projector misses it
        info.bads.clear();
        MNE_VERIFY(needs_eeg_average_ref_proj(info));
        // Another projector of the EEG is no average reference
        info.projs.front().kind = 1;
        info.projs.front().desc = "PCA-v1";
        info.bads.push_back("EEG3");
        MNE_VERIFY(needs_eeg_average_ref_proj(info));
        // Recognised by its description, as MNE-Python's "^Average .* reference$"
        info.projs.front().desc = "Average EEG reference";
        MNE_VERIFY(!needs_eeg_average_ref_proj(info));

        // Every EEG channel bad: nothing to reference
        info.projs.clear();
        info.bads = {"EEG1", "EEG2", "EEG3"};
        MNE_VERIFY(!needs_eeg_average_ref_proj(info) && !has_eeg_average_ref_proj(info));
    }

    //=========================================================================================================
    /**
     * @brief A custom reference, as MNE-Python's info["custom_ref_applied"]: read from the evoked responses MNE-Python
     * re-referenced to E1 (data/make_custom_reference.py; MNE-Python generated the expected values), it needs no
     * average reference projector (_needs_eeg_average_ref_proj); adding the projector clears it, re-referencing the
     * data sets it, and it is written and read back.
     */
    void testCustomReference()
    {
        const JSONObject oracle = JSONDocument::from_json(read_text_file(DATA_DIR "/custom_reference.json").value_or(std::string())).object();
        Expected<EvokedSet> read = read_evokeds(DATA_DIR "/custom_ref-ave.fif", {}, {}, false);
        MNE_VERIFY(read.has_value());
        if (!read) {
            return;
        }
        MNE_COMPARE(read->info.custom_ref_applied, static_cast<std::int32_t>(oracle["custom_ref_applied"].to_integer()));
        MNE_COMPARE(read->info.custom_ref_applied, static_cast<std::int32_t>(FIFFV_MNE_CUSTOM_REF_ON));
        MNE_COMPARE(read->evoked.front().info.custom_ref_applied, static_cast<std::int32_t>(FIFFV_MNE_CUSTOM_REF_ON));
        MNE_COMPARE(needs_eeg_average_ref_proj(read->info), oracle["needs_eeg_average_ref_proj"].to_bool());

        // Written and read back; without the flag no tag
        const std::filesystem::path written = std::filesystem::current_path() / "test_dsp_eeg_reference_custom_ref-ave.fif";
        MNE_VERIFY(write_evokeds(written, *read).has_value());
        Expected<EvokedSet> again = read_evokeds(written, {}, {}, false);
        MNE_VERIFY(again && again->info.custom_ref_applied == FIFFV_MNE_CUSTOM_REF_ON);

        // The projector makes any reference the average one
        Info info = read->info;
        MatrixXd none;
        set_eeg_reference(none, info, {}, true);
        const JSONObject projected = oracle["with_projector"].to_object();
        MNE_COMPARE(info.custom_ref_applied, static_cast<std::int32_t>(projected["custom_ref_applied"].to_integer()));
        MNE_COMPARE(needs_eeg_average_ref_proj(info), projected["needs_eeg_average_ref_proj"].to_bool());
        MNE_VERIFY(info.projs.size() == 1 && info.projs.front().desc == projected["projectors"].to_array().at(0).to_string());
        read->info = info;
        for (Evoked& evoked : read->evoked) {
            evoked.info = info;
        }
        MNE_VERIFY(write_evokeds(written, *read).has_value());
        again = read_evokeds(written, {}, {}, false);
        MNE_VERIFY(again && again->info.custom_ref_applied == FIFFV_MNE_CUSTOM_REF_OFF && !needs_eeg_average_ref_proj(again->info));
        std::filesystem::remove(written);

        // Re-referencing the data marks it, as MNE-Python's set_eeg_reference(["EEG1"]) and ("average") do
        Info custom = makeTestInfo();
        MatrixXd data = makeTestData();
        MNE_VERIFY(needs_eeg_average_ref_proj(custom));
        set_eeg_reference(data, custom, {"EEG1"});
        MNE_VERIFY(custom.custom_ref_applied == FIFFV_MNE_CUSTOM_REF_ON && !needs_eeg_average_ref_proj(custom));
        // A current source density is not re-referenced
        custom.custom_ref_applied = FIFFV_MNE_CUSTOM_REF_CSD;
        const MatrixXd before = data;
        set_eeg_reference(data, custom, {});
        MNE_COMPARE(data, before);
    }

    //=========================================================================================================
    /**
     * @brief Edge case: empty data matrix does not crash.
     */
    void testEmptyData()
    {
        Info info;
        info.nchan = 0;
        MatrixXd data(0, 0);

        // Should not crash
        set_eeg_reference(data, info);
        MNE_COMPARE(data.rows(), static_cast<Eigen::Index>(0));
        MNE_COMPARE(data.cols(), static_cast<Eigen::Index>(0));

        add_reference_channels(data, info, StringList{});
        MNE_COMPARE(data.rows(), static_cast<Eigen::Index>(0));

        set_bipolar_reference(data, info, StringList{}, StringList{});
        MNE_COMPARE(data.rows(), static_cast<Eigen::Index>(0));
    }
    //=========================================================================================================
    /**
     * @brief A reference that cannot be set leaves the data and the measurement info as they were, as
     *        mne.set_eeg_reference and mne.set_bipolar_reference refuse it: rows that are not the channels, no EEG,
     *        only bad EEG, an unknown reference, an anode without a cathode, an unknown anode or cathode, and an
     *        average projector without a good EEG channel.
     */
    void testRefusedReferencesChangeNothing()
    {
        const MatrixXd original = makeTestData();
        const auto unchanged = [&](const MatrixXd& data, const Info& info) {
            return data == original && info.ch_names == makeTestInfo().ch_names && info.projs.empty();
        };
        Info info = makeTestInfo();
        MatrixXd data = original;
        MatrixXd fewer = original.topRows(4);
        set_eeg_reference(fewer, info);
        MNE_VERIFY(fewer == original.topRows(4));
        set_eeg_reference(data, info, StringList{"EEG9"});
        MNE_VERIFY(unchanged(data, info));
        Info allBad = makeTestInfo();
        allBad.bads = {"EEG1", "EEG2", "EEG3"};
        set_eeg_reference(data, allBad);
        MNE_VERIFY(data == original);
        set_eeg_reference(data, allBad, StringList(), true);
        MNE_VERIFY(data == original && allBad.projs.empty());
        Info meg = makeTestInfo();
        for (ChannelInfo& ch : meg.chs) {
            ch.kind = FIFFV_MEG_CH;
        }
        set_eeg_reference(data, meg);
        MNE_VERIFY(data == original);
        set_bipolar_reference(data, info, StringList{"EEG1", "EEG2"}, StringList{"EEG3"});
        MNE_VERIFY(unchanged(data, info));
        set_bipolar_reference(fewer, info, StringList{"EEG1"}, StringList{"EEG2"});
        MNE_VERIFY(fewer == original.topRows(4));
        set_bipolar_reference(data, info, StringList{"EEG9"}, StringList{"EEG2"});
        MNE_VERIFY(unchanged(data, info));
        set_bipolar_reference(data, info, StringList{"EEG1"}, StringList{"EEG9"});
        MNE_VERIFY(unchanged(data, info));
    }
};

//=============================================================================================================

MNE_TEST_MAIN(TestDspEegReference, MNE_TEST(testAverageReference), MNE_TEST(testAverageReferencePreservesNonEeg), MNE_TEST(testSpecificChannelReference), MNE_TEST(testMultipleChannelReference), MNE_TEST(testAddReferenceChannels), MNE_TEST(testBipolarReference), MNE_TEST(testBipolarReferenceDropOriginals), MNE_TEST(testBipolarReferencekeepOriginals), MNE_TEST(testBadChannelsExcluded), MNE_TEST_DATA(testMatchesMnePython), MNE_TEST(testAverageProjector), MNE_TEST(testAverageProjectorNeeded), MNE_TEST(testCustomReference), MNE_TEST(testEmptyData), MNE_TEST(testRefusedReferencesChangeNothing))

//=============================================================================================================
