//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_raw_data.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of @ref mne::BIDSRawData — end-to-end BIDS raw-dataset read / write orchestration including all electrophysiology sidecars.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bids_raw_data.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include "bids_channel.h"
#include "bids_dataset_description.h"
#include "bids_const.h"
#include "bids_tsv_file.h"
#include <mne/io/edf/edf_reader.h>
#include <mne/io/brainvision/brainvision_reader.h>

#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// ANONYMOUS HELPERS — read side
//=============================================================================================================

namespace
{

//=========================================================================================================
/** channels.tsv units and their FIFF unit and multiplier (mne-bids UNITS_BIDS_TO_FIFF_MAP and UNITS_FIFF_TO_BIDS_MAP). */
struct BidsUnit
{
    std::string_view bids;
    int unit;
    int mul;
};
constexpr BidsUnit bidsUnits[] = {
    {"V", FIFF_UNIT_V, FIFF_UNITM_NONE},
    {"\xC2\xB5V", FIFF_UNIT_V, FIFF_UNITM_MU}, // UTF-8 micro sign
    {"uV", FIFF_UNIT_V, FIFF_UNITM_MU},
    {"mV", FIFF_UNIT_V, FIFF_UNITM_M},
    {"nV", FIFF_UNIT_V, FIFF_UNITM_N},
    {"T", FIFF_UNIT_T, FIFF_UNITM_NONE},
    {"fT", FIFF_UNIT_T, FIFF_UNITM_F},
    {"pT", FIFF_UNIT_T, FIFF_UNITM_P},
    {"T/m", FIFF_UNIT_T_M, FIFF_UNITM_NONE},
    {"rad", FIFF_UNIT_RAD, FIFF_UNITM_NONE},
    {"S", FIFF_UNIT_MHO, FIFF_UNITM_NONE},
    {"oC", FIFF_UNIT_CEL, FIFF_UNITM_NONE},
    {"M", FIFF_UNIT_MOL, FIFF_UNITM_NONE},
    {"arbitrary", FIFF_UNIT_NONE, FIFF_UNITM_NONE},
};

//=========================================================================================================
/** FIFF unit of a channels.tsv unit as mne-bids UNITS_BIDS_TO_FIFF_MAP (unknown units are left alone); the multiplier keeps the stored unit for writing. */
void bidsUnitToFiff(std::string_view sUnit, int& unit, int& unitMul)
{
    const std::string_view u = mne::trimmed(sUnit);
    for (const BidsUnit& e : bidsUnits) {
        if (u == e.bids) {
            unit = e.unit;
            unitMul = e.mul;
            return;
        }
    }
}

//=========================================================================================================
std::string toUpper(std::string_view text)
{
    std::string upper(text);
    std::ranges::transform(upper, upper.begin(), [](unsigned char c) { return static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c); });
    return upper;
}

//=========================================================================================================
void applyChannelsTsv(Info& info, const std::vector<BIDSChannel>& channels)
{
    if (channels.empty())
        return;

    std::map<std::string, const BIDSChannel*, std::less<>> channelMap;
    for (const BIDSChannel& ch : channels)
        channelMap[ch.name] = &ch;

    info.bads.clear();

    for (ChannelInfo& fiffCh : info.chs) {
        auto it = channelMap.find(fiffCh.ch_name);
        if (it == channelMap.end())
            continue;
        const BIDSChannel* rec = it->second;

        if (const std::optional<int> kind = bids_lookup(BIDS_TYPE_TO_FIFF_KIND, toUpper(rec->type)))
            fiffCh.kind = *kind;

        bidsUnitToFiff(rec->units, fiffCh.unit, fiffCh.unit_mul);

        if (mne::iequals(rec->status, "bad"))
            info.bads.push_back(fiffCh.ch_name);
    }
}

//=========================================================================================================
void applyElectrodePositions(Info& info,
                             const std::vector<BIDSElectrode>& electrodes,
                             std::string_view coordSystemName,
                             std::string_view coordUnits)
{
    if (electrodes.empty())
        return;

    const int coordFrame = bids_lookup(BIDS_COORD_TO_FIFF_FRAME, coordSystemName).value_or(FIFFV_COORD_UNKNOWN);

    float scaleFactor = 1.0f;
    if (mne::iequals(coordUnits, "mm"))
        scaleFactor = 0.001f;
    else if (mne::iequals(coordUnits, "cm"))
        scaleFactor = 0.01f;

    // Ident = 1-based ordinal among electrode channels, the order buildElectrodeRecords() reads them back in
    std::map<std::string, int, std::less<>> chOrdinal;
    for (const auto& ch : info.chs) {
        if (ch.kind == FIFFV_EEG_CH || ch.kind == FIFFV_ECOG_CH || ch.kind == FIFFV_SEEG_CH || ch.kind == FIFFV_DBS_CH)
            chOrdinal.emplace(ch.ch_name, static_cast<int>(chOrdinal.size()) + 1);
    }

    info.dig.clear();
    int extraIdent = static_cast<int>(chOrdinal.size()) + 1;
    for (const BIDSElectrode& elec : electrodes) {
        if (elec.x == "n/a" || elec.y == "n/a" || elec.z == "n/a")
            continue;

        DigPoint dp;
        const auto ordinal = chOrdinal.find(elec.name);
        dp.kind = ordinal != chOrdinal.end() ? FIFFV_POINT_EEG : FIFFV_POINT_EXTRA;
        dp.ident = ordinal != chOrdinal.end() ? ordinal->second : extraIdent++;
        dp.r[0] = static_cast<float>(mne::to_double(elec.x).value_or(0.0)) * scaleFactor;
        dp.r[1] = static_cast<float>(mne::to_double(elec.y).value_or(0.0)) * scaleFactor;
        dp.r[2] = static_cast<float>(mne::to_double(elec.z).value_or(0.0)) * scaleFactor;
        dp.coord_frame = coordFrame;

        info.dig.push_back(dp);
    }
}

//=========================================================================================================
mne::JSONDocument readJsonFile(const std::filesystem::path& path)
{
    const mne::Expected<std::string> text = mne::read_text_file(path);
    return text ? mne::JSONDocument::from_json(*text) : mne::JSONDocument();
}

//=========================================================================================================
void readSidecarJson(const std::filesystem::path& path,
                     Info& info,
                     BIDSRawData& data)
{
    const mne::JSONDocument doc = readJsonFile(path);
    const mne::JSONObject& json = doc.object();
    if (json.empty())
        return;

    // Apply to Info
    const double plf = json.value("PowerLineFrequency").to_double();
    if (plf > 0.0)
        info.linefreq = static_cast<float>(plf);

    const double sf = json.value("SamplingFrequency").to_double();
    if (sf > 0.0 && std::abs(info.sfreq - static_cast<float>(sf)) > 0.5f)
        mne::Log::warning("[BIDSRawData::read] Sampling frequency mismatch: raw = {} sidecar = {}", info.sfreq, sf);

    // Store independent metadata fields on BIDSRawData
    data.ieegReference = json.value("iEEGReference").to_string();
    data.taskDescription = json.value("TaskDescription").to_string();
    data.manufacturer = json.value("Manufacturer").to_string();
    data.manufacturerModelName = json.value("ManufacturerModelName").to_string();
    data.softwareVersions = json.value("SoftwareVersions").to_string();
    data.recordingType = json.value("RecordingType").to_string();
}

//=============================================================================================================
// ANONYMOUS HELPERS — write side
//=============================================================================================================

/** BIDS channel type of the coil of an MEG or MEG reference channel, as mne-bids writes it (mne_bids.pick.get_coil_types). */
constexpr std::array<std::pair<int, std::string_view>, 23> FIFF_COIL_TO_BIDS_MEG_TYPE{{
    {FIFFV_COIL_KIT_GRAD, "MEGGRADAXIAL"},
    {FIFFV_COIL_CTF_GRAD, "MEGGRADAXIAL"},
    {FIFFV_COIL_CTF_GRAD | (3 << 16), "MEGGRADAXIAL"},
    {FIFFV_COIL_CTF_GRAD | (2 << 16), "MEGGRADAXIAL"},
    {FIFFV_COIL_AXIAL_GRAD_5CM, "MEGGRADAXIAL"},
    {FIFFV_COIL_BABY_GRAD, "MEGGRADAXIAL"},
    {FIFFV_COIL_CTF_REF_GRAD, "MEGREFGRADAXIAL"},
    {FIFFV_COIL_CTF_REF_GOFF, "MEGREFGRADAXIAL"},
    {FIFFV_COIL_VV_PLANAR_T1, "MEGGRADPLANAR"},
    {FIFFV_COIL_VV_PLANAR_T2, "MEGGRADPLANAR"},
    {FIFFV_COIL_VV_PLANAR_T3, "MEGGRADPLANAR"},
    {FIFFV_COIL_POINT_MAGNETOMETER, "MEGMAG"},
    {FIFFV_COIL_VV_MAG_W, "MEGMAG"},
    {FIFFV_COIL_VV_MAG_T1, "MEGMAG"},
    {FIFFV_COIL_VV_MAG_T2, "MEGMAG"},
    {FIFFV_COIL_VV_MAG_T3, "MEGMAG"},
    {FIFFV_COIL_NM_122, "MEGMAG"},
    {FIFFV_COIL_MAGNES_MAG, "MEGMAG"},
    {FIFFV_COIL_BABY_MAG, "MEGMAG"},
    {FIFFV_COIL_QUSPIN_ZFOPM_MAG, "MEGMAG"},
    {FIFFV_COIL_KIT_REF_GRAD, "MEGREFMAG"},
    {FIFFV_COIL_CTF_REF_MAG, "MEGREFMAG"},
    {FIFFV_COIL_BABY_REF_MAG, "MEGREFMAG"},
}};

//=========================================================================================================
std::string fiffUnitToBidsString(int unit, int unitMul)
{
    for (const BidsUnit& e : bidsUnits) {
        if (e.unit == unit && e.mul == unitMul && e.unit != FIFF_UNIT_NONE)
            return std::string(e.bids);
    }
    // A multiplier BIDS has no name for: the SI unit
    for (const BidsUnit& e : bidsUnits) {
        if (e.unit == unit && e.mul == FIFF_UNITM_NONE && e.unit != FIFF_UNIT_NONE)
            return std::string(e.bids);
    }
    return "n/a";
}

//=========================================================================================================
std::string_view channelTypeDescription(int kind)
{
    switch (kind) {
        case FIFFV_EEG_CH:
            return "ElectroEncephaloGram";
        case FIFFV_ECOG_CH:
            return "Electrocorticography";
        case FIFFV_SEEG_CH:
            return "StereoElectroEncephaloGram";
        case FIFFV_DBS_CH:
            return "DeepBrainStimulation";
        case FIFFV_MEG_CH:
            return "MagnetoEncephaloGram";
        case FIFFV_STIM_CH:
            return "Trigger";
        case FIFFV_EOG_CH:
            return "ElectroOculoGram";
        case FIFFV_ECG_CH:
            return "ElectroCardioGram";
        case FIFFV_EMG_CH:
            return "ElectroMyoGram";
        case FIFFV_MISC_CH:
            return "Miscellaneous";
        case FIFFV_RESP_CH:
            return "Respiration";
        default:
            return "n/a";
    }
}

//=========================================================================================================
/** @return The BIDS type of a channel: MEG and MEG reference channels by their coil, as mne-bids writes them. */
std::string_view bidsChannelType(const ChannelInfo& ch)
{
    if (ch.kind == FIFFV_MEG_CH || ch.kind == FIFFV_REF_MEG_CH) {
        if (const std::optional<std::string_view> type = bids_lookup(FIFF_COIL_TO_BIDS_MEG_TYPE, ch.chpos.coil_type)) {
            return *type;
        }
        // A coil mne-bids does not know: a gradiometer measures T/m
        const bool gradiometer = ch.unit == FIFF_UNIT_T_M;
        if (ch.kind == FIFFV_REF_MEG_CH) {
            return gradiometer ? "MEGREFGRADPLANAR" : "MEGREFMAG";
        }
        return gradiometer ? "MEGGRADPLANAR" : "MEGMAG";
    }
    if (ch.kind == FIFFV_FNIRS_CH) {
        switch (ch.chpos.coil_type) {
            case FIFFV_COIL_FNIRS_HBO:
                return "NIRSCWHBO";
            case FIFFV_COIL_FNIRS_HBR:
                return "NIRSCWHBR";
            case FIFFV_COIL_FNIRS_OD:
                return "NIRSCWOPTICALDENSITY";
            default:
                return "NIRSCWAMPLITUDE";
        }
    }
    return bids_lookup(FIFF_KIND_TO_BIDS_TYPE, ch.kind).value_or("MISC");
}

//=========================================================================================================
/** @return The description of a BIDS channel type of NIRS, as mne-bids writes it; empty for another type. */
std::string_view nirs_type_description(std::string_view type)
{
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 4> descriptions{
        {{"NIRSCWAMPLITUDE", "Near Infrared Spectroscopy (continuous wave)"},
         {"NIRSCWOPTICALDENSITY", "Near Infrared Spectroscopy (continuous wave optical density)"},
         {"NIRSCWHBO", "Near Infrared Spectroscopy (continuous wave oxyhemoglobin)"},
         {"NIRSCWHBR", "Near Infrared Spectroscopy (continuous wave deoxyhemoglobin)"}}};
    return bids_lookup(descriptions, type).value_or(std::string_view());
}

//=========================================================================================================
/** @return The source and detector of an fNIRS channel named "S<source>_D<detector> ...", or none. */
std::optional<std::pair<int, int>> nirs_optodes(const std::string& name)
{
    int source = 0;
    int detector = 0;
    char rest = 0;
    if (std::sscanf(name.c_str(), "S%d_D%d%c", &source, &detector, &rest) < 2) {
        return std::nullopt;
    }
    return std::pair{source, detector};
}

//=========================================================================================================
/** @return The description of a BIDS channel type of MEG, as mne-bids writes it; empty for another type. */
std::string_view megTypeDescription(std::string_view type)
{
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 7> descriptions{{{"MEGGRADAXIAL", "Axial Gradiometer"},
                                                                                                {"MEGREFGRADAXIAL", "Axial Gradiometer Reference"},
                                                                                                {"MEGGRADPLANAR", "Planar Gradiometer"},
                                                                                                {"MEGREFGRADPLANAR", "Planar Gradiometer Reference"},
                                                                                                {"MEGMAG", "Magnetometer"},
                                                                                                {"MEGREFMAG", "Magnetometer Reference"},
                                                                                                {"MEGOTHER", "MEG Other"}}};
    return bids_lookup(descriptions, type).value_or(std::string_view());
}

//=========================================================================================================
std::vector<BIDSChannel> buildChannelRecords(const Info& info)
{
    std::vector<BIDSChannel> records;
    records.reserve(info.chs.size());

    for (const ChannelInfo& ch : info.chs) {
        BIDSChannel rec;
        rec.name = ch.ch_name;
        rec.type = bidsChannelType(ch);
        rec.units = fiffUnitToBidsString(ch.unit, ch.unit_mul);
        rec.samplingFreq = std::format("{:.10g}", static_cast<double>(info.sfreq));
        rec.lowCutoff = info.highpass > 0.0f ? std::format("{:.10g}", static_cast<double>(info.highpass)) : "n/a";
        rec.highCutoff = info.lowpass > 0.0f ? std::format("{:.10g}", static_cast<double>(info.lowpass)) : "n/a";
        rec.notch = "n/a";
        rec.status = info.isBad(ch.ch_name) ? "bad" : "good";
        const std::string_view meg = megTypeDescription(rec.type);
        const std::string_view nirs = nirs_type_description(rec.type);
        rec.description = !meg.empty() ? meg : (!nirs.empty() ? nirs : channelTypeDescription(ch.kind));
        if (const auto optodes = ch.kind == FIFFV_FNIRS_CH ? nirs_optodes(ch.ch_name) : std::nullopt) {
            // NIRS: the optodes of the channel, and the wavelength of amplitudes and optical densities
            rec.source = std::format("S{}", optodes->first);
            rec.detector = std::format("D{}", optodes->second);
            const bool hb = ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBO || ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBR;
            rec.wavelengthNominal = !hb && ch.chpos.ez[0] > 0.0f ? std::format("{:.10g}", static_cast<double>(ch.chpos.ez[0])) : std::string("n/a");
        }

        records.push_back(std::move(rec));
    }
    return records;
}

//=========================================================================================================
std::vector<BIDSElectrode> buildElectrodeRecords(const Info& info)
{
    std::vector<BIDSElectrode> records;

    std::map<int, const DigPoint*> digByIdent;
    for (const auto& dp : info.dig) {
        if (dp.kind == FIFFV_POINT_EEG || dp.kind == FIFFV_POINT_EXTRA)
            digByIdent[dp.ident] = &dp;
    }

    const auto coordinate = [](float value) {
        return std::format("{:.8g}", static_cast<double>(value));
    };
    int digIdx = 0;

    for (const ChannelInfo& ch : info.chs) {
        if (ch.kind != FIFFV_EEG_CH && ch.kind != FIFFV_ECOG_CH &&
            ch.kind != FIFFV_SEEG_CH && ch.kind != FIFFV_DBS_CH)
            continue;

        BIDSElectrode rec;
        rec.name = ch.ch_name;

        ++digIdx;
        bool hasPosition = false;

        if (const auto it = digByIdent.find(digIdx); it != digByIdent.end()) {
            const DigPoint* dp = it->second;
            if (std::isfinite(dp->r[0]) && std::isfinite(dp->r[1]) && std::isfinite(dp->r[2])) {
                rec.x = coordinate(dp->r[0]);
                rec.y = coordinate(dp->r[1]);
                rec.z = coordinate(dp->r[2]);
                hasPosition = true;
            }
        }

        if (!hasPosition) {
            const Eigen::Vector3f& r0 = ch.chpos.r0;
            if (r0.squaredNorm() > 0.0f && std::isfinite(r0[0])) {
                rec.x = coordinate(r0[0]);
                rec.y = coordinate(r0[1]);
                rec.z = coordinate(r0[2]);
            } else {
                rec.x = "n/a";
                rec.y = "n/a";
                rec.z = "n/a";
            }
        }

        rec.size = "n/a";
        rec.type = "n/a";
        rec.material = "n/a";
        rec.impedance = "n/a";

        records.push_back(std::move(rec));
    }
    return records;
}

//=========================================================================================================
mne::JSONObject buildSidecarJson(const BIDSRawData& data,
                                 const BIDSPath& bidsPath)
{
    mne::JSONObject json;
    const Info& info = data.raw.info;
    const std::string& datatype = bidsPath.datatype();

    // Required for every electrophysiology datatype
    json.insert("TaskName", bidsPath.task());
    json.insert("SamplingFrequency", static_cast<double>(info.sfreq));
    if (info.linefreq > 0.0f)
        json.insert("PowerLineFrequency", static_cast<double>(info.linefreq));
    else
        json.insert("PowerLineFrequency", "n/a");
    json.insert("SoftwareFilters", "n/a");

    // Required per datatype
    const std::string reference = data.ieegReference.empty() ? std::string("n/a") : data.ieegReference;
    if (datatype == "meg") {
        json.insert("DewarPosition", "n/a");
        json.insert("DigitizedLandmarks", false);
        json.insert("DigitizedHeadPoints", !info.dig.empty());
    } else if (datatype == "eeg") {
        json.insert("EEGReference", reference);
    } else if (datatype == "nirs") {
        // The channels and the distinct sources and detectors, as mne-bids counts them
        std::set<int> sources;
        std::set<int> detectors;
        int channels = 0;
        for (const ChannelInfo& ch : info.chs) {
            if (const auto optodes = ch.kind == FIFFV_FNIRS_CH ? nirs_optodes(ch.ch_name) : std::nullopt) {
                ++channels;
                sources.insert(optodes->first);
                detectors.insert(optodes->second);
            }
        }
        json.insert("NIRSChannelCount", channels);
        json.insert("NIRSSourceOptodeCount", static_cast<int>(sources.size()));
        json.insert("NIRSDetectorOptodeCount", static_cast<int>(detectors.size()));
    } else {
        json.insert("iEEGReference", reference);
    }

    // Channel counts — computed from Info
    int meg = 0, megRef = 0, ecog = 0, seeg = 0, dbs = 0, eeg = 0, eog = 0, ecg = 0, emg = 0, misc = 0, trig = 0;
    for (const auto& ch : info.chs) {
        switch (ch.kind) {
            case FIFFV_MEG_CH:
                ++meg;
                break;
            case FIFFV_REF_MEG_CH:
                ++megRef;
                break;
            case FIFFV_ECOG_CH:
                ++ecog;
                break;
            case FIFFV_SEEG_CH:
                ++seeg;
                break;
            case FIFFV_DBS_CH:
                ++dbs;
                break;
            case FIFFV_EEG_CH:
                ++eeg;
                break;
            case FIFFV_EOG_CH:
                ++eog;
                break;
            case FIFFV_ECG_CH:
                ++ecg;
                break;
            case FIFFV_EMG_CH:
                ++emg;
                break;
            case FIFFV_MISC_CH:
                ++misc;
                break;
            case FIFFV_STIM_CH:
                ++trig;
                break;
            default:
                break;
        }
    }
    if (datatype == "meg") {
        json.insert("MEGChannelCount", meg);
        json.insert("MEGREFChannelCount", megRef);
    }
    if (datatype == "ieeg") {
        json.insert("ECOGChannelCount", ecog);
        json.insert("SEEGChannelCount", seeg);
        if (dbs > 0)
            json.insert("DBSChannelCount", dbs);
    }
    if (eeg > 0 || datatype == "eeg")
        json.insert("EEGChannelCount", eeg);
    if (eog > 0)
        json.insert("EOGChannelCount", eog);
    if (ecg > 0)
        json.insert("ECGChannelCount", ecg);
    if (emg > 0)
        json.insert("EMGChannelCount", emg);
    if (misc > 0)
        json.insert("MiscChannelCount", misc);
    if (trig > 0)
        json.insert("TriggerChannelCount", trig);

    // Recording metadata
    json.insert("RecordingType", data.recordingType.empty() ? std::string("continuous") : data.recordingType);

    // mne-bids writes raw.times[-1]
    if (info.sfreq > 0.0f && data.raw.last_samp >= data.raw.first_samp) {
        const double dur = static_cast<double>(data.raw.last_samp - data.raw.first_samp) / static_cast<double>(info.sfreq);
        json.insert("RecordingDuration", dur);
    }

    // Optional strings from BIDSRawData
    if (!data.taskDescription.empty())
        json.insert("TaskDescription", data.taskDescription);
    if (!data.manufacturer.empty())
        json.insert("Manufacturer", data.manufacturer);
    if (!data.manufacturerModelName.empty())
        json.insert("ManufacturerModelName", data.manufacturerModelName);
    if (!data.softwareVersions.empty())
        json.insert("SoftwareVersions", data.softwareVersions);

    return json;
}

//=========================================================================================================
bool fileExists(const std::filesystem::path& path)
{
    std::error_code error;
    return std::filesystem::exists(path, error);
}

//=========================================================================================================
bool copyFile(const std::filesystem::path& src, const std::filesystem::path& dst, bool overwrite)
{
    if (!fileExists(src)) {
        mne::Log::warning("[BIDSRawData::write] Source file does not exist: {}", mne::utf8_from_path(src));
        return false;
    }
    if (fileExists(dst) && !overwrite) {
        mne::Log::warning("[BIDSRawData::write] Target file already exists: {}", mne::utf8_from_path(dst));
        return false;
    }
    std::error_code error;
    return std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, error);
}

//=========================================================================================================
/** Replaces every occurrence of @p from in @p text by @p to. */
void replaceAll(std::string& text, std::string_view from, std::string_view to)
{
    if (from.empty())
        return;
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
        text.replace(at, from.size(), to);
}

//=========================================================================================================
/** The value after "key=" if @p line (trimmed) starts with it, compared case-insensitively. */
std::optional<std::string_view> headerValue(std::string_view line, std::string_view key)
{
    line = mne::trimmed(line);
    if (line.size() < key.size() || !mne::iequals(line.substr(0, key.size()), key))
        return std::nullopt;
    return mne::trimmed(line.substr(key.size()));
}

//=========================================================================================================
bool copyBrainVisionFiles(const std::filesystem::path& srcVhdr, const BIDSPath& bidsPath, bool overwrite)
{
    const mne::Expected<std::string> vhdrContent = mne::read_text_file(srcVhdr);
    if (!vhdrContent) {
        mne::Log::warning("[BIDSRawData::write] Cannot open .vhdr file: {}", mne::utf8_from_path(srcVhdr));
        return false;
    }

    std::string dataFileName;
    std::string markerFileName;
    for (const std::string& line : mne::split(*vhdrContent, '\n')) {
        if (const auto data = headerValue(line, "DataFile="))
            dataFileName = *data;
        else if (const auto marker = headerValue(line, "MarkerFile="))
            markerFileName = *marker;
    }

    const std::filesystem::path srcDir = std::filesystem::absolute(srcVhdr).parent_path();
    const std::filesystem::path dstDir = bidsPath.directory();
    std::string dstBase = bidsPath.basename();
    dstBase = dstBase.substr(0, dstBase.rfind('.'));

    const std::filesystem::path dstVhdr = bidsPath.file_path();
    const std::string newDataFile = dstBase + ".eeg";
    const std::string newMarkerFile = dstBase + ".vmrk";

    std::string vhdr = *vhdrContent;
    if (!dataFileName.empty())
        replaceAll(vhdr, "DataFile=" + dataFileName, "DataFile=" + newDataFile);
    if (!markerFileName.empty())
        replaceAll(vhdr, "MarkerFile=" + markerFileName, "MarkerFile=" + newMarkerFile);

    if (fileExists(dstVhdr) && !overwrite) {
        mne::Log::warning("[BIDSRawData::write] Target file already exists: {}", mne::utf8_from_path(dstVhdr));
        return false;
    }
    if (!mne::write_text_file(dstVhdr, vhdr)) {
        mne::Log::warning("[BIDSRawData::write] Cannot write .vhdr file: {}", mne::utf8_from_path(dstVhdr));
        return false;
    }

    if (!dataFileName.empty()) {
        const std::filesystem::path srcData = srcDir / mne::path_from_utf8(dataFileName);
        if (!copyFile(srcData, dstDir / mne::path_from_utf8(newDataFile), overwrite)) {
            mne::Log::warning("[BIDSRawData::write] Failed to copy data file: {}", mne::utf8_from_path(srcData));
            return false;
        }
    }

    if (!markerFileName.empty()) {
        const std::filesystem::path srcMarker = srcDir / mne::path_from_utf8(markerFileName);
        const std::filesystem::path dstMarker = dstDir / mne::path_from_utf8(newMarkerFile);

        if (mne::Expected<std::string> marker = mne::read_text_file(srcMarker)) {
            replaceAll(*marker, "DataFile=" + dataFileName, "DataFile=" + newDataFile);

            if (fileExists(dstMarker) && !overwrite) {
                mne::Log::warning("[BIDSRawData::write] Target marker file already exists: {}", mne::utf8_from_path(dstMarker));
                return false;
            }
            if (!mne::write_text_file(dstMarker, *marker))
                mne::Log::warning("[BIDSRawData::write] Cannot write marker file: {}", mne::utf8_from_path(dstMarker));
        }
    }

    return true;
}

//=========================================================================================================
/** Adds the subject to participants.tsv at the root, as mne-bids does: a row of "n/a" values beside its id. */
bool writeParticipant(const BIDSPath& bidsPath)
{
    const std::filesystem::path path = bidsPath.root() / "participants.tsv";
    const std::string id = "sub-" + bidsPath.subject();
    std::vector<std::string> headers;
    std::vector<BIDSTSVRow> rows;
    if (fileExists(path)) {
        rows = BIDSTSVFile::read_tsv(path, headers);
    }
    if (headers.empty()) {
        headers = {"participant_id", "age", "sex", "hand", "weight", "height"};
    }
    if (std::ranges::any_of(rows, [&id](const BIDSTSVRow& row) { return BIDSTSVFile::value(row, "participant_id") == id; })) {
        return true;
    }
    rows.push_back(BIDSTSVRow{{"participant_id", id}});
    return BIDSTSVFile::write_tsv(path, headers, rows);
}

//=========================================================================================================
/** @return The acquisition time of a measurement date as mne-bids writes it in scans.tsv, or "n/a". */
std::string acquisitionTime(const Info& info)
{
    if (info.meas_date[0] == 0) {
        return "n/a";
    }
    const std::chrono::sys_seconds seconds{std::chrono::seconds(info.meas_date[0])};
    return std::format("{:%Y-%m-%dT%H:%M:%S}.{:06}Z", seconds, std::max(info.meas_date[1], 0));
}

//=========================================================================================================
/** Lists the data file in the scans.tsv of its subject and session with its acquisition time, as mne-bids does. */
bool writeScan(const BIDSPath& bidsPath, const Info& info)
{
    std::filesystem::path folder = bidsPath.root() / ("sub-" + bidsPath.subject());
    std::string name = "sub-" + bidsPath.subject();
    if (!bidsPath.session().empty()) {
        folder /= "ses-" + bidsPath.session();
        name += "_ses-" + bidsPath.session();
    }
    const std::filesystem::path path = folder / (name + "_scans.tsv");
    const std::string file = bidsPath.datatype() + "/" + bidsPath.basename();
    std::vector<std::string> headers;
    std::vector<BIDSTSVRow> rows;
    if (fileExists(path)) {
        rows = BIDSTSVFile::read_tsv(path, headers);
    }
    if (headers.empty()) {
        headers = {"filename", "acq_time"};
    }
    // The file was just written: its row says when it was acquired
    std::erase_if(rows, [&file](const BIDSTSVRow& row) { return BIDSTSVFile::value(row, "filename") == file; });
    rows.push_back(BIDSTSVRow{{"filename", file}, {"acq_time", acquisitionTime(info)}});
    std::ranges::sort(rows, {}, [](const BIDSTSVRow& row) { return std::string(BIDSTSVFile::value(row, "filename")); });
    return BIDSTSVFile::write_tsv(path, headers, rows);
}

//=========================================================================================================
bool copyRawDataFile(const std::filesystem::path& sourcePath, const BIDSPath& bidsPath, bool overwrite)
{
    if (sourcePath.empty())
        return true;

    const std::string ext = mne::to_lower(bidsPath.extension());
    if (ext == ".vhdr" || ext == ".ahdr")
        return copyBrainVisionFiles(sourcePath, bidsPath, overwrite);

    return copyFile(sourcePath, bidsPath.file_path(), overwrite);
}

} // anonymous namespace

//=============================================================================================================
// MEMBER METHODS
//=============================================================================================================

BIDSRawData::BIDSRawData(BIDSRawData&& other) noexcept
: raw(std::move(other.raw))
, events(std::move(other.events))
, eventIdMap(std::move(other.eventIdMap))
, electrodes(std::move(other.electrodes))
, coordinateSystem(std::move(other.coordinateSystem))
, reader(std::move(other.reader))
, ieegReference(std::move(other.ieegReference))
, taskDescription(std::move(other.taskDescription))
, manufacturer(std::move(other.manufacturer))
, manufacturerModelName(std::move(other.manufacturerModelName))
, softwareVersions(std::move(other.softwareVersions))
, recordingType(std::move(other.recordingType))
, m_bIsValid(other.m_bIsValid)
{
    other.m_bIsValid = false;
}

//=============================================================================================================

BIDSRawData& BIDSRawData::operator=(BIDSRawData&& other) noexcept
{
    if (this != &other) {
        raw = std::move(other.raw);
        events = std::move(other.events);
        eventIdMap = std::move(other.eventIdMap);
        electrodes = std::move(other.electrodes);
        coordinateSystem = std::move(other.coordinateSystem);
        reader = std::move(other.reader);
        ieegReference = std::move(other.ieegReference);
        taskDescription = std::move(other.taskDescription);
        manufacturer = std::move(other.manufacturer);
        manufacturerModelName = std::move(other.manufacturerModelName);
        softwareVersions = std::move(other.softwareVersions);
        recordingType = std::move(other.recordingType);
        m_bIsValid = other.m_bIsValid;
        other.m_bIsValid = false;
    }
    return *this;
}

//=============================================================================================================

void BIDSRawData::clear()
{
    raw = Raw();
    events.clear();
    eventIdMap.clear();
    electrodes.clear();
    reader.reset();

    ieegReference.clear();
    taskDescription.clear();
    manufacturer.clear();
    manufacturerModelName.clear();
    softwareVersions.clear();
    recordingType.clear();

    coordinateSystem = BIDSCoordinateSystem();

    m_bIsValid = false;
}

//=============================================================================================================

std::unique_ptr<RawReader> BIDSRawData::create_reader(std::string_view sExtension)
{
    if (auto reader = std::make_unique<BrainVisionReader>(); reader->supports_extension(sExtension)) {
        return reader;
    }
    if (auto reader = std::make_unique<EDFReader>(); reader->supports_extension(sExtension)) {
        return reader;
    }
    return nullptr;
}

//=============================================================================================================
// BIDSRawData::read()
//=============================================================================================================

BIDSRawData BIDSRawData::read(const BIDSPath& bidsPath)
{
    BIDSRawData result;

    //=========================================================================================================
    // Step 1 — Validate BIDSPath
    //=========================================================================================================
    if (bidsPath.root().empty()) {
        mne::Log::warning("[BIDSRawData::read] BIDSPath root is not set");
        return result;
    }
    if (bidsPath.subject().empty()) {
        mne::Log::warning("[BIDSRawData::read] BIDSPath subject is not set");
        return result;
    }
    if (bidsPath.extension().empty()) {
        mne::Log::warning("[BIDSRawData::read] BIDSPath extension is not set");
        return result;
    }

    //=========================================================================================================
    // Step 2 — Resolve raw file path
    //=========================================================================================================
    std::filesystem::path rawFilePath = bidsPath.file_path();

    if (!fileExists(rawFilePath) && mne::to_lower(bidsPath.extension()) == ".edf") {
        BIDSPath altPath(bidsPath);
        altPath.set_extension(".EDF");
        if (fileExists(altPath.file_path()))
            rawFilePath = altPath.file_path();
    }

    if (!fileExists(rawFilePath)) {
        mne::Log::warning("[BIDSRawData::read] Raw data file not found: {}", mne::utf8_from_path(rawFilePath));
        return result;
    }

    //=========================================================================================================
    // Step 3 — Create and open the format reader
    //=========================================================================================================
    result.reader = create_reader(bidsPath.extension());
    if (!result.reader) {
        mne::Log::warning("[BIDSRawData::read] Unsupported file extension: {}", bidsPath.extension());
        return result;
    }

    if (!result.reader->open(rawFilePath)) {
        mne::Log::warning("[BIDSRawData::read] Failed to open raw file: {}", mne::utf8_from_path(rawFilePath));
        return result;
    }

    //=========================================================================================================
    // Step 4 — Build Raw from the reader
    //=========================================================================================================
    result.raw = result.reader->to_raw();

    //=========================================================================================================
    // Step 5 — Read and apply *_channels.tsv
    //=========================================================================================================
    if (const std::filesystem::path channelsPath = bidsPath.channels_tsv_path().file_path(); fileExists(channelsPath))
        applyChannelsTsv(result.raw.info, BIDSChannel::read_tsv(channelsPath));

    //=========================================================================================================
    // Step 6 — Read *_coordsystem.json (before electrodes, for scale/frame info)
    //=========================================================================================================
    if (const std::filesystem::path coordsysPath = bidsPath.coordsystem_json_path().file_path(); fileExists(coordsysPath))
        result.coordinateSystem = BIDSCoordinateSystem::read_json(coordsysPath);

    //=========================================================================================================
    // Step 7 — Read and apply *_electrodes.tsv
    //=========================================================================================================
    if (const std::filesystem::path electrodesPath = bidsPath.electrodes_tsv_path().file_path(); fileExists(electrodesPath)) {
        result.electrodes = BIDSElectrode::read_tsv(electrodesPath);
        applyElectrodePositions(result.raw.info, result.electrodes,
                                result.coordinateSystem.system, result.coordinateSystem.units);
    }

    //=========================================================================================================
    // Step 8 — Read *_events.tsv
    //=========================================================================================================
    if (const std::filesystem::path eventsPath = bidsPath.events_tsv_path().file_path(); fileExists(eventsPath)) {
        result.events = BIDSEvent::read_tsv(eventsPath);

        // Compute sample from onset*sfreq if sample column was absent
        const float sfreq = result.raw.info.sfreq;
        for (BIDSEvent& ev : result.events) {
            if (ev.sample == 0 && ev.onset > 0.0f && sfreq > 0)
                ev.sample = static_cast<int>(ev.onset * sfreq);
        }

        // Build eventIdMap from trial_type → value
        for (const BIDSEvent& ev : result.events) {
            if (!ev.trialType.empty() && ev.trialType != "n/a")
                result.eventIdMap.insert_or_assign(ev.trialType, ev.value);
        }
    }

    //=========================================================================================================
    // Step 9 — Read sidecar *_{datatype}.json
    //=========================================================================================================
    if (const std::filesystem::path sidecarPath = bidsPath.sidecar_json_path().file_path(); fileExists(sidecarPath))
        readSidecarJson(sidecarPath, result.raw.info, result);

    //=========================================================================================================
    // Done
    //=========================================================================================================
    result.m_bIsValid = true;
    return result;
}

//=============================================================================================================
// BIDSRawData::write()
//=============================================================================================================

BIDSPath BIDSRawData::write(const BIDSPath& bidsPath,
                            const std::filesystem::path& sourcePath,
                            const WriteOptions& options) const
{
    BIDSPath result;

    //=========================================================================================================
    // Step 1 — Validate
    //=========================================================================================================
    if (bidsPath.root().empty()) {
        mne::Log::warning("[BIDSRawData::write] BIDSPath root is not set");
        return result;
    }
    if (bidsPath.subject().empty()) {
        mne::Log::warning("[BIDSRawData::write] BIDSPath subject is not set");
        return result;
    }
    if (bidsPath.task().empty()) {
        mne::Log::warning("[BIDSRawData::write] BIDSPath task is not set");
        return result;
    }
    if (bidsPath.datatype().empty()) {
        mne::Log::warning("[BIDSRawData::write] BIDSPath datatype is not set");
        return result;
    }
    if (raw.info.empty()) {
        mne::Log::warning("[BIDSRawData::write] Raw info is empty");
        return result;
    }

    //=========================================================================================================
    // Step 2 — Create directory structure
    //=========================================================================================================
    if (!bidsPath.mkdirs()) {
        mne::Log::warning("[BIDSRawData::write] Failed to create directory: {}", mne::utf8_from_path(bidsPath.directory()));
        return result;
    }

    //=========================================================================================================
    // Step 3 — Copy raw data file
    //=========================================================================================================
    if (options.copyData && !sourcePath.empty()) {
        if (!copyRawDataFile(sourcePath, bidsPath, options.overwrite)) {
            mne::Log::warning("[BIDSRawData::write] Failed to copy raw data file");
            return result;
        }
    }

    //=========================================================================================================
    // Step 4 — Write *_channels.tsv
    //=========================================================================================================
    {
        const std::filesystem::path channelsPath = bidsPath.channels_tsv_path().file_path();
        if (!options.overwrite && fileExists(channelsPath)) {
            mne::Log::warning("[BIDSRawData::write] channels.tsv already exists: {}", mne::utf8_from_path(channelsPath));
            return result;
        }

        if (!BIDSChannel::write_tsv(channelsPath, buildChannelRecords(raw.info))) {
            mne::Log::warning("[BIDSRawData::write] Failed to write channels.tsv");
            return result;
        }
    }

    //=========================================================================================================
    // Step 5 — Write *_electrodes.tsv + *_coordsystem.json
    //=========================================================================================================
    {
        std::vector<BIDSElectrode> electrodeRecords = buildElectrodeRecords(raw.info);
        // Electrodes without any position say nothing a channels.tsv does not.
        if (std::ranges::none_of(electrodeRecords, [](const BIDSElectrode& e) { return e.x != "n/a"; }))
            electrodeRecords.clear();

        if (!electrodeRecords.empty()) {
            const std::filesystem::path electrodesPath = bidsPath.electrodes_tsv_path().file_path();
            if (options.overwrite || !fileExists(electrodesPath)) {
                if (!BIDSElectrode::write_tsv(electrodesPath, electrodeRecords))
                    mne::Log::warning("[BIDSRawData::write] Failed to write electrodes.tsv");
            }
        }

        // NIRS: the optodes with their positions, as mne-bids writes optodes.tsv, and their coordinate system.
        if (bidsPath.datatype() == "nirs") {
            std::map<std::string, std::array<float, 3>> sources;
            std::map<std::string, std::array<float, 3>> detectors;
            for (const ChannelInfo& ch : raw.info.chs) {
                if (const auto optodes = ch.kind == FIFFV_FNIRS_CH ? nirs_optodes(ch.ch_name) : std::nullopt) {
                    sources.try_emplace(std::format("S{}", optodes->first), std::array<float, 3>{ch.chpos.ex[0], ch.chpos.ex[1], ch.chpos.ex[2]});
                    detectors.try_emplace(std::format("D{}", optodes->second), std::array<float, 3>{ch.chpos.ey[0], ch.chpos.ey[1], ch.chpos.ey[2]});
                }
            }
            const auto placed = [](const auto& optodes) {
                return !optodes.empty() && std::ranges::all_of(optodes, [](const auto& o) { return std::ranges::all_of(o.second, [](float v) { return std::isfinite(v); }); });
            };
            if (placed(sources) && placed(detectors)) {
                BIDSPath optodesPath = bidsPath.electrodes_tsv_path();
                optodesPath.set_suffix("optodes");
                std::vector<BIDSTSVRow> rows;
                for (const auto& [kind, optodes] : {std::pair<std::string, const std::map<std::string, std::array<float, 3>>*>{"source", &sources}, {"detector", &detectors}}) {
                    for (const auto& [name, r] : *optodes) {
                        rows.push_back(BIDSTSVRow{{"name", name}, {"type", kind}, {"x", std::format("{:.8g}", r[0])}, {"y", std::format("{:.8g}", r[1])}, {"z", std::format("{:.8g}", r[2])}});
                    }
                }
                const std::vector<std::string> headers{"name", "type", "x", "y", "z"};
                if ((options.overwrite || !fileExists(optodesPath.file_path())) && !BIDSTSVFile::write_tsv(optodesPath.file_path(), headers, rows)) {
                    mne::Log::warning("[BIDSRawData::write] Failed to write optodes.tsv");
                }
                BIDSCoordinateSystem cs = coordinateSystem;
                if (cs.system.empty()) {
                    cs.system = "Other";
                    cs.units = "m";
                    cs.description = "Head coordinates of the optodes, as the device reports them";
                }
                const std::filesystem::path coordsysPath = bidsPath.coordsystem_json_path().file_path();
                if ((options.overwrite || !fileExists(coordsysPath)) && !BIDSCoordinateSystem::write_json(coordsysPath, cs, "NIRS")) {
                    mne::Log::warning("[BIDSRawData::write] Failed to write coordsystem.json");
                }
            }
        }

        // MEG always states its coordinate system (sensor positions live in the data file).
        const std::string& datatype = bidsPath.datatype();
        const bool isMeg = datatype == "meg";
        const std::filesystem::path coordsysPath = bidsPath.coordsystem_json_path().file_path();
        if ((isMeg || !electrodeRecords.empty()) && (options.overwrite || !fileExists(coordsysPath))) {
            // Build coordinate system, deriving defaults from Info if needed
            BIDSCoordinateSystem cs = coordinateSystem;
            if (cs.system.empty()) {
                if (isMeg) {
                    // Head digitizers describe the subject, not the MEG sensor frame. FIFF can also hold other systems.
                    const bool neuromag = iequals(bidsPath.extension(), ".fif") && std::ranges::any_of(raw.info.chs, [](const ChannelInfo& ch) {
                                              return ch.kind == FIFFV_MEG_CH && (FIFFM_IS_VV_COIL(ch.chpos.coil_type) || ch.chpos.coil_type == FIFFV_COIL_NM_122);
                                          });
                    cs.system = neuromag ? "ElektaNeuromag" : "Other";
                    cs.units = "m";
                } else if (raw.info.dig.empty()) {
                    cs.system = "Other";
                    cs.units = "n/a";
                } else {
                    cs.system = bids_lookup(FIFF_FRAME_TO_BIDS_COORD, raw.info.dig.front().coord_frame).value_or("Other");
                    cs.units = "m";
                }
            }
            if (!isMeg && cs.description.empty() && !raw.info.dig.empty())
                cs.description = "Coordinate system derived from recording data";
            // REQUIRED by BIDS for "Other".
            if (cs.description.empty() && cs.system == "Other")
                cs.description = isMeg ? "Device coordinates of the acquisition system"
                                       : "Coordinate system of the electrode positions";

            const std::string_view modality = isMeg ? "MEG" : datatype == "eeg" ? "EEG"
                                                                                : "iEEG";
            if (!BIDSCoordinateSystem::write_json(coordsysPath, cs, modality))
                mne::Log::warning("[BIDSRawData::write] Failed to write coordsystem.json");
        }
    }

    //=========================================================================================================
    // Step 6 — Write *_events.tsv
    //=========================================================================================================
    if (!events.empty()) {
        const std::filesystem::path eventsPath = bidsPath.events_tsv_path().file_path();
        if (!options.overwrite && fileExists(eventsPath)) {
            mne::Log::warning("[BIDSRawData::write] events.tsv already exists: {}", mne::utf8_from_path(eventsPath));
            return result;
        }

        std::vector<BIDSEvent> eventsToWrite = events;

        // Apply trial_type fallback from eventIdMap
        std::map<int, std::string> valueToType;
        for (const auto& [type, value] : eventIdMap)
            valueToType[value] = type;
        for (BIDSEvent& ev : eventsToWrite) {
            if (ev.trialType.empty() || ev.trialType == "n/a") {
                const auto it = valueToType.find(ev.value);
                ev.trialType = it != valueToType.end() ? it->second : "n/a";
            }
        }

        if (!BIDSEvent::write_tsv(eventsPath, eventsToWrite))
            mne::Log::warning("[BIDSRawData::write] Failed to write events.tsv");
    }

    //=========================================================================================================
    // Step 7 — Write *_{datatype}.json sidecar
    //=========================================================================================================
    {
        const std::filesystem::path sidecarPath = bidsPath.sidecar_json_path().file_path();
        if (!options.overwrite && fileExists(sidecarPath)) {
            mne::Log::warning("[BIDSRawData::write] Sidecar JSON already exists: {}", mne::utf8_from_path(sidecarPath));
            return result;
        }

        if (!mne::write_text_file(sidecarPath, mne::JSONDocument(buildSidecarJson(*this, bidsPath)).to_json())) {
            mne::Log::warning("[BIDSRawData::write] Failed to write sidecar JSON");
            return result;
        }
    }

    //=========================================================================================================
    // Step 8 — List the subject in participants.tsv and the file in its session's scans.tsv
    //=========================================================================================================
    if (!writeParticipant(bidsPath)) {
        mne::Log::warning("[BIDSRawData::write] Failed to write participants.tsv");
    }
    if (!writeScan(bidsPath, raw.info)) {
        mne::Log::warning("[BIDSRawData::write] Failed to write scans.tsv");
    }

    //=========================================================================================================
    // Step 9 — Write dataset_description.json (never overwrite)
    //=========================================================================================================
    {
        const std::filesystem::path descPath = bidsPath.root() / "dataset_description.json";

        if (!fileExists(descPath)) {
            BIDSDatasetDescription desc;
            desc.name = options.datasetName.empty() ? std::string("[Unspecified]") : options.datasetName;
            desc.bidsVersion = "1.9.0";
            desc.datasetType = "raw";

            if (!BIDSDatasetDescription::write(descPath, desc))
                mne::Log::warning("[BIDSRawData::write] Failed to write dataset_description.json");
        }
    }

    //=========================================================================================================
    // Done
    //=========================================================================================================
    result = bidsPath;
    return result;
}
