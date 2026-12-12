//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_files.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The file idioms of the tests that used QFile and QDataStream: copy, write and read a file named by a UTF-8 path,
 *           numbers in a byte order (TASK 26, D60).
 *
 * @code
 * MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(scratch("labels"))));
 * MNE_VERIFY(mne::test::copy_file(m_sAveFile, scratch("ave.fif")));
 * MNE_VERIFY(mne::test::write_file(scratch("cov.desc"), "cov { def { event 1 } }\n"));
 * const std::string log = mne::test::read_file(scratch("run.log"));
 * @endcode
 *
 * It links mne_base.
 */

#ifndef MNE_TESTS_TEST_FILES_H
#define MNE_TESTS_TEST_FILES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

//=============================================================================================================
// DEFINE NAMESPACE mne::test
//=============================================================================================================

namespace mne::test
{

//=============================================================================================================
/**
 * Copies a file, as QFile::copy(): it fails if @p from does not exist or @p to does.
 *
 * @param[in] from   The file to copy, a UTF-8 path.
 * @param[in] to     The new file, a UTF-8 path.
 *
 * @return Whether the copy was made.
 *
 * @since 3.0.0
 */
inline bool copy_file(const std::string& from, const std::string& to)
{
    std::error_code error;
    return std::filesystem::copy_file(mne::path_from_utf8(from), mne::path_from_utf8(to), error) && !error;
}

//=============================================================================================================
/**
 * Creates a folder and its parents, as QDir::mkpath(): a folder that exists already is fine.
 *
 * @param[in] path   The folder.
 *
 * @return Whether the folder exists.
 *
 * @since 3.0.0
 */
inline bool make_path(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::create_directories(path, error);
    return std::filesystem::is_directory(path, error);
}

//=============================================================================================================
/**
 * The size of a file, as QFileInfo::size().
 *
 * @param[in] path   The file, a UTF-8 path.
 *
 * @return Its size in bytes, or 0 if it does not exist.
 *
 * @since 3.0.0
 */
inline std::uintmax_t file_size(const std::string& path)
{
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(mne::path_from_utf8(path), error);
    return error ? 0 : size;
}

//=============================================================================================================
/**
 * Writes a file, as QFile::open(QIODevice::WriteOnly) and write(): a file that exists is replaced. The text is written
 * as it is, with '\\n' line ends on every platform.
 *
 * @param[in] path   The file, a UTF-8 path.
 * @param[in] text   What it holds.
 *
 * @return Whether it was written.
 *
 * @since 3.0.0
 */
inline bool write_file(const std::string& path, std::string_view text)
{
    return mne::write_text_file(mne::path_from_utf8(path), text).has_value();
}

//=============================================================================================================
/**
 * Reads a whole file, as QFile::open(QIODevice::ReadOnly) and readAll().
 *
 * @param[in] path   The file, a UTF-8 path.
 *
 * @return What it holds, or nothing if it cannot be read.
 *
 * @since 3.0.0
 */
inline std::optional<std::string> read_file(const std::string& path)
{
    mne::Expected<std::string> text = mne::read_text_file(mne::path_from_utf8(path));
    if (!text) {
        return std::nullopt;
    }
    return std::move(*text);
}

//=============================================================================================================
/**
 * Writes numbers to a new file in a fixed byte order, as a QDataStream on a QFile with setByteOrder(): integers and
 * bool with their size, floating-point numbers as 8 bytes (QDataStream::DoublePrecision, Qt's default) or 4 bytes
 * (QDataStream::SinglePrecision).
 *
 * @code
 * mne::test::BinaryFileWriter out(path, std::endian::little, mne::test::BinaryFileWriter::Precision::Single);
 * MNE_VERIFY(out.is_open());
 * out << std::int16_t(100) << 1.5f;
 * @endcode
 *
 * @since 3.0.0
 */
class BinaryFileWriter
{
public:
    /** The size of floating-point numbers in the file. */
    enum class Precision
    {
        Single, /**< 4 bytes, as QDataStream::SinglePrecision. */
        Double  /**< 8 bytes, as QDataStream::DoublePrecision. */
    };

    /**
     * Creates or truncates the file.
     *
     * @param[in] path        The file, a UTF-8 path.
     * @param[in] order       The byte order of the numbers.
     * @param[in] precision   The size of floating-point numbers.
     */
    BinaryFileWriter(const std::string& path, std::endian order, Precision precision = Precision::Double)
    : m_stream(mne::FileByteStream::open(mne::path_from_utf8(path), mne::FileByteStream::Mode::Write))
    , m_order(order)
    , m_precision(precision)
    {
    }

    /** @return Whether the file could be created. */
    [[nodiscard]] bool is_open() const
    {
        return m_stream != nullptr;
    }

    /** @return Whether everything was written, as QDataStream::status() == QDataStream::Ok. */
    [[nodiscard]] bool ok() const
    {
        return m_stream != nullptr && m_ok;
    }

    /**
     * Writes one number.
     *
     * @param[in] value   The number.
     *
     * @return This writer.
     */
    template<typename T>
    requires std::is_arithmetic_v<T> BinaryFileWriter& operator<<(T value)
    {
        if constexpr (std::is_floating_point_v<T>) {
            if (m_precision == Precision::Single) {
                put(static_cast<float>(value));
            } else {
                put(static_cast<double>(value));
            }
        } else if constexpr (std::is_same_v<T, bool>) {
            put(static_cast<std::uint8_t>(value ? 1 : 0));
        } else {
            put(value);
        }
        return *this;
    }

    /**
     * Writes bytes as they are, as QDataStream::writeRawData().
     *
     * @param[in] data   The bytes.
     */
    void write_raw(std::string_view data)
    {
        m_ok = m_ok && m_stream != nullptr && m_stream->write(data.data(), data.size()) == data.size();
    }

    /** Closes the file. */
    void close()
    {
        if (m_stream != nullptr) {
            m_stream->close();
        }
    }

private:
    template<typename T>
    void put(T value)
    {
        auto bytes = std::bit_cast<std::array<std::byte, sizeof(T)>>(value);
        if (m_order != std::endian::native) {
            std::ranges::reverse(bytes);
        }
        m_ok = m_ok && m_stream != nullptr && m_stream->write(bytes.data(), bytes.size()) == bytes.size();
    }

    std::unique_ptr<mne::FileByteStream> m_stream;
    std::endian m_order;
    Precision m_precision;
    bool m_ok = true;
};

} // namespace mne::test

#endif // MNE_TESTS_TEST_FILES_H
