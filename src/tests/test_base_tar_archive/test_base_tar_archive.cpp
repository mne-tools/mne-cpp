//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_tar_archive.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests extract_tar_gz(): files, folders, permission bits, links, long paths (pax), plain and gzip archives,
 *           and the entries and data it must refuse (paths and links out of the folder, devices, damaged headers,
 *           archives cut short), and cancellation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/tar_writer.h"
#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>
#include <mne/base/tar_archive.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using mne::test::TarWriter;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

std::string text_of(const std::filesystem::path& file)
{
    return read_text_file(file).value_or("<missing>");
}

/** Extracts an archive into a fresh folder and returns the error code, or -1 if it was taken. */
int refused_code(const TarWriter& writer, const std::filesystem::path& root, const std::string& name)
{
    const std::filesystem::path archive = root / (name + ".tar.gz");
    writer.write(archive);
    const auto extracted = extract_tar_gz(archive, root / name / "into");
    return extracted ? -1 : static_cast<int>(extracted.error().code);
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests extract_tar_gz().
 */
class TestBaseTarArchive
{
public:
    void extractsFilesFoldersAndLinks();
    void extractsPlainTarAndLongPaths();
    void refusesEntriesOutsideTheFolder();
    void refusesDamagedArchives();
    void stopsWhenCancelled();
};

//=============================================================================================================

void TestBaseTarArchive::extractsFilesFoldersAndLinks()
{
    const TemporaryDirectory dir("test_base_tar_archive");
    MNE_VERIFY(dir.is_valid());
    TarWriter writer;
    writer.add_folder("./");
    writer.add_folder("bin/");
    writer.add_file("bin/tool", "#!/bin/sh\necho tool\n", 0755);
    writer.add_file("lib/libone.so.1", "library");
    writer.add_symlink("lib/libone.so", "libone.so.1");
    writer.add_hardlink("lib/libone.copy", "lib/libone.so.1");
    writer.add_file("share/empty", "");
    std::string big(200000, 'x');
    big[123456] = 'y';
    writer.add_file("share/big.bin", big);
    const std::filesystem::path archive = dir.path() / "a.tar.gz";
    MNE_VERIFY(writer.write(archive));

    const std::filesystem::path into = dir.path() / "a";
    const auto extracted = extract_tar_gz(archive, into);
    MNE_VERIFY2(extracted, extracted ? "" : extracted.error().what());
    MNE_COMPARE(extracted->folders, std::uint64_t{1});
    MNE_COMPARE(extracted->files, std::uint64_t{6});
    MNE_COMPARE(extracted->bytes, std::uint64_t{20 + 7 + 200000});
    MNE_COMPARE(text_of(into / "bin" / "tool"), std::string("#!/bin/sh\necho tool\n"));
    MNE_COMPARE(text_of(into / "lib" / "libone.so"), std::string("library"));
    MNE_COMPARE(text_of(into / "lib" / "libone.copy"), std::string("library"));
    MNE_COMPARE(text_of(into / "share" / "big.bin"), big);
    MNE_VERIFY(std::filesystem::is_regular_file(into / "share" / "empty"));
#if !defined(_WIN32)
    MNE_VERIFY(std::filesystem::is_symlink(into / "lib" / "libone.so"));
    const auto perms = std::filesystem::status(into / "bin" / "tool").permissions();
    MNE_VERIFY((perms & std::filesystem::perms::owner_exec) != std::filesystem::perms::none);
    MNE_VERIFY((std::filesystem::status(into / "lib" / "libone.so.1").permissions() & std::filesystem::perms::owner_exec) == std::filesystem::perms::none);
#endif

    // Unpacking again replaces what is there
    MNE_VERIFY(write_text_file(into / "bin" / "tool", "changed").has_value());
    MNE_VERIFY(extract_tar_gz(archive, into).has_value());
    MNE_COMPARE(text_of(into / "bin" / "tool"), std::string("#!/bin/sh\necho tool\n"));
}

//=============================================================================================================

void TestBaseTarArchive::extractsPlainTarAndLongPaths()
{
    const TemporaryDirectory dir("test_base_tar_archive");
    MNE_VERIFY(dir.is_valid());
    const std::string longName = std::string(60, 'a') + "/" + std::string(60, 'b') + "/" + std::string(30, 'c') + ".txt";
    TarWriter writer;
    writer.add_file(longName, "long");
    writer.add_symlink("short", longName);
    const std::filesystem::path archive = dir.path() / "plain.tar";
    MNE_VERIFY(writer.write(archive, false));
    const auto extracted = extract_tar_gz(archive, dir.path() / "plain");
    MNE_VERIFY2(extracted, extracted ? "" : extracted.error().what());
    MNE_COMPARE(text_of(dir.path() / "plain" / path_from_utf8(longName)), std::string("long"));
    MNE_COMPARE(text_of(dir.path() / "plain" / "short"), std::string("long"));

    // An empty file holds no entries: nothing is unpacked
    MNE_VERIFY(write_text_file(dir.path() / "empty.tar", "").has_value());
    const auto empty = extract_tar_gz(dir.path() / "empty.tar", dir.path() / "empty");
    MNE_VERIFY(empty && empty->files == 0);
    MNE_VERIFY(!extract_tar_gz(dir.path() / "missing.tar.gz", dir.path() / "missing").has_value());
}

//=============================================================================================================

void TestBaseTarArchive::refusesEntriesOutsideTheFolder()
{
    const TemporaryDirectory dir("test_base_tar_archive");
    MNE_VERIFY(dir.is_valid());
    const int format = static_cast<int>(ErrorCode::Format);
    const auto file = [](const std::string& name) {
        TarWriter writer;
        writer.add_file(name, "evil");
        return writer;
    };
    MNE_COMPARE(refused_code(file("../evil"), dir.path(), "parent"), format);
    MNE_COMPARE(refused_code(file("a/../../evil"), dir.path(), "nested"), format);
    MNE_COMPARE(refused_code(file("/etc/evil"), dir.path(), "absolute"), format);
    MNE_COMPARE(refused_code(file("C:/evil"), dir.path(), "drive"), format);
    MNE_COMPARE(refused_code(file("a\\..\\evil"), dir.path(), "backslash"), format);
    MNE_VERIFY(!std::filesystem::exists(dir.path() / "evil"));

    TarWriter link;
    link.add_symlink("up", "../../outside");
    MNE_COMPARE(refused_code(link, dir.path(), "link"), format);
    TarWriter absoluteLink;
    absoluteLink.add_symlink("abs", "/etc");
    MNE_COMPARE(refused_code(absoluteLink, dir.path(), "absolute_link"), format);
    TarWriter hardLink;
    hardLink.add_hardlink("hard", "../outside");
    MNE_COMPARE(refused_code(hardLink, dir.path(), "hard_link"), format);
    TarWriter fifo;
    fifo.add_entry("pipe", '6', {}, "", 0644);
    MNE_COMPARE(refused_code(fifo, dir.path(), "fifo"), format);

    // A link that stays inside is fine, also one that climbs within the folder
    TarWriter inside;
    inside.add_file("a/b/file", "ok");
    inside.add_symlink("a/c/link", "../b/file");
    MNE_COMPARE(refused_code(inside, dir.path(), "inside"), -1);
}

//=============================================================================================================

void TestBaseTarArchive::refusesDamagedArchives()
{
    const TemporaryDirectory dir("test_base_tar_archive");
    MNE_VERIFY(dir.is_valid());
    TarWriter writer;
    writer.add_file("file", std::string(3000, 'z'));

    // A header with another checksum
    std::vector<std::byte> tar = writer.tar();
    tar[10] = std::byte{'Q'};
    MNE_VERIFY(write_file_bytes(dir.path() / "bad_header.tar", tar).has_value());
    const auto badHeader = extract_tar_gz(dir.path() / "bad_header.tar", dir.path() / "bad_header");
    MNE_VERIFY(!badHeader && badHeader.error().code == ErrorCode::Format);

    // Cut short: in the data of the file, and in the gzip stream
    std::vector<std::byte> cut = writer.tar();
    cut.resize(1500);
    MNE_VERIFY(write_file_bytes(dir.path() / "cut.tar", cut).has_value());
    const auto cutTar = extract_tar_gz(dir.path() / "cut.tar", dir.path() / "cut");
    MNE_VERIFY(!cutTar && cutTar.error().code == ErrorCode::Format);
    std::vector<std::byte> gz = writer.gzip();
    gz.resize(gz.size() / 2);
    MNE_VERIFY(write_file_bytes(dir.path() / "cut.tar.gz", gz).has_value());
    const auto cutGz = extract_tar_gz(dir.path() / "cut.tar.gz", dir.path() / "cut_gz");
    MNE_VERIFY(!cutGz && cutGz.error().code == ErrorCode::Format);

    // Damaged compressed data: a stored block whose length does not match its complement
    std::vector<std::byte> damaged = writer.gzip();
    damaged[12] ^= std::byte{0xff};
    MNE_VERIFY(write_file_bytes(dir.path() / "damaged.tar.gz", damaged).has_value());
    const auto damagedGz = extract_tar_gz(dir.path() / "damaged.tar.gz", dir.path() / "damaged");
    MNE_VERIFY(!damagedGz && damagedGz.error().code == ErrorCode::Format);
}

//=============================================================================================================

void TestBaseTarArchive::stopsWhenCancelled()
{
    const TemporaryDirectory dir("test_base_tar_archive");
    MNE_VERIFY(dir.is_valid());
    TarWriter writer;
    writer.add_file("one", std::string(300000, 'o'));
    writer.add_file("two", "two");
    MNE_VERIFY(writer.write(dir.path() / "c.tar.gz"));
    int asked = 0;
    const auto cancelled = extract_tar_gz(dir.path() / "c.tar.gz", dir.path() / "c", [&asked]() { return ++asked > 2; });
    MNE_VERIFY(!cancelled && cancelled.error().code == ErrorCode::Cancelled);
    MNE_VERIFY(!std::filesystem::exists(dir.path() / "c" / "two"));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestBaseTarArchive, MNE_TEST(extractsFilesFoldersAndLinks), MNE_TEST(extractsPlainTarAndLongPaths), MNE_TEST(refusesEntriesOutsideTheFolder),
              MNE_TEST(refusesDamagedArchives), MNE_TEST(stopsWhenCancelled))
