//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fiff_evoked_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing evoked responses of a FIFF file: read_evoked(), read_evokeds(), write_evokeds() and FIFFEvokedFile.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_evoked_io.h"

#include "fiff_dir_entry.h"
#include "fiff_dir_node.h"
#include "fiff_evoked_file.h"
#include "fiff_stream.h"
#include "fiff_tag.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_name.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <numeric>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The integer of a tag; nothing for a missing tag or one of another type. */
std::optional<std::int32_t> int_of(const std::optional<FIFFTag>& tag)
{
    if (!tag || tag->size() < sizeof(std::int32_t)) {
        return std::nullopt;
    }
    const std::int32_t* value = tag->to_int();
    return value ? std::optional<std::int32_t>(*value) : std::nullopt;
}

/** @return The float of a tag; nothing for a missing tag or one of another type. */
std::optional<float> float_of(const std::optional<FIFFTag>& tag)
{
    if (!tag || tag->size() < sizeof(float)) {
        return std::nullopt;
    }
    const float* value = tag->to_float();
    return value ? std::optional<float>(*value) : std::nullopt;
}

/** @return The values of a vector tag of type T as doubles. */
template<typename T>
RowVectorXd values_of(const FIFFTag& tag)
{
    return Map<const Matrix<T, 1, Dynamic>>(reinterpret_cast<const T*>(tag.data()), static_cast<Index>(tag.size() / sizeof(T))).template cast<double>();
}

/**
 * The samples of one channel in an old style epoch tag, as MNE-Python's read_tag decodes them: floats, doubles,
 * integers, shorts, or Neuromag's 16-bit packing (FIFFT_OLD_PACK: offset and scale, then shorts, as the Elekta
 * averager writes them).
 *
 * @return The samples; nothing for a tag of another type.
 */
std::optional<RowVectorXd> channel_of(const FIFFTag& tag)
{
    if (tag.is_matrix() || tag.data() == nullptr) {
        return std::nullopt;
    }
    switch (tag.data_type()) {
        case FIFFT_FLOAT:
            return values_of<float>(tag);
        case FIFFT_DOUBLE:
            return values_of<double>(tag);
        case FIFFT_INT:
            return values_of<std::int32_t>(tag);
        case FIFFT_SHORT:
        case FIFFT_DAU_PACK16:
            return values_of<std::int16_t>(tag);
        case FIFFT_OLD_PACK: {
            if (tag.size() < 2 * sizeof(float)) {
                return std::nullopt;
            }
            const auto* header = reinterpret_cast<const float*>(tag.data());
            const auto offset = static_cast<double>(header[0]);
            const auto scale = static_cast<double>(header[1]);
            const Index n = static_cast<Index>((tag.size() - 2 * sizeof(float)) / sizeof(std::int16_t));
            const Map<const Matrix<std::int16_t, 1, Dynamic>> packed(reinterpret_cast<const std::int16_t*>(tag.data() + 2 * sizeof(float)), n);
            return (packed.cast<double>().array() * scale + offset).matrix().eval();
        }
        default:
            return std::nullopt;
    }
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<Evoked> mne::read_evoked(const std::filesystem::path& path,
                                  const Evoked::Condition& condition,
                                  const Evoked::Baseline& baseline,
                                  bool proj,
                                  fiff_int_t kind)
{
    auto file = FIFFEvokedFile::open(path);
    if (!file) {
        return std::unexpected(file.error());
    }
    const auto set = file->find(condition, kind);
    if (!set) {
        return std::unexpected(set.error());
    }
    return file->read(*set, baseline, proj);
}

//=============================================================================================================

Expected<EvokedSet> mne::read_evokeds(const std::filesystem::path& path,
                                      const std::vector<Evoked::Condition>& conditions,
                                      const Evoked::Baseline& baseline,
                                      bool proj)
{
    auto file = FIFFEvokedFile::open(path);
    if (!file) {
        return std::unexpected(file.error());
    }
    std::vector<int> sets;
    for (const Evoked::Condition& condition : conditions) {
        const auto found = file->find(condition, FIFFV_ASPECT_AVERAGE);
        if (!found) {
            return std::unexpected(found.error());
        }
        sets.push_back(*found);
    }
    if (conditions.empty()) {
        sets.resize(file->size());
        std::iota(sets.begin(), sets.end(), 0);
    }

    EvokedSet set;
    set.info = file->info;
    for (const int i : sets) {
        auto evoked = file->read(i, baseline, proj);
        if (!evoked) {
            return std::unexpected(evoked.error());
        }
        set.evoked.push_back(std::move(*evoked));
    }
    return set;
}

//=============================================================================================================

Expected<void> mne::write_evokeds(const std::filesystem::path& path, const EvokedSet& evokeds)
{
    auto pStream = path.empty() ? nullptr : FIFFStream::start_file(path);
    if (!pStream) {
        return fail(ErrorCode::Io, "Cannot write the evoked data to '{}'", utf8_from_path(path));
    }

    pStream->write_evoked_set(evokeds);
    pStream->end_file();
    pStream->close();
    return {};
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Expected<FIFFEvokedFile> FIFFEvokedFile::open(const std::filesystem::path& path)
{
    auto opened = FIFFStream::open(path);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    FIFFEvokedFile file(std::move(*opened), utf8_from_path(path));
    FIFFStream& stream = file.m_stream;
    Log::info("Reading {} ...\n", file.m_file);

    std::shared_ptr<FIFFDirNode> meas;
    if (stream.dirtree()->dir_tree_find(FIFFB_MEAS).empty()) {
        return fail(ErrorCode::NotFound, "No measurement in {}", file.m_file);
    }
    if (!stream.read_meas_info(stream.dirtree(), file.info, meas)) {
        return fail(ErrorCode::Format, "No measurement info in {}", file.m_file);
    }
    file.info.filename = stream.stream_name();
    if (meas->dir_tree_find(FIFFB_PROCESSED_DATA).empty()) {
        return fail(ErrorCode::NotFound, "No processed data in {}", file.m_file);
    }
    file.m_sets = meas->dir_tree_find(FIFFB_EVOKED);
    if (file.m_sets.empty()) {
        return fail(ErrorCode::NotFound, "No evoked data in {}", file.m_file);
    }
    std::string listing;
    stream.get_evoked_entries(file.m_sets, file.m_comments, file.m_kinds, listing);
    return file;
}

//=============================================================================================================

Expected<int> FIFFEvokedFile::find(const Evoked::Condition& condition, fiff_int_t kind) const
{
    if (const int* index = std::get_if<int>(&condition)) {
        if (*index >= 0 && *index < std::ssize(m_sets)) {
            return *index;
        }
    } else {
        const std::string& wanted = std::get<std::string>(condition);
        for (std::size_t i = 0; i < m_comments.size(); ++i) {
            if (m_comments[i] == wanted && m_kinds[i] == kind) {
                return static_cast<int>(i);
            }
        }
    }
    return fail(ErrorCode::NotFound, "No evoked data set {} of kind {} in {}",
                std::visit([](const auto& c) { return std::format("{}", c); }, condition), kind, m_file);
}

//=============================================================================================================

Expected<Evoked> FIFFEvokedFile::read(int set, const Evoked::Baseline& baseline, bool proj)
{
    if (set < 0 || set >= std::ssize(m_sets)) {
        return fail(ErrorCode::NotFound, "No evoked data set {} in {}", set, m_file);
    }
    Info evokedInfo = this->info;
    const std::string& file = m_file;
    Evoked p_Evoked;
    std::shared_ptr<FIFFDirNode> my_evoked = m_sets[static_cast<std::size_t>(set)];

    //
    //   Identify the aspects
    //
    std::vector<std::shared_ptr<FIFFDirNode>> aspects = my_evoked->dir_tree_find(FIFFB_ASPECT);
    if (aspects.empty()) {
        return fail(ErrorCode::Format, "Evoked data set {} without data in {}", set, file);
    }

    if (aspects.size() > 1)
        Log::info("\tMultiple ({}) aspects found. Taking first one.\n", aspects.size());

    const std::shared_ptr<FIFFDirNode>& my_aspect = aspects[0];

    //
    //   Now find the data in the evoked block; a tag of another type than FIFF prescribes makes the file invalid
    //
    const auto invalid = [&file, set](std::string_view what) {
        return fail(ErrorCode::Format, "Invalid {} in evoked data set {} of {}", what, set, file);
    };
    fiff_int_t nchan = 0;
    float sfreq = -1.0f;
    std::vector<ChannelInfo> chs;
    std::optional<fiff_int_t> first;
    std::optional<fiff_int_t> last;
    std::optional<float> firstTime;
    std::optional<fiff_int_t> samples;
    std::string comment;
    std::int32_t k = 0;
    for (const FIFFDirEntry& entry : my_evoked->dir) {
        switch (entry.kind) {
            case FIFF_COMMENT:
                if (const std::optional<FIFFTag> tag = m_stream.read_tag(entry.pos)) {
                    comment = tag->to_string();
                }
                break;
            case FIFF_FIRST_SAMPLE:
                if (first = int_of(m_stream.read_tag(entry.pos)); !first) {
                    return invalid("first sample");
                }
                break;
            case FIFF_LAST_SAMPLE:
                if (last = int_of(m_stream.read_tag(entry.pos)); !last) {
                    return invalid("last sample");
                }
                break;
            case FIFF_FIRST_TIME:
                if (firstTime = float_of(m_stream.read_tag(entry.pos)); !firstTime) {
                    return invalid("first time");
                }
                break;
            case FIFF_NO_SAMPLES:
                if (samples = int_of(m_stream.read_tag(entry.pos)); !samples) {
                    return invalid("number of samples");
                }
                break;
            case FIFF_NCHAN: {
                const std::optional<fiff_int_t> value = int_of(m_stream.read_tag(entry.pos));
                if (!value || *value < 0) {
                    return invalid("number of channels");
                }
                nchan = *value;
                break;
            }
            case FIFF_SFREQ: {
                const std::optional<float> value = float_of(m_stream.read_tag(entry.pos));
                if (!value) {
                    return invalid("sampling frequency");
                }
                sfreq = *value;
                break;
            }
            case FIFF_CH_INFO: {
                const std::optional<FIFFTag> tag = m_stream.read_tag(entry.pos);
                if (!tag || tag->data_type() != FIFFT_CH_INFO_STRUCT || tag->size() < static_cast<std::size_t>(FIFFTag::ch_info_struct_size)) {
                    return invalid("channel information");
                }
                chs.push_back(tag->to_ch_info());
                break;
            }
            default:
                break;
        }
    }
    if (comment.empty())
        comment = "No comment";

    //
    //   Local channel information?
    //
    if (nchan > 0) {
        if (chs.size() == 0) {
            return fail(ErrorCode::Format, "Local channel information missing in {}", file);
        }
        if (std::ssize(chs) != nchan) {
            return fail(ErrorCode::Format, "{} channels but {} channel definitions in {}", nchan, chs.size(), file);
        }
        evokedInfo.chs = chs;
        evokedInfo.nchan = nchan;
        evokedInfo.ch_names.clear();
        for (const ChannelInfo& ch : chs) {
            evokedInfo.ch_names.push_back(ch.ch_name);
        }
        Log::info("\tFound channel information in evoked data. nchan = {}\n", nchan);
        if (sfreq > 0.0f)
            evokedInfo.sfreq = sfreq;
    }
    if (!(evokedInfo.sfreq > 0.0f) || !std::isfinite(evokedInfo.sfreq)) {
        return invalid("sampling frequency");
    }
    if (evokedInfo.nchan != std::ssize(evokedInfo.chs)) {
        return fail(ErrorCode::Format, "{} channels but {} channel definitions in {}", evokedInfo.nchan, evokedInfo.chs.size(), file);
    }
    // The time axis as MNE-Python takes it: from the first time and the number of samples if the file has them,
    // else from the first and last sample
    if (firstTime && samples) {
        if (*samples <= 0 || !std::isfinite(*firstTime)) {
            return invalid("time axis");
        }
        if (!first) {
            first = static_cast<fiff_int_t>(std::lround(static_cast<double>(*firstTime) * static_cast<double>(evokedInfo.sfreq)));
        }
        last = *first + *samples - 1;
    } else if (!first || !last) {
        return invalid("time axis");
    }
    const std::int64_t nsamp = static_cast<std::int64_t>(*last) - static_cast<std::int64_t>(*first) + 1;
    if (nsamp <= 0) {
        return invalid("time axis");
    }
    Log::info("\tFound the data of interest:\n");
    Log::info("\t\tt = {:10.2f} ... {:10.2f} ms ({})\n", 1000 * static_cast<float>(*first) / evokedInfo.sfreq, 1000 * static_cast<float>(*last) / evokedInfo.sfreq, comment);
    if (evokedInfo.comps.size() > 0)
        Log::info("\t\t{} CTF compensation matrices available\n", evokedInfo.comps.size());

    //
    // Read the data in the aspect block
    //
    fiff_int_t aspect_kind = -1;
    fiff_int_t nave = -1;
    std::vector<FIFFTag> epoch;
    for (const FIFFDirEntry& entry : my_aspect->dir) {
        switch (entry.kind) {
            case FIFF_COMMENT:
                if (const std::optional<FIFFTag> tag = m_stream.read_tag(entry.pos)) {
                    comment = tag->to_string();
                }
                break;
            case FIFF_ASPECT_KIND: {
                const std::optional<fiff_int_t> value = int_of(m_stream.read_tag(entry.pos));
                if (!value) {
                    return invalid("aspect kind");
                }
                aspect_kind = *value;
                break;
            }
            case FIFF_NAVE: {
                const std::optional<fiff_int_t> value = int_of(m_stream.read_tag(entry.pos));
                if (!value) {
                    return invalid("number of averages");
                }
                nave = *value;
                break;
            }
            case FIFF_EPOCH: {
                std::optional<FIFFTag> tag = m_stream.read_tag(entry.pos);
                if (!tag) {
                    return invalid("epoch");
                }
                epoch.push_back(std::move(*tag));
                break;
            }
            default:
                break;
        }
    }
    if (nave == -1)
        nave = 1;
    Log::info("\t\tnave = {} - aspect type = {}\n", nave, aspect_kind);

    std::int32_t nepoch = static_cast<int>(epoch.size());
    if (nepoch == 0 || (nepoch != 1 && nepoch != evokedInfo.nchan)) {
        return fail(ErrorCode::Format, "{} epoch tags for {} channels in {}", nepoch, evokedInfo.nchan, file);
    }
    MatrixXd all_data;
    if (nepoch == 1 && epoch[0].is_matrix()) {
        //
        //   Only one epoch: a matrix of times x channels
        //
        all_data = epoch[0].to_float_matrix().cast<double>();
        if (all_data.size() == 0) {
            return invalid("epoch");
        }
        all_data.transposeInPlace();
        //
        //   May need a transpose if the number of channels is one
        //
        if (all_data.cols() == 1 && evokedInfo.nchan == 1)
            all_data.transposeInPlace();
    } else {
        //
        //   Put the old style epochs together: one channel per tag
        //
        for (k = 0; k < nepoch; ++k) {
            const std::optional<RowVectorXd> channel = channel_of(epoch[static_cast<std::size_t>(k)]);
            if (!channel) {
                return invalid("epoch");
            }
            if (k == 0) {
                all_data.resize(nepoch, channel->size());
            } else if (channel->size() != all_data.cols()) {
                return fail(ErrorCode::Format, "Old style epochs of lengths {} and {} in {}", channel->size(), all_data.cols(), file);
            }
            all_data.row(k) = *channel;
        }
    }
    if (all_data.rows() != evokedInfo.nchan) {
        return fail(ErrorCode::Format, "{} channels of data instead of {} in {}", all_data.rows(), evokedInfo.nchan, file);
    }
    if (all_data.cols() != nsamp) {
        return fail(ErrorCode::Format, "{} samples instead of {} in {}", all_data.cols(), nsamp, file);
    }

    //
    //   Calibrate
    //
    Log::info("\n\tPreprocessing...\n");
    Log::info("\t{} channels remain after picking\n", evokedInfo.nchan);

    using T = Eigen::Triplet<double>;
    std::vector<T> tripletList;
    tripletList.reserve(evokedInfo.nchan);
    for (k = 0; k < evokedInfo.nchan; ++k)
        tripletList.push_back(T(k, k, evokedInfo.chs[k].cal));
    SparseMatrix<double> cals(evokedInfo.nchan, evokedInfo.nchan);
    cals.setFromTriplets(tripletList.begin(), tripletList.end());

    all_data = cals * all_data;

    RowVectorXf times = RowVectorXf(nsamp);
    for (k = 0; k < times.size(); ++k)
        times[k] = firstTime && samples ? *firstTime + static_cast<float>(k) / evokedInfo.sfreq : static_cast<float>(*first + k) / evokedInfo.sfreq;

    //
    // Set up projection
    //
    if (evokedInfo.projs.size() == 0 || !proj) {
        Log::info("\tNo projector specified for these data.\n");
        p_Evoked.proj = MatrixXd();
    } else {
        //   Create the projector
        MatrixXd projection;
        std::int32_t nproj = evokedInfo.make_projector(projection);
        if (nproj == 0) {
            Log::warning("\tThe projection vectors do not apply to these channels\n");
            p_Evoked.proj = MatrixXd();
        } else {
            Log::info("\tCreated an SSP operator (subspace dimension = {})\n", nproj);
            p_Evoked.proj = projection;
        }

        //   The projection items have been activated
        Projection::activate_projs(evokedInfo.projs);
    }

    if (p_Evoked.proj.rows() > 0) {
        all_data = p_Evoked.proj * all_data;
        Log::info("\tSSP projectors applied to the evoked data\n");
    }

    // Put it all together
    p_Evoked.info = evokedInfo;
    p_Evoked.nave = nave;
    p_Evoked.aspect_kind = aspect_kind;
    p_Evoked.first = *first;
    p_Evoked.last = *last;
    p_Evoked.comment = std::move(comment);
    p_Evoked.times = times;
    p_Evoked.data = all_data;

    if (baseline && baseline->first != baseline->second) {
        std::pair<float, float> window(baseline->first, baseline->second);
        p_Evoked.applyBaselineCorrection(window);
    } else {
        Log::info("\tNo baseline correction applied\n");
    }

    return p_Evoked;
}
