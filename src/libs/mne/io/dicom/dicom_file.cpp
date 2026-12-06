//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     dicom_file.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The minimal DICOM reader and writer: data elements of implicit and explicit VR little endian.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dicom_file.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::uint32_t kUndefinedLength = 0xFFFFFFFFU;
constexpr const char* kImplicitLittle = "1.2.840.10008.1.2";
constexpr const char* kExplicitLittle = "1.2.840.10008.1.2.1";
constexpr const char* kMRImageStorage = "1.2.840.10008.5.1.4.1.1.4";
constexpr const char* kImplementationUID = "1.2.826.0.1.3680043.10.1418.3.0";

/** A tag as group << 16 | element. */
constexpr std::uint32_t tag_of(std::uint16_t group, std::uint16_t element) noexcept
{
    return (static_cast<std::uint32_t>(group) << 16U) | element;
}

constexpr std::uint32_t kItem = tag_of(0xFFFE, 0xE000);
constexpr std::uint32_t kItemEnd = tag_of(0xFFFE, 0xE00D);
constexpr std::uint32_t kSequenceEnd = tag_of(0xFFFE, 0xE0DD);
constexpr std::uint32_t kPixelData = tag_of(0x7FE0, 0x0010);

/** Whether an explicit VR has a 4-byte length after two reserved bytes. */
bool long_vr(std::string_view vr) noexcept
{
    for (const char* candidate : {"OB", "OD", "OF", "OL", "OV", "OW", "SQ", "SV", "UC", "UN", "UR", "UT", "UV"}) {
        if (vr == candidate) {
            return true;
        }
    }
    return false;
}

/** One data element: its tag, VR (empty in implicit VR), length and where its value starts. */
struct Element
{
    std::uint32_t tag = 0;
    std::string_view vr;
    std::uint32_t length = 0;
    std::size_t value = 0;
};

/** Reads data elements of little-endian bytes. */
class ElementReader
{
public:
    ElementReader(const std::vector<std::uint8_t>& bytes, std::size_t position)
    : m_bytes(bytes)
    , m_position(position)
    {
    }

    [[nodiscard]] std::size_t position() const noexcept
    {
        return m_position;
    }

    [[nodiscard]] bool at_end() const noexcept
    {
        return m_position >= m_bytes.size();
    }

    [[nodiscard]] std::uint16_t u16(std::size_t at) const noexcept
    {
        return static_cast<std::uint16_t>(m_bytes[at] | (m_bytes[at + 1] << 8U));
    }

    [[nodiscard]] std::uint32_t u32(std::size_t at) const noexcept
    {
        return static_cast<std::uint32_t>(m_bytes[at]) | (static_cast<std::uint32_t>(m_bytes[at + 1]) << 8U) |
            (static_cast<std::uint32_t>(m_bytes[at + 2]) << 16U) | (static_cast<std::uint32_t>(m_bytes[at + 3]) << 24U);
    }

    /** The next element's header; nullopt if the bytes end inside it. */
    std::optional<Element> next(bool explicitVR)
    {
        if (m_position + 8 > m_bytes.size()) {
            return std::nullopt;
        }
        Element element;
        element.tag = tag_of(u16(m_position), u16(m_position + 2));
        const bool delimiter = (element.tag >> 16U) == 0xFFFE;
        if (explicitVR && !delimiter) {
            element.vr = std::string_view(reinterpret_cast<const char*>(m_bytes.data() + m_position + 4), 2);
            if (long_vr(element.vr)) {
                if (m_position + 12 > m_bytes.size()) {
                    return std::nullopt;
                }
                element.length = u32(m_position + 8);
                element.value = m_position + 12;
            } else {
                element.length = u16(m_position + 6);
                element.value = m_position + 8;
            }
        } else {
            element.length = u32(m_position + 4);
            element.value = m_position + 8;
        }
        m_position = element.value;
        return element;
    }

    /** Moves past the value of @p element; false if the bytes end before it does. */
    bool skip_value(const Element& element, bool explicitVR)
    {
        if (element.length != kUndefinedLength) {
            if (element.value + element.length > m_bytes.size()) {
                return false;
            }
            m_position = element.value + element.length;
            return true;
        }
        // A sequence of undefined length (also an implicit or UN element of undefined length): items until its end
        return skip_until(kSequenceEnd, explicitVR && element.vr != "UN");
    }

    /** Skips elements and items until the delimiter @p end; false if the bytes end first. */
    bool skip_until(std::uint32_t end, bool explicitVR)
    {
        while (true) {
            auto element = next(explicitVR);
            if (!element) {
                return false;
            }
            if (element->tag == end) {
                return true;
            }
            if (element->tag == kItem) {
                if (element->length == kUndefinedLength) {
                    if (!skip_until(kItemEnd, explicitVR)) {
                        return false;
                    }
                } else if (!skip_value(*element, explicitVR)) {
                    return false;
                }
                continue;
            }
            if (!skip_value(*element, explicitVR)) {
                return false;
            }
        }
    }

private:
    const std::vector<std::uint8_t>& m_bytes;
    std::size_t m_position;
};

/** The value of a text element without padding. */
std::string text_of(const std::vector<std::uint8_t>& bytes, const Element& element)
{
    std::string text(reinterpret_cast<const char*>(bytes.data() + element.value), element.length);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\0')) {
        text.pop_back();
    }
    const std::size_t first = text.find_first_not_of(' ');
    return first == std::string::npos ? std::string() : text.substr(first);
}

/** The numbers of a DS or IS value, separated by '\\'. */
std::vector<double> numbers_of(const std::string& text)
{
    std::vector<double> values;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = std::min(text.find('\\', start), text.size());
        std::string_view field(text.data() + start, end - start);
        while (!field.empty() && field.front() == ' ') {
            field.remove_prefix(1);
        }
        while (!field.empty() && field.back() == ' ') {
            field.remove_suffix(1);
        }
        if (!field.empty() && field.front() == '+') {
            field.remove_prefix(1);
        }
        double value = 0.0;
        if (!field.empty() && std::from_chars(field.data(), field.data() + field.size(), value).ec == std::errc()) {
            values.push_back(value);
        }
        start = end + 1;
    }
    return values;
}

/** A TM value (HHMMSS.FFFFFF, or HH:MM:SS) in seconds since midnight. */
std::optional<double> time_of(std::string text)
{
    std::erase(text, ':');
    if (text.size() < 2) {
        return std::nullopt;
    }
    const auto field = [&text](std::size_t at) {
        return at + 2 <= text.size() ? (text[at] - '0') * 10 + (text[at + 1] - '0') : 0;
    };
    double seconds = field(0) * 3600.0 + field(2) * 60.0 + field(4);
    if (text.size() > 6 && text[6] == '.') {
        double fraction = 0.0;
        std::from_chars(text.data() + 6, text.data() + text.size(), fraction);
        seconds += fraction;
    }
    return seconds;
}

/** An unsigned value of a US, UL or UN element by its length. */
std::uint32_t unsigned_of(const ElementReader& reader, const Element& element) noexcept
{
    if (element.length == 2) {
        return reader.u16(element.value);
    }
    return element.length >= 4 ? reader.u32(element.value) : 0;
}

/** Bytes of a DICOM value, written element by element. */
class ElementWriter
{
public:
    explicit ElementWriter(bool explicitVR)
    : m_explicit(explicitVR)
    {
    }

    [[nodiscard]] const std::vector<std::uint8_t>& bytes() const noexcept
    {
        return m_bytes;
    }

    void u16(std::uint16_t value)
    {
        m_bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
        m_bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
    }

    void u32(std::uint32_t value)
    {
        u16(static_cast<std::uint16_t>(value & 0xFFFFU));
        u16(static_cast<std::uint16_t>(value >> 16U));
    }

    /** An element of @p vr with @p value, padded to an even length. */
    void element(std::uint32_t tag, std::string_view vr, std::vector<std::uint8_t> value)
    {
        if (value.size() % 2 != 0) {
            value.push_back(vr == "UI" || vr == "OB" || vr == "OW" || vr == "US" ? 0 : ' ');
        }
        u16(static_cast<std::uint16_t>(tag >> 16U));
        u16(static_cast<std::uint16_t>(tag & 0xFFFFU));
        if (m_explicit) {
            m_bytes.push_back(static_cast<std::uint8_t>(vr[0]));
            m_bytes.push_back(static_cast<std::uint8_t>(vr[1]));
            if (long_vr(vr)) {
                u16(0);
                u32(static_cast<std::uint32_t>(value.size()));
            } else {
                u16(static_cast<std::uint16_t>(value.size()));
            }
        } else {
            u32(static_cast<std::uint32_t>(value.size()));
        }
        m_bytes.insert(m_bytes.end(), value.begin(), value.end());
    }

    void text(std::uint32_t tag, std::string_view vr, std::string_view value)
    {
        element(tag, vr, std::vector<std::uint8_t>(value.begin(), value.end()));
    }

    void us(std::uint32_t tag, std::uint16_t value)
    {
        element(tag, "US", {static_cast<std::uint8_t>(value & 0xFFU), static_cast<std::uint8_t>(value >> 8U)});
    }

    void numbers(std::uint32_t tag, std::string_view vr, std::span<const double> values)
    {
        std::string text;
        for (std::size_t i = 0; i < values.size(); ++i) {
            text += (i > 0 ? "\\" : "") + std::format("{:.10g}", values[i]);
        }
        this->text(tag, vr, text);
    }

private:
    bool m_explicit;
    std::vector<std::uint8_t> m_bytes;
};

/** The DICOM TM of @p seconds since midnight. */
std::string tm_of(double seconds)
{
    const auto whole = static_cast<int>(std::floor(seconds));
    const double fraction = seconds - whole;
    return std::format("{:02}{:02}{:02}.{:06}", whole / 3600, (whole / 60) % 60, whole % 60, static_cast<int>(std::llround(fraction * 1e6)) % 1000000);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

bool DICOMImage::is_mosaic() const noexcept
{
    return mosaic_images > 0;
}

//=============================================================================================================

std::uint32_t DICOMImage::mosaic_tiles() const noexcept
{
    if (!is_mosaic()) {
        return 1;
    }
    auto tiles = static_cast<std::uint32_t>(std::ceil(std::sqrt(static_cast<double>(mosaic_images)) - 1e-9));
    return std::max<std::uint32_t>(tiles, 1);
}

//=============================================================================================================

std::uint32_t DICOMImage::slice_count() const noexcept
{
    return is_mosaic() ? mosaic_images : frames;
}

//=============================================================================================================

std::uint32_t DICOMImage::slice_rows() const noexcept
{
    return rows / mosaic_tiles();
}

//=============================================================================================================

std::uint32_t DICOMImage::slice_columns() const noexcept
{
    return columns / mosaic_tiles();
}

//=============================================================================================================

std::vector<float> DICOMImage::voxels() const
{
    if (!is_mosaic()) {
        return pixels;
    }
    const std::uint32_t tiles = mosaic_tiles();
    const std::size_t sliceRows = slice_rows();
    const std::size_t sliceColumns = slice_columns();
    std::vector<float> out(sliceRows * sliceColumns * mosaic_images);
    for (std::uint32_t k = 0; k < mosaic_images; ++k) {
        const std::size_t tileRow = k / tiles;
        const std::size_t tileColumn = k % tiles;
        for (std::size_t y = 0; y < sliceRows; ++y) {
            const float* source = pixels.data() + (tileRow * sliceRows + y) * columns + tileColumn * sliceColumns;
            std::copy(source, source + sliceColumns, out.begin() + static_cast<std::ptrdiff_t>((k * sliceRows + y) * sliceColumns));
        }
    }
    return out;
}

//=============================================================================================================

std::array<double, 16> DICOMImage::affine() const
{
    const std::array<double, 6> orientation = image_orientation.value_or(std::array<double, 6>{1.0, 0.0, 0.0, 0.0, 1.0, 0.0});
    std::array<double, 3> position = image_position.value_or(std::array<double, 3>{0.0, 0.0, 0.0});
    const std::array<double, 3> row{orientation[0], orientation[1], orientation[2]};
    const std::array<double, 3> column{orientation[3], orientation[4], orientation[5]};
    const std::array<double, 3> normal{row[1] * column[2] - row[2] * column[1], row[2] * column[0] - row[0] * column[2], row[0] * column[1] - row[1] * column[0]};
    const double sliceSpacing = spacing_between_slices > 0.0 ? spacing_between_slices : (slice_thickness > 0.0 ? slice_thickness : 1.0);
    if (is_mosaic()) {
        // Siemens gives the corner of the whole mosaic; the first slice lies half the mosaic's surplus further in
        const double dx = 0.5 * (static_cast<double>(columns) - slice_columns()) * pixel_spacing[1];
        const double dy = 0.5 * (static_cast<double>(rows) - slice_rows()) * pixel_spacing[0];
        for (std::size_t i = 0; i < 3; ++i) {
            position[i] += dx * row[i] + dy * column[i];
        }
    }
    // LPS to RAS: x and y negated
    const std::array<double, 3> flip{-1.0, -1.0, 1.0};
    std::array<double, 16> affine{};
    for (std::size_t i = 0; i < 3; ++i) {
        affine[4 * i + 0] = flip[i] * row[i] * pixel_spacing[1];
        affine[4 * i + 1] = flip[i] * column[i] * pixel_spacing[0];
        affine[4 * i + 2] = flip[i] * normal[i] * sliceSpacing;
        affine[4 * i + 3] = flip[i] * position[i];
    }
    affine[15] = 1.0;
    return affine;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<DICOMImage> mne::read_dicom(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return fail(ErrorCode::Io, "cannot open the DICOM file {}", path.string());
    }
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    bool explicitVR = false;
    std::size_t dataset = 0;
    if (bytes.size() >= 132 && std::memcmp(bytes.data() + 128, "DICM", 4) == 0) {
        // The file meta information is always explicit VR little endian
        ElementReader meta(bytes, 132);
        std::string syntax;
        while (!meta.at_end() && bytes.size() >= meta.position() + 2 && meta.u16(meta.position()) == 0x0002) {
            auto element = meta.next(true);
            if (!element || element->length == kUndefinedLength || element->value + element->length > bytes.size()) {
                return fail(ErrorCode::Format, "{}: the file meta information is truncated", path.string());
            }
            if (element->tag == tag_of(0x0002, 0x0010)) {
                syntax = text_of(bytes, *element);
            }
            static_cast<void>(meta.skip_value(*element, true));
        }
        if (syntax == kExplicitLittle) {
            explicitVR = true;
        } else if (syntax != kImplicitLittle) {
            return fail(ErrorCode::Unsupported, "{}: transfer syntax {} is compressed or big endian; read_dicom takes implicit and explicit VR little endian",
                        path.string(), syntax.empty() ? std::string("(none)") : syntax);
        }
        dataset = meta.position();
    } else if (bytes.size() < 8) {
        return fail(ErrorCode::Format, "{} is not a DICOM file", path.string());
    }

    DICOMImage image;
    ElementReader reader(bytes, dataset);
    std::uint16_t bitsAllocated = 16;
    std::uint16_t pixelRepresentation = 0;
    std::uint16_t samplesPerPixel = 1;
    std::string privateCreator;
    std::optional<Element> pixelData;
    bool any = false;
    while (!reader.at_end()) {
        auto element = reader.next(explicitVR);
        if (!element) {
            return fail(ErrorCode::Format, "{}: a data element is truncated", path.string());
        }
        // A bare data set starts with the identifying groups; anything else is not DICOM
        const auto group = static_cast<std::uint16_t>(element->tag >> 16U);
        if (!any && dataset == 0 && group != 0x0002 && group != 0x0008) {
            return fail(ErrorCode::Format, "{} is not a DICOM file", path.string());
        }
        any = true;
        if (element->length != kUndefinedLength && element->value + element->length > bytes.size()) {
            return fail(ErrorCode::Format, "{}: the element ({:04X},{:04X}) is truncated", path.string(), element->tag >> 16U, element->tag & 0xFFFFU);
        }
        if (element->tag == kPixelData) {
            if (element->length == kUndefinedLength) {
                return fail(ErrorCode::Unsupported, "{}: encapsulated (compressed) pixel data", path.string());
            }
            pixelData = element;
            static_cast<void>(reader.skip_value(*element, explicitVR));
            continue;
        }
        if (element->length != kUndefinedLength && element->vr != "SQ") {
            const auto numbers = [&]() {
                return numbers_of(text_of(bytes, *element));
            };
            switch (element->tag) {
                case tag_of(0x0008, 0x0008):
                    image.image_type = text_of(bytes, *element);
                    break;
                case tag_of(0x0008, 0x0018):
                    image.sop_instance_uid = text_of(bytes, *element);
                    break;
                case tag_of(0x0008, 0x0032):
                    image.acquisition_time = time_of(text_of(bytes, *element));
                    break;
                case tag_of(0x0008, 0x0060):
                    image.modality = text_of(bytes, *element);
                    break;
                case tag_of(0x0018, 0x0050):
                    image.slice_thickness = numbers().empty() ? 0.0 : numbers().front();
                    break;
                case tag_of(0x0018, 0x0080):
                    image.repetition_time = numbers().empty() ? 0.0 : numbers().front();
                    break;
                case tag_of(0x0018, 0x0081):
                    image.echo_time = numbers().empty() ? 0.0 : numbers().front();
                    break;
                case tag_of(0x0018, 0x0088):
                    image.spacing_between_slices = numbers().empty() ? 0.0 : numbers().front();
                    break;
                case tag_of(0x0019, 0x0010):
                    privateCreator = text_of(bytes, *element);
                    break;
                case tag_of(0x0019, 0x100A):
                    if (privateCreator.empty() || privateCreator.find("SIEMENS") != std::string::npos) {
                        image.mosaic_images = unsigned_of(reader, *element);
                    }
                    break;
                case tag_of(0x0020, 0x000E):
                    image.series_instance_uid = text_of(bytes, *element);
                    break;
                case tag_of(0x0020, 0x0011):
                    image.series_number = numbers().empty() ? 0 : static_cast<std::int32_t>(numbers().front());
                    break;
                case tag_of(0x0020, 0x0012):
                    image.acquisition_number = numbers().empty() ? 0 : static_cast<std::int32_t>(numbers().front());
                    break;
                case tag_of(0x0020, 0x0013):
                    image.instance_number = numbers().empty() ? 0 : static_cast<std::int32_t>(numbers().front());
                    break;
                case tag_of(0x0020, 0x0032):
                    if (const auto values = numbers(); values.size() == 3) {
                        image.image_position = std::array<double, 3>{values[0], values[1], values[2]};
                    }
                    break;
                case tag_of(0x0020, 0x0037):
                    if (const auto values = numbers(); values.size() == 6) {
                        image.image_orientation = std::array<double, 6>{values[0], values[1], values[2], values[3], values[4], values[5]};
                    }
                    break;
                case tag_of(0x0020, 0x1002):
                    image.images_in_acquisition = numbers().empty() ? 0 : static_cast<std::uint32_t>(numbers().front());
                    break;
                case tag_of(0x0020, 0x1041):
                    if (const auto values = numbers(); !values.empty()) {
                        image.slice_location = values.front();
                    }
                    break;
                case tag_of(0x0028, 0x0002):
                    samplesPerPixel = static_cast<std::uint16_t>(unsigned_of(reader, *element));
                    break;
                case tag_of(0x0028, 0x0008):
                    image.frames = numbers().empty() ? 1 : static_cast<std::uint32_t>(std::max(1.0, numbers().front()));
                    break;
                case tag_of(0x0028, 0x0010):
                    image.rows = static_cast<std::uint16_t>(unsigned_of(reader, *element));
                    break;
                case tag_of(0x0028, 0x0011):
                    image.columns = static_cast<std::uint16_t>(unsigned_of(reader, *element));
                    break;
                case tag_of(0x0028, 0x0030):
                    if (const auto values = numbers(); values.size() == 2) {
                        image.pixel_spacing = {values[0], values[1]};
                    }
                    break;
                case tag_of(0x0028, 0x0100):
                    bitsAllocated = static_cast<std::uint16_t>(unsigned_of(reader, *element));
                    break;
                case tag_of(0x0028, 0x0103):
                    pixelRepresentation = static_cast<std::uint16_t>(unsigned_of(reader, *element));
                    break;
                case tag_of(0x0028, 0x1052):
                    image.rescale_intercept = numbers().empty() ? 0.0 : numbers().front();
                    break;
                case tag_of(0x0028, 0x1053):
                    image.rescale_slope = numbers().empty() ? 1.0 : numbers().front();
                    break;
                default:
                    break;
            }
        }
        if (!reader.skip_value(*element, explicitVR)) {
            return fail(ErrorCode::Format, "{}: a sequence is truncated", path.string());
        }
    }
    if (!pixelData) {
        return fail(ErrorCode::Format, "{} has no pixel data", path.string());
    }
    if (image.image_type.find("MOSAIC") == std::string::npos) {
        image.mosaic_images = 0;
    }
    if (samplesPerPixel != 1) {
        return fail(ErrorCode::Unsupported, "{}: {} samples per pixel; read_dicom takes monochrome images", path.string(), samplesPerPixel);
    }
    if (bitsAllocated != 8 && bitsAllocated != 16 && bitsAllocated != 32) {
        return fail(ErrorCode::Unsupported, "{}: {} bits allocated", path.string(), bitsAllocated);
    }
    const std::size_t count = std::size_t{image.rows} * image.columns * image.frames;
    const std::size_t bytesPer = bitsAllocated / 8U;
    if (count == 0 || pixelData->length < count * bytesPer) {
        return fail(ErrorCode::Format, "{}: {} bytes of pixel data for {} x {} x {} pixels", path.string(), pixelData->length, image.rows, image.columns, image.frames);
    }
    image.pixels.resize(count);
    const std::uint8_t* raw = bytes.data() + pixelData->value;
    for (std::size_t i = 0; i < count; ++i) {
        double value = 0.0;
        const std::uint8_t* at = raw + i * bytesPer;
        if (bitsAllocated == 8) {
            value = pixelRepresentation != 0 ? static_cast<double>(static_cast<std::int8_t>(at[0])) : static_cast<double>(at[0]);
        } else if (bitsAllocated == 16) {
            const auto word = static_cast<std::uint16_t>(at[0] | (at[1] << 8U));
            value = pixelRepresentation != 0 ? static_cast<double>(static_cast<std::int16_t>(word)) : static_cast<double>(word);
        } else {
            const std::uint32_t word = static_cast<std::uint32_t>(at[0]) | (static_cast<std::uint32_t>(at[1]) << 8U) | (static_cast<std::uint32_t>(at[2]) << 16U) |
                (static_cast<std::uint32_t>(at[3]) << 24U);
            value = pixelRepresentation != 0 ? static_cast<double>(static_cast<std::int32_t>(word)) : static_cast<double>(word);
        }
        image.pixels[i] = static_cast<float>(value * image.rescale_slope + image.rescale_intercept);
    }
    return image;
}

//=============================================================================================================

Expected<void> mne::write_dicom(const std::filesystem::path& path, const DICOMImage& image, const DICOMWriteOptions& options)
{
    const std::size_t count = std::size_t{image.rows} * image.columns * image.frames;
    if (count == 0 || image.pixels.size() != count) {
        return fail(ErrorCode::Format, "{} pixels for an image of {} x {} x {}", image.pixels.size(), image.rows, image.columns, image.frames);
    }
    if (image.rescale_slope == 0.0) {
        return fail(ErrorCode::Format, "a rescale slope of 0");
    }
    const std::string sopInstance = image.sop_instance_uid.empty() ? std::format("2.25.{}{}", image.series_number, image.instance_number + 1) : image.sop_instance_uid;
    ElementWriter data(!options.implicit_vr);
    std::string type = image.image_type.empty() ? std::string("ORIGINAL\\PRIMARY\\M") : image.image_type;
    if (image.is_mosaic() && type.find("MOSAIC") == std::string::npos) {
        type += "\\MOSAIC";
    }
    data.text(tag_of(0x0008, 0x0008), "CS", type);
    data.text(tag_of(0x0008, 0x0016), "UI", kMRImageStorage);
    data.text(tag_of(0x0008, 0x0018), "UI", sopInstance);
    if (image.acquisition_time) {
        data.text(tag_of(0x0008, 0x0032), "TM", tm_of(*image.acquisition_time));
    }
    data.text(tag_of(0x0008, 0x0060), "CS", image.modality.empty() ? std::string("MR") : image.modality);
    const std::array<double, 1> thickness{image.slice_thickness};
    data.numbers(tag_of(0x0018, 0x0050), "DS", thickness);
    const std::array<double, 1> tr{image.repetition_time};
    data.numbers(tag_of(0x0018, 0x0080), "DS", tr);
    const std::array<double, 1> te{image.echo_time};
    data.numbers(tag_of(0x0018, 0x0081), "DS", te);
    if (image.spacing_between_slices > 0.0) {
        const std::array<double, 1> spacing{image.spacing_between_slices};
        data.numbers(tag_of(0x0018, 0x0088), "DS", spacing);
    }
    if (image.is_mosaic()) {
        data.text(tag_of(0x0019, 0x0010), "LO", "SIEMENS MR HEADER");
        data.us(tag_of(0x0019, 0x100A), static_cast<std::uint16_t>(image.mosaic_images));
    }
    data.text(tag_of(0x0020, 0x000E), "UI", image.series_instance_uid.empty() ? std::string("2.25.1") : image.series_instance_uid);
    for (const auto& [element, value] : {std::pair{0x0011, image.series_number}, std::pair{0x0012, image.acquisition_number}, std::pair{0x0013, image.instance_number}}) {
        data.text(tag_of(0x0020, static_cast<std::uint16_t>(element)), "IS", std::to_string(value));
    }
    if (image.image_position) {
        data.numbers(tag_of(0x0020, 0x0032), "DS", *image.image_position);
    }
    if (image.image_orientation) {
        data.numbers(tag_of(0x0020, 0x0037), "DS", *image.image_orientation);
    }
    if (image.images_in_acquisition > 0) {
        data.text(tag_of(0x0020, 0x1002), "IS", std::to_string(image.images_in_acquisition));
    }
    if (image.slice_location) {
        const std::array<double, 1> location{*image.slice_location};
        data.numbers(tag_of(0x0020, 0x1041), "DS", location);
    }
    data.us(tag_of(0x0028, 0x0002), 1);
    data.text(tag_of(0x0028, 0x0004), "CS", "MONOCHROME2");
    if (image.frames > 1) {
        data.text(tag_of(0x0028, 0x0008), "IS", std::to_string(image.frames));
    }
    data.us(tag_of(0x0028, 0x0010), image.rows);
    data.us(tag_of(0x0028, 0x0011), image.columns);
    data.numbers(tag_of(0x0028, 0x0030), "DS", image.pixel_spacing);
    data.us(tag_of(0x0028, 0x0100), 16);
    data.us(tag_of(0x0028, 0x0101), 16);
    data.us(tag_of(0x0028, 0x0102), 15);
    data.us(tag_of(0x0028, 0x0103), 1);
    const std::array<double, 1> intercept{image.rescale_intercept};
    data.numbers(tag_of(0x0028, 0x1052), "DS", intercept);
    const std::array<double, 1> slope{image.rescale_slope};
    data.numbers(tag_of(0x0028, 0x1053), "DS", slope);
    std::vector<std::uint8_t> pixels;
    pixels.reserve(2 * count);
    for (const float value : image.pixels) {
        const double raw = std::round((static_cast<double>(value) - image.rescale_intercept) / image.rescale_slope);
        const auto word = static_cast<std::int16_t>(std::clamp(raw, -32768.0, 32767.0));
        const auto bits = static_cast<std::uint16_t>(word);
        pixels.push_back(static_cast<std::uint8_t>(bits & 0xFFU));
        pixels.push_back(static_cast<std::uint8_t>(bits >> 8U));
    }
    data.element(kPixelData, "OW", std::move(pixels));

    std::vector<std::uint8_t> out;
    if (options.preamble) {
        ElementWriter meta(true);
        const std::vector<std::uint8_t> version{0x00, 0x01};
        meta.element(tag_of(0x0002, 0x0001), "OB", version);
        meta.text(tag_of(0x0002, 0x0002), "UI", kMRImageStorage);
        meta.text(tag_of(0x0002, 0x0003), "UI", sopInstance);
        meta.text(tag_of(0x0002, 0x0010), "UI", options.implicit_vr ? kImplicitLittle : kExplicitLittle);
        meta.text(tag_of(0x0002, 0x0012), "UI", kImplementationUID);
        ElementWriter group(true);
        const auto length = static_cast<std::uint32_t>(meta.bytes().size());
        group.element(tag_of(0x0002, 0x0000), "UL",
                      {static_cast<std::uint8_t>(length & 0xFFU), static_cast<std::uint8_t>((length >> 8U) & 0xFFU), static_cast<std::uint8_t>((length >> 16U) & 0xFFU),
                       static_cast<std::uint8_t>(length >> 24U)});
        out.assign(128, 0);
        out.insert(out.end(), {'D', 'I', 'C', 'M'});
        out.insert(out.end(), group.bytes().begin(), group.bytes().end());
        out.insert(out.end(), meta.bytes().begin(), meta.bytes().end());
    } else if (!options.implicit_vr) {
        return fail(ErrorCode::Format, "a DICOM data set without the file meta information is implicit VR little endian");
    }
    out.insert(out.end(), data.bytes().begin(), data.bytes().end());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file || !file.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()))) {
        return fail(ErrorCode::Io, "cannot write the DICOM file {}", path.string());
    }
    return {};
}
