//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_raw_writer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    FIFFRawWriter: crash-safe FIFF raw data in page-aligned blocks, with aligned direct I/O.
 *
 * Every block written to a file is a sequence of FIFF tags, a FIFF_NOP padding them to a page boundary, and a
 * page holding only a terminating FIFF_NOP whose next field is FIFFV_NEXT_NONE, so readers stop there. After
 * the following block is durable, the writer rewrites that terminator page with FIFFV_NEXT_SEQ, linking the
 * new block; a page with samples is never rewritten. Whatever is cut off, the file ends at a NOP that says
 * "no more tags".
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_raw_writer.h"
#include "fiff_constants.h"
#include "fiff_stream.h"
#include <mne/io/direct_file_p.h>
#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <system_error>
#include <type_traits>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::detail;

//=============================================================================================================
// DEFINE LOCAL
//=============================================================================================================

namespace
{

constexpr std::size_t kPage = DirectFile::kBlockBytes;
constexpr std::size_t kTagHeader = 16;
constexpr std::uint64_t kMaxSplitBytes = 2147483648ULL;
constexpr std::uint64_t kTrailerReserve = 2 * kPage;
constexpr std::uint64_t kAnnotationReserve = 1048576; // room left in the first part for its annotations, as MNE-Python

std::size_t align_up(std::size_t bytes)
{
    return (bytes + kPage - 1) / kPage * kPage;
}

void put_be32(std::byte* out, std::uint32_t value)
{
    out[0] = static_cast<std::byte>(value >> 24U);
    out[1] = static_cast<std::byte>(value >> 16U);
    out[2] = static_cast<std::byte>(value >> 8U);
    out[3] = static_cast<std::byte>(value);
}

void put_tag_header(std::byte* out, int kind, int type, std::size_t size, int next)
{
    put_be32(out, static_cast<std::uint32_t>(kind));
    put_be32(out + 4, static_cast<std::uint32_t>(type));
    put_be32(out + 8, static_cast<std::uint32_t>(size));
    put_be32(out + 12, static_cast<std::uint32_t>(next));
}

template<typename T>
void store_be(std::byte* out, T value)
{
    using U = std::conditional_t<sizeof(T) == 2, std::uint16_t, std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>>;
    U bits = std::bit_cast<U>(value);
    if constexpr (std::endian::native == std::endian::little) {
        bits = std::byteswap(bits);
    }
    std::memcpy(out, &bits, sizeof(bits));
}

int fiff_type(RawSampleType type)
{
    switch (type) {
        case RawSampleType::Int16:
            return FIFFT_DAU_PACK16;
        case RawSampleType::Int32:
            return FIFFT_INT;
        case RawSampleType::Float32:
            return FIFFT_FLOAT;
        case RawSampleType::Float64:
            break;
    }
    return FIFFT_DOUBLE;
}

std::size_t type_bytes(RawSampleType type)
{
    return type == RawSampleType::Int16 ? 2U : (type == RawSampleType::Float64 ? 8U : 4U);
}

/** @p value in the stored type @p Dst: integers rounded to nearest and saturated, NaN as 0. */
template<typename Dst, typename Src>
Dst to_stored(Src value)
{
    if constexpr (std::is_integral_v<Dst>) {
        if constexpr (std::is_integral_v<Src>) {
            return static_cast<Dst>(std::clamp<std::int64_t>(value, std::numeric_limits<Dst>::min(), std::numeric_limits<Dst>::max()));
        } else {
            if (std::isnan(value)) {
                return 0;
            }
            const double rounded = std::nearbyint(static_cast<double>(value));
            return static_cast<Dst>(std::clamp(rounded, static_cast<double>(std::numeric_limits<Dst>::min()),
                                               static_cast<double>(std::numeric_limits<Dst>::max())));
        }
    } else {
        return static_cast<Dst>(value);
    }
}

/**
 * Big-endian frames of @p block in the stored type at @p out; physical values are divided by @p cals first, in
 * double precision, as mne.io.Raw.save divides by the calibrations.
 */
template<typename Dst, typename Map>
void pack_frames(const Map& values, const std::vector<double>& cals, bool physical, std::byte* out)
{
    const Eigen::Index channels = values.rows();
    for (Eigen::Index s = 0; s < values.cols(); ++s) {
        std::byte* frame = out + static_cast<std::size_t>(s * channels) * sizeof(Dst);
        for (Eigen::Index c = 0; c < channels; ++c) {
            const auto value = values(c, s);
            Dst stored;
            if (physical) {
                stored = to_stored<Dst>(static_cast<double>(value) / cals[static_cast<std::size_t>(c)]);
            } else {
                stored = to_stored<Dst>(value);
            }
            store_be(frame + static_cast<std::size_t>(c) * sizeof(Dst), stored);
        }
    }
}

/** FIFF tags written by FIFFStream into memory. */
template<typename Write>
std::vector<std::byte> fiff_tags(Write&& write)
{
    auto bytes = std::make_unique<MemoryByteStream>();
    const MemoryByteStream& written = *bytes;
    FIFFStream stream(std::move(bytes));
    write(stream);
    return written.data();
}

/** One unit written to a file: whole pages ending in a NOP that terminates the file. */
struct Block
{
    std::unique_ptr<AlignedBuffer> buffer;
    std::size_t bytes = 0;  // written length, whole pages
    std::size_t padTag = 0; // offset of the terminator page
};

/** Bytes of a block holding @p used bytes of tags: padding to a page boundary plus the terminator page. */
std::size_t sealed_bytes(std::size_t used)
{
    return align_up(used + kTagHeader) + kPage;
}

/** Pads @p used bytes of tags in @p block to a page boundary and appends the terminator page. */
void seal(Block& block, std::size_t used)
{
    const std::size_t pad = align_up(used + kTagHeader);
    std::byte* data = block.buffer->data();
    put_tag_header(data + used, FIFF_NOP, FIFFT_VOID, pad - used - kTagHeader, FIFFV_NEXT_SEQ);
    std::memset(data + used + kTagHeader, 0, pad - used - kTagHeader);
    put_tag_header(data + pad, FIFF_NOP, FIFFT_VOID, kPage - kTagHeader, FIFFV_NEXT_NONE);
    std::memset(data + pad + kTagHeader, 0, kPage - kTagHeader);
    block.bytes = pad + kPage;
    block.padTag = pad;
}

Block metadata_block(std::span<const std::byte> tags)
{
    Block block;
    block.buffer = std::make_unique<AlignedBuffer>(sealed_bytes(tags.size()));
    std::memcpy(block.buffer->data(), tags.data(), tags.size());
    seal(block, tags.size());
    return block;
}

/** The terminator page of the last written block, which links the following block once that is durable. */
struct Link
{
    bool valid = false;
    std::uint64_t pageOffset = 0;
    std::unique_ptr<AlignedBuffer> page = std::make_unique<AlignedBuffer>(kPage);
};

} // namespace

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct FIFFRawWriter::Impl
{
    RawWriterOptions options;
    Info info;
    std::string firstPath;
    std::vector<double> cals; // cal * range per channel
    std::size_t channels = 0;
    std::size_t frameBytes = 0;
    std::int32_t measDate[2] = {-1, 0};
    bool begun = false;
    bool finished = false;

    DirectFile file;
    std::uint64_t offset = 0;
    Link link;
    std::uint64_t firstEnd = 0; // end of the closed first part
    Link firstLink;
    std::size_t part = 0;
    std::uint64_t partBytes = 0;
    Block data;
    Annotations annotations;
    std::vector<std::filesystem::path> paths;
    RawWriterStatus status;

    /** Path of part @p index as it is created; the first part keeps the given name until a split. */
    std::string part_path(std::size_t index) const
    {
        if (index == 0) {
            return firstPath;
        }
        if (options.bidsSplitNames) {
            return split_path(index);
        }
        const std::filesystem::path first = path_from_utf8(firstPath);
        return sibling(utf8_from_path(first.stem()) + "-" + std::to_string(index) + utf8_from_path(first.extension()));
    }

    /** @p name in the directory of the first part, spelled as the caller gave it (no separator rewrite on Windows). */
    std::string sibling(const std::string& name) const
    {
        const std::string first = utf8_from_path(path_from_utf8(firstPath).filename());
        return firstPath.substr(0, firstPath.size() - first.size()) + name;
    }

    /** BIDS name of part @p index of a split recording: sub-01_task-x_meg.fif -> sub-01_task-x_split-02_meg.fif. */
    std::string split_path(std::size_t index) const
    {
        const std::string name = utf8_from_path(path_from_utf8(firstPath).filename());
        const std::size_t suffix = name.rfind('_');
        char split[16];
        std::snprintf(split, sizeof(split), "_split-%02zu", index + 1);
        return sibling(name.substr(0, suffix) + split + name.substr(suffix));
    }

    /** Name of part @p index once the recording is complete, as the links between parts give it. */
    std::string final_name(std::size_t index) const
    {
        return utf8_from_path(path_from_utf8(options.bidsSplitNames ? split_path(index) : part_path(index)).filename());
    }

    /** Room kept free at the end of the current part. */
    std::uint64_t reserve() const
    {
        return kTrailerReserve + (part == 0 ? kAnnotationReserve : 0);
    }

    //=========================================================================================================
    // Metadata blocks.

    Block header(std::size_t index, std::int64_t firstTag) const
    {
        auto memory = std::make_unique<MemoryByteStream>();
        const MemoryByteStream& written = *memory;
        Eigen::RowVectorXd ignored;
        auto tags = FIFFStream::start_writing_raw(std::move(memory), info, ignored, defaultMatrixXi, false, fiff_type(options.sampleType));
        if (firstTag != 0) {
            const auto value = static_cast<fiff_int_t>(firstTag);
            tags->write_int(FIFF_FIRST_SAMPLE, &value);
        }
        if (index > 0) {
            tags->start_block(FIFFB_REF);
            const fiff_int_t role = FIFFV_ROLE_PREV_FILE;
            tags->write_int(FIFF_REF_ROLE, &role);
            tags->write_string(FIFF_REF_FILE_NAME, final_name(index - 1));
            const auto number = static_cast<fiff_int_t>(index - 1);
            tags->write_int(FIFF_REF_FILE_NUM, &number);
            tags->end_block(FIFFB_REF);
        }
        return metadata_block(written.data());
    }

    /** End of a part: link to the next part, end of the raw data, and for the last part the annotations. */
    Block trailer(bool last) const
    {
        const std::vector<std::byte> bytes = fiff_tags([&](FIFFStream& tags) {
            if (!last) {
                tags.start_block(FIFFB_REF);
                const fiff_int_t role = FIFFV_ROLE_NEXT_FILE;
                tags.write_int(FIFF_REF_ROLE, &role);
                tags.write_string(FIFF_REF_FILE_NAME, final_name(part + 1));
                const auto number = static_cast<fiff_int_t>(part + 1);
                tags.write_int(FIFF_REF_FILE_NUM, &number);
                tags.end_block(FIFFB_REF);
            }
            tags.end_block(FIFFB_RAW_DATA);
            // The first part ends its measurement block when the annotations are known, at the end.
            if (part == 0 && last) {
                tags.write_annotations(annotations, measDate);
            }
            if (part != 0 || last) {
                tags.end_block(FIFFB_MEAS);
            }
        });
        return metadata_block(bytes);
    }

    Block first_part_annotations() const
    {
        return metadata_block(fiff_tags([&](FIFFStream& tags) {
            tags.write_annotations(annotations, measDate);
            tags.end_block(FIFFB_MEAS);
        }));
    }

    //=========================================================================================================
    // Files.

    Expected<void> write_block(const Block& block, Link& previous)
    {
        if (auto e = file.writeAt(offset, block.buffer->data(), block.bytes); !e) {
            return e;
        }
        if (options.durable) {
            if (auto e = file.barrier(); !e) {
                return e;
            }
        }
        if (previous.valid) {
            put_be32(previous.page->data() + 12, static_cast<std::uint32_t>(FIFFV_NEXT_SEQ));
            if (auto e = file.writeAt(previous.pageOffset, previous.page->data(), kPage); !e) {
                return e;
            }
        }
        previous.valid = true;
        previous.pageOffset = offset + block.padTag;
        std::memcpy(previous.page->data(), block.buffer->data() + block.padTag, kPage);
        offset += block.bytes;
        partBytes += block.bytes;
        status.bytes += block.bytes;
        return {};
    }

    Expected<void> open_part(std::size_t index)
    {
        const std::string path = part_path(index);
        if (auto e = file.open(path, options.directIo); !e) {
            return e;
        }
        status.directIo = file.isDirect();
        offset = 0;
        partBytes = 0;
        link.valid = false;
        paths.push_back(path_from_utf8(path));
        status.files = paths.size();
        return write_block(header(index, index == 0 ? options.firstSample : options.firstSample + static_cast<std::int64_t>(status.samples)), link);
    }

    Expected<void> close_part(bool last)
    {
        if (auto e = write_block(trailer(last), link); !e) {
            return e;
        }
        if (auto e = file.barrier(); !e) {
            return e;
        }
        file.close();
        if (part == 0) {
            firstEnd = offset;
            std::swap(firstLink, link);
            if (options.bidsSplitNames && !last) {
                return rename_first();
            }
        }
        return {};
    }

    /** BIDS naming: once a recording is split, the first part is split-01 as well. */
    Expected<void> rename_first()
    {
        const std::string renamed = split_path(0);
        std::error_code ec;
        std::filesystem::rename(paths.front(), path_from_utf8(renamed), ec);
        if (ec) {
            return fail(ErrorCode::Io, "cannot rename {}: {}", utf8_from_path(paths.front()), ec.message());
        }
        paths.front() = path_from_utf8(renamed);
        return {};
    }

    Expected<void> fail_closed(Expected<void> error)
    {
        file.close();
        finished = true;
        return error;
    }
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FIFFRawWriter::FIFFRawWriter()
: m_pImpl(std::make_unique<Impl>())
{
}

//=============================================================================================================

FIFFRawWriter::~FIFFRawWriter()
{
    static_cast<void>(finish());
}

//=============================================================================================================

Expected<void> FIFFRawWriter::begin(const std::filesystem::path& path, const Info& info, const RawWriterOptions& options)
{
    Impl& d = *m_pImpl;
    if (d.begun) {
        return fail(ErrorCode::InvalidArgument, "the writer has begun already");
    }
    if (options.splitBytes > kMaxSplitBytes) {
        return fail(ErrorCode::InvalidArgument, "splitBytes above 2 GiB");
    }
    if (!(info.sfreq > 0.0f)) {
        return fail(ErrorCode::Unsupported, "FIFF raw data needs a sampling rate");
    }
    if (options.firstSample < 0 || options.firstSample > std::numeric_limits<fiff_int_t>::max()) {
        return fail(ErrorCode::InvalidArgument, "firstSample outside the int32 range of FIFF");
    }
    d.options = options;
    if (d.options.splitBytes == 0) {
        d.options.splitBytes = kMaxSplitBytes;
    }
    d.info = info;
    d.info.nchan = static_cast<fiff_int_t>(info.chs.size());
    d.channels = info.chs.size();
    d.frameBytes = d.channels * type_bytes(options.sampleType);
    d.cals.resize(d.channels);
    for (std::size_t c = 0; c < d.channels; ++c) {
        d.cals[c] = static_cast<double>(info.chs[c].cal) * static_cast<double>(info.chs[c].range);
    }
    d.measDate[0] = info.meas_date[0];
    d.measDate[1] = info.meas_date[1];
    const std::size_t bufferSamples = options.bufferSamples > 0 ? options.bufferSamples : std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(info.sfreq)));
    if (kTagHeader + bufferSamples * d.frameBytes > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
        return fail(ErrorCode::InvalidArgument, "bufferSamples too large for a FIFF tag");
    }
    d.firstPath = utf8_from_path(path);
    const Block first = d.header(0, options.firstSample);
    if (d.options.splitBytes < first.bytes + sealed_bytes(kTagHeader + bufferSamples * d.frameBytes) + d.reserve()) {
        return fail(ErrorCode::InvalidArgument, "splitBytes smaller than the header and one buffer");
    }
    d.data.buffer = std::make_unique<AlignedBuffer>(sealed_bytes(kTagHeader + bufferSamples * d.frameBytes));
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    d.begun = true;
    // The measurement info is on disk when begin() returns, so a bad path fails here.
    if (auto e = d.open_part(0); !e) {
        return d.fail_closed(std::move(e));
    }
    if (auto e = d.file.barrier(); !e) {
        return d.fail_closed(std::move(e));
    }
    return {};
}

//=============================================================================================================

Expected<void> FIFFRawWriter::append(std::size_t stream, const RawBlockView& block)
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return fail(ErrorCode::InvalidArgument, "the writer is not writing");
    }
    if (stream != 0 || static_cast<std::size_t>(block.channels()) != d.channels) {
        return fail(ErrorCode::InvalidArgument, "a block of {} channels for {} channels of stream 0", block.channels(), d.channels);
    }
    if (block.samples() == 0) {
        return {};
    }
    const auto samples = static_cast<std::size_t>(block.samples());
    const std::size_t used = kTagHeader + samples * d.frameBytes;
    if (sealed_bytes(used) > d.data.buffer->capacity()) {
        if (used > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
            return fail(ErrorCode::InvalidArgument, "a block too large for a FIFF tag");
        }
        d.data.buffer = std::make_unique<AlignedBuffer>(sealed_bytes(used));
    }
    std::byte* out = d.data.buffer->data();
    put_tag_header(out, FIFF_DATA_BUFFER, fiff_type(d.options.sampleType), used - kTagHeader, FIFFV_NEXT_SEQ);
    const bool physical = block.units() == RawBlockUnits::Physical;
    block.visit([&](const auto& values) {
        switch (d.options.sampleType) {
            case RawSampleType::Int16:
                pack_frames<std::int16_t>(values, d.cals, physical, out + kTagHeader);
                break;
            case RawSampleType::Int32:
                pack_frames<std::int32_t>(values, d.cals, physical, out + kTagHeader);
                break;
            case RawSampleType::Float32:
                pack_frames<float>(values, d.cals, physical, out + kTagHeader);
                break;
            case RawSampleType::Float64:
                pack_frames<double>(values, d.cals, physical, out + kTagHeader);
                break;
        }
    });
    seal(d.data, used);
    if (d.partBytes + d.data.bytes + d.reserve() > d.options.splitBytes) {
        if (auto e = d.close_part(false); !e) {
            return d.fail_closed(std::move(e));
        }
        ++d.part;
        if (auto e = d.open_part(d.part); !e) {
            return d.fail_closed(std::move(e));
        }
    }
    if (auto e = d.write_block(d.data, d.link); !e) {
        return d.fail_closed(std::move(e));
    }
    d.status.samples += samples;
    return {};
}

//=============================================================================================================

Expected<void> FIFFRawWriter::annotate(std::span<const Annotation> annotations)
{
    Impl& d = *m_pImpl;
    if (d.finished) {
        return fail(ErrorCode::InvalidArgument, "the annotations of the file are written already");
    }
    for (const Annotation& a : annotations) {
        d.annotations.push_back(a);
    }
    return {};
}

//=============================================================================================================

Expected<void> FIFFRawWriter::finish()
{
    Impl& d = *m_pImpl;
    if (!d.begun || d.finished) {
        return {};
    }
    d.finished = true;
    if (auto e = d.close_part(true); !e) {
        d.file.close();
        return e;
    }
    if (d.part > 0) {
        // The first part was closed at a split; its annotations go after its last block.
        if (auto e = d.file.open(utf8_from_path(d.paths.front()), d.options.directIo, false); !e) {
            return e;
        }
        d.offset = d.firstEnd;
        if (auto e = d.write_block(d.first_part_annotations(), d.firstLink); !e) {
            d.file.close();
            return e;
        }
        auto e = d.file.barrier();
        d.file.close();
        return e;
    }
    return {};
}

//=============================================================================================================

RawWriterCapabilities FIFFRawWriter::capabilities() const
{
    RawWriterCapabilities c;
    c.crashSafe = true;
    c.lossless = true;
    c.anySampleType = true;
    c.sizeLimit = kMaxSplitBytes;
    c.resolution = "every sample in its stored type (int16, int32, float32 or float64), bit-exact for stored values; physical values divided by cal * range";
    return c;
}

//=============================================================================================================

RawWriterStatus FIFFRawWriter::status() const
{
    return m_pImpl->status;
}

//=============================================================================================================

std::vector<std::filesystem::path> FIFFRawWriter::files() const
{
    return m_pImpl->paths;
}

//=============================================================================================================

std::string_view FIFFRawWriter::format_name() const
{
    return "FIFF";
}

//=============================================================================================================

bool FIFFRawWriter::supports_extension(std::string_view extension) const
{
    return iequals(extension, ".fif");
}
