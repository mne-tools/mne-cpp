//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_byte_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests the endian helpers and byte streams, against the closed form of the byte orders (the reference
 *           QDataStream was before the test left Qt Test, TASK 26).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/endian.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

constexpr int kBenchValues = 1 << 20;

/** The unsigned integer with the bits of a value of type @p T. */
template<typename T>
using Bits = std::conditional_t<sizeof(T) == 2, std::uint16_t, std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>>;

/** Appends the bytes of @p value, the most significant first (big-endian) or last. */
template<typename T>
void append(std::vector<std::byte>& out, T value, bool bigEndian)
{
    const auto bits = std::bit_cast<Bits<T>>(value);
    for (std::size_t k = 0; k < sizeof(T); ++k) {
        const std::size_t shift = 8 * (bigEndian ? sizeof(T) - 1 - k : k);
        out.push_back(static_cast<std::byte>((bits >> shift) & 0xFFu));
    }
}

/** The value of type @p T whose bytes, the most significant first, start at @p bytes. */
template<typename T>
T from_big_endian_bytes(const std::byte* bytes)
{
    Bits<T> bits = 0;
    for (std::size_t k = 0; k < sizeof(T); ++k) {
        bits = static_cast<Bits<T>>((bits << 8) | std::to_integer<Bits<T>>(bytes[k]));
    }
    return std::bit_cast<T>(bits);
}

/** The bytes of @p values in FIFF's byte order (big-endian), the reference for every big-endian check. */
std::vector<std::byte> referenceBigEndian(const std::vector<std::int32_t>& ints, const std::vector<float>& floats, const std::vector<double>& doubles)
{
    std::vector<std::byte> bytes;
    for (const std::int32_t v : ints) {
        append(bytes, v, true);
    }
    for (const float v : floats) {
        append(bytes, v, true);
    }
    for (const double v : doubles) {
        append(bytes, v, true);
    }
    return bytes;
}

std::vector<std::byte> readAll(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(content.size());
    std::memcpy(bytes.data(), content.data(), content.size());
    return bytes;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestUtilsByteStream
 *
 * @brief Tests ByteSwap helpers, MemoryByteStream and FileByteStream.
 */
class TestUtilsByteStream
{
public:
    void byteSwapReversesBytes();
    void bigEndianMatchesQDataStream();
    void readsWhatQDataStreamWrote();
    void readsWhatQDataStreamWroteLittleEndian();
    void arraysSwapInPlace();
    void memoryStreamSeeksAndReportsShortReads();
    void memoryStreamOverwritesAndGrows();
    void fileStreamRoundTripAndModes();
    void fileStreamFailsOnMissingFile();
    void fileStreamCloseWritesAndEnds();
    void fileStreamResizesTheFileItHasOpen();
    void readFileBytesPlainAndGzip();
    void deflateRoundTripAndLimits();
    void textFilesRoundTripExactly();
    void benchmarkReadBigEndianFloats_data();
    void benchmarkReadBigEndianFloats();
};

//=============================================================================================================

void TestUtilsByteStream::byteSwapReversesBytes()
{
    static_assert(byte_swap(std::uint16_t{0x1234}) == 0x3412);
    static_assert(byte_swap(std::uint32_t{0x12345678}) == 0x78563412);
    static_assert(byte_swap(std::uint64_t{0x0102030405060708}) == 0x0807060504030201);
    static_assert(byte_swap(std::int8_t{-5}) == -5);
    MNE_COMPARE(byte_swap(std::int16_t{-2}), std::int16_t{-257});
    MNE_COMPARE(byte_swap(byte_swap(-123456789)), -123456789);
    MNE_COMPARE(byte_swap(byte_swap(3.25f)), 3.25f);
    MNE_COMPARE(byte_swap(byte_swap(-1.0e300)), -1.0e300);
    MNE_VERIFY(std::isnan(byte_swap(byte_swap(std::numeric_limits<double>::quiet_NaN()))));

    MNE_COMPARE(from_big_endian(to_big_endian(std::int64_t{-42})), std::int64_t{-42});
    std::uint32_t big = to_big_endian(std::uint32_t{0x01020304});
    unsigned char raw[4];
    std::memcpy(raw, &big, 4);
    MNE_COMPARE(raw[0], static_cast<unsigned char>(0x01));
    MNE_COMPARE(raw[3], static_cast<unsigned char>(0x04));
}

//=============================================================================================================

void TestUtilsByteStream::bigEndianMatchesQDataStream()
{
    const std::vector<std::int32_t> ints = {0, 1, -1, 101, std::numeric_limits<std::int32_t>::min()};
    const std::vector<float> floats = {0.0f, -2.5f, 1.0e-30f, std::numeric_limits<float>::infinity()};
    const std::vector<double> doubles = {3.141592653589793, -0.0, 1.0e300};

    MemoryByteStream stream;
    for (const std::int32_t v : ints) {
        MNE_VERIFY(stream.write_big_endian(v));
    }
    MNE_VERIFY(stream.write_big_endian(floats.data(), floats.size()));
    MNE_VERIFY(stream.write_big_endian(doubles.data(), doubles.size()));

    MNE_COMPARE(stream.data(), referenceBigEndian(ints, floats, doubles));
    MNE_COMPARE(stream.size(), std::uint64_t(5 * 4 + 4 * 4 + 3 * 8));
}

//=============================================================================================================

void TestUtilsByteStream::readsWhatQDataStreamWrote()
{
    const std::vector<std::int32_t> ints = {7, -300000};
    const std::vector<float> floats = {1.5f, -0.125f};
    const std::vector<double> doubles = {2.0e-9};
    MemoryByteStream stream(referenceBigEndian(ints, floats, doubles));

    std::int32_t i0 = 0;
    std::int32_t i1 = 0;
    MNE_VERIFY(stream.read_big_endian(i0) && stream.read_big_endian(i1));
    MNE_COMPARE(i0, 7);
    MNE_COMPARE(i1, -300000);
    float f[2] = {};
    MNE_VERIFY(stream.read_big_endian(f, 2));
    MNE_COMPARE(f[0], 1.5f);
    MNE_COMPARE(f[1], -0.125f);
    double d = 0.0;
    MNE_VERIFY(stream.read_big_endian(d));
    MNE_COMPARE(d, 2.0e-9);
    MNE_VERIFY(stream.at_end());
    MNE_VERIFY(!stream.read_big_endian(d));
}

//=============================================================================================================

void TestUtilsByteStream::readsWhatQDataStreamWroteLittleEndian()
{
    std::vector<std::byte> buffer;
    append(buffer, std::int16_t(-2), false);
    append(buffer, std::int32_t(70000), false);
    append(buffer, 1.5f, false);
    MemoryByteStream stream(buffer);

    std::int16_t i16 = 0;
    MNE_VERIFY(stream.read_little_endian(i16));
    MNE_COMPARE(i16, std::int16_t{-2});
    MNE_COMPARE(from_little_endian(to_little_endian(std::int32_t{70000})), 70000);
    std::int32_t i32 = 0;
    MNE_VERIFY(stream.read_little_endian(&i32, 1));
    MNE_COMPARE(i32, 70000);
    float f = 0.0f;
    MNE_VERIFY(stream.read_little_endian(f));
    MNE_COMPARE(f, 1.5f);
    MNE_VERIFY(!stream.read_little_endian(f));
}

//=============================================================================================================

void TestUtilsByteStream::arraysSwapInPlace()
{
    std::vector<std::int16_t> values = {0x0102, 0x0304, -1};
    byte_swap_in_place(values.data(), values.size());
    MNE_COMPARE(values[0], std::int16_t{0x0201});
    MNE_COMPARE(values[1], std::int16_t{0x0403});
    MNE_COMPARE(values[2], std::int16_t{-1});
    byte_swap_in_place(values.data(), 0);
    MNE_COMPARE(values[0], std::int16_t{0x0201});
}

//=============================================================================================================

void TestUtilsByteStream::memoryStreamSeeksAndReportsShortReads()
{
    MemoryByteStream stream({std::byte{1}, std::byte{2}, std::byte{3}});
    MNE_COMPARE(stream.pos(), std::uint64_t(0));
    MNE_VERIFY(stream.seek(2));
    std::byte buffer[4] = {};
    MNE_COMPARE(stream.read(buffer, 4), std::size_t(1));
    MNE_COMPARE(buffer[0], std::byte{3});
    MNE_VERIFY(stream.at_end());
    MNE_VERIFY(stream.seek(3));
    MNE_VERIFY(!stream.seek(4));
    MNE_COMPARE(stream.pos(), std::uint64_t(3));

    std::int32_t value = 0;
    MNE_VERIFY(stream.seek(0));
    MNE_VERIFY(!stream.read_big_endian(value)); // three bytes only
}

//=============================================================================================================

void TestUtilsByteStream::memoryStreamOverwritesAndGrows()
{
    MemoryByteStream stream;
    MNE_VERIFY(stream.write_big_endian(std::int32_t{1}));
    MNE_VERIFY(stream.write_big_endian(std::int32_t{2}));
    MNE_VERIFY(stream.seek(0));
    MNE_VERIFY(stream.write_big_endian(std::int32_t{9}));
    MNE_COMPARE(stream.size(), std::uint64_t(8));
    MNE_VERIFY(stream.seek(6));
    MNE_VERIFY(stream.write_big_endian(std::int32_t{0x0A0B0C0D}));
    MNE_COMPARE(stream.size(), std::uint64_t(10));

    MNE_VERIFY(stream.seek(0));
    std::int32_t first = 0;
    MNE_VERIFY(stream.read_big_endian(first));
    MNE_COMPARE(first, 9);
    MNE_COMPARE(stream.data()[6], std::byte{0x0A});
    MNE_COMPARE(stream.data()[9], std::byte{0x0D});
}

//=============================================================================================================

void TestUtilsByteStream::fileStreamRoundTripAndModes()
{
    const TemporaryDirectory dir("test_base_byte_stream");
    MNE_VERIFY(dir.is_valid());
    const std::filesystem::path path = dir.file_path("stream.bin");
    const std::vector<double> values = {1.0, -2.0, 4.5};
    {
        auto stream = FileByteStream::open(path, FileByteStream::Mode::Write);
        MNE_VERIFY(stream);
        MNE_VERIFY(stream->write_big_endian(std::int32_t{3}));
        MNE_VERIFY(stream->write_big_endian(values.data(), values.size()));
        MNE_COMPARE(stream->size(), std::uint64_t(4 + 3 * 8));
    }
    {
        // Updating a field in place keeps the rest of the file, as FIFF does for its directory pointer.
        auto stream = FileByteStream::open(path, FileByteStream::Mode::ReadWrite);
        MNE_VERIFY(stream);
        MNE_VERIFY(stream->seek(0));
        MNE_VERIFY(stream->write_big_endian(std::int32_t{-3}));
        MNE_COMPARE(stream->size(), std::uint64_t(28));
    }
    const std::vector<std::byte> file = readAll(path);
    MNE_VERIFY(file.size() == 28);
    const auto count = from_big_endian_bytes<std::int32_t>(file.data());
    const auto third = from_big_endian_bytes<double>(file.data() + 4 + 16);
    MNE_COMPARE(count, -3);
    MNE_COMPARE(third, 4.5);

    auto stream = FileByteStream::open(path, FileByteStream::Mode::Read);
    MNE_VERIFY(stream);
    MNE_VERIFY(stream->seek(4));
    std::vector<double> back(3);
    MNE_VERIFY(stream->read_big_endian(back.data(), back.size()));
    MNE_COMPARE(back, values);
    MNE_VERIFY(stream->at_end());
    MNE_COMPARE(stream->write("x", 1), std::size_t(0)); // read-only
    MNE_VERIFY(!stream->resize(4));
    stream.reset();

    // Cutting a file short drops its tail, as FIFF does when it discards a directory before appending.
    auto update = FileByteStream::open(path, FileByteStream::Mode::ReadWrite);
    MNE_VERIFY(update);
    MNE_VERIFY(update->seek(20));
    MNE_VERIFY(update->resize(12));
    MNE_COMPARE(update->size(), std::uint64_t(12));
    MNE_COMPARE(update->pos(), std::uint64_t(12));
    MNE_VERIFY(update->write_big_endian(4.5));
    update.reset();
    MNE_COMPARE(std::filesystem::file_size(path), std::uintmax_t(20));
    auto reread = FileByteStream::open(path, FileByteStream::Mode::Read);
    MNE_VERIFY(reread && reread->seek(4));
    MNE_VERIFY(reread->read_big_endian(back.data(), 2));
    MNE_COMPARE(back[0], 1.0);
    MNE_COMPARE(back[1], 4.5);
}

//=============================================================================================================

void TestUtilsByteStream::fileStreamFailsOnMissingFile()
{
    const TemporaryDirectory dir("test_base_byte_stream");
    MNE_VERIFY(!FileByteStream::open(dir.file_path("missing.bin"), FileByteStream::Mode::Read));
    MNE_VERIFY(!FileByteStream::open(dir.file_path("missing.bin"), FileByteStream::Mode::ReadWrite));
    MNE_VERIFY(!FileByteStream::open(dir.file_path("no/dir/out.bin"), FileByteStream::Mode::Write));
}

//=============================================================================================================

void TestUtilsByteStream::fileStreamCloseWritesAndEnds()
{
    const TemporaryDirectory dir("test_base_byte_stream");
    const std::filesystem::path path = dir.file_path("closed.bin");
    auto stream = FileByteStream::open(path, FileByteStream::Mode::Write);
    MNE_VERIFY(stream);
    MNE_VERIFY(stream->is_open());
    MNE_VERIFY(stream->write_big_endian(std::int32_t{7}));
    stream->close();
    MNE_VERIFY(!stream->is_open());
    // The bytes are on disk while the stream object still exists, and later calls fail instead of crashing.
    MNE_COMPARE(std::filesystem::file_size(path), std::uintmax_t(4));
    MNE_COMPARE(stream->write("x", 1), std::size_t(0));
    char byte = 0;
    MNE_COMPARE(stream->read(&byte, 1), std::size_t(0));
    MNE_VERIFY(!stream->seek(0));
    stream->close();

    // Reopening reads what was written, without truncating it
    MNE_VERIFY(stream->reopen());
    MNE_VERIFY(stream->is_open());
    std::int32_t value = 0;
    MNE_VERIFY(stream->read_big_endian(value));
    MNE_COMPARE(value, std::int32_t{7});
    MNE_COMPARE(std::filesystem::file_size(path), std::uintmax_t(4));
    MNE_VERIFY(stream->reopen());
    MemoryByteStream memory;
    memory.close();
    MNE_VERIFY(memory.reopen());
}

//=============================================================================================================

void TestUtilsByteStream::fileStreamResizesTheFileItHasOpen()
{
    // Cutting a file goes through the open file, not its path: Windows refuses to resize a file through its path
    // while the stream holds it, and the path may by now name another file or none.
    const TemporaryDirectory dir("test_base_byte_stream");
    const std::filesystem::path path = dir.file_path("open.bin");
    const std::filesystem::path moved = dir.file_path("moved.bin");
    auto stream = FileByteStream::open(path, FileByteStream::Mode::Write);
    MNE_VERIFY(stream);
    MNE_VERIFY(stream->write_big_endian(std::int64_t{1}) && stream->write_big_endian(std::int64_t{2}));
    MNE_VERIFY(stream->flush());
    std::error_code error;
    std::filesystem::rename(path, moved, error);
    if (error) {
        MNE_SKIP("this file system does not rename an open file");
    }
    MNE_VERIFY(stream->resize(8));
    MNE_COMPARE(stream->size(), std::uint64_t(8));
    stream.reset();
    MNE_COMPARE(std::filesystem::file_size(moved), std::uintmax_t(8));
}

//=============================================================================================================

void TestUtilsByteStream::readFileBytesPlainAndGzip()
{
    const TemporaryDirectory dir("test_base_byte_stream");
    const auto write = [&dir](const char* name, std::initializer_list<unsigned char> bytes) {
        const std::filesystem::path path = dir.file_path(name);
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(std::data(bytes)), static_cast<std::streamsize>(bytes.size()));
        return path;
    };
    // gzip -n of "hello"
    const std::filesystem::path gz = write("hello.gz", {0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00, 0x86, 0xa6, 0x10, 0x36, 0x05, 0x00, 0x00, 0x00});
    const std::filesystem::path cut = write("cut.gz", {0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xcb, 0x48, 0xcd});
    const std::filesystem::path plain = write("plain.bin", {'h', 'i'});
    const std::filesystem::path empty = write("empty.bin", {});

    const auto text = [](const std::vector<std::byte>& bytes) {
        return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    };
    MNE_COMPARE(text(read_file_bytes(gz, Compression::Gzip).value()), std::string("hello"));
    MNE_COMPARE(text(read_file_bytes(plain).value()), std::string("hi"));
    MNE_VERIFY(read_file_bytes(empty).value().empty());

    const auto truncated = read_file_bytes(cut, Compression::Gzip);
    MNE_VERIFY(!truncated && truncated.error().code == ErrorCode::Format);
    const auto notGzip = read_file_bytes(plain, Compression::Gzip);
    MNE_VERIFY(!notGzip && notGzip.error().code == ErrorCode::Format);
    const auto missing = read_file_bytes(dir.file_path("missing.bin"));
    MNE_VERIFY(!missing && missing.error().code == ErrorCode::Io);
}

//=============================================================================================================

void TestUtilsByteStream::deflateRoundTripAndLimits()
{
    // zlib.compress(b"hello") of Python: header 78 9c, the deflate block, the Adler-32 of "hello"
    const std::vector<std::byte> hello = {std::byte{0x78}, std::byte{0x9c}, std::byte{0xcb}, std::byte{0x48}, std::byte{0xcd}, std::byte{0xc9}, std::byte{0xc9},
                                          std::byte{0x07}, std::byte{0x00}, std::byte{0x06}, std::byte{0x2c}, std::byte{0x02}, std::byte{0x15}};
    const auto text = [](const std::vector<std::byte>& bytes) {
        return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    };
    MNE_COMPARE(text(deflate_decompress(hello, 5, 1024).value()), std::string("hello"));

    std::vector<std::byte> data(100000);
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<std::byte>((i * 7919u) % 251u);
    }
    for (const int level : {0, 1, 6, 9}) {
        const std::vector<std::byte> packed = deflate_compress(data, level);
        MNE_VERIFY(!packed.empty());
        MNE_VERIFY(deflate_decompress(packed, 0, data.size()).value() == data);
        // A stream that inflates beyond the limit is refused, not allocated
        const auto tooLarge = deflate_decompress(packed, 0, data.size() - 1);
        MNE_VERIFY(!tooLarge && tooLarge.error().code == ErrorCode::Format);
    }
    MNE_VERIFY(deflate_decompress(deflate_compress({}), 0, 16).value().empty());

    // The expected size of a damaged file is not allocated up front (Windows commits what is allocated): a terabyte
    // expected of a 13-byte stream, and a stream that does inflate beyond what is allocated up front
    constexpr std::size_t kTerabyte = std::size_t{1} << 40;
    MNE_COMPARE(text(deflate_decompress(hello, kTerabyte, kTerabyte).value()), std::string("hello"));
    std::vector<std::byte> zeros(std::size_t{70} << 20);
    zeros.back() = std::byte{1};
    MNE_VERIFY(deflate_decompress(deflate_compress(zeros), zeros.size(), kTerabyte).value() == zeros);

    const std::vector<std::byte> cut(hello.begin(), hello.begin() + 6);
    const auto truncated = deflate_decompress(cut, 5, 1024);
    MNE_VERIFY(!truncated && truncated.error().code == ErrorCode::Format);
    std::vector<std::byte> flipped = hello;
    flipped[11] ^= std::byte{0x01};
    const auto badChecksum = deflate_decompress(flipped, 5, 1024);
    MNE_VERIFY(!badChecksum && badChecksum.error().code == ErrorCode::Format);
}

//=============================================================================================================

void TestUtilsByteStream::textFilesRoundTripExactly()
{
    const TemporaryDirectory dir("test_base_byte_stream");
    const std::filesystem::path path = dir.file_path("text.json");
    // Bytes are written as given: no CR is added, and NUL and UTF-8 survive.
    const std::string text("{\n  \"Name\": \"\xc3\xa4\"\n}\n\0end", 23);
    MNE_VERIFY(write_text_file(path, text).has_value());
    MNE_COMPARE(read_text_file(path).value(), text);
    MNE_VERIFY(write_text_file(path, "short").has_value());
    MNE_COMPARE(read_text_file(path).value(), std::string("short"));

    const auto missing = read_text_file(path.parent_path() / "missing.txt");
    MNE_VERIFY(!missing && missing.error().code == ErrorCode::Io);
    const auto unwritable = write_text_file(path.parent_path() / "no" / "dir.txt", text);
    MNE_VERIFY(!unwritable && unwritable.error().code == ErrorCode::Io);
    std::vector<std::byte> bytes;
    bytes.reserve(256);
    for (int i = 0; i < 256; ++i) {
        bytes.push_back(static_cast<std::byte>(i));
    }
    MNE_VERIFY(write_file_bytes(path, bytes).has_value());
    MNE_COMPARE(read_file_bytes(path).value(), bytes);
    MNE_VERIFY(write_file_bytes(path, std::span(bytes).first(3)).has_value());
    MNE_COMPARE(read_file_bytes(path).value().size(), std::size_t(3));
    const auto unwritableBytes = write_file_bytes(path.parent_path() / "no" / "dir.bin", bytes);
    MNE_VERIFY(!unwritableBytes && unwritableBytes.error().code == ErrorCode::Io);
}

//=============================================================================================================

void TestUtilsByteStream::benchmarkReadBigEndianFloats_data()
{
    // The reference decodes the bytes one by one, as QDataStream did in the rows the test had with Qt
    mne::test::add_column<bool>("reference");
    mne::test::add_column<bool>("file");
    mne::test::new_row("reference on memory") << true << false;
    mne::test::new_row("MemoryByteStream") << false << false;
    mne::test::new_row("reference on std::ifstream") << true << true;
    mne::test::new_row("FileByteStream") << false << true;
}

//=============================================================================================================

void TestUtilsByteStream::benchmarkReadBigEndianFloats()
{
    MNE_FETCH(bool, reference);
    MNE_FETCH(bool, file);
    std::vector<float> floats(kBenchValues);
    for (int i = 0; i < kBenchValues; ++i) {
        floats[static_cast<std::size_t>(i)] = static_cast<float>(i) * 0.5f;
    }
    const std::vector<std::byte> bytes = referenceBigEndian({}, floats, {});
    const TemporaryDirectory dir("test_base_byte_stream");
    const std::filesystem::path path = dir.file_path("floats.bin");
    if (file) {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        MNE_VERIFY(out.good());
    }
    std::vector<float> back(floats.size());
    if (reference) {
        {
            const std::vector<std::byte> raw = file ? readAll(path) : bytes;
            for (std::size_t i = 0; i < back.size() && 4 * i + 4 <= raw.size(); ++i) {
                back[i] = from_big_endian_bytes<float>(raw.data() + 4 * i);
            }
        }
    } else if (file) {
        {
            auto stream = FileByteStream::open(path, FileByteStream::Mode::Read);
            stream->read_big_endian(back.data(), back.size());
        }
    } else {
        {
            MemoryByteStream stream(bytes);
            stream.read_big_endian(back.data(), back.size());
        }
    }
    MNE_COMPARE(back, floats);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestUtilsByteStream, MNE_TEST(byteSwapReversesBytes), MNE_TEST(bigEndianMatchesQDataStream), MNE_TEST(readsWhatQDataStreamWrote), MNE_TEST(readsWhatQDataStreamWroteLittleEndian), MNE_TEST(arraysSwapInPlace), MNE_TEST(memoryStreamSeeksAndReportsShortReads), MNE_TEST(memoryStreamOverwritesAndGrows), MNE_TEST(fileStreamRoundTripAndModes), MNE_TEST(fileStreamFailsOnMissingFile), MNE_TEST(fileStreamCloseWritesAndEnds), MNE_TEST(fileStreamResizesTheFileItHasOpen), MNE_TEST(readFileBytesPlainAndGzip), MNE_TEST(deflateRoundTripAndLimits), MNE_TEST(textFilesRoundTripExactly), MNE_TEST_DATA(benchmarkReadBigEndianFloats))
