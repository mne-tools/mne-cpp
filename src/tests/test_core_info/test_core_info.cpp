// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include "../common/mne_test.h"
#include <algorithm>
#include <mne/base/string_utils.h>
#include <Eigen/Dense>

#include <cstring>
#include <new>

#include <mne/base/log.h>
#include <mne/base/json.h>
#include <mne/base/byte_stream.h>
#include <mne/core/info_id.h>

#include <mne/core/channel_name.h>
#include <mne/core/info_base.h>
#include <mne/core/info.h>
#include <mne/core/projection.h>
#include <mne/core/named_matrix.h>
#include <mne/core/channel_info.h>
#include <mne/core/raw.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/dig_point_set.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <format>
#include <string>
#include <cmath>
#include <filesystem>

using namespace mne;
using namespace Eigen;

class TestCoreInfo
{
private:
    std::string m_sDataPath;

    bool hasData() const
    {
        return !m_sDataPath.empty();
    }

    ChannelInfo makeCh(const std::string& name, int kind, int unit, int coilType)
    {
        ChannelInfo ch;
        ch.ch_name = name;
        ch.kind = kind;
        ch.unit = unit;
        ch.chpos.coil_type = coilType;
        ch.range = 1.0;
        ch.cal = 1.0;
        return ch;
    }

    InfoBase makeSyntheticInfoBase(int nCh = 4)
    {
        InfoBase info;
        info.nchan = nCh;
        for (int i = 0; i < nCh; ++i) {
            std::string name = std::format("MEG {:04}", i);
            info.chs.push_back(makeCh(name, FIFFV_MEG_CH, FIFF_UNIT_T, FIFFV_COIL_VV_MAG_T3));
            info.ch_names.push_back(name);
        }
        info.bads.clear();
        return info;
    }

public:
    void initTestCase()
    {
        std::string base = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
        if (std::filesystem::exists(mne::path_from_utf8(base + "/MEG/sample/sample_audvis_trunc_raw.fif")))
            m_sDataPath = base;
    }
    //=========================================================================
    // Channel names
    //=========================================================================
    void channelNames_readAsStored()
    {
        if (m_sDataPath.empty())
            MNE_SKIP("No test data");
        // As mne-python reads them: names, bads and projector columns keep their spaces
        const Raw raw = read_raw_fif(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif").value();
        MNE_COMPARE(raw.info.ch_names.front(), std::string("MEG 0113"));
        MNE_COMPARE(raw.info.chs.front().ch_name, std::string("MEG 0113"));
        MNE_COMPARE(raw.info.bads, (mne::StringList{"MEG 2443", "EEG 053"}));
        MNE_VERIFY(!raw.info.projs.empty());
        MNE_COMPARE(raw.info.projs.front().data.col_names.front(), std::string("MEG 0111"));
    }

    void channelNames_matchAcrossConventions()
    {
        MNE_VERIFY(same_channel("MEG 0113", "MEG0113"));
        MNE_VERIFY(same_channel("meg0113", "MEG 0113"));
        MNE_VERIFY(same_channel("STI 014", "STI 014"));
        MNE_VERIFY(same_channel("", "  "));
        MNE_VERIFY(!same_channel("MEG 0113", "MEG 0112"));
        MNE_VERIFY(!same_channel("MEG 011", "MEG 0113"));

        // An exact name wins over one that only matches across conventions
        const mne::StringList names{"EEG001", "EEG 001", "STI 014"};
        MNE_COMPARE(channel_index(names, "EEG 001"), 1);
        MNE_COMPARE(channel_index(names, "STI014"), 2);
        MNE_COMPARE(channel_index(names, "EEG 002"), -1);

        // Selections and look-ups accept either convention
        InfoBase info = makeSyntheticInfoBase(3); // MEG 0000 .. MEG 0002
        info.bads = {"MEG0002"};
        MNE_COMPARE(info.channelIndex("MEG0001"), 1);
        MNE_VERIFY(info.isBad("MEG 0002"));
        MNE_VERIFY(!info.isBad("MEG 0001"));
        MNE_COMPARE(InfoBase::pick_channels(info.ch_names, {"meg0002"}).size(), 1);
        MNE_COMPARE(InfoBase::pick_channels(info.ch_names, {}, {"MEG0001"}).size(), 2);
    }

    //=========================================================================
    // InfoBase
    //=========================================================================
    void infoBase_defaultCtor()
    {
        InfoBase info;
        MNE_VERIFY(info.empty());
    }

    void infoBase_copyCtor()
    {
        InfoBase info = makeSyntheticInfoBase(3);
        InfoBase copy(info);
        MNE_COMPARE(copy.nchan, 3);
        MNE_COMPARE(copy.ch_names.size(), 3);
    }

    void infoBase_clear()
    {
        InfoBase info = makeSyntheticInfoBase(4);
        info.clear();
        MNE_VERIFY(info.empty());
    }

    void info_clearThroughBase()
    {
        // A Info cleared through its base clears its own fields too.
        Info info;
        info.sfreq = 1000.0f;
        info.device_info.type = "synthetic";
        info.acq_pars = "ACQch001 110113";
        InfoBase& base = info;
        base.clear();
        MNE_COMPARE(info.sfreq, -1.0f);
        MNE_VERIFY(info.device_info.empty());
        MNE_VERIFY(info.acq_pars.empty());
    }

    void infoBase_channelType()
    {
        InfoBase info = makeSyntheticInfoBase(2);
        std::string type = info.channel_type(0);
        MNE_VERIFY(!type.empty());
    }

    void infoBase_pickChannels()
    {
        StringList allNames;
        allNames.push_back("MEG 0001");
        allNames.push_back("MEG 0002");
        allNames.push_back("MEG 0003");
        allNames.push_back("EEG 001");
        StringList include;
        include.push_back("MEG 0001");
        include.push_back("MEG 0003");
        StringList exclude;

        RowVectorXi picks = InfoBase::pick_channels(allNames, include, exclude);
        MNE_COMPARE(picks.size(), 2);
        MNE_COMPARE(picks(0), 0);
        MNE_COMPARE(picks(1), 2);
    }

    void infoBase_pickChannelsExclude()
    {
        StringList allNames;
        allNames.push_back("MEG 0001");
        allNames.push_back("MEG 0002");
        allNames.push_back("MEG 0003");
        StringList include; // empty = include all
        StringList exclude;
        exclude.push_back("MEG 0002");

        RowVectorXi picks = InfoBase::pick_channels(allNames, include, exclude);
        MNE_COMPARE(picks.size(), 2);
    }

    void infoBase_pickInfo()
    {
        InfoBase info = makeSyntheticInfoBase(4);
        RowVectorXi picks(2);
        picks << 0, 2;
        InfoBase picked = info.pick_info(&picks);
        MNE_COMPARE(picked.nchan, 2);
        MNE_COMPARE(picked.ch_names.size(), 2);
    }

    void infoBase_getChannelTypes()
    {
        InfoBase info = makeSyntheticInfoBase(3);
        StringList types = info.get_channel_types();
        MNE_VERIFY(types.size() > 0);
        MNE_VERIFY(std::ranges::contains(types, "mag"));
    }

    void infoBase_equality()
    {
        InfoBase info1 = makeSyntheticInfoBase(2);
        InfoBase info2 = makeSyntheticInfoBase(2);
        MNE_VERIFY(info1 == info2);
        // ez was left uninitialized, so this held only when the stack happened to be finite.
        alignas(ChannelPosition) unsigned char storage[sizeof(ChannelPosition)];
        std::memset(storage, 0xff, sizeof(storage));
        ChannelPosition* pos = new (storage) ChannelPosition;
        MNE_VERIFY(pos->r0.isZero() && pos->ex.isZero() && pos->ey.isZero() && pos->ez.isZero());
        pos->~ChannelPosition();
    }

    void info_defaultIsDeterministic()
    {
        // proj_id and the microseconds of meas_date were left uninitialized, so writers stored stack garbage
        alignas(Info) unsigned char storage[sizeof(Info)];
        std::memset(storage, 0xab, sizeof(storage));
        Info* info = new (storage) Info;
        MNE_COMPARE(info->proj_id, -1);
        MNE_COMPARE(info->meas_date[0], -1);
        MNE_COMPARE(info->meas_date[1], 0);
        info->~Info();

        Info cleared;
        cleared.meas_date[1] = 7;
        cleared.clear();
        MNE_COMPARE(cleared.meas_date[1], 0);
    }

    void infoBase_pickTypes()
    {
        InfoBase info = makeSyntheticInfoBase(4);
        RowVectorXi megPicks = info.pick_types("mag", false, false);
        MNE_VERIFY(megPicks.size() > 0);
        // A default-constructed info has nchan -1 and no channels; this used to throw bad_alloc.
        MNE_COMPARE(InfoBase().pick_types("mag", true, true).size(), Index(0));
    }

    void info_picksMatchMnePython()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        // Reference values produced by mne 1.11 on sample_audvis_trunc_raw.fif (bads MEG 2443, EEG 053, 376 channels):
        //   mne.pick_types(info, meg, eeg, stim) (exclude="bads"), pick_types(..., exclude=[]),
        //   mne.pick_channels(ch_names, include=["EEG 001", "MEG 0113", "STI 014"]), pick_channels(exclude=bads),
        //   mne.pick_info(info, [3, 10, 316]) -> MEG 0122, MEG 0142, EEG 002 and no bads
        const Raw raw = read_raw_fif(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif").value();
        const Info& info = raw.info;
        MNE_COMPARE(info.nchan, 376);
        MNE_COMPARE(info.bads, StringList({"MEG 2443", "EEG 053"}));

        const RowVectorXi meg = info.pick_types(true, false, false, {}, info.bads);
        MNE_COMPARE(meg.size(), Index(305));
        MNE_COMPARE(meg(304), 305);
        const RowVectorXi eeg = info.pick_types(false, true, false, {}, info.bads);
        MNE_COMPARE(eeg.size(), Index(59));
        MNE_COMPARE(eeg(0), 315);
        MNE_COMPARE(eeg(58), 374);
        const RowVectorXi stim = info.pick_types(false, false, true, {}, info.bads);
        MNE_COMPARE(stim.size(), Index(9));
        MNE_COMPARE(stim(0), 306);
        MNE_COMPARE(stim(8), 314);
        MNE_COMPARE(info.pick_types(true, true, false).size(), Index(366));

        MNE_COMPARE(InfoBase::pick_channels(info.ch_names, {"EEG 001", "MEG 0113", "STI 014"}), RowVectorXi((RowVectorXi(3) << 0, 312, 315).finished()));
        MNE_COMPARE(InfoBase::pick_channels(info.ch_names, {}, info.bads).size(), Index(374));

        const RowVectorXi sel = (RowVectorXi(3) << 3, 10, 316).finished();
        const Info sub = info.pick_info(sel);
        MNE_COMPARE(sub.ch_names, StringList({"MEG 0122", "MEG 0142", "EEG 002"}));
        MNE_COMPARE(sub.nchan, 3);
        MNE_VERIFY(sub.bads.empty());
    }

    //=========================================================================
    // Projection
    //=========================================================================
    void proj_defaultCtor()
    {
        Projection proj;
        MNE_COMPARE(proj.active, false);
        MNE_COMPARE(proj.kind, (fiff_int_t)-1);
    }

    void proj_parameterizedCtor()
    {
        NamedMatrix data;
        data.nrow = 1;
        data.ncol = 3;
        data.data = MatrixXd::Ones(1, 3) / std::sqrt(3.0);
        data.col_names.push_back("CH1");
        data.col_names.push_back("CH2");
        data.col_names.push_back("CH3");
        data.row_names.push_back("Proj1");

        Projection proj(FIFFV_MNE_PROJ_ITEM_EEG_AVREF, true, "TestProj", data);
        MNE_COMPARE(proj.active, true);
        MNE_VERIFY(proj.data.nrow == 1);
    }

    void proj_copyCtor()
    {
        Projection proj;
        proj.active = true;
        proj.desc = "test";
        Projection copy(proj);
        MNE_COMPARE(copy.active, true);
        MNE_COMPARE(copy.desc, std::string("test"));
    }

    void proj_activateProjs()
    {
        Projection proj;
        proj.active = false;
        std::vector<Projection> projs;
        projs.push_back(proj);
        Projection::activate_projs(projs);
        MNE_COMPARE(projs[0].active, true);
    }

    void proj_makeProjector()
    {
        NamedMatrix data;
        data.nrow = 1;
        data.ncol = 3;
        data.data = MatrixXd::Ones(1, 3) / std::sqrt(3.0);
        data.col_names.push_back("CH1");
        data.col_names.push_back("CH2");
        data.col_names.push_back("CH3");
        data.row_names.push_back("PCA1");

        Projection proj(FIFFV_MNE_PROJ_ITEM_EEG_AVREF, true, "PCA", data);
        std::vector<Projection> projs;
        projs.push_back(proj);

        StringList chNames;
        chNames.push_back("CH1");
        chNames.push_back("CH2");
        chNames.push_back("CH3");
        MatrixXd P;
        int nProj = Projection::make_projector(projs, chNames, P);
        MNE_VERIFY(nProj >= 0);
        if (nProj > 0) {
            MNE_COMPARE(P.rows(), 3);
            MNE_COMPARE(P.cols(), 3);
        }
    }

    //=========================================================================
    // Info from raw file
    //=========================================================================
    void info_readFromRaw()
    {
        std::string rawPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawPath))) {
            MNE_SKIP("Sample raw file not found");
        }
        Raw raw = read_raw_fif(rawPath).value();
        MNE_VERIFY(raw.info.nchan > 0);
        MNE_VERIFY(raw.info.sfreq > 0);

        RowVectorXi megPicks = raw.info.pick_types("mag", false, false);
        MNE_VERIFY(megPicks.size() > 0);

        RowVectorXi gradPicks = raw.info.pick_types("grad", false, false);
        MNE_VERIFY(gradPicks.size() > 0);

        RowVectorXi eegPicks = raw.info.pick_types("", true, false);
        MNE_VERIFY(eegPicks.size() > 0);

        InfoBase pickedInfo = raw.info.pick_info(megPicks);
        MNE_COMPARE(pickedInfo.nchan, megPicks.size());
    }

    void info_channelTypes()
    {
        std::string rawPath = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
        if (!std::filesystem::exists(mne::path_from_utf8(rawPath))) {
            MNE_SKIP("Sample raw file not found");
        }
        Raw raw = read_raw_fif(rawPath).value();

        StringList chTypes = raw.info.get_channel_types();
        MNE_VERIFY(chTypes.size() > 0);
        MNE_VERIFY(std::ranges::contains(chTypes, "mag") || std::ranges::contains(chTypes, "grad") || std::ranges::contains(chTypes, "eeg"));
    }

    //=========================================================================
    // DATA-DRIVEN: Full channel picking from real raw info
    //=========================================================================
    void data_pickTypes_allCombinations()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        Raw raw = read_raw_fif(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif").value();

        // Pick magnetometers
        RowVectorXi magPicks = raw.info.pick_types("mag", false, false);
        MNE_VERIFY(magPicks.size() > 0);

        // Pick gradiometers
        RowVectorXi gradPicks = raw.info.pick_types("grad", false, false);
        MNE_VERIFY(gradPicks.size() > 0);

        // Pick EEG
        RowVectorXi eegPicks = raw.info.pick_types("", true, false);
        MNE_VERIFY(eegPicks.size() > 0);

        // Pick STI
        RowVectorXi stiPicks = raw.info.pick_types("", false, true);
        MNE_VERIFY(stiPicks.size() > 0);

        // All combined should cover more
        int totalPicked = magPicks.size() + gradPicks.size() + eegPicks.size() + stiPicks.size();
        MNE_VERIFY(totalPicked > 0);
        MNE_VERIFY(totalPicked <= raw.info.nchan);
    }

    void data_pickInfo_fromRaw()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        Raw raw = read_raw_fif(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif").value();

        // Pick first 50 channels
        RowVectorXi picks(50);
        for (int i = 0; i < 50; ++i)
            picks(i) = i;

        Info pickedInfo = raw.info.pick_info(picks);
        MNE_COMPARE(pickedInfo.nchan, 50);
        MNE_COMPARE(pickedInfo.ch_names.size(), 50);
        MNE_COMPARE(pickedInfo.chs.size(), 50);
    }

    //=========================================================================
    // DATA-DRIVEN: SSP projectors from real raw data
    //=========================================================================
    void data_proj_fromRealInfo()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        Raw raw = read_raw_fif(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif").value();

        std::vector<Projection>& projs = raw.info.projs;
        if (projs.empty())
            MNE_SKIP("No projectors in file");

        Log::debug("Found {} projectors:", projs.size());
        for (const Projection& p : projs) {
            Log::debug("  {} active= {} kind= {}", p.desc, p.active, p.kind);
        }

        // Activate all
        Projection::activate_projs(projs);
        for (const Projection& p : projs)
            MNE_VERIFY(p.active);

        // Make projector matrix
        MatrixXd P;
        int nProj = Projection::make_projector(projs, raw.info.ch_names, P);
        MNE_VERIFY(nProj > 0);
        MNE_COMPARE(P.rows(), (Eigen::Index)raw.info.nchan);
        MNE_COMPARE(P.cols(), (Eigen::Index)raw.info.nchan);

        // P should be idempotent (P*P = P)
        MatrixXd PP = P * P;
        MNE_VERIFY(PP.isApprox(P, 1e-10));
    }

    //=========================================================================
    // DATA-DRIVEN: Covariance from file
    //=========================================================================
    void data_cov_readAndPick()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        std::string path = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Covariance file not found");

        Covariance cov = read_cov(path).value();
        MNE_VERIFY(!cov.empty());
        MNE_VERIFY(cov.data.rows() > 0);
        MNE_COMPARE(cov.data.rows(), cov.data.cols());
        MNE_VERIFY(cov.names.size() > 0);

        // Pick subset
        int nPick = std::min(30, static_cast<int>(cov.names.size()));
        StringList pickNames = StringList(cov.names.begin() + 0, cov.names.begin() + 0 + nPick);
        Covariance picked = cov.pick_channels(pickNames);
        MNE_COMPARE(picked.names.size(), nPick);
    }

    //=========================================================================
    // DATA-DRIVEN: Read evoked and exercise info
    //=========================================================================
    void data_evokedInfo()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        std::string path = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        const std::filesystem::path file = mne::path_from_utf8(path);
        if (!std::filesystem::exists(file))
            MNE_SKIP("Evoked file not found");

        EvokedSet evokedSet = read_evokeds(path).value();
        MNE_VERIFY(evokedSet.evoked.size() > 0);
        MNE_VERIFY(evokedSet.info.nchan > 0);

        // Exercise pick_channels
        StringList picks;
        for (int i = 0; i < std::min(20, evokedSet.info.nchan); ++i)
            picks.push_back(evokedSet.info.ch_names[i]);

        EvokedSet pickedSet = evokedSet.pick_channels(picks);
        MNE_COMPARE(pickedSet.info.nchan, picks.size());
    }

    //=========================================================================
    // InfoId: info["meas_id"] and info["file_id"] as MNE-Python reads them
    //=========================================================================
    void infoId_matchesMnePython()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        // The expected values were generated with MNE-Python 1.13.2 (data/make_info_id_oracle.py,
        // info_id_oracle.json): mne.Info["meas_id"] and info["file_id"] of a raw file whose identifiers are
        // equal, of an evoked file (read_evokeds, condition 0) whose identifiers differ in their microseconds, and
        // of a raw file written by MNE-CPP with other versions and machines. They are integers, compared exactly.
        const JSONDocument oracle = JSONDocument::from_json(read_text_file(INFO_TEST_DATA_DIR "/info_id_oracle.json").value_or(std::string()));
        const JSONObject& files = oracle.object()["files"].to_object();
        MNE_COMPARE(files.size(), std::size_t{3});
        const auto same = [](const InfoId& id, const JSONValue& expected) {
            if (expected.is_null())
                return id.empty();
            const JSONObject& o = expected.to_object();
            const JSONArray& machid = o["machid"].to_array();
            return id.version == o["version"].to_integer() && id.machid[0] == machid[0].to_integer() && id.machid[1] == machid[1].to_integer() && id.secs == o["secs"].to_integer() && id.usecs == o["usecs"].to_integer();
        };
        for (const auto& member : files) {
            const std::string path = m_sDataPath + "/MEG/sample/" + member.key();
            const Info info = member.key().ends_with("-ave.fif") ? read_evokeds(path).value().info : read_raw_fif(path).value().info;
            const JSONObject& expected = member.value().to_object();
            MNE_VERIFY2(same(info.meas_id, expected["meas_id"]), (member.key() + ": meas_id differs from MNE-Python's").c_str());
            MNE_VERIFY2(same(info.file_id, expected["file_id"]), (member.key() + ": file_id differs from MNE-Python's").c_str());
        }
    }

    //=========================================================================
    // DATA-DRIVEN: Digitization points from raw info
    //=========================================================================
    void data_digPoints()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        Raw raw = read_raw_fif(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif").value();

        DigPointSet digSet = raw.info.dig;
        if (digSet.size() == 0)
            MNE_SKIP("No dig points");

        Log::debug("Found {} digitization points", digSet.size());

        // Check that dig points have valid coordinates
        for (int i = 0; i < std::ssize(digSet); ++i) {
            DigPoint dp = digSet[i];
            MNE_VERIFY(dp.kind >= 0);
        }
    }

    //=========================================================================
    // DATA-DRIVEN: Info comp data
    //=========================================================================
    void data_compInfo()
    {
        if (!hasData())
            MNE_SKIP("No test data");
        Raw raw = read_raw_fif(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif").value();

        // Get current compensation
        fiff_int_t comp = raw.info.get_current_comp();
        Log::debug("Current compensation grade: {}", comp);

        // Set compensation (exercise the code path)
        raw.info.set_current_comp(0);
        MNE_COMPARE(raw.info.get_current_comp(), (fiff_int_t)0);

        // Restore
        raw.info.set_current_comp(comp);
        MNE_COMPARE(raw.info.get_current_comp(), comp);
    }

    //=========================================================================
    // HPI coil excitation frequencies
    //=========================================================================
    void hpiCoilFreqs_readFromFile()
    {
        if (m_sDataPath.empty())
            MNE_SKIP("Test data not available");

        const std::filesystem::path file = mne::path_from_utf8(m_sDataPath + "/MEG/sample/test_hpiFit_raw.fif");
        if (!std::filesystem::exists(file))
            MNE_SKIP("test_hpiFit_raw.fif not available");

        Raw raw = read_raw_fif(m_sDataPath + "/MEG/sample/test_hpiFit_raw.fif").value();

        // This file carries a FIFFB_HPI_MEAS block with one FIFFB_HPI_COIL
        // sub block per coil, each holding a FIFF_HPI_COIL_FREQ tag.
        MNE_COMPARE(raw.info.hpi_coil_freqs.size(), 4);
        MNE_COMPARE(std::lround(raw.info.hpi_coil_freqs.at(0)), 154);
        MNE_COMPARE(std::lround(raw.info.hpi_coil_freqs.at(1)), 158);
        MNE_COMPARE(std::lround(raw.info.hpi_coil_freqs.at(2)), 161);
        MNE_COMPARE(std::lround(raw.info.hpi_coil_freqs.at(3)), 166);
    }

    void hpiCoilFreqs_emptyWithoutHpiBlock()
    {
        if (m_sDataPath.empty())
            MNE_SKIP("Test data not available");

        Raw raw = read_raw_fif(m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif").value();

        // No HPI measurement block in this file, so the list stays empty
        // rather than being filled with garbage.
        MNE_VERIFY(raw.info.hpi_coil_freqs.empty());
    }

    void cleanupTestCase()
    {
    }
};

MNE_TEST_MAIN(TestCoreInfo, MNE_TEST(channelNames_readAsStored), MNE_TEST(channelNames_matchAcrossConventions), MNE_TEST(infoBase_defaultCtor), MNE_TEST(infoBase_copyCtor), MNE_TEST(infoBase_clear), MNE_TEST(info_clearThroughBase), MNE_TEST(infoBase_channelType), MNE_TEST(infoBase_pickChannels), MNE_TEST(infoBase_pickChannelsExclude), MNE_TEST(infoBase_pickInfo), MNE_TEST(infoBase_getChannelTypes), MNE_TEST(infoBase_equality), MNE_TEST(info_defaultIsDeterministic), MNE_TEST(infoBase_pickTypes), MNE_TEST(info_picksMatchMnePython), MNE_TEST(proj_defaultCtor), MNE_TEST(proj_parameterizedCtor), MNE_TEST(proj_copyCtor), MNE_TEST(proj_activateProjs), MNE_TEST(proj_makeProjector), MNE_TEST(info_readFromRaw), MNE_TEST(info_channelTypes), MNE_TEST(data_pickTypes_allCombinations), MNE_TEST(data_pickInfo_fromRaw), MNE_TEST(data_proj_fromRealInfo), MNE_TEST(data_cov_readAndPick), MNE_TEST(data_evokedInfo), MNE_TEST(infoId_matchesMnePython), MNE_TEST(data_digPoints), MNE_TEST(data_compInfo), MNE_TEST(hpiCoilFreqs_readFromFile), MNE_TEST(hpiCoilFreqs_emptyWithoutHpiBlock))

#include <vector>
