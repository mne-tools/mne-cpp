//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tar_archive.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    extract_tar_gz() definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "tar_archive.h"
#include "string_utils.h"
#include <zlib.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::size_t kBlock = 512;
constexpr std::size_t kChunk = 64 * 1024;

/** The bytes of an archive, inflated if it is gzip-compressed. */
class ArchiveSource
{
public:
    explicit ArchiveSource(const std::filesystem::path& archive)
    : m_file(archive, std::ios::binary)
    , m_input(kChunk)
    {
    }

    ~ArchiveSource()
    {
        if (m_inflating) {
            inflateEnd(&m_stream);
        }
    }

    ArchiveSource(const ArchiveSource&) = delete;
    ArchiveSource& operator=(const ArchiveSource&) = delete;
    ArchiveSource(ArchiveSource&&) = delete;
    ArchiveSource& operator=(ArchiveSource&&) = delete;

    [[nodiscard]] bool is_open() const
    {
        return m_file.is_open();
    }

    /** Reads up to out.size() bytes; 0 at the end of the archive. */
    Expected<std::size_t> read(std::span<std::byte> out)
    {
        if (!m_started) {
            if (auto started = start(); !started) {
                return std::unexpected(started.error());
            }
        }
        if (!m_gzip) {
            const std::size_t fromBuffer = std::min(out.size(), m_bufferedPlain.size() - m_plainOffset);
            std::copy_n(m_bufferedPlain.begin() + static_cast<std::ptrdiff_t>(m_plainOffset), fromBuffer, out.begin());
            m_plainOffset += fromBuffer;
            if (fromBuffer == out.size()) {
                return fromBuffer;
            }
            m_file.read(reinterpret_cast<char*>(out.data() + fromBuffer), static_cast<std::streamsize>(out.size() - fromBuffer));
            if (m_file.bad()) {
                return fail(ErrorCode::Io, "cannot read the archive");
            }
            return fromBuffer + static_cast<std::size_t>(m_file.gcount());
        }
        std::size_t produced = 0;
        while (produced < out.size() && !m_ended) {
            if (m_stream.avail_in == 0) {
                m_file.read(reinterpret_cast<char*>(m_input.data()), static_cast<std::streamsize>(m_input.size()));
                if (m_file.bad()) {
                    return fail(ErrorCode::Io, "cannot read the archive");
                }
                const auto got = static_cast<std::size_t>(m_file.gcount());
                if (got == 0) {
                    return fail(ErrorCode::Format, "the archive is cut short");
                }
                m_stream.next_in = reinterpret_cast<Bytef*>(m_input.data());
                m_stream.avail_in = static_cast<uInt>(got);
            }
            m_stream.next_out = reinterpret_cast<Bytef*>(out.data() + produced);
            m_stream.avail_out = static_cast<uInt>(out.size() - produced);
            const uInt before = m_stream.avail_out;
            const int ret = inflate(&m_stream, Z_NO_FLUSH);
            produced += before - m_stream.avail_out;
            if (ret == Z_STREAM_END) {
                // Another gzip member may follow (concatenated archives)
                if (m_stream.avail_in == 0 && m_file.peek() == std::char_traits<char>::eof()) {
                    m_ended = true;
                } else {
                    inflateReset(&m_stream);
                }
            } else if (ret != Z_OK && ret != Z_BUF_ERROR) {
                return fail(ErrorCode::Format, "the archive's compressed data is damaged (zlib error {})", ret);
            }
        }
        return produced;
    }

private:
    Expected<void> start()
    {
        m_started = true;
        std::array<char, 2> magic{};
        m_file.read(magic.data(), magic.size());
        const auto got = static_cast<std::size_t>(m_file.gcount());
        m_gzip = got == 2 && static_cast<unsigned char>(magic[0]) == 0x1f && static_cast<unsigned char>(magic[1]) == 0x8b;
        if (!m_gzip) {
            for (std::size_t i = 0; i < got; ++i) {
                m_bufferedPlain.push_back(static_cast<std::byte>(magic[i]));
            }
            m_file.clear();
            return {};
        }
        m_input[0] = static_cast<std::byte>(magic[0]);
        m_input[1] = static_cast<std::byte>(magic[1]);
        m_stream = z_stream{};
        m_stream.next_in = reinterpret_cast<Bytef*>(m_input.data());
        m_stream.avail_in = 2;
        // MAX_WBITS + 16 selects the gzip wrapper
        if (inflateInit2(&m_stream, MAX_WBITS + 16) != Z_OK) {
            return fail(ErrorCode::Format, "cannot start decompressing the archive");
        }
        m_inflating = true;
        return {};
    }

    std::ifstream m_file;
    std::vector<std::byte> m_input;
    std::vector<std::byte> m_bufferedPlain;
    std::size_t m_plainOffset = 0;
    z_stream m_stream{};
    bool m_started = false;
    bool m_gzip = false;
    bool m_inflating = false;
    bool m_ended = false;
};

/** Reads exactly out.size() bytes; false at a clean end before the first byte. */
Expected<bool> read_exact(ArchiveSource& source, std::span<std::byte> out)
{
    std::size_t filled = 0;
    while (filled < out.size()) {
        auto got = source.read(out.subspan(filled));
        if (!got) {
            return std::unexpected(got.error());
        }
        if (*got == 0) {
            if (filled == 0) {
                return false;
            }
            return fail(ErrorCode::Format, "the archive is cut short");
        }
        filled += *got;
    }
    return true;
}

Expected<void> skip(ArchiveSource& source, std::uint64_t bytes)
{
    std::array<std::byte, kBlock * 16> sink{};
    while (bytes > 0) {
        const auto take = static_cast<std::size_t>(std::min<std::uint64_t>(bytes, sink.size()));
        auto read = read_exact(source, std::span(sink).first(take));
        if (!read) {
            return std::unexpected(read.error());
        }
        if (!*read) {
            return fail(ErrorCode::Format, "the archive is cut short");
        }
        bytes -= take;
    }
    return {};
}

std::uint64_t padding_of(std::uint64_t size)
{
    return (kBlock - (size % kBlock)) % kBlock;
}

/** A NUL-terminated text field of a header. */
std::string field_text(std::span<const std::byte> header, std::size_t offset, std::size_t length)
{
    std::string text;
    for (std::size_t i = offset; i < offset + length; ++i) {
        const auto c = std::to_integer<char>(header[i]);
        if (c == '\0') {
            break;
        }
        text.push_back(c);
    }
    return text;
}

/** A numeric field: octal digits, or base-256 when its first byte has the high bit set (GNU). */
std::optional<std::uint64_t> field_number(std::span<const std::byte> header, std::size_t offset, std::size_t length)
{
    if ((std::to_integer<unsigned>(header[offset]) & 0x80U) != 0) {
        std::uint64_t value = 0;
        for (std::size_t i = offset + 1; i < offset + length; ++i) {
            value = (value << 8) | std::to_integer<std::uint64_t>(header[i]);
        }
        return value;
    }
    std::uint64_t value = 0;
    bool digits = false;
    for (std::size_t i = offset; i < offset + length; ++i) {
        const auto c = std::to_integer<char>(header[i]);
        if (c >= '0' && c <= '7') {
            value = (value * 8) + static_cast<std::uint64_t>(c - '0');
            digits = true;
        } else if (c == ' ' || c == '\0') {
            if (digits) {
                break;
            }
        } else {
            return std::nullopt;
        }
    }
    return value;
}

bool checksum_matches(std::span<const std::byte> header)
{
    const std::optional<std::uint64_t> stored = field_number(header, 148, 8);
    if (!stored) {
        return false;
    }
    std::uint64_t unsignedSum = 0;
    std::int64_t signedSum = 0;
    for (std::size_t i = 0; i < kBlock; ++i) {
        const bool inField = i >= 148 && i < 156;
        const auto byte = inField ? static_cast<unsigned char>(' ') : std::to_integer<unsigned char>(header[i]);
        unsignedSum += byte;
        signedSum += static_cast<signed char>(byte);
    }
    return *stored == unsignedSum || static_cast<std::int64_t>(*stored) == signedSum;
}

/** The parts of a path inside the archive: no absolute path, drive, backslash or "..". */
Expected<std::vector<std::string>> path_parts(std::string_view name)
{
    if (name.empty() || name.front() == '/' || name.find('\\') != std::string_view::npos || name.find(':') != std::string_view::npos) {
        return fail(ErrorCode::Format, "the archive holds the path '{}', which would leave the destination", name);
    }
    std::vector<std::string> parts;
    for (const std::string& part : split(name, '/', true)) {
        if (part == ".") {
            continue;
        }
        if (part == "..") {
            return fail(ErrorCode::Format, "the archive holds the path '{}', which would leave the destination", name);
        }
        parts.push_back(part);
    }
    return parts;
}

std::filesystem::path join_parts(const std::filesystem::path& root, const std::vector<std::string>& parts)
{
    std::filesystem::path out = root;
    for (const std::string& part : parts) {
        out /= path_from_utf8(part);
    }
    return out;
}

/** Whether a link at @p link_parts pointing to @p target stays inside the destination. */
bool link_stays_inside(const std::vector<std::string>& link_parts, std::string_view target)
{
    if (target.empty() || target.front() == '/' || target.find('\\') != std::string_view::npos || target.find(':') != std::string_view::npos) {
        return false;
    }
    std::vector<std::string> resolved(link_parts.begin(), link_parts.end() - 1);
    for (const std::string& part : split(target, '/', true)) {
        if (part == ".") {
            continue;
        }
        if (part == "..") {
            if (resolved.empty()) {
                return false;
            }
            resolved.pop_back();
        } else {
            resolved.push_back(part);
        }
    }
    return true;
}

/** Parses the records "<length> <key>=<value>\n" of a pax extended header. */
void parse_pax(std::string_view data, std::optional<std::string>& path, std::optional<std::string>& link, std::optional<std::uint64_t>& size)
{
    while (!data.empty()) {
        const std::size_t space = data.find(' ');
        if (space == std::string_view::npos) {
            return;
        }
        const std::optional<int> length = to_int(data.substr(0, space));
        if (!length || *length <= static_cast<int>(space) || static_cast<std::size_t>(*length) > data.size()) {
            return;
        }
        std::string_view record = data.substr(space + 1, static_cast<std::size_t>(*length) - space - 1);
        if (!record.empty() && record.back() == '\n') {
            record.remove_suffix(1);
        }
        if (const std::size_t equals = record.find('='); equals != std::string_view::npos) {
            const std::string_view key = record.substr(0, equals);
            const std::string_view value = record.substr(equals + 1);
            if (key == "path") {
                path = std::string(value);
            } else if (key == "linkpath") {
                link = std::string(value);
            } else if (key == "size") {
                if (const std::optional<double> number = to_double(value); number && *number >= 0.0) {
                    size = static_cast<std::uint64_t>(*number);
                }
            }
        }
        data.remove_prefix(static_cast<std::size_t>(*length));
    }
}

Expected<std::string> read_text_entry(ArchiveSource& source, std::uint64_t size)
{
    constexpr std::uint64_t kLimit = 1024 * 1024;
    if (size > kLimit) {
        return fail(ErrorCode::Format, "the archive holds an extended header of {} bytes", size);
    }
    std::vector<std::byte> data(static_cast<std::size_t>(size));
    if (auto read = read_exact(source, data); !read || !*read) {
        return read ? fail(ErrorCode::Format, "the archive is cut short") : std::unexpected(read.error());
    }
    if (auto skipped = skip(source, padding_of(size)); !skipped) {
        return std::unexpected(skipped.error());
    }
    std::string text(data.size(), '\0');
    std::ranges::transform(data, text.begin(), [](std::byte b) { return std::to_integer<char>(b); });
    while (!text.empty() && text.back() == '\0') {
        text.pop_back();
    }
    return text;
}

/** Removes what is at @p path (a file or a link, never a folder's content through a link). */
void remove_entry(const std::filesystem::path& path)
{
    std::error_code ec;
    const std::filesystem::file_status status = std::filesystem::symlink_status(path, ec);
    if (!ec && std::filesystem::exists(status) && !std::filesystem::is_directory(status)) {
        std::filesystem::remove(path, ec);
    }
}

void apply_mode([[maybe_unused]] const std::filesystem::path& path, [[maybe_unused]] std::uint64_t mode)
{
#if !defined(_WIN32)
    if (mode != 0) {
        std::error_code ec;
        std::filesystem::permissions(path, static_cast<std::filesystem::perms>(mode & 0777U), ec);
    }
#endif
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<TarExtraction> mne::extract_tar_gz(const std::filesystem::path& archive, const std::filesystem::path& destination, const std::function<bool()>& cancelled)
{
    ArchiveSource source(archive);
    if (!source.is_open()) {
        return fail(ErrorCode::Io, "cannot open {}", utf8_from_path(archive));
    }
    std::error_code ec;
    std::filesystem::create_directories(destination, ec);
    if (ec) {
        return fail(ErrorCode::Io, "cannot create {}: {}", utf8_from_path(destination), ec.message());
    }
    const auto in_archive = [&archive](const Error& error) {
        return std::unexpected(Error(error.code, std::format("{}: {}", utf8_from_path(archive), error.what())));
    };

    TarExtraction result;
    std::optional<std::string> nextPath;
    std::optional<std::string> nextLink;
    std::optional<std::uint64_t> nextSize;
    std::array<std::byte, kBlock> header{};
    std::vector<std::byte> chunk(kChunk);
    while (true) {
        if (cancelled && cancelled()) {
            return fail(ErrorCode::Cancelled, "unpacking {} was cancelled", utf8_from_path(archive));
        }
        auto read = read_exact(source, header);
        if (!read) {
            return in_archive(read.error());
        }
        if (!*read) {
            break;
        }
        if (std::ranges::all_of(header, [](std::byte b) { return b == std::byte{0}; })) {
            // The end: two zero blocks (one is enough; some writers stop there)
            break;
        }
        if (!checksum_matches(header)) {
            return in_archive(Error(ErrorCode::Format, "a header's checksum does not match"));
        }
        const char type = std::to_integer<char>(header[156]);
        const std::optional<std::uint64_t> headerSize = field_number(header, 124, 12);
        const std::optional<std::uint64_t> mode = field_number(header, 100, 8);
        if (!headerSize || !mode) {
            return in_archive(Error(ErrorCode::Format, "a header holds no valid size or mode"));
        }
        const std::uint64_t size = nextSize.value_or(*headerSize);
        if (type == 'x' || type == 'g' || type == 'L' || type == 'K') {
            auto text = read_text_entry(source, size);
            if (!text) {
                return in_archive(text.error());
            }
            if (type == 'x') {
                parse_pax(*text, nextPath, nextLink, nextSize);
            } else if (type == 'L') {
                nextPath = *text;
            } else if (type == 'K') {
                nextLink = *text;
            }
            continue;
        }

        std::string name = nextPath.value_or(std::string());
        if (!nextPath) {
            const std::string prefix = field_text(header, 345, 155);
            name = field_text(header, 0, 100);
            if (!prefix.empty() && field_text(header, 257, 5) == "ustar") {
                name = prefix + "/" + name;
            }
        }
        const std::string linkName = nextLink.value_or(field_text(header, 157, 100));
        nextPath.reset();
        nextLink.reset();
        nextSize.reset();

        auto parts = path_parts(name);
        if (!parts) {
            return in_archive(parts.error());
        }
        const std::filesystem::path target = join_parts(destination, *parts);
        if (parts->empty()) {
            // The archive's root, "./"
            if (auto skipped = skip(source, size + padding_of(size)); !skipped) {
                return in_archive(skipped.error());
            }
            continue;
        }
        std::filesystem::create_directories(target.parent_path(), ec);

        switch (type) {
            case '5': {
                remove_entry(target);
                std::filesystem::create_directories(target, ec);
                if (ec) {
                    return fail(ErrorCode::Io, "cannot create {}: {}", utf8_from_path(target), ec.message());
                }
                ++result.folders;
                if (auto skipped = skip(source, size + padding_of(size)); !skipped) {
                    return in_archive(skipped.error());
                }
                break;
            }
            case '0':
            case '7':
            case '\0': {
                remove_entry(target);
                std::ofstream out(target, std::ios::binary | std::ios::trunc);
                if (!out) {
                    return fail(ErrorCode::Io, "cannot write {}", utf8_from_path(target));
                }
                std::uint64_t remaining = size;
                while (remaining > 0) {
                    const auto take = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, chunk.size()));
                    auto data = read_exact(source, std::span(chunk).first(take));
                    if (!data || !*data) {
                        return in_archive(data ? Error(ErrorCode::Format, "the archive is cut short") : data.error());
                    }
                    out.write(reinterpret_cast<const char*>(chunk.data()), static_cast<std::streamsize>(take));
                    if (!out) {
                        return fail(ErrorCode::Io, "cannot write {}", utf8_from_path(target));
                    }
                    remaining -= take;
                    if (cancelled && cancelled()) {
                        return fail(ErrorCode::Cancelled, "unpacking {} was cancelled", utf8_from_path(archive));
                    }
                }
                out.close();
                apply_mode(target, *mode);
                ++result.files;
                result.bytes += size;
                if (auto skipped = skip(source, padding_of(size)); !skipped) {
                    return in_archive(skipped.error());
                }
                break;
            }
            case '2': {
                if (!link_stays_inside(*parts, linkName)) {
                    return in_archive(Error(ErrorCode::Format, std::format("the link {} points to '{}', outside the destination", name, linkName)));
                }
                remove_entry(target);
                std::filesystem::create_symlink(path_from_utf8(linkName), target, ec);
                if (ec) {
                    // Windows without the privilege to make links: a copy of what the link points to, if it is there
                    std::error_code copyError;
                    std::filesystem::copy(target.parent_path() / path_from_utf8(linkName), target, std::filesystem::copy_options::recursive, copyError);
                    if (copyError) {
                        return fail(ErrorCode::Io, "cannot create the link {}: {}", utf8_from_path(target), ec.message());
                    }
                }
                ++result.files;
                if (auto skipped = skip(source, size + padding_of(size)); !skipped) {
                    return in_archive(skipped.error());
                }
                break;
            }
            case '1': {
                auto sourceParts = path_parts(linkName);
                if (!sourceParts || sourceParts->empty()) {
                    return in_archive(Error(ErrorCode::Format, std::format("the hard link {} points to '{}', outside the destination", name, linkName)));
                }
                const std::filesystem::path linked = join_parts(destination, *sourceParts);
                remove_entry(target);
                std::filesystem::create_hard_link(linked, target, ec);
                if (ec) {
                    std::error_code copyError;
                    std::filesystem::copy_file(linked, target, std::filesystem::copy_options::overwrite_existing, copyError);
                    if (copyError) {
                        return fail(ErrorCode::Io, "cannot create the hard link {}: {}", utf8_from_path(target), copyError.message());
                    }
                }
                ++result.files;
                if (auto skipped = skip(source, size + padding_of(size)); !skipped) {
                    return in_archive(skipped.error());
                }
                break;
            }
            default:
                return in_archive(Error(ErrorCode::Format, std::format("the entry {} is of type '{}', which is not unpacked", name, type)));
        }
    }
    return result;
}
