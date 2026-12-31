//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_file.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of HDF5File, HDF5Object, HDF5Group, HDF5Dataset and HDF5Attribute.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_file.h"
#include "hdf5_format_p.h"

#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <new>
#include <stdexcept>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::hdf5_detail;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

std::string joined(const std::string& parent, std::string_view path)
{
    if (path.starts_with('/')) {
        return std::string(path);
    }
    return parent == "/" ? "/" + std::string(path) : parent + "/" + std::string(path);
}

/**
 * Runs a read that allocates from sizes in the file; a damaged file stays within the limits of the reader, but what
 * fits into memory depends on the machine (Windows commits what is allocated where macOS and Linux overcommit), so an
 * allocation that fails is an error of the read, not an exception that ends the program.
 */
template<class Read>
auto without_exceptions(Read&& read) -> decltype(read())
{
    try {
        return read();
    } catch (const std::bad_alloc&) {
        return std::unexpected(Error(ErrorCode::Unsupported, "HDF5: the value does not fit into memory"));
    } catch (const std::length_error&) {
        return std::unexpected(Error(ErrorCode::Unsupported, "HDF5: the value is larger than a vector can hold"));
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5FileData (handles)
//=============================================================================================================

HDF5Group HDF5FileData::makeGroup(std::shared_ptr<HDF5FileData> file, std::shared_ptr<const HDF5ObjectData> object, std::string path)
{
    HDF5Group g;
    g.m_file = std::move(file);
    g.m_object = std::move(object);
    g.m_path = std::move(path);
    return g;
}

//=============================================================================================================

HDF5Dataset HDF5FileData::makeDataset(std::shared_ptr<HDF5FileData> file, std::shared_ptr<const HDF5ObjectData> object, std::string path, HDF5Datatype type, HDF5Dataspace space)
{
    HDF5Dataset d;
    d.m_type = std::move(type);
    d.m_space = std::move(space);
    d.m_file = std::move(file);
    d.m_object = std::move(object);
    d.m_path = std::move(path);
    return d;
}

//=============================================================================================================

HDF5Attribute HDF5FileData::makeAttribute(std::shared_ptr<HDF5FileData> file, std::string name, HDF5Datatype type, HDF5Dataspace space, std::vector<std::byte> data)
{
    HDF5Attribute a;
    a.m_file = std::move(file);
    a.m_name = std::move(name);
    a.m_type = std::move(type);
    a.m_space = std::move(space);
    a.m_data = std::move(data);
    return a;
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5Attribute
//=============================================================================================================

const std::string& HDF5Attribute::name() const
{
    return m_name;
}

//=============================================================================================================

const HDF5Datatype& HDF5Attribute::datatype() const
{
    return m_type;
}

//=============================================================================================================

const HDF5Dataspace& HDF5Attribute::dataspace() const
{
    return m_space;
}

//=============================================================================================================

Expected<HDF5Value> HDF5Attribute::read() const
{
    return without_exceptions([this] { return HDF5ValueCodec::decode(m_data, m_type, m_space.dims(), m_space.kind() == HDF5DataspaceKind::Null, m_file.get()); });
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5Object
//=============================================================================================================

std::uint64_t HDF5Object::address() const
{
    return m_object ? m_object->address : kUndefinedAddress;
}

//=============================================================================================================

const std::string& HDF5Object::path() const
{
    return m_path;
}

//=============================================================================================================

Expected<std::vector<std::string>> HDF5Object::attributeNames() const
{
    auto all = m_file->attributes(*m_object);
    if (!all) {
        return std::unexpected(all.error());
    }
    std::vector<std::string> names;
    for (const HDF5Attribute& a : *all) {
        names.push_back(a.name());
    }
    return names;
}

//=============================================================================================================

bool HDF5Object::hasAttribute(std::string_view name) const
{
    return attribute(name).has_value();
}

//=============================================================================================================

Expected<HDF5Attribute> HDF5Object::attribute(std::string_view name) const
{
    auto all = m_file->attributes(*m_object);
    if (!all) {
        return std::unexpected(all.error());
    }
    for (HDF5Attribute& a : *all) {
        if (a.name() == name) {
            return std::move(a);
        }
    }
    return std::unexpected(Error(ErrorCode::NotFound, std::format("HDF5: {} has no attribute {}", m_path, name)));
}

//=============================================================================================================

Expected<HDF5Value> HDF5Object::readAttribute(std::string_view name) const
{
    auto a = attribute(name);
    if (!a) {
        return std::unexpected(a.error());
    }
    return a->read();
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5Group
//=============================================================================================================

Expected<std::vector<std::string>> HDF5Group::linkNames() const
{
    auto all = m_file->links(*m_object);
    if (!all) {
        return std::unexpected(all.error());
    }
    std::vector<std::string> names;
    names.reserve(all->size());
    for (const Link& l : *all) {
        names.push_back(l.name);
    }
    return names;
}

//=============================================================================================================

Expected<std::vector<std::string>> HDF5Group::linkNamesInCreationOrder() const
{
    auto all = m_file->links(*m_object);
    if (!all) {
        return std::unexpected(all.error());
    }
    // Keep the cached name order intact and use it to break ties in creation order.
    std::vector<const Link*> ordered;
    ordered.reserve(all->size());
    for (const Link& link : *all) {
        ordered.push_back(&link);
    }
    std::stable_sort(ordered.begin(), ordered.end(), [](const Link* a, const Link* b) { return a->creationOrder < b->creationOrder; });
    std::vector<std::string> names;
    names.reserve(ordered.size());
    for (const Link* link : ordered) {
        names.push_back(link->name);
    }
    return names;
}

//=============================================================================================================

Expected<HDF5ObjectKind> HDF5Group::kindOf(std::string_view path) const
{
    auto address = m_file->resolve(m_object->address, path, false);
    if (!address) {
        return std::unexpected(address.error());
    }
    if (*address == kUndefinedAddress) {
        return HDF5ObjectKind::SoftLink;
    }
    return m_file->kindOf(*address);
}

//=============================================================================================================

bool HDF5Group::contains(std::string_view path) const
{
    auto address = m_file->resolve(m_object->address, path, true);
    if (!address) {
        return false;
    }
    auto kind = m_file->kindOf(*address);
    return kind && (*kind == HDF5ObjectKind::Group || *kind == HDF5ObjectKind::Dataset);
}

//=============================================================================================================

Expected<HDF5Group> HDF5Group::group(std::string_view path) const
{
    auto address = m_file->resolve(m_object->address, path, true);
    if (!address) {
        return std::unexpected(address.error());
    }
    auto object = m_file->object(*address);
    if (!object) {
        return std::unexpected(object.error());
    }
    if ((*object)->isDataset() || !(*object)->isGroup()) {
        return std::unexpected(Error(ErrorCode::NotFound, std::format("HDF5: {} is not a group", joined(m_path, path))));
    }
    return HDF5FileData::makeGroup(m_file, *object, joined(m_path, path));
}

//=============================================================================================================

Expected<HDF5Dataset> HDF5Group::dataset(std::string_view path) const
{
    auto address = m_file->resolve(m_object->address, path, true);
    if (!address) {
        return std::unexpected(address.error());
    }
    auto object = m_file->object(*address);
    if (!object) {
        return std::unexpected(object.error());
    }
    if (!(*object)->isDataset()) {
        return std::unexpected(Error(ErrorCode::NotFound, std::format("HDF5: {} is not a dataset", joined(m_path, path))));
    }
    // Check the type, space and layout once, so the accessors cannot fail
    auto type = m_file->datatypeOf(**object);
    auto space = m_file->dataspaceOf(**object);
    auto layout = m_file->layoutOf(**object);
    if (!type || !space || !layout) {
        return std::unexpected(!type ? type.error() : (!space ? space.error() : layout.error()));
    }
    return HDF5FileData::makeDataset(m_file, *object, joined(m_path, path), *std::move(type), *std::move(space));
}

//=============================================================================================================

Expected<std::string> HDF5Group::softLinkTarget(std::string_view name) const
{
    auto all = m_file->links(*m_object);
    if (!all) {
        return std::unexpected(all.error());
    }
    for (const Link& l : *all) {
        if (l.name == name && (l.kind == HDF5ObjectKind::SoftLink || l.kind == HDF5ObjectKind::ExternalLink)) {
            return l.target;
        }
    }
    return std::unexpected(Error(ErrorCode::NotFound, std::format("HDF5: {} has no soft link {}", m_path, name)));
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5Dataset
//=============================================================================================================

const HDF5Datatype& HDF5Dataset::datatype() const
{
    return m_type;
}

//=============================================================================================================

const HDF5Dataspace& HDF5Dataset::dataspace() const
{
    return m_space;
}

//=============================================================================================================

HDF5Layout HDF5Dataset::layout() const
{
    auto layout = m_file->layoutOf(*m_object);
    return layout ? layout->layoutClass : HDF5Layout::Contiguous;
}

//=============================================================================================================

HDF5ChunkIndex HDF5Dataset::chunkIndex() const
{
    auto layout = m_file->layoutOf(*m_object);
    return layout ? layout->index : HDF5ChunkIndex::None;
}

//=============================================================================================================

std::vector<std::uint64_t> HDF5Dataset::chunkShape() const
{
    auto layout = m_file->layoutOf(*m_object);
    return layout && layout->layoutClass == HDF5Layout::Chunked ? layout->chunk : std::vector<std::uint64_t>();
}

//=============================================================================================================

std::vector<HDF5Filter> HDF5Dataset::filters() const
{
    std::vector<HDF5Filter> out;
    auto pipeline = m_file->filtersOf(*m_object);
    if (pipeline) {
        for (const Filter& f : *pipeline) {
            out.push_back(static_cast<HDF5Filter>(f.id));
        }
    }
    return out;
}

//=============================================================================================================

Expected<HDF5Value> HDF5Dataset::read() const
{
    const std::vector<std::uint64_t> start(m_space.dims().size(), 0);
    return read(start, m_space.dims());
}

//=============================================================================================================

Expected<HDF5Value> HDF5Dataset::read(std::span<const std::uint64_t> start, std::span<const std::uint64_t> count) const
{
    return without_exceptions([&]() -> Expected<HDF5Value> {
        auto raw = m_file->readElements(*m_object, m_type, m_space, start, count);
        if (!raw) {
            return std::unexpected(raw.error());
        }
        return HDF5ValueCodec::decode(*raw, m_type, std::vector<std::uint64_t>(count.begin(), count.end()), m_space.kind() == HDF5DataspaceKind::Null, m_file.get());
    });
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5File
//=============================================================================================================

Expected<HDF5File> HDF5File::open(const std::filesystem::path& path)
{
    auto stream = FileByteStream::open(path, FileByteStream::Mode::Read);
    if (!stream) {
        return std::unexpected(Error(ErrorCode::Io, std::format("HDF5: cannot open {}", utf8_from_path(path))));
    }
    auto data = without_exceptions([&stream] { return HDF5FileData::open(std::move(stream)); });
    if (!data) {
        return std::unexpected(Error(data.error().code, std::format("{} ({})", data.error().what(), utf8_from_path(path))));
    }
    HDF5File file;
    file.m_data = *std::move(data);
    return file;
}

//=============================================================================================================

Expected<HDF5File> HDF5File::fromBytes(std::vector<std::byte> bytes)
{
    auto data = without_exceptions([&bytes] { return HDF5FileData::open(std::make_unique<MemoryByteStream>(std::move(bytes))); });
    if (!data) {
        return std::unexpected(data.error());
    }
    HDF5File file;
    file.m_data = *std::move(data);
    return file;
}

//=============================================================================================================

int HDF5File::superblockVersion() const
{
    return m_data->superblockVersion;
}

//=============================================================================================================

std::uint64_t HDF5File::superblockOffset() const
{
    return m_data->superblockOffset;
}

//=============================================================================================================

HDF5Group HDF5File::root() const
{
    // open() read the root object header, so it is in the cache
    return HDF5FileData::makeGroup(m_data, m_data->headers.at(m_data->rootAddress), "/");
}

//=============================================================================================================

Expected<std::string> HDF5File::pathOf(std::uint64_t address) const
{
    return m_data->pathOf(address);
}
