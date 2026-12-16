//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     byte_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of @ref mne::MemoryByteStream, @ref mne::FileByteStream and the file and zlib helpers.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "byte_stream.h"
#include "string_utils.h"

#include <zlib.h>

#ifdef _WIN32
#include <io.h>
#include <share.h>
// std::min and std::max of this file, not the macros of windows.h
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <system_error>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

bool seekFile(std::FILE* file, std::uint64_t position)
{
#ifdef _WIN32
    return _fseeki64(file, static_cast<long long>(position), SEEK_SET) == 0;
#else
    return fseeko(file, static_cast<off_t>(position), SEEK_SET) == 0;
#endif
}

/** Sets the length of the open @p file; through its path, Windows refuses while the file is open. */
bool truncateFile(std::FILE* file, std::uint64_t size)
{
#ifdef _WIN32
    return _chsize_s(_fileno(file), static_cast<long long>(size)) == 0;
#else
    return ftruncate(fileno(file), static_cast<off_t>(size)) == 0;
#endif
}

//=============================================================================================================

std::FILE* openFile(const std::filesystem::path& path, FileByteStream::Mode mode)
{
#ifdef _WIN32
    const auto* flags = mode == FileByteStream::Mode::Read ? L"rb" : (mode == FileByteStream::Mode::Write ? L"w+b" : L"r+b");
    // Shared like a POSIX file: _wfopen_s would lock out every other handle, so a second reader of the same FIFF
    // file, or a QFile or QTemporaryFile that holds it, could not open it
    return _wfsopen(path.c_str(), flags, _SH_DENYNO);
#else
    const auto* flags = mode == FileByteStream::Mode::Read ? "rb" : (mode == FileByteStream::Mode::Write ? "w+b" : "r+b");
    return std::fopen(path.c_str(), flags);
#endif
}

/**
 * The whole content of @p path. On Windows the file is opened with every sharing mode, delete included, so that a
 * writer can replace it (write a temporary file, rename it over) while it is read, as on POSIX systems.
 */
Expected<std::vector<std::byte>> read_whole_file(const std::filesystem::path& path)
{
#ifdef _WIN32
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected(Error(ErrorCode::Io, std::format("cannot open {}", utf8_from_path(path))));
    }
    std::vector<std::byte> content;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(handle, &size) != 0 && size.QuadPart >= 0;
    if (ok) {
        content.resize(static_cast<std::size_t>(size.QuadPart));
        std::size_t done = 0;
        while (ok && done < content.size()) {
            const DWORD wanted = static_cast<DWORD>(std::min<std::size_t>(content.size() - done, 1u << 30));
            DWORD got = 0;
            ok = ReadFile(handle, content.data() + done, wanted, &got, nullptr) != 0 && got > 0;
            done += got;
        }
    }
    CloseHandle(handle);
    if (!ok) {
        return std::unexpected(Error(ErrorCode::Io, std::format("cannot read {}", utf8_from_path(path))));
    }
    return content;
#else
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        return std::unexpected(Error(ErrorCode::Io, std::format("cannot open {}", utf8_from_path(path))));
    }
    std::vector<std::byte> content(static_cast<std::size_t>(std::max<std::streamoff>(file.tellg(), 0)));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(content.data()), static_cast<std::streamsize>(content.size()))) {
        return std::unexpected(Error(ErrorCode::Io, std::format("cannot read {}", utf8_from_path(path))));
    }
    return content;
#endif
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MemoryByteStream::MemoryByteStream(std::vector<std::byte> data)
: m_data(std::move(data))
{
}

//=============================================================================================================

std::size_t MemoryByteStream::read(void* data, std::size_t bytes)
{
    const std::size_t n = std::min(bytes, m_data.size() - m_pos);
    if (n > 0) {
        std::memcpy(data, m_data.data() + m_pos, n);
        m_pos += n;
    }
    return n;
}

//=============================================================================================================

std::size_t MemoryByteStream::write(const void* data, std::size_t bytes)
{
    if (bytes == 0) {
        return 0;
    }
    if (m_pos + bytes > m_data.size()) {
        m_data.resize(m_pos + bytes);
    }
    std::memcpy(m_data.data() + m_pos, data, bytes);
    m_pos += bytes;
    return bytes;
}

//=============================================================================================================

bool MemoryByteStream::seek(std::uint64_t position)
{
    if (position > m_data.size()) {
        return false;
    }
    m_pos = static_cast<std::size_t>(position);
    return true;
}

//=============================================================================================================

std::uint64_t MemoryByteStream::pos() const
{
    return m_pos;
}

//=============================================================================================================

std::uint64_t MemoryByteStream::size() const
{
    return m_data.size();
}

//=============================================================================================================

std::unique_ptr<FileByteStream> FileByteStream::open(const std::filesystem::path& path, Mode mode)
{
    std::FILE* file = openFile(path, mode);
    if (!file) {
        return nullptr;
    }
    std::unique_ptr<FileByteStream> stream(new FileByteStream(file, mode, path));
    std::error_code ec;
    const std::uintmax_t bytes = std::filesystem::file_size(path, ec);
    stream->m_size = ec ? 0 : static_cast<std::uint64_t>(bytes);
    return stream;
}

//=============================================================================================================

FileByteStream::FileByteStream(std::FILE* file, Mode mode, std::filesystem::path path)
: m_file(file)
, m_mode(mode)
, m_path(std::move(path))
{
}

//=============================================================================================================

FileByteStream::~FileByteStream()
{
    close();
}

//=============================================================================================================

void FileByteStream::close()
{
    if (m_file) {
        std::fclose(m_file);
        m_file = nullptr;
    }
}

//=============================================================================================================

void FileByteStream::switch_direction(bool writing)
{
    if (writing != m_lastWrite) {
        seekFile(m_file, m_pos);
        m_lastWrite = writing;
    }
}

//=============================================================================================================

std::size_t FileByteStream::read(void* data, std::size_t bytes)
{
    if (!m_file) {
        return 0;
    }
    switch_direction(false);
    const std::size_t n = std::fread(data, 1, bytes, m_file);
    m_pos += n;
    return n;
}

//=============================================================================================================

std::size_t FileByteStream::write(const void* data, std::size_t bytes)
{
    if (!m_file || m_mode == Mode::Read || bytes == 0) {
        return 0;
    }
    switch_direction(true);
    const std::size_t n = std::fwrite(data, 1, bytes, m_file);
    m_pos += n;
    m_size = std::max(m_size, m_pos);
    return n;
}

//=============================================================================================================

bool FileByteStream::seek(std::uint64_t position)
{
    if (!m_file || position > m_size || !seekFile(m_file, position)) {
        return false;
    }
    m_pos = position;
    return true;
}

//=============================================================================================================

std::uint64_t FileByteStream::pos() const
{
    return m_pos;
}

//=============================================================================================================

std::uint64_t FileByteStream::size() const
{
    return m_size;
}

//=============================================================================================================

bool FileByteStream::is_open() const
{
    return m_file != nullptr;
}

//=============================================================================================================

bool FileByteStream::reopen()
{
    if (m_file)
        return true;
    // A written file is opened for update, so reopening does not truncate it
    m_file = openFile(m_path, m_mode == Mode::Read ? Mode::Read : Mode::ReadWrite);
    if (!m_file)
        return false;
    std::error_code ec;
    const std::uintmax_t bytes = std::filesystem::file_size(m_path, ec);
    m_size = ec ? 0 : static_cast<std::uint64_t>(bytes);
    m_pos = 0;
    m_lastWrite = false;
    return true;
}

//=============================================================================================================

bool FileByteStream::flush()
{
    return m_file && std::fflush(m_file) == 0;
}

//=============================================================================================================

bool FileByteStream::resize(std::uint64_t size)
{
    if (!m_file || m_mode == Mode::Read || !flush()) {
        return false;
    }
    if (!truncateFile(m_file, size)) {
        return false;
    }
    m_size = size;
    m_lastWrite = false;
    const std::uint64_t position = std::min(m_pos, size);
    if (!seekFile(m_file, position)) {
        return false;
    }
    m_pos = position;
    return true;
}

//=============================================================================================================

Expected<std::vector<std::byte>> mne::read_file_bytes(const std::filesystem::path& path, Compression compression)
{
    auto read = read_whole_file(path);
    if (!read) {
        return std::unexpected(read.error());
    }
    std::vector<std::byte> content = std::move(*read);
    if (compression == Compression::None) {
        return content;
    }

    const auto damaged = [&path](int code) {
        return std::unexpected(Error(ErrorCode::Format, std::format("cannot decompress {} (zlib error {})", utf8_from_path(path), code)));
    };
    z_stream strm = {};
    // MAX_WBITS + 16 selects the gzip wrapper
    if (inflateInit2(&strm, MAX_WBITS + 16) != Z_OK) {
        return damaged(Z_MEM_ERROR);
    }
    std::size_t consumed = 0;

    // Gzip stores the uncompressed size modulo 2^32 in its last four bytes; it is a good first guess
    std::size_t guess = 256 * 1024;
    if (content.size() >= 18) {
        const auto* tail = reinterpret_cast<const unsigned char*>(content.data() + content.size() - 4);
        const std::size_t isize = tail[0] | (tail[1] << 8) | (tail[2] << 16) | (std::size_t{tail[3]} << 24);
        // Deflate expands at most 1032:1, which bounds what a damaged trailer can make us allocate
        guess = std::clamp<std::size_t>(isize, guess, content.size() * 1032);
    }
    std::vector<std::byte> raw(guess);
    std::size_t used = 0;
    int ret = Z_OK;
    do {
        if (used == raw.size()) {
            raw.resize(raw.size() * 2);
        }
        // zlib counts in uInt: a file beyond 4 GiB goes in pieces
        strm.next_in = reinterpret_cast<Bytef*>(content.data() + consumed);
        strm.avail_in = static_cast<uInt>(std::min<std::size_t>(content.size() - consumed, 1u << 30));
        strm.next_out = reinterpret_cast<Bytef*>(raw.data() + used);
        strm.avail_out = static_cast<uInt>(std::min<std::size_t>(raw.size() - used, 1u << 30));
        const uInt inBefore = strm.avail_in;
        const uInt before = strm.avail_out;
        ret = inflate(&strm, Z_NO_FLUSH);
        consumed += inBefore - strm.avail_in;
        used += before - strm.avail_out;
        // With all input consumed and output room left, a stream that has not ended is cut short
        const bool truncated = ret != Z_STREAM_END && consumed == content.size() && strm.avail_out > 0;
        if (ret == Z_STREAM_ERROR || ret == Z_DATA_ERROR || ret == Z_MEM_ERROR || ret == Z_NEED_DICT || truncated) {
            inflateEnd(&strm);
            return damaged(truncated ? Z_BUF_ERROR : ret);
        }
    } while (ret != Z_STREAM_END);
    inflateEnd(&strm);
    raw.resize(used);
    return raw;
}

//=============================================================================================================

std::vector<std::byte> mne::deflate_compress(std::span<const std::byte> data, int level)
{
    z_stream strm = {};
    if (deflateInit(&strm, std::clamp(level, 0, 9)) != Z_OK) {
        return {};
    }
    // zlib counts in uInt, and its totals are uLong, 32 bits on Windows: buffers beyond 4 GiB go in pieces and the
    // bytes are counted here
    constexpr std::size_t kPiece = std::size_t{1} << 30;
    std::vector<std::byte> out(deflateBound(&strm, static_cast<uLong>(std::min(data.size(), kPiece))));
    std::size_t consumed = 0;
    std::size_t produced = 0;
    int ret = Z_OK;
    do {
        if (produced == out.size()) {
            out.resize(out.size() * 2 + 64);
        }
        const std::size_t piece = std::min(data.size() - consumed, kPiece);
        strm.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data.data() + consumed));
        strm.avail_in = static_cast<uInt>(piece);
        strm.next_out = reinterpret_cast<Bytef*>(out.data() + produced);
        strm.avail_out = static_cast<uInt>(std::min<std::size_t>(out.size() - produced, kPiece));
        const uInt inBefore = strm.avail_in;
        const uInt outBefore = strm.avail_out;
        const bool last = consumed + piece == data.size();
        ret = deflate(&strm, last ? Z_FINISH : Z_NO_FLUSH);
        consumed += inBefore - strm.avail_in;
        produced += outBefore - strm.avail_out;
    } while (ret == Z_OK || ret == Z_BUF_ERROR);
    out.resize(produced);
    deflateEnd(&strm);
    return ret == Z_STREAM_END ? out : std::vector<std::byte>{};
}

//=============================================================================================================

Expected<std::vector<std::byte>> mne::deflate_decompress(std::span<const std::byte> data, std::size_t expectedSize, std::size_t maxSize)
{
    const auto damaged = [](int code) {
        return std::unexpected(Error(ErrorCode::Format, std::format("the deflate stream is damaged (zlib error {})", code)));
    };
    z_stream strm = {};
    if (inflateInit(&strm) != Z_OK) {
        return damaged(Z_MEM_ERROR);
    }
    // The expected size comes from a file and may be damaged: up front at most what deflate can expand the input to
    // (1032:1) and at most 64 MiB, more as the stream produces it. Windows commits what is allocated, where macOS and
    // Linux overcommit, so a damaged size must not allocate gigabytes the stream never fills
    constexpr std::size_t kUpFront = std::size_t{64} << 20;
    const std::size_t reachable = std::min(data.size(), kUpFront / 1032) * 1032 + 1024;
    std::vector<std::byte> raw(std::min({std::max<std::size_t>(expectedSize, 4096), std::max<std::size_t>(maxSize, 1), reachable, kUpFront}));
    std::size_t used = 0;
    std::size_t consumed = 0;
    int ret = Z_OK;
    do {
        if (used == raw.size()) {
            if (raw.size() >= maxSize) {
                inflateEnd(&strm);
                return std::unexpected(Error(ErrorCode::Format, std::format("the deflate stream inflates beyond {} bytes", maxSize)));
            }
            raw.resize(std::min(raw.size() * 2, maxSize));
        }
        strm.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data.data() + consumed));
        strm.avail_in = static_cast<uInt>(std::min<std::size_t>(data.size() - consumed, std::numeric_limits<uInt>::max()));
        strm.next_out = reinterpret_cast<Bytef*>(raw.data() + used);
        strm.avail_out = static_cast<uInt>(std::min<std::size_t>(raw.size() - used, std::numeric_limits<uInt>::max()));
        const uInt inBefore = strm.avail_in;
        const uInt outBefore = strm.avail_out;
        ret = inflate(&strm, Z_NO_FLUSH);
        consumed += inBefore - strm.avail_in;
        used += outBefore - strm.avail_out;
        // With all input consumed and output room left, a stream that has not ended is cut short
        const bool truncated = ret != Z_STREAM_END && consumed == data.size() && strm.avail_out > 0;
        if (ret == Z_STREAM_ERROR || ret == Z_DATA_ERROR || ret == Z_MEM_ERROR || ret == Z_NEED_DICT || truncated) {
            inflateEnd(&strm);
            return damaged(truncated ? Z_BUF_ERROR : ret);
        }
    } while (ret != Z_STREAM_END);
    inflateEnd(&strm);
    raw.resize(used);
    return raw;
}

//=============================================================================================================

Expected<std::string> mne::read_text_file(const std::filesystem::path& path)
{
    auto read = read_whole_file(path);
    if (!read) {
        return std::unexpected(read.error());
    }
    return std::string(reinterpret_cast<const char*>(read->data()), read->size());
}

//=============================================================================================================

Expected<void> mne::write_text_file(const std::filesystem::path& path, std::string_view text)
{
    return write_file_bytes(path, std::as_bytes(std::span(text)));
}

//=============================================================================================================

Expected<void> mne::write_file_bytes(const std::filesystem::path& path, std::span<const std::byte> data)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file || !file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size())) || !file.flush()) {
        return std::unexpected(Error(ErrorCode::Io, std::format("cannot write {}", utf8_from_path(path))));
    }
    return {};
}
