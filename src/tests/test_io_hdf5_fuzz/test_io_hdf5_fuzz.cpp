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
 *           UndefinedBehaviorSanitizer after changing the reader.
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
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <random>
#include <string>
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
}

std::size_t mutants_per_file()
{
    if (const char* count = std::getenv("MNE_CPP_HDF5_FUZZ_MUTANTS")) {
        return static_cast<std::size_t>(std::strtoul(count, nullptr, 10));
    }
    return 400;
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
    MNE_COMPARE(outcome.variants, seeds.size() * perFile);
    MNE_VERIFY(outcome.errors[ErrorCode::Format] > 0);
    MNE_VERIFY(outcome.opened > 0);
}

//=============================================================================================================

MNE_TEST_MAIN(TestIOHDF5Fuzz, MNE_TEST(survivesDamagedFiles))
