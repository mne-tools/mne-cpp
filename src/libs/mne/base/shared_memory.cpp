//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     shared_memory.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SharedMemorySegment with shm_open() and mmap(), or a named file mapping on Windows.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "shared_memory.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <cstring>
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

#if defined(_WIN32)
/** @return The name of the file mapping, in the namespace of the logon session. */
std::wstring mapping_name(std::string_view name)
{
    std::wstring wide = L"Local\\mne_";
    wide.append(name.begin(), name.end()); // valid names are ASCII
    return wide;
}

/** @return The message of the last Windows error. */
std::string last_error()
{
    return std::system_category().message(static_cast<int>(GetLastError()));
}
#elif !defined(__EMSCRIPTEN__)
/** @return The POSIX name of the shared memory object. */
std::string object_name(std::string_view name)
{
    std::string path = "/";
    path.append(name);
    return path;
}
#endif

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SharedMemorySegment::~SharedMemorySegment()
{
    release();
}

//=============================================================================================================

SharedMemorySegment::SharedMemorySegment(SharedMemorySegment&& other) noexcept
: m_name(std::move(other.m_name))
, m_data(std::exchange(other.m_data, nullptr))
, m_size(std::exchange(other.m_size, 0))
, m_handle(std::exchange(other.m_handle, nullptr))
, m_owner(std::exchange(other.m_owner, false))
{
    other.m_name.clear();
}

//=============================================================================================================

SharedMemorySegment& SharedMemorySegment::operator=(SharedMemorySegment&& other) noexcept
{
    if (this != &other) {
        release();
        m_name = std::move(other.m_name);
        other.m_name.clear();
        m_data = std::exchange(other.m_data, nullptr);
        m_size = std::exchange(other.m_size, 0);
        m_handle = std::exchange(other.m_handle, nullptr);
        m_owner = std::exchange(other.m_owner, false);
    }
    return *this;
}

//=============================================================================================================

bool SharedMemorySegment::valid_name(std::string_view name) noexcept
{
    return !name.empty() && name.size() <= kMaxNameLength && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    });
}

//=============================================================================================================

Expected<SharedMemorySegment> SharedMemorySegment::create(std::string_view name, std::size_t bytes)
{
    if (!valid_name(name)) {
        return fail(ErrorCode::Format, "'{}' is no shared-memory name (1 to {} letters, digits, '.', '_' or '-')", name, kMaxNameLength);
    }
    if (bytes == 0) {
        return fail(ErrorCode::Format, "shared memory '{}' needs at least one byte", name);
    }
#if defined(__EMSCRIPTEN__)
    return fail(ErrorCode::Unsupported, "WebAssembly has no shared memory between processes ('{}')", name);
#else
    SharedMemorySegment segment;
#if defined(_WIN32)
    const std::wstring wide = mapping_name(name);
    const auto size = static_cast<std::uint64_t>(bytes);
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, static_cast<DWORD>(size >> 32U),
                                        static_cast<DWORD>(size & 0xFFFFFFFFU), wide.c_str());
    if (mapping == nullptr) {
        return fail(ErrorCode::Io, "cannot create shared memory '{}': {}", name, last_error());
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mapping);
        return fail(ErrorCode::Io, "shared memory '{}' exists already", name);
    }
    void* view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, bytes);
    if (view == nullptr) {
        const std::string error = last_error();
        CloseHandle(mapping);
        return fail(ErrorCode::Io, "cannot map shared memory '{}': {}", name, error);
    }
    segment.m_handle = mapping;
    segment.m_data = static_cast<std::byte*>(view);
#else
    const std::string path = object_name(name);
    const int fd = shm_open(path.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        return fail(ErrorCode::Io, "cannot create shared memory '{}': {}", name, std::generic_category().message(errno));
    }
    if (ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
        const int error = errno;
        close(fd);
        shm_unlink(path.c_str());
        return fail(ErrorCode::Io, "cannot size shared memory '{}' to {} bytes: {}", name, bytes, std::generic_category().message(error));
    }
    void* view = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (view == MAP_FAILED) {
        const int error = errno;
        shm_unlink(path.c_str());
        return fail(ErrorCode::Io, "cannot map shared memory '{}': {}", name, std::generic_category().message(error));
    }
    segment.m_data = static_cast<std::byte*>(view);
#endif
    segment.m_name = std::string(name);
    segment.m_size = bytes;
    segment.m_owner = true;
    std::memset(segment.m_data, 0, bytes);
    return segment;
#endif
}

//=============================================================================================================

Expected<SharedMemorySegment> SharedMemorySegment::open(std::string_view name)
{
    if (!valid_name(name)) {
        return fail(ErrorCode::Format, "'{}' is no shared-memory name (1 to {} letters, digits, '.', '_' or '-')", name, kMaxNameLength);
    }
#if defined(__EMSCRIPTEN__)
    return fail(ErrorCode::Unsupported, "WebAssembly has no shared memory between processes ('{}')", name);
#else
    SharedMemorySegment segment;
#if defined(_WIN32)
    const std::wstring wide = mapping_name(name);
    HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, wide.c_str());
    if (mapping == nullptr) {
        return fail(GetLastError() == ERROR_FILE_NOT_FOUND ? ErrorCode::NotFound : ErrorCode::Io, "cannot open shared memory '{}': {}", name, last_error());
    }
    void* view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (view == nullptr) {
        const std::string error = last_error();
        CloseHandle(mapping);
        return fail(ErrorCode::Io, "cannot map shared memory '{}': {}", name, error);
    }
    MEMORY_BASIC_INFORMATION info{};
    VirtualQuery(view, &info, sizeof(info));
    segment.m_handle = mapping;
    segment.m_data = static_cast<std::byte*>(view);
    segment.m_size = info.RegionSize;
#else
    const std::string path = object_name(name);
    const int fd = shm_open(path.c_str(), O_RDWR, 0600);
    if (fd < 0) {
        const int error = errno;
        return fail(error == ENOENT ? ErrorCode::NotFound : ErrorCode::Io, "cannot open shared memory '{}': {}", name, std::generic_category().message(error));
    }
    struct stat status{};
    if (fstat(fd, &status) != 0 || status.st_size <= 0) {
        close(fd);
        return fail(ErrorCode::Io, "shared memory '{}' has no size", name);
    }
    const auto bytes = static_cast<std::size_t>(status.st_size);
    void* view = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (view == MAP_FAILED) {
        return fail(ErrorCode::Io, "cannot map shared memory '{}': {}", name, std::generic_category().message(errno));
    }
    segment.m_data = static_cast<std::byte*>(view);
    segment.m_size = bytes;
#endif
    segment.m_name = std::string(name);
    return segment;
#endif
}

//=============================================================================================================

std::span<std::byte> SharedMemorySegment::bytes() noexcept
{
    return {m_data, m_size};
}

//=============================================================================================================

std::span<const std::byte> SharedMemorySegment::bytes() const noexcept
{
    return {m_data, m_size};
}

//=============================================================================================================

const std::string& SharedMemorySegment::name() const noexcept
{
    return m_name;
}

//=============================================================================================================

bool SharedMemorySegment::owner() const noexcept
{
    return m_owner;
}

//=============================================================================================================

bool SharedMemorySegment::valid() const noexcept
{
    return m_data != nullptr;
}

//=============================================================================================================

void SharedMemorySegment::release() noexcept
{
    if (m_data == nullptr) {
        return;
    }
#if defined(_WIN32)
    UnmapViewOfFile(m_data);
    CloseHandle(m_handle);
#elif !defined(__EMSCRIPTEN__)
    munmap(m_data, m_size);
    if (m_owner) {
        shm_unlink(object_name(m_name).c_str());
    }
#endif
    m_data = nullptr;
    m_size = 0;
    m_handle = nullptr;
    m_owner = false;
    m_name.clear();
}
