//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_hdf5_fuzz.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Mutation test of the HDF5 reader of mne_io (TASK 29, T29.1): thousands of damaged variants of the
 *           fixtures of test_io_hdf5 (flipped bits, overwritten addresses and sizes, cut files), each opened and
 *           walked completely; every variant must give values or a structured Error, never a crash, hang or
 *           unbounded allocation. Deterministic (fixed seeds); run it under AddressSanitizer and
 *           UndefinedBehaviorSanitizer after changing the reader. The structures with a signature (superblock,
 *           object headers, B-trees, heaps, chunk indexes) are also damaged field by field with their checksums
 *           made to match, so that the checks behind a checksum are reached too.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>
#include <mne/io/hdf5/hdf5_file.h>
#include <mne/io/hdf5/hdf5_value.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <map>
#include <random>
#include <span>
#include <format>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

const std::filesystem::path kData = HDF5_TEST_DATA_DIR;

/** What reading the variants gave. */
struct Outcome
{
    std::size_t variants = 0;
    std::size_t opened = 0;
    std::size_t values = 0;
    std::map<ErrorCode, std::size_t> errors;
    std::vector<std::string> exceptions; /**< What escaped the reader: none may (each would end a program). */
};

void note(Outcome& outcome, const Error& error)
{
    ++outcome.errors[error.code];
}

/** Reads everything below @p group: links, attributes, dataset values, a block of each, references. */
void walk(const HDF5File& file, const HDF5Group& group, int depth, std::size_t& budget, Outcome& outcome)
{
    const auto attributes = [&](const HDF5Object& object) {
        auto names = object.attributeNames();
        if (!names) {
            note(outcome, names.error());
            return;
        }
        for (const std::string& name : *names) {
            auto value = object.readAttribute(name);
            if (value) {
                ++outcome.values;
            } else {
                note(outcome, value.error());
            }
        }
    };
    attributes(group);
    auto links = group.linkNames();
    if (!links) {
        note(outcome, links.error());
        return;
    }
    for (const std::string& name : *links) {
        if (budget == 0) {
            return;
        }
        --budget;
        auto kind = group.kindOf(name);
        if (!kind) {
            note(outcome, kind.error());
            continue;
        }
        if (*kind == HDF5ObjectKind::Group && depth < 6) {
            auto child = group.group(name);
            if (child) {
                walk(file, *child, depth + 1, budget, outcome);
            } else {
                note(outcome, child.error());
            }
        } else if (*kind == HDF5ObjectKind::Dataset) {
            auto dataset = group.dataset(name);
            if (!dataset) {
                note(outcome, dataset.error());
                continue;
            }
            attributes(*dataset);
            auto value = dataset->read();
            if (value) {
                ++outcome.values;
                if (value->kind() == HDF5ValueKind::Reference) {
                    for (const std::uint64_t address : value->unsignedIntegers()) {
                        if (auto path = file.pathOf(address); !path) {
                            note(outcome, path.error());
                        }
                    }
                }
                [[maybe_unused]] const auto matrix = value->toMatrix();
            } else {
                note(outcome, value.error());
            }
            const std::vector<std::uint64_t>& dims = dataset->dataspace().dims();
            std::vector<std::uint64_t> start(dims.size());
            std::vector<std::uint64_t> count(dims.size());
            for (std::size_t d = 0; d < dims.size(); ++d) {
                start[d] = dims[d] / 2;
                count[d] = dims[d] - start[d];
            }
            if (auto block = dataset->read(start, count)) {
                ++outcome.values;
            } else {
                note(outcome, block.error());
            }
        }
    }
}

void read_variant(std::vector<std::byte> bytes, Outcome& outcome)
{
    ++outcome.variants;
    try {
        auto file = HDF5File::fromBytes(std::move(bytes));
        if (!file) {
            note(outcome, file.error());
            return;
        }
        ++outcome.opened;
        std::size_t budget = 400;
        walk(*file, file->root(), 0, budget, outcome);
        [[maybe_unused]] const bool soft = file->root().contains("/groups/soft");
        [[maybe_unused]] const auto dotted = file->root().group("/a/b/c/../x");
    } catch (const std::exception& e) {
        // The reader reports errors as values; an exception would end the program that reads the file
        outcome.exceptions.push_back(std::format("variant {}: {}", outcome.variants, e.what()));
    }
}

std::size_t mutants_per_file()
{
    if (const char* count = std::getenv("MNE_CPP_HDF5_FUZZ_MUTANTS")) {
        return static_cast<std::size_t>(std::strtoul(count, nullptr, 10));
    }
    return 400;
}

/** Bob Jenkins' lookup3 hashlittle (initval 0), the checksum of HDF5's version 2 structures. */
std::uint32_t lookup3(std::span<const std::byte> data)
{
    const auto rot = [](std::uint32_t x, int k) {
        return (x << k) | (x >> (32 - k));
    };
    const auto byte = [&data](std::size_t i) {
        return std::uint32_t{std::to_integer<std::uint8_t>(data[i])};
    };
    std::uint32_t a = 0xdeadbeef + static_cast<std::uint32_t>(data.size());
    std::uint32_t b = a;
    std::uint32_t c = a;
    std::size_t length = data.size();
    std::size_t k = 0;
    while (length > 12) {
        a += byte(k) + (byte(k + 1) << 8) + (byte(k + 2) << 16) + (byte(k + 3) << 24);
        b += byte(k + 4) + (byte(k + 5) << 8) + (byte(k + 6) << 16) + (byte(k + 7) << 24);
        c += byte(k + 8) + (byte(k + 9) << 8) + (byte(k + 10) << 16) + (byte(k + 11) << 24);
        a -= c;
        a ^= rot(c, 4);
        c += b;
        b -= a;
        b ^= rot(a, 6);
        a += c;
        c -= b;
        c ^= rot(b, 8);
        b += a;
        a -= c;
        a ^= rot(c, 16);
        c += b;
        b -= a;
        b ^= rot(a, 19);
        a += c;
        c -= b;
        c ^= rot(b, 4);
        b += a;
        length -= 12;
        k += 12;
    }
    if (length == 0) {
        return c;
    }
    std::array<std::uint32_t, 12> tail{};
    for (std::size_t i = 0; i < length; ++i) {
        tail[i] = byte(k + i);
    }
    c += tail[8] + (tail[9] << 8) + (tail[10] << 16) + (tail[11] << 24);
    b += tail[4] + (tail[5] << 8) + (tail[6] << 16) + (tail[7] << 24);
    a += tail[0] + (tail[1] << 8) + (tail[2] << 16) + (tail[3] << 24);
    c ^= b;
    c -= rot(b, 14);
    a ^= c;
    a -= rot(c, 11);
    b ^= a;
    b -= rot(a, 25);
    c ^= b;
    c -= rot(b, 16);
    a ^= c;
    a -= rot(c, 4);
    b ^= a;
    b -= rot(a, 14);
    c ^= b;
    c -= rot(b, 24);
    return c;
}

/** A structure of a file found by its signature, with the length its checksum covers (0: it has none). */
struct Structure
{
    std::size_t at = 0;
    std::size_t checked = 0;
};

/** The signatures of the HDF5 structures (File Format Specification 3.0), the superblock's first. */
constexpr std::array<std::string_view, 19> kSignatures = {"\x89HDF\r\n\x1a\n", "OHDR", "OCHK", "TREE", "HEAP", "SNOD", "GCOL", "FRHP", "FHDB", "FHIB", "BTHD", "BTIN", "BTLF", "FAHD", "FADB", "EAHD", "EAIB", "EASB", "EADB"};

/** Up to @p perSignature structures of each kind in @p bytes, each with the length its stored checksum covers. */
std::vector<Structure> structures_of(const std::vector<std::byte>& bytes, std::size_t perSignature)
{
    const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::vector<Structure> out;
    for (const std::string_view signature : kSignatures) {
        std::vector<std::size_t> found;
        for (std::size_t at = text.find(signature); at != std::string_view::npos; at = text.find(signature, at + 1)) {
            found.push_back(at);
        }
        // The first, last and middle ones: the kinds of a structure differ more than their number
        for (std::size_t i = 0; i < found.size() && i < perSignature; ++i) {
            const std::size_t at = found[i == 0 ? 0 : (i == 1 ? found.size() - 1 : found.size() / 2)];
            Structure structure{at, 0};
            for (std::size_t length = 8; at + length + 4 <= bytes.size() && length < 4096; ++length) {
                std::uint32_t stored = 0;
                for (std::size_t b = 0; b < 4; ++b) {
                    stored |= std::uint32_t{std::to_integer<std::uint8_t>(bytes[at + length + b])} << (8 * b);
                }
                if (stored == lookup3(std::span<const std::byte>(bytes).subspan(at, length))) {
                    structure.checked = length;
                    break;
                }
            }
            out.push_back(structure);
        }
    }
    return out;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIOHDF5Fuzz
 *
 * @brief Reads damaged variants of HDF5 files.
 */
class TestIOHDF5Fuzz
{
public:
    void survivesDamagedFiles();
    void survivesDamagedStructures();
};

//=============================================================================================================

void TestIOHDF5Fuzz::survivesDamagedFiles()
{
    Outcome outcome;
    std::vector<std::filesystem::path> seeds;
    for (const auto& entry : std::filesystem::directory_iterator(kData)) {
        if (entry.path().extension() == ".h5") {
            seeds.push_back(entry.path());
        }
    }
    std::sort(seeds.begin(), seeds.end());
    MNE_VERIFY(seeds.size() >= 12);
    const std::size_t perFile = mutants_per_file();
    for (std::size_t s = 0; s < seeds.size(); ++s) {
        const std::vector<std::byte> original = read_file_bytes(seeds[s]).value_or(std::vector<std::byte>());
        MNE_VERIFY(!original.empty());
        std::mt19937_64 random(0x4844463500000000ULL + s);
        const auto below = [&random](std::uint64_t n) {
            return n == 0 ? 0 : random() % n;
        };
        for (std::size_t m = 0; m < perFile; ++m) {
            std::vector<std::byte> bytes = original;
            // Most metadata is in the first kilobytes; aim half of the mutations there
            const std::uint64_t span = m % 2 == 0 ? std::min<std::uint64_t>(bytes.size(), 4096) : bytes.size();
            switch (m % 5) {
                case 0: // flip a few bits
                    for (std::uint64_t k = 0, n = 1 + below(4); k < n; ++k) {
                        bytes[below(span)] ^= static_cast<std::byte>(1u << below(8));
                    }
                    break;
                case 1: // overwrite a field with all ones (the undefined address) or a large number
                    for (std::uint64_t at = below(span), k = 0; k < 8 && at + k < bytes.size(); ++k) {
                        bytes[at + k] = m % 3 == 0 ? std::byte{0xFF} : static_cast<std::byte>(below(256));
                    }
                    break;
                case 2: // random bytes
                    for (std::uint64_t k = 0, n = 1 + below(16); k < n; ++k) {
                        bytes[below(span)] = static_cast<std::byte>(below(256));
                    }
                    break;
                case 3: // cut the file
                    bytes.resize(below(bytes.size()));
                    break;
                default: // a small number in a field: sizes and counts become plausible
                    bytes[below(span)] = static_cast<std::byte>(below(4));
                    break;
            }
            read_variant(std::move(bytes), outcome);
        }
        // The undamaged file reads without an error
        Outcome clean;
        read_variant(original, clean);
        MNE_VERIFY2(clean.opened == 1 && clean.errors.empty(), utf8_from_path(seeds[s].filename()).c_str());
    }
    std::printf("HDF5 mutation test: %zu variants of %zu files, %zu opened, %zu values read; errors: Format %zu, Unsupported %zu, NotFound %zu, InvalidArgument %zu, Io %zu\n", outcome.variants, seeds.size(), outcome.opened, outcome.values, outcome.errors[ErrorCode::Format], outcome.errors[ErrorCode::Unsupported], outcome.errors[ErrorCode::NotFound], outcome.errors[ErrorCode::InvalidArgument], outcome.errors[ErrorCode::Io]);
    MNE_VERIFY2(outcome.exceptions.empty(), outcome.exceptions.empty() ? "" : outcome.exceptions.front().c_str());
    MNE_COMPARE(outcome.variants, seeds.size() * perFile);
    MNE_VERIFY(outcome.errors[ErrorCode::Format] > 0);
    MNE_VERIFY(outcome.opened > 0);
}

//=============================================================================================================

void TestIOHDF5Fuzz::survivesDamagedStructures()
{
    Outcome outcome;
    std::size_t structures = 0;
    std::size_t checksummed = 0;
    std::vector<std::filesystem::path> seeds;
    for (const auto& entry : std::filesystem::directory_iterator(kData)) {
        if (entry.path().extension() == ".h5") {
            seeds.push_back(entry.path());
        }
    }
    std::sort(seeds.begin(), seeds.end());
    for (const std::filesystem::path& seed : seeds) {
        const std::vector<std::byte> original = read_file_bytes(seed).value_or(std::vector<std::byte>());
        MNE_VERIFY(!original.empty());
        // Which file it is at, should a variant end the program on one platform only
        std::printf("structures of %s\n", utf8_from_path(seed.filename()).c_str());
        std::fflush(stdout);
        for (const Structure& structure : structures_of(original, 3)) {
            std::printf("  structure at %zu\n", structure.at);
            std::fflush(stdout);
            ++structures;
            checksummed += structure.checked > 0 ? 1 : 0;
            // Every byte of the fields after the signature: all ones, zero and one more, the checksum made to match
            // The fixed fields are in the first 48 bytes of every structure, each edited three ways; the entries of a
            // checksummed one after them (chunk addresses and sizes of the chunk indexes) once
            const std::size_t end = std::min({structure.at + (structure.checked > 0 ? std::min<std::size_t>(structure.checked, 160) : 48), original.size()});
            for (std::size_t at = structure.at + 4; at < end; ++at) {
                for (int edit = 0; edit < (at < structure.at + 48 ? 3 : 1); ++edit) {
                    std::vector<std::byte> bytes = original;
                    bytes[at] = edit == 0 ? std::byte{0xFF} : (edit == 1 ? std::byte{0} : static_cast<std::byte>(std::to_integer<std::uint8_t>(bytes[at]) + 1));
                    if (bytes[at] == original[at]) {
                        continue;
                    }
                    if (structure.checked > 0) {
                        const std::uint32_t sum = lookup3(std::span<const std::byte>(bytes).subspan(structure.at, structure.checked));
                        for (std::size_t b = 0; b < 4; ++b) {
                            bytes[structure.at + structure.checked + b] = static_cast<std::byte>((sum >> (8 * b)) & 0xFFu);
                        }
                    }
                    read_variant(std::move(bytes), outcome);
                }
            }
        }
    }
    std::printf("HDF5 structure test: %zu variants of %zu structures (%zu with a checksum), %zu opened, %zu values read; errors: Format %zu, Unsupported %zu, NotFound %zu, InvalidArgument %zu, Io %zu\n", outcome.variants, structures, checksummed, outcome.opened, outcome.values, outcome.errors[ErrorCode::Format], outcome.errors[ErrorCode::Unsupported], outcome.errors[ErrorCode::NotFound], outcome.errors[ErrorCode::InvalidArgument], outcome.errors[ErrorCode::Io]);
    MNE_VERIFY2(outcome.exceptions.empty(), outcome.exceptions.empty() ? "" : outcome.exceptions.front().c_str());
    MNE_VERIFY(structures > 100 && checksummed > 20);
    MNE_VERIFY(outcome.errors[ErrorCode::Format] > 0 && outcome.errors[ErrorCode::Unsupported] > 0);
}

//=============================================================================================================

MNE_TEST_MAIN(TestIOHDF5Fuzz, MNE_TEST(survivesDamagedFiles), MNE_TEST(survivesDamagedStructures))
