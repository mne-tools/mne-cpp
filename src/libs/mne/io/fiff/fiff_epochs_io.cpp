//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_epochs_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of read_epochs(), after MNE-Python 1.13 (mne/epochs.py: _read_one_epoch_file, EpochsFIF;
 *           mne/event.py: _read_events_fif).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_epochs_io.h"
#include "fiff_constants.h"
#include "fiff_dir_node.h"
#include "fiff_stream.h"
#include "fiff_tag.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr int kOldEpochsBlock = 122; // MNE-Python before 0.11
constexpr int kOldBaselineMin = 304;
constexpr int kOldBaselineMax = 305;

std::unexpected<Error> damaged(const std::filesystem::path& path, std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("{}: {}", utf8_from_path(path.filename()), what)));
}

/** The limits of a channel type of a JSON object ({"eeg": 1e-4, ...}; null for none). */
std::map<std::string, double> limits_of(const JSONValue& value)
{
    std::map<std::string, double> out;
    if (value.is_object()) {
        for (const auto& member : value.to_object()) {
            out.emplace(std::string(member.key()), member.value().to_double());
        }
    }
    return out;
}

/** The event names of FIFF_DESCRIPTION: "name:id;name:id", a name may hold ':' (the id follows the last one). */
std::vector<std::pair<std::string, int>> event_names(const std::string& text)
{
    std::vector<std::pair<std::string, int>> out;
    for (const std::string& item : split(text, ';')) {
        const std::size_t colon = item.rfind(':');
        if (colon == std::string::npos) {
            continue;
        }
        if (const std::optional<int> id = to_int(item.substr(colon + 1))) {
            out.emplace_back(item.substr(0, colon), *id);
        }
    }
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<EpochsFile> mne::read_epochs(const std::filesystem::path& path, bool proj)
{
    auto opened = FIFFStream::open(path);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    FIFFStream& stream = *opened;
    const std::shared_ptr<FIFFDirNode>& tree = stream.dirtree();
    EpochsFile out;
    std::shared_ptr<FIFFDirNode> meas;
    if (tree->dir_tree_find(FIFFB_MEAS).empty() || !stream.read_meas_info(tree, out.info, meas)) {
        return damaged(path, "it has no measurement info");
    }
    out.info.filename = utf8_from_path(path);
    for (const auto& ref : tree->dir_tree_find(FIFFB_REF)) {
        for (const FIFFDirEntry& entry : ref->dir) {
            if (entry.kind == FIFF_REF_ROLE) {
                const auto tag = stream.read_tag(entry.pos);
                if (tag && tag->to_int() != nullptr && *tag->to_int() == FIFFV_ROLE_NEXT_FILE) {
                    return std::unexpected(Error(ErrorCode::Unsupported, std::format("{} continues in another file; epochs split over files are not read", utf8_from_path(path.filename()))));
                }
            }
        }
    }

    // The annotations
    fiff_int_t origTime[2] = {-1, 0};
    stream.read_annotations(tree, out.annotations, origTime);

    // The events and their names
    const auto eventBlocks = tree->dir_tree_find(FIFFB_MNE_EVENTS);
    bool haveEvents = false;
    bool negativeSample = false;
    std::optional<std::vector<std::pair<std::string, int>>> names;
    if (!eventBlocks.empty()) {
        for (const FIFFDirEntry& entry : eventBlocks.front()->dir) {
            if (entry.kind == FIFF_MNE_EVENT_LIST && !haveEvents) {
                const auto tag = stream.read_tag(entry.pos);
                if (!tag || tag->is_matrix() || tag->data_type() != FIFFT_INT || tag->size() % 12 != 0) {
                    return damaged(path, "its event list is damaged");
                }
                // FIFF stores consecutive triples, not consecutive columns.
                const std::int32_t* triples = tag->to_int();
                out.events = Matrix<int>(tag->size() / 12, 3);
                for (std::size_t row = 0; row < out.events.extent(0); ++row) {
                    out.events[row, 0] = triples[3 * row];
                    out.events[row, 1] = triples[3 * row + 1];
                    out.events[row, 2] = triples[3 * row + 2];
                    negativeSample |= out.events[row, 0] < 0;
                }
                haveEvents = true;
            } else if (entry.kind == FIFF_DESCRIPTION && !names) {
                const auto tag = stream.read_tag(entry.pos);
                if (tag) {
                    names = event_names(tag->to_string());
                }
            }
        }
    }
    if (!haveEvents) {
        out.events = Matrix<int>(0, 3);
    }

    // The metadata: the records of a DataFrame as JSON
    for (const auto& block : tree->dir_tree_find(FIFFB_MNE_METADATA)) {
        for (const FIFFDirEntry& entry : block->dir) {
            if (entry.kind == FIFF_DESCRIPTION && !out.metadata) {
                const auto tag = stream.read_tag(entry.pos);
                JSONParseError error;
                JSONDocument doc = JSONDocument::from_json(tag ? tag->to_string() : std::string(), &error);
                if (!doc.is_array()) {
                    return damaged(path, "its metadata is not a list of records");
                }
                out.metadata = std::move(doc);
            }
        }
    }

    if (meas->dir_tree_find(FIFFB_PROCESSED_DATA).empty()) {
        return damaged(path, "it has no processed data");
    }
    auto epochsBlocks = tree->dir_tree_find(FIFFB_MNE_EPOCHS);
    if (epochsBlocks.empty()) {
        epochsBlocks = tree->dir_tree_find(kOldEpochsBlock);
    }
    if (epochsBlocks.empty()) {
        return damaged(path, "it holds no epochs");
    }
    std::optional<int> first;
    std::optional<int> last;
    std::optional<FIFFTag> data;
    std::optional<std::vector<int>> selection;
    std::optional<std::vector<std::vector<std::string>>> dropLog;
    for (const FIFFDirEntry& entry : epochsBlocks.front()->dir) {
        const fiff_int_t kind = entry.kind;
        if (kind != FIFF_FIRST_SAMPLE && kind != FIFF_LAST_SAMPLE && kind != FIFF_EPOCH && kind != FIFF_MNE_BASELINE_MIN && kind != kOldBaselineMin && kind != FIFF_MNE_BASELINE_MAX && kind != kOldBaselineMax && kind != FIFF_MNE_EPOCHS_SELECTION && kind != FIFF_MNE_EPOCHS_DROP_LOG && kind != FIFF_MNE_EPOCHS_REJECT_FLAT && kind != FIFF_MNE_EPOCHS_RAW_SFREQ) {
            continue;
        }
        auto tag = stream.read_tag(entry.pos);
        if (!tag) {
            return damaged(path, std::format("tag {} of the epochs cannot be read", kind));
        }
        const bool isInt = !tag->is_matrix() && tag->data_type() == FIFFT_INT && tag->size() >= 4;
        const bool isFloat = !tag->is_matrix() && tag->data_type() == FIFFT_FLOAT && tag->size() >= 4;
        const bool isDouble = !tag->is_matrix() && tag->data_type() == FIFFT_DOUBLE && tag->size() >= 8;
        const auto number = [&]() {
            return isFloat ? static_cast<double>(*tag->to_float()) : isDouble ? *tag->to_double()
                : isInt                                                       ? static_cast<double>(*tag->to_int())
                                                                              : std::numeric_limits<double>::quiet_NaN();
        };
        if (kind == FIFF_FIRST_SAMPLE && isInt) {
            first = *tag->to_int();
        } else if (kind == FIFF_LAST_SAMPLE && isInt) {
            last = *tag->to_int();
        } else if (kind == FIFF_EPOCH) {
            data = std::move(*tag);
        } else if (kind == FIFF_MNE_BASELINE_MIN || kind == kOldBaselineMin) {
            out.baselineMin = number();
        } else if (kind == FIFF_MNE_BASELINE_MAX || kind == kOldBaselineMax) {
            out.baselineMax = number();
        } else if (kind == FIFF_MNE_EPOCHS_SELECTION && tag->data_type() == FIFFT_INT) {
            selection = std::vector<int>(tag->to_int(), tag->to_int() + tag->size() / 4);
        } else if (kind == FIFF_MNE_EPOCHS_DROP_LOG) {
            const JSONDocument log = JSONDocument::from_json(tag->to_string());
            if (!log.is_array()) {
                return damaged(path, "its drop log is no list");
            }
            dropLog.emplace();
            for (const JSONValue& entryLog : log.array()) {
                std::vector<std::string> reasons;
                for (const JSONValue& reason : entryLog.to_array()) {
                    reasons.emplace_back(reason.to_string());
                }
                dropLog->push_back(std::move(reasons));
            }
        } else if (kind == FIFF_MNE_EPOCHS_REJECT_FLAT) {
            const JSONDocument params = JSONDocument::from_json(tag->to_string());
            out.reject = limits_of(params["reject"]);
            out.flat = limits_of(params["flat"]);
        } else if (kind == FIFF_MNE_EPOCHS_RAW_SFREQ) {
            out.rawSfreq = number();
        }
    }
    if (!first || !last || *last < *first) {
        return damaged(path, "the epochs have no first and last sample");
    }
    if (!data) {
        return damaged(path, "the epochs have no data");
    }
    if (data->data_type() == FIFFT_COMPLEX_FLOAT || data->data_type() == FIFFT_COMPLEX_DOUBLE) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{} holds complex epochs", utf8_from_path(path.filename()))));
    }
    const std::size_t itemSize = data->data_type() == FIFFT_DOUBLE ? 8 : data->data_type() == FIFFT_FLOAT ? 4
                                                                                                          : 0;
    if (itemSize == 0 || !data->is_matrix()) {
        return damaged(path, "the epochs are not a matrix of floats");
    }
    const auto nchan = static_cast<std::size_t>(out.info.nchan);
    const auto nsamp = static_cast<std::size_t>(static_cast<std::int64_t>(*last) - *first + 1);
    const std::size_t nepochs = out.events.extent(0);
    // MNE-Python's check: the values of the tag (without its 16 bytes of dimensions) are the epochs
    const std::size_t values = data->size() / itemSize - 16 / itemSize;
    if (values != nepochs * nchan * nsamp) {
        return damaged(path, std::format("{} samples instead of {} ({} epochs of {} channels x {} samples)", values, nepochs * nchan * nsamp, nepochs, nchan, nsamp));
    }

    // Times, events and names as EpochsFIF: tmin from the first sample, ids of the events when there are no names
    const double sfreq = static_cast<double>(out.info.sfreq);
    out.tmin = static_cast<double>(*first) / sfreq;
    out.tmax = static_cast<double>(*last) / sfreq;
    out.times = Vector<double>(nsamp);
    for (std::size_t s = 0; s < nsamp; ++s) {
        out.times[s] = (static_cast<double>(*first) + static_cast<double>(s)) / sfreq;
    }
    if (negativeSample) {
        Log::warning("{}: incorrect events, set to consecutive increasing integers", utf8_from_path(path.filename()));
        for (std::size_t i = 0; i < nepochs; ++i) {
            out.events[i, 0] = static_cast<int>(i) + 1;
        }
    }
    if (names) {
        out.eventId = *std::move(names);
    } else {
        std::vector<int> ids(nepochs);
        for (std::size_t i = 0; i < nepochs; ++i) {
            ids[i] = out.events[i, 2];
        }
        std::ranges::sort(ids);
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        for (const int id : ids) {
            out.eventId.emplace_back(std::to_string(id), id);
        }
    }
    out.epochs.selection = selection.value_or(std::vector<int>());
    if (!selection) {
        for (std::size_t i = 0; i < nepochs; ++i) {
            out.epochs.selection.push_back(static_cast<int>(i));
        }
    }
    out.epochs.drop_log = dropLog.value_or(std::vector<std::vector<std::string>>(nepochs));

    // The data: epochs x channels x samples, calibrated by cal as MNE-Python (in double precision)
    // MNE-Python's setup_proj: the projector of all projection vectors, active ones included
    Eigen::MatrixXd projector;
    std::vector<Projection> all = out.info.projs;
    Projection::activate_projs(all);
    const bool project = proj && !all.empty() && Projection::make_projector(all, out.info.ch_names, projector, out.info.bads) > 0;
    for (std::size_t e = 0; e < nepochs; ++e) {
        auto epoch = std::make_shared<EpochData>();
        epoch->data.resize(static_cast<Eigen::Index>(nchan), static_cast<Eigen::Index>(nsamp));
        for (std::size_t c = 0; c < nchan; ++c) {
            const double cal = static_cast<double>(out.info.chs[c].cal);
            for (std::size_t s = 0; s < nsamp; ++s) {
                const std::size_t at = ((e * nchan) + c) * nsamp + s;
                double value = 0.0;
                if (itemSize == 4) {
                    float f = 0.0F;
                    std::memcpy(&f, data->data() + at * 4, 4);
                    value = static_cast<double>(f);
                } else {
                    std::memcpy(&value, data->data() + at * 8, 8);
                }
                epoch->data(static_cast<Eigen::Index>(c), static_cast<Eigen::Index>(s)) = value * cal;
            }
        }
        if (project) {
            epoch->data = projector * epoch->data;
        }
        epoch->event = out.events[e, 2];
        epoch->eventSample = out.events[e, 0];
        epoch->tmin = out.tmin;
        epoch->tmax = out.tmax;
        out.epochs.push_back(std::move(epoch));
    }
    if (proj) {
        for (Projection& p : out.info.projs) {
            p.active = true;
        }
    }
    return out;
}
