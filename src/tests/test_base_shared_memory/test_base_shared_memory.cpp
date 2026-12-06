//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_shared_memory.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests SharedMemorySegment: names, create and open, ownership of the name, moves, and a second process that
 *           writes into a segment this one created.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/process.h>
#include <mne/base/shared_memory.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <format>
#include <string>
#include <string_view>
#include <utility>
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

constexpr std::string_view kChild = "--child-write";
constexpr std::string_view kText = "written by the child";

/** @return A segment name unique to this process and @p tag. */
std::string unique_name(std::string_view tag)
{
    return std::format("mnet{}{}", current_process_id(), tag);
}

/** What this executable does when started with --child-write <name>: writes kText into the segment. */
int child(const char* name)
{
    auto segment = SharedMemorySegment::open(name);
    if (!segment || segment->bytes().size() < kText.size() || segment->owner()) {
        return 1;
    }
    std::memcpy(segment->bytes().data(), kText.data(), kText.size());
    return 0;
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests SharedMemorySegment.
 */
class TestBaseSharedMemory : public QObject
{
    Q_OBJECT

private slots:
    void checksNames();
    void createsAndOpensASegment();
    void refusesATakenNameAndAMissingSegment();
    void removesTheNameWithItsCreator();
    void movesTheMapping();
    void sharesTheBytesWithAnotherProcess();
};

//=============================================================================================================

void TestBaseSharedMemory::checksNames()
{
    QVERIFY(SharedMemorySegment::valid_name("mne123-4"));
    QVERIFY(SharedMemorySegment::valid_name("a.b_c-D"));
    QVERIFY(!SharedMemorySegment::valid_name(""));
    QVERIFY(!SharedMemorySegment::valid_name("with/slash"));
    QVERIFY(!SharedMemorySegment::valid_name("with space"));
    QVERIFY(SharedMemorySegment::valid_name(std::string(SharedMemorySegment::kMaxNameLength, 'x')));
    QVERIFY(!SharedMemorySegment::valid_name(std::string(SharedMemorySegment::kMaxNameLength + 1, 'x')));
    const auto invalid = SharedMemorySegment::create("bad name", 64);
    QVERIFY(!invalid);
    QCOMPARE(invalid.error().code, ErrorCode::Format);
    const auto empty = SharedMemorySegment::create(unique_name("e"), 0);
    QVERIFY(!empty);
    QCOMPARE(empty.error().code, ErrorCode::Format);
    QVERIFY(!SharedMemorySegment::open("bad/name"));
}

//=============================================================================================================

void TestBaseSharedMemory::createsAndOpensASegment()
{
    const std::string name = unique_name("a");
    auto created = SharedMemorySegment::create(name, 10000);
    QVERIFY2(created, created ? "" : created.error().what());
    QVERIFY(created->valid());
    QVERIFY(created->owner());
    QCOMPARE(created->name(), name);
    QCOMPARE(created->bytes().size(), std::size_t{10000});
    QVERIFY(std::ranges::all_of(created->bytes(), [](std::byte b) { return b == std::byte{0}; }));
    created->bytes()[123] = std::byte{42};

    auto opened = SharedMemorySegment::open(name);
    QVERIFY2(opened, opened ? "" : opened.error().what());
    QVERIFY(!opened->owner());
    QVERIFY(opened->bytes().size() >= std::size_t{10000});
    QCOMPARE(opened->bytes()[123], std::byte{42});
    opened->bytes()[7] = std::byte{9};
    const SharedMemorySegment& constant = *created;
    QCOMPARE(constant.bytes()[7], std::byte{9});
}

//=============================================================================================================

void TestBaseSharedMemory::refusesATakenNameAndAMissingSegment()
{
    const std::string name = unique_name("b");
    auto created = SharedMemorySegment::create(name, 64);
    QVERIFY(created);
    const auto again = SharedMemorySegment::create(name, 64);
    QVERIFY(!again);
    QCOMPARE(again.error().code, ErrorCode::Io);
    const auto missing = SharedMemorySegment::open(unique_name("missing"));
    QVERIFY(!missing);
    QCOMPARE(missing.error().code, ErrorCode::NotFound);
}

//=============================================================================================================

void TestBaseSharedMemory::removesTheNameWithItsCreator()
{
    const std::string name = unique_name("c");
    {
        auto created = SharedMemorySegment::create(name, 64);
        QVERIFY(created);
    }
    const auto gone = SharedMemorySegment::open(name);
    QVERIFY(!gone);
    QCOMPARE(gone.error().code, ErrorCode::NotFound);
    // The name can be taken again
    QVERIFY(SharedMemorySegment::create(name, 64));
}

//=============================================================================================================

void TestBaseSharedMemory::movesTheMapping()
{
    const std::string name = unique_name("d");
    auto created = SharedMemorySegment::create(name, 256);
    QVERIFY(created);
    SharedMemorySegment moved(std::move(*created));
    QVERIFY(moved.valid());
    QVERIFY(!created->valid()); // NOLINT(bugprone-use-after-move): the moved-from segment is empty by contract
    QVERIFY(created->name().empty());
    SharedMemorySegment assigned;
    QVERIFY(!assigned.valid());
    QVERIFY(assigned.bytes().empty());
    assigned = std::move(moved);
    QVERIFY(assigned.valid());
    QVERIFY(assigned.owner());
    QCOMPARE(assigned.name(), name);
    QVERIFY(SharedMemorySegment::open(name));
    assigned = SharedMemorySegment();
    QVERIFY(!SharedMemorySegment::open(name));
}

//=============================================================================================================

void TestBaseSharedMemory::sharesTheBytesWithAnotherProcess()
{
    const std::string name = unique_name("p");
    auto created = SharedMemorySegment::create(name, 4096);
    QVERIFY(created);
    const ProcessResult child =
        run_process(path_from_utf8(QCoreApplication::applicationFilePath().toStdString()), std::vector<std::string>{std::string(kChild), name});
    QVERIFY2(child.ok(), child.std_err.c_str());
    const std::string_view written(reinterpret_cast<const char*>(created->bytes().data()), kText.size());
    QVERIFY(written == kText);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (argc > 2 && std::string_view(argv[1]) == kChild) {
        return child(argv[2]);
    }
    QCoreApplication app(argc, argv);
    TestBaseSharedMemory test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_base_shared_memory.moc"
