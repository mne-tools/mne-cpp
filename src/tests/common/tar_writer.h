//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tar_writer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    TarWriter: writes ustar archives, gzip-wrapped with stored deflate blocks, for tests of
 *           extract_tar_gz() and MNE Launcher; it also writes the entries an extractor must refuse.
 */

#ifndef MNE_TESTS_TAR_WRITER_H
#define MNE_TESTS_TAR_WRITER_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::test
//=============================================================================================================

namespace mne::test
{

/**
 * @brief Builds a tar archive entry by entry; long paths get a pax header.
 *
 * @since 3.0.0
 */
class TarWriter
{
public:
    /** Adds a regular file. */
    void add_file(const std::string& name, std::string_view content, unsigned mode = 0644)
    {
        add_entry(name, '0', content, "", mode);
    }

    /** Adds a folder. */
    void add_folder(const std::string& name)
    {
        add_entry(name, '5', {}, "", 0755);
    }

    /** Adds a symbolic link. */
    void add_symlink(const std::string& name, const std::string& target)
    {
        add_entry(name, '2', {}, target, 0777);
    }

    /** Adds a hard link to an earlier entry. */
    void add_hardlink(const std::string& name, const std::string& target)
    {
        add_entry(name, '1', {}, target, 0644);
    }

    /** Adds an entry of any type, e.g. a FIFO ('6'). */
    void add_entry(const std::string& name, char type, std::string_view content, const std::string& link, unsigned mode)
    {
        if (name.size() > 99 || link.size() > 99) {
            std::string records = record("path", name);
            if (!link.empty()) {
                records += record("linkpath", link);
            }
            append_header("PaxHeader", 'x', records.size(), "", 0644);
            append_data(records);
        }
        append_header(name.substr(0, 99), type, content.size(), link.substr(0, 99), mode);
        append_data(content);
    }

    /** @return The archive with its two closing zero blocks. */
    [[nodiscard]] std::vector<std::byte> tar() const
    {
        std::vector<std::byte> out = m_data;
        out.resize(out.size() + 1024, std::byte{0});
        return out;
    }

    /** @return The archive in gzip format, with stored (uncompressed) deflate blocks. */
    [[nodiscard]] std::vector<std::byte> gzip() const
    {
        return gzip_stored(tar());
    }

    /** Writes the archive, gzip-wrapped or plain. */
    bool write(const std::filesystem::path& file, bool compressed = true) const
    {
        const std::vector<std::byte> bytes = compressed ? gzip() : tar();
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return static_cast<bool>(out);
    }

    /** @return @p data in gzip format with stored deflate blocks. */
    static std::vector<std::byte> gzip_stored(const std::vector<std::byte>& data)
    {
        std::vector<std::byte> out{std::byte{0x1f}, std::byte{0x8b}, std::byte{8}, std::byte{0}, std::byte{0}, std::byte{0},
                                   std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0xff}};
        std::size_t offset = 0;
        do {
            const std::size_t length = std::min<std::size_t>(data.size() - offset, 65535);
            const bool last = offset + length == data.size();
            out.push_back(std::byte{static_cast<unsigned char>(last ? 1 : 0)});
            push_le16(out, static_cast<std::uint16_t>(length));
            push_le16(out, static_cast<std::uint16_t>(~length & 0xffffU));
            out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(offset), data.begin() + static_cast<std::ptrdiff_t>(offset + length));
            offset += length;
        } while (offset < data.size());
        push_le32(out, crc32(data));
        push_le32(out, static_cast<std::uint32_t>(data.size()));
        return out;
    }

private:
    static std::string record(std::string_view key, std::string_view value)
    {
        // "<length> <key>=<value>\n", the length counting its own digits
        const std::size_t rest = key.size() + value.size() + 3;
        std::size_t length = rest + 1;
        while (std::to_string(length).size() + rest != length) {
            ++length;
        }
        return std::format("{} {}={}\n", length, key, value);
    }

    void append_header(const std::string& name, char type, std::size_t size, const std::string& link, unsigned mode)
    {
        std::array<char, 512> h{};
        const auto put = [&h](std::size_t offset, std::string_view text) {
            std::copy(text.begin(), text.end(), h.begin() + static_cast<std::ptrdiff_t>(offset));
        };
        put(0, name);
        put(100, std::format("{:07o}", mode));
        put(108, "0000000");
        put(116, "0000000");
        put(124, std::format("{:011o}", size));
        put(136, "14713551000");
        std::fill(h.begin() + 148, h.begin() + 156, ' ');
        h[156] = type;
        put(157, link);
        put(257, "ustar");
        put(263, "00");
        unsigned sum = 0;
        for (const char c : h) {
            sum += static_cast<unsigned char>(c);
        }
        put(148, std::format("{:06o}", sum));
        h[154] = '\0';
        h[155] = ' ';
        for (const char c : h) {
            m_data.push_back(static_cast<std::byte>(c));
        }
    }

    void append_data(std::string_view content)
    {
        for (const char c : content) {
            m_data.push_back(static_cast<std::byte>(c));
        }
        m_data.resize(m_data.size() + ((512 - (content.size() % 512)) % 512), std::byte{0});
    }

    static void push_le16(std::vector<std::byte>& out, std::uint16_t value)
    {
        out.push_back(static_cast<std::byte>(value & 0xffU));
        out.push_back(static_cast<std::byte>(value >> 8));
    }

    static void push_le32(std::vector<std::byte>& out, std::uint32_t value)
    {
        for (int i = 0; i < 4; ++i) {
            out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xffU));
        }
    }

    static std::uint32_t crc32(const std::vector<std::byte>& data)
    {
        std::uint32_t crc = 0xffffffffU;
        for (const std::byte b : data) {
            crc ^= std::to_integer<std::uint32_t>(b);
            for (int k = 0; k < 8; ++k) {
                crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
            }
        }
        return ~crc;
    }

    std::vector<std::byte> m_data;
};

} // namespace mne::test

#endif // MNE_TESTS_TAR_WRITER_H
