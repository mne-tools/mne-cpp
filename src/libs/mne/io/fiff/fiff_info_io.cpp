//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fiff_info_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Writing the measurement info to FIFF, reading its channels from FIFF files and bad channel lists.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_info_io.h"

#include "fiff_constants.h"
#include "fiff_dir_node.h"
#include "fiff_stream.h"
#include "fiff_tag.h"
#include <mne/base/byte_stream.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_name.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <memory>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::MatrixXd;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<Info> mne::read_info(const std::filesystem::path& path)
{
    const std::string name = mne::utf8_from_path(path);
    auto bytes = mne::FileByteStream::open(path, mne::FileByteStream::Mode::Read);
    if (!bytes) {
        return mne::fail(mne::ErrorCode::Io, "cannot open {}", name);
    }
    FIFFStream stream(std::move(bytes), name);
    if (!stream.open()) {
        return mne::fail(mne::ErrorCode::Format, "{} is not a FIFF file", name);
    }
    if (stream.dirtree()->dir_tree_find(FIFFB_MEAS).empty()) {
        return mne::fail(mne::ErrorCode::NotFound, "no measurement in {}", name);
    }
    Info info;
    std::shared_ptr<FIFFDirNode> meas;
    if (!stream.read_meas_info(stream.dirtree(), info, meas)) {
        return mne::fail(mne::ErrorCode::Format, "cannot read the measurement info of {}", name);
    }
    return info;
}

//=============================================================================================================

void mne::write_meas_info(FIFFStream& stream, const Info& info)
{
    //
    //   We will always write floats
    //
    fiff_int_t data_type = 4;
    std::vector<ChannelInfo> chsToWrite(info.chs.begin(), info.chs.begin() + info.nchan);

    fiff_int_t nchanToWrite = static_cast<int>(chsToWrite.size());

    //
    // write the essentials
    //
    stream.start_block(FIFFB_MEAS); //4
    stream.write_id(FIFF_BLOCK_ID); //5
    if (info.meas_id.version != -1) {
        stream.write_id(FIFF_PARENT_BLOCK_ID, info.meas_id); //6
    }
    //
    //    Measurement info
    //
    stream.start_block(FIFFB_MEAS_INFO); //7

    //
    //    Blocks from the original -> skip this
    //
    //        std::vector<fiff_int_t> blocks;
    //        blocks << FIFFB_SUBJECT << FIFFB_HPI_MEAS << FIFFB_HPI_RESULT << FIFFB_ISOTRAK << FIFFB_PROCESSING_HISTORY;
    bool have_hpi_result = false;
    bool have_isotrak = false;
    //
    //    megacq parameters
    //
    if (!info.acq_pars.empty() || !info.acq_stim.empty()) {
        stream.start_block(FIFFB_DACQ_PARS);
        if (!info.acq_pars.empty())
            stream.write_string(FIFF_DACQ_PARS, info.acq_pars);

        if (!info.acq_stim.empty())
            stream.write_string(FIFF_DACQ_STIM, info.acq_stim);

        stream.end_block(FIFFB_DACQ_PARS);
    }
    stream.write_device_info(info.device_info);
    //
    //    Coordinate transformations if the HPI result block was not there
    //
    if (!have_hpi_result) {
        if (!info.dev_head_t.empty())
            stream.write_coord_trans(info.dev_head_t);

        if (!info.ctf_head_t.empty())
            stream.write_coord_trans(info.ctf_head_t);
    }
    //
    //    Polhemus data
    //
    if (info.dig.size() > 0 && !have_isotrak) {
        stream.start_block(FIFFB_ISOTRAK);
        for (std::int32_t k = 0; k < std::ssize(info.dig); ++k)
            stream.write_dig_point(info.dig[k]);

        stream.end_block(FIFFB_ISOTRAK);
    }
    //
    //    Projectors
    //
    stream.write_proj(info.projs);
    //
    //    CTF compensation info
    //
    stream.write_ctf_comp(info.comps);
    //
    //    Bad channels
    //
    if (info.bads.size() > 0) {
        stream.start_block(FIFFB_MNE_BAD_CHANNELS);
        stream.write_name_list(FIFF_MNE_CH_NAME_LIST, info.bads);
        stream.end_block(FIFFB_MNE_BAD_CHANNELS);
    }
    //
    //    General
    //
    stream.write_float(FIFF_SFREQ, &info.sfreq);
    if (info.linefreq >= 0.0f)
        stream.write_float(FIFF_LINE_FREQ, &info.linefreq);
    stream.write_float(FIFF_HIGHPASS, &info.highpass);
    stream.write_float(FIFF_LOWPASS, &info.lowpass);
    stream.write_string(FIFF_EXPERIMENTER, info.experimenter);
    stream.write_string(FIFF_DESCRIPTION, info.description);
    stream.write_string(FIFF_UTC_OFFSET, info.utc_offset);
    stream.write_string(FIFF_PROJ_NAME, info.proj_name);
    stream.write_int(FIFF_PROJ_ID, &info.proj_id);
    stream.write_int(FIFF_GANTRY_ANGLE, &info.gantry_angle);
    if (info.custom_ref_applied != FIFFV_MNE_CUSTOM_REF_OFF) {
        stream.write_int(FIFF_MNE_CUSTOM_REF, &info.custom_ref_applied);
    }
    stream.write_int(FIFF_NCHAN, &nchanToWrite);
    stream.write_int(FIFF_DATA_PACK, &data_type);
    if (info.meas_date[0] != -1)
        stream.write_int(FIFF_MEAS_DATE, info.meas_date, 2);
    //
    //    Channel info
    //
    MatrixXd cals(1, nchanToWrite);

    for (std::int32_t k = 0; k < nchanToWrite; ++k) {
        //
        //    Scan numbers may have been messed up
        //
        chsToWrite[k].scanNo = k + 1;                        //+1 because
                                                             //        chs[k].range  = 1.0f;//Why? -> cause its already calibrated through reading
        cals(0, k) = static_cast<double>(chsToWrite[k].cal); //ToDo whats going on with cals?
        stream.write_ch_info(chsToWrite[k]);
    }
    //
    //
    stream.end_block(FIFFB_MEAS_INFO);
}

//=============================================================================================================

mne::Expected<void> mne::replace_bad_channels(const std::filesystem::path& path, const StringList& bads)
{
    const std::string name = utf8_from_path(path);
    const Expected<Info> info = read_info(path);
    if (!info) {
        return std::unexpected(info.error());
    }
    for (const std::string& bad : bads) {
        if (std::ranges::find(info->ch_names, bad) == info->ch_names.end()) {
            return fail(ErrorCode::InvalidArgument, "there is no channel called {} in {}", bad, name);
        }
    }
    std::error_code error;
    if (std::filesystem::file_size(path, error) >= static_cast<std::uintmax_t>(std::numeric_limits<fiff_int_t>::max()) - 65536U) {
        return fail(ErrorCode::InvalidArgument, "{} is too large to be changed in place (FIFF tags point to 32-bit positions)", name);
    }
    std::unique_ptr<FIFFStream> stream = FIFFStream::open_update(path);
    if (!stream) {
        return fail(ErrorCode::Io, "cannot open {} for update", name);
    }
    const std::vector<FIFFDirEntry> dir = stream->dir();

    // The first measurement info: its end, its bad-channel block and the name lists in it
    std::vector<fiff_int_t> blocks;
    std::ptrdiff_t infoEnd = -1;
    std::ptrdiff_t badBlock = -1;
    std::vector<std::ptrdiff_t> lists;
    for (std::ptrdiff_t k = 0; k < std::ssize(dir) && infoEnd < 0; ++k) {
        const FIFFDirEntry& entry = dir[static_cast<std::size_t>(k)];
        const bool inInfo = std::ranges::find(blocks, FIFFB_MEAS_INFO) != blocks.end();
        if (entry.kind == FIFF_BLOCK_START || entry.kind == FIFF_BLOCK_END) {
            const std::optional<FIFFTag> tag = stream->read_tag(entry.pos);
            const fiff_int_t block = tag && tag->to_int() ? *tag->to_int() : -1;
            if (entry.kind == FIFF_BLOCK_START) {
                blocks.push_back(block);
                if (block == FIFFB_MNE_BAD_CHANNELS && inInfo && badBlock < 0) {
                    badBlock = k;
                }
            } else {
                if (block == FIFFB_MEAS_INFO) {
                    infoEnd = k;
                }
                if (!blocks.empty()) {
                    blocks.pop_back();
                }
            }
        } else if (entry.kind == FIFF_MNE_CH_NAME_LIST && inInfo && !blocks.empty() && blocks.back() == FIFFB_MNE_BAD_CHANNELS) {
            lists.push_back(k);
        }
    }
    if (infoEnd < 1) {
        return fail(ErrorCode::Format, "{} has no measurement info", name);
    }

    // The old lists become free space of the same size
    for (const std::ptrdiff_t k : lists) {
        const fiff_long_t pos = dir[static_cast<std::size_t>(k)].pos;
        std::optional<FIFFTag> tag = stream->read_tag(pos);
        if (!tag) {
            return fail(ErrorCode::Io, "cannot read the bad channels of {}", name);
        }
        tag->kind = FIFF_FREE_BLOCK;
        stream->write_tag(*tag, pos);
    }

    // The new list goes to the end of the file, linked in after the block start or before the end of the info
    if (!bads.empty()) {
        const FIFFDirEntry& where = dir[static_cast<std::size_t>(badBlock >= 0 ? badBlock : infoEnd - 1)];
        std::optional<FIFFTag> after = stream->read_tag(where.pos);
        if (!after) {
            return fail(ErrorCode::Io, "cannot read {}", name);
        }
        const auto resume = static_cast<fiff_int_t>(after->next > 0 ? after->next : where.pos + 16 + where.size);
        mne::ByteStream& bytes = stream->byte_stream();
        bytes.seek(bytes.size());
        fiff_long_t first = -1;
        if (badBlock >= 0) {
            first = stream->write_name_list(FIFF_MNE_CH_NAME_LIST, bads);
            std::optional<FIFFTag> list = stream->read_tag(first);
            if (!list) {
                return fail(ErrorCode::Io, "cannot write {}", name);
            }
            list->next = resume;
            stream->write_tag(*list, first);
        } else {
            first = stream->start_block(FIFFB_MNE_BAD_CHANNELS);
            stream->write_name_list(FIFF_MNE_CH_NAME_LIST, bads);
            stream->end_block(FIFFB_MNE_BAD_CHANNELS, resume);
        }
        after->next = static_cast<fiff_int_t>(first);
        stream->write_tag(*after, where.pos);
    }
    stream->close();
    return {};
}

//=============================================================================================================

bool mne::read_meg_eeg_channels(const std::string& name,
                                bool do_meg,
                                bool do_eeg,
                                const StringList& bads,
                                std::vector<ChannelInfo>& chsp,
                                int& nmegp,
                                int& neegp)
{
    FIFFStream stream(name);

    if (!stream.open())
        return false;

    Info info;
    std::shared_ptr<FIFFDirNode> infoNode;
    if (!stream.read_meas_info(stream.dirtree(), info, infoNode)) {
        Log::critical("{} : could not read measurement info", name);
        stream.close();
        return false;
    }
    stream.close();

    std::vector<ChannelInfo> meg;
    std::vector<ChannelInfo> eeg;

    for (int k = 0; k < std::ssize(info.chs); k++) {
        if (mne::has_channel(bads, info.chs[k].ch_name))
            continue;
        if (do_meg && info.chs[k].kind == FIFFV_MEG_CH)
            meg.push_back(info.chs[k]);
        else if (do_eeg && info.chs[k].isValidEeg())
            eeg.push_back(info.chs[k]);
    }

    chsp.clear();
    chsp.reserve(meg.size() + eeg.size());
    chsp.insert(chsp.end(), meg.begin(), meg.end());
    chsp.insert(chsp.end(), eeg.begin(), eeg.end());

    nmegp = static_cast<int>(meg.size());
    neegp = static_cast<int>(eeg.size());
    return true;
}

//=============================================================================================================

bool mne::read_bad_channels_file(const std::string& name, StringList& listOut)
{
    if (name.empty()) {
        listOut.clear();
        return true;
    }
    std::ifstream file(mne::path_from_utf8(name));
    if (!file) {
        mne::Log::critical("Cannot open bad channel file: {}", name);
        return false;
    }
    StringList list;
    std::string line;
    while (std::getline(file, line)) {
        const std::string_view trimmed = mne::trimmed(line);
        if (trimmed.empty() || trimmed.front() == '#')
            continue;
        list.emplace_back(trimmed);
    }
    if (file.bad()) {
        mne::Log::critical("Error reading bad channel file: {}", name);
        return false;
    }
    listOut = std::move(list);
    return true;
}
