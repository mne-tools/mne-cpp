//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     cbor.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Implementation of the CBOR classes declared in cbor.h.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "cbor.h"
#include "json.h"
#include "string_utils.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL FUNCTIONS
//=============================================================================================================

namespace
{

constexpr int kMaxNesting = 1024;

/** Appends CBOR to a byte buffer. */
class Encoder
{
public:
    explicit Encoder(CborByteArray& out)
    : m_out(out)
    {
    }

    void head(unsigned major, std::uint64_t value)
    {
        const auto type = static_cast<std::byte>(major << 5);
        if (value < 24) {
            m_out.push_back(type | static_cast<std::byte>(value));
        } else if (value <= 0xff) {
            m_out.push_back(type | std::byte{24});
            big_endian(value, 1);
        } else if (value <= 0xffff) {
            m_out.push_back(type | std::byte{25});
            big_endian(value, 2);
        } else if (value <= 0xffffffffULL) {
            m_out.push_back(type | std::byte{26});
            big_endian(value, 4);
        } else {
            m_out.push_back(type | std::byte{27});
            big_endian(value, 8);
        }
    }

    void text(std::string_view value)
    {
        head(3, value.size());
        const auto* first = reinterpret_cast<const std::byte*>(value.data());
        m_out.insert(m_out.end(), first, first + value.size());
    }

    void big_endian(std::uint64_t value, int bytes)
    {
        for (int shift = (bytes - 1) * 8; shift >= 0; shift -= 8) {
            m_out.push_back(static_cast<std::byte>((value >> shift) & 0xff));
        }
    }

    void value(const CBORValue& v)
    {
        switch (v.type()) {
            case CBORValue::Integer: {
                const std::int64_t i = v.to_integer();
                if (i >= 0) {
                    head(0, static_cast<std::uint64_t>(i));
                } else {
                    head(1, static_cast<std::uint64_t>(-1 - i));
                }
                break;
            }
            case CBORValue::ByteArray: {
                const CborByteArray& bytes = v.to_byte_array();
                head(2, bytes.size());
                m_out.insert(m_out.end(), bytes.begin(), bytes.end());
                break;
            }
            case CBORValue::String:
                text(v.to_string());
                break;
            case CBORValue::Array:
                head(4, v.to_array().size());
                for (const CBORValue& element : v.to_array()) {
                    value(element);
                }
                break;
            case CBORValue::Map:
                head(5, v.to_map().size());
                for (const auto& [key, member] : v.to_map()) {
                    text(key);
                    value(member);
                }
                break;
            case CBORValue::Tag:
                head(6, v.tag());
                value(v.tagged_value());
                break;
            case CBORValue::False:
                m_out.push_back(std::byte{0xf4});
                break;
            case CBORValue::True:
                m_out.push_back(std::byte{0xf5});
                break;
            case CBORValue::Null:
                m_out.push_back(std::byte{0xf6});
                break;
            case CBORValue::Undefined:
                m_out.push_back(std::byte{0xf7});
                break;
            case CBORValue::Double:
                m_out.push_back(std::byte{0xfb});
                big_endian(std::bit_cast<std::uint64_t>(v.to_double()), 8);
                break;
        }
    }

private:
    CborByteArray& m_out;
};

/** Decodes one CBOR value from a byte span. */
class Decoder
{
public:
    explicit Decoder(std::span<const std::byte> data)
    : m_data(data)
    {
    }

    CBORParseError error;

    std::size_t pos() const
    {
        return m_pos;
    }

    bool failed() const
    {
        return error.error != CBORParseError::NoError;
    }

    std::size_t remaining() const
    {
        return m_data.size() - m_pos;
    }

    CBORValue value(int depth)
    {
        const std::size_t start = m_pos;
        if (remaining() == 0) {
            return fail(CBORParseError::EndOfFile, start);
        }
        const auto initial = std::to_integer<unsigned>(m_data[m_pos++]);
        const unsigned major = initial >> 5;
        const unsigned info = initial & 31;
        if (info >= 28 && info <= 30) {
            return fail(CBORParseError::UnknownType, start);
        }
        if (info == 31 && (major <= 1 || major == 6)) {
            return fail(CBORParseError::IllegalNumber, start);
        }
        if (major == 7) {
            return simple(info, start);
        }
        std::uint64_t argument = 0;
        if (info != 31 && !read_argument(info, argument, start)) {
            return {};
        }
        switch (major) {
            case 0:
                return argument <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ? CBORValue(static_cast<std::int64_t>(argument))
                                                                                                        : CBORValue(static_cast<double>(argument));
            case 1:
                return argument <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ? CBORValue(-1 - static_cast<std::int64_t>(argument))
                                                                                                        : CBORValue(-1.0 - static_cast<double>(argument));
            case 2:
            case 3:
                return string(major, info == 31, argument, start);
            case 4:
            case 5:
            case 6:
                if (depth >= kMaxNesting) {
                    return fail(CBORParseError::NestingTooDeep, start);
                }
                return major == 4 ? array(info == 31, argument, depth) : major == 5 ? map(info == 31, argument, depth)
                                                                                    : CBORValue::tagged(argument, value(depth + 1));
            default:
                return {};
        }
    }

private:
    CBORValue fail(CBORParseError::Code code, std::size_t offset)
    {
        if (!failed()) {
            error.error = code;
            error.offset = offset;
        }
        return {};
    }

    bool read_argument(unsigned info, std::uint64_t& argument, std::size_t start)
    {
        if (info < 24) {
            argument = info;
            return true;
        }
        const std::size_t bytes = std::size_t{1} << (info - 24);
        if (remaining() < bytes) {
            fail(CBORParseError::EndOfFile, start);
            return false;
        }
        argument = 0;
        for (std::size_t i = 0; i < bytes; ++i) {
            argument = (argument << 8) | std::to_integer<std::uint64_t>(m_data[m_pos++]);
        }
        return true;
    }

    bool at_break()
    {
        if (remaining() > 0 && m_data[m_pos] == std::byte{0xff}) {
            ++m_pos;
            return true;
        }
        return false;
    }

    CBORValue simple(unsigned info, std::size_t start)
    {
        switch (info) {
            case 20:
                return false;
            case 21:
                return true;
            case 22:
                return nullptr;
            case 23:
                return {};
            case 24:
                if (remaining() < 1) {
                    return fail(CBORParseError::EndOfFile, start);
                }
                ++m_pos;
                return fail(CBORParseError::IllegalSimpleType, start);
            case 25:
            case 26:
            case 27: {
                std::uint64_t bits = 0;
                if (!read_argument(info, bits, start)) {
                    return {};
                }
                if (info == 27) {
                    return std::bit_cast<double>(bits);
                }
                if (info == 26) {
                    return static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(bits)));
                }
                return half_to_double(static_cast<std::uint16_t>(bits));
            }
            case 31:
                return fail(CBORParseError::UnexpectedBreak, start);
            default:
                return fail(CBORParseError::IllegalSimpleType, start);
        }
    }

    static double half_to_double(std::uint16_t half)
    {
        const int exponent = (half >> 10) & 0x1f;
        const int mantissa = half & 0x3ff;
        double value = 0.0;
        if (exponent == 0) {
            value = std::ldexp(mantissa, -24);
        } else if (exponent == 31) {
            value = mantissa == 0 ? std::numeric_limits<double>::infinity() : std::numeric_limits<double>::quiet_NaN();
        } else {
            value = std::ldexp(mantissa + 1024, exponent - 25);
        }
        return (half & 0x8000) ? -value : value;
    }

    CBORValue string(unsigned major, bool indefinite, std::uint64_t length, std::size_t start)
    {
        std::string bytes;
        if (!indefinite) {
            if (!append_chunk(bytes, length, start)) {
                return {};
            }
        } else {
            while (!at_break()) {
                const std::size_t chunkStart = m_pos;
                if (remaining() == 0) {
                    return fail(CBORParseError::EndOfFile, chunkStart);
                }
                const auto initial = std::to_integer<unsigned>(m_data[m_pos++]);
                const unsigned info = initial & 31;
                if ((initial >> 5) != major || info == 31) {
                    return fail(CBORParseError::IllegalType, chunkStart);
                }
                if (info >= 28) {
                    return fail(CBORParseError::UnknownType, chunkStart);
                }
                std::uint64_t chunk = 0;
                if (!read_argument(info, chunk, chunkStart) || !append_chunk(bytes, chunk, chunkStart)) {
                    return {};
                }
            }
        }
        if (major == 2) {
            const auto* first = reinterpret_cast<const std::byte*>(bytes.data());
            return CborByteArray(first, first + bytes.size());
        }
        if (!is_utf8(bytes)) {
            return fail(CBORParseError::InvalidUtf8String, start);
        }
        return bytes;
    }

    bool append_chunk(std::string& bytes, std::uint64_t length, std::size_t start)
    {
        if (length > remaining()) {
            fail(CBORParseError::DataTooLarge, start);
            return false;
        }
        bytes.append(reinterpret_cast<const char*>(m_data.data() + m_pos), static_cast<std::size_t>(length));
        m_pos += static_cast<std::size_t>(length);
        return true;
    }

    CBORValue array(bool indefinite, std::uint64_t count, int depth)
    {
        CBORArray array;
        if (indefinite) {
            while (!failed() && !at_break()) {
                array.append(value(depth + 1));
            }
        } else {
            // Every element takes at least one byte
            if (count > remaining()) {
                return fail(CBORParseError::DataTooLarge, m_pos);
            }
            array.reserve(static_cast<std::size_t>(count));
            for (std::uint64_t i = 0; i < count && !failed(); ++i) {
                array.append(value(depth + 1));
            }
        }
        return failed() ? CBORValue() : CBORValue(std::move(array));
    }

    CBORValue map(bool indefinite, std::uint64_t count, int depth)
    {
        CBORMap map;
        if (!indefinite) {
            // Every key and every value takes at least one byte
            if (count > remaining() / 2) {
                return fail(CBORParseError::DataTooLarge, m_pos);
            }
            map.reserve(static_cast<std::size_t>(count));
        }
        for (std::uint64_t i = 0; !failed() && (indefinite ? !at_break() : i < count); ++i) {
            const std::size_t keyStart = m_pos;
            const CBORValue key = value(depth + 1);
            std::string text;
            if (key.is_string()) {
                text = key.to_string();
            } else if (key.is_integer()) {
                text = std::to_string(key.to_integer());
            } else if (!failed()) {
                return fail(CBORParseError::UnsupportedType, keyStart);
            }
            CBORValue member = value(depth + 1);
            if (!failed()) {
                map.append(std::move(text), std::move(member));
            }
        }
        return failed() ? CBORValue() : CBORValue(std::move(map));
    }

    std::span<const std::byte> m_data;
    std::size_t m_pos = 0;
};

} // namespace

//=============================================================================================================
// CBORParseError
//=============================================================================================================

std::string_view CBORParseError::error_string() const noexcept
{
    switch (error) {
        case NoError:
            return "No error";
        case GarbageAtEnd:
            return "Data found after the end of the stream";
        case EndOfFile:
            return "Unexpected end of input data";
        case UnexpectedBreak:
            return "Invalid CBOR stream: unexpected 'break' byte";
        case UnknownType:
            return "Invalid CBOR stream: unknown type";
        case IllegalType:
            return "Invalid CBOR stream: illegal type found";
        case IllegalNumber:
            return "Invalid CBOR stream: illegal number encoding (future extension)";
        case IllegalSimpleType:
            return "Invalid CBOR stream: illegal simple type";
        case InvalidUtf8String:
            return "Invalid CBOR stream: invalid UTF-8 text string";
        case DataTooLarge:
            return "Internal limitation: data set too large";
        case NestingTooDeep:
            return "Internal limitation: data nesting too deep";
        case UnsupportedType:
            return "Unsupported CBOR type: map key is neither text nor an integer";
    }
    return "Unknown error";
}

//=============================================================================================================
// CBORArray
//=============================================================================================================

CBORArray::CBORArray(std::initializer_list<CBORValue> values)
: m_values(values)
{
}

std::size_t CBORArray::size() const noexcept
{
    return m_values.size();
}

bool CBORArray::empty() const noexcept
{
    return m_values.empty();
}

const CBORValue& CBORArray::at(std::size_t i) const noexcept
{
    return i < m_values.size() ? m_values[i] : CBORValue::undefined_value();
}

const CBORValue& CBORArray::operator[](std::size_t i) const noexcept
{
    return at(i);
}

void CBORArray::append(CBORValue value)
{
    m_values.push_back(std::move(value));
}

void CBORArray::reserve(std::size_t capacity)
{
    m_values.reserve(capacity);
}

CBORArray::iterator CBORArray::begin() noexcept
{
    return m_values.begin();
}

CBORArray::iterator CBORArray::end() noexcept
{
    return m_values.end();
}

CBORArray::const_iterator CBORArray::begin() const noexcept
{
    return m_values.begin();
}

CBORArray::const_iterator CBORArray::end() const noexcept
{
    return m_values.end();
}

bool CBORArray::operator==(const CBORArray& other) const
{
    return m_values == other.m_values;
}

CBORArray CBORArray::from_json_array(const JSONArray& array)
{
    CBORArray result;
    result.reserve(array.size());
    for (const JSONValue& value : array) {
        result.append(CBORValue::from_json_value(value));
    }
    return result;
}

CBORArray CBORArray::from_string_list(std::span<const std::string> list)
{
    CBORArray result;
    result.reserve(list.size());
    for (const std::string& item : list) {
        result.append(item);
    }
    return result;
}

JSONArray CBORArray::to_json_array() const
{
    JSONArray result;
    result.reserve(m_values.size());
    for (const CBORValue& value : m_values) {
        result.append(value.to_json_value());
    }
    return result;
}

//=============================================================================================================
// CBORMap
//=============================================================================================================

CBORMap::CBORMap(std::initializer_list<value_type> members)
: m_members(members)
{
}

std::size_t CBORMap::size() const noexcept
{
    return m_members.size();
}

bool CBORMap::empty() const noexcept
{
    return m_members.empty();
}

bool CBORMap::contains(std::string_view key) const noexcept
{
    return std::ranges::any_of(m_members, [key](const value_type& member) { return member.first == key; });
}

const CBORValue& CBORMap::value(std::string_view key) const noexcept
{
    const auto it = std::ranges::find(m_members, key, &value_type::first);
    return it == m_members.end() ? CBORValue::undefined_value() : it->second;
}

const CBORValue& CBORMap::operator[](std::string_view key) const noexcept
{
    return value(key);
}

CBORValue& CBORMap::operator[](std::string_view key)
{
    const auto it = std::ranges::find(m_members, key, &value_type::first);
    if (it != m_members.end()) {
        return it->second;
    }
    return m_members.emplace_back(std::string(key), CBORValue()).second;
}

void CBORMap::insert(std::string_view key, CBORValue value)
{
    (*this)[key] = std::move(value);
}

void CBORMap::append(std::string key, CBORValue value)
{
    m_members.emplace_back(std::move(key), std::move(value));
}

void CBORMap::remove(std::string_view key)
{
    std::erase_if(m_members, [key](const value_type& member) { return member.first == key; });
}

std::vector<std::string> CBORMap::keys() const
{
    std::vector<std::string> keys;
    keys.reserve(m_members.size());
    for (const value_type& member : m_members) {
        keys.push_back(member.first);
    }
    return keys;
}

void CBORMap::reserve(std::size_t capacity)
{
    m_members.reserve(capacity);
}

CBORMap::iterator CBORMap::begin() noexcept
{
    return m_members.begin();
}

CBORMap::iterator CBORMap::end() noexcept
{
    return m_members.end();
}

CBORMap::const_iterator CBORMap::begin() const noexcept
{
    return m_members.begin();
}

CBORMap::const_iterator CBORMap::end() const noexcept
{
    return m_members.end();
}

bool CBORMap::operator==(const CBORMap& other) const
{
    return m_members == other.m_members;
}

CBORMap CBORMap::from_json_object(const JSONObject& object)
{
    CBORMap result;
    result.reserve(object.size());
    for (const auto& [key, value] : object) {
        result.append(key, CBORValue::from_json_value(value));
    }
    return result;
}

JSONObject CBORMap::to_json_object(std::initializer_list<std::string_view> except) const
{
    JSONObject result;
    result.reserve(m_members.size());
    for (const auto& [key, value] : m_members) {
        if (std::ranges::find(except, std::string_view(key)) == except.end()) {
            result.insert(key, value.to_json_value());
        }
    }
    return result;
}

//=============================================================================================================
// CBORValue
//=============================================================================================================

CBORValue::CBORValue(std::nullptr_t) noexcept
: m_value(nullptr)
{
}

CBORValue::CBORValue(bool value) noexcept
: m_value(value)
{
}

CBORValue::CBORValue(const char* value)
: m_value(std::string(value))
{
}

CBORValue::CBORValue(std::string_view value)
: m_value(std::string(value))
{
}

CBORValue::CBORValue(std::string value) noexcept
: m_value(std::move(value))
{
}

CBORValue::CBORValue(CborByteArray value) noexcept
: m_value(std::move(value))
{
}

CBORValue::CBORValue(CBORArray value) noexcept
: m_value(std::move(value))
{
}

CBORValue::CBORValue(CBORMap value) noexcept
: m_value(std::move(value))
{
}

CBORValue CBORValue::tagged(std::uint64_t tag, CBORValue value)
{
    CBORValue result;
    result.m_value = Tagged{tag, CBORArray{std::move(value)}};
    return result;
}

CBORValue::Type CBORValue::type() const noexcept
{
    static constexpr Type types[] = {Undefined, Null, False, Integer, Double, String, ByteArray, Array, Map, Tag};
    if (const bool* b = std::get_if<bool>(&m_value)) {
        return *b ? True : False;
    }
    return types[m_value.index()];
}

bool CBORValue::is_integer() const noexcept
{
    return std::holds_alternative<std::int64_t>(m_value);
}

bool CBORValue::is_byte_array() const noexcept
{
    return std::holds_alternative<CborByteArray>(m_value);
}

bool CBORValue::is_string() const noexcept
{
    return std::holds_alternative<std::string>(m_value);
}

bool CBORValue::is_array() const noexcept
{
    return std::holds_alternative<CBORArray>(m_value);
}

bool CBORValue::is_map() const noexcept
{
    return std::holds_alternative<CBORMap>(m_value);
}

bool CBORValue::is_tag() const noexcept
{
    return std::holds_alternative<Tagged>(m_value);
}

bool CBORValue::is_bool() const noexcept
{
    return std::holds_alternative<bool>(m_value);
}

bool CBORValue::is_null() const noexcept
{
    return std::holds_alternative<std::nullptr_t>(m_value);
}

bool CBORValue::is_undefined() const noexcept
{
    return std::holds_alternative<UndefinedTag>(m_value);
}

bool CBORValue::is_double() const noexcept
{
    return std::holds_alternative<double>(m_value);
}

bool CBORValue::to_bool(bool defaultValue) const noexcept
{
    const bool* value = std::get_if<bool>(&m_value);
    return value ? *value : defaultValue;
}

std::int64_t CBORValue::to_integer(std::int64_t defaultValue) const noexcept
{
    const std::int64_t* value = std::get_if<std::int64_t>(&m_value);
    return value ? *value : defaultValue;
}

double CBORValue::to_double(double defaultValue) const noexcept
{
    if (const double* value = std::get_if<double>(&m_value)) {
        return *value;
    }
    if (const std::int64_t* value = std::get_if<std::int64_t>(&m_value)) {
        return static_cast<double>(*value);
    }
    return defaultValue;
}

std::string_view CBORValue::to_string(std::string_view defaultValue) const noexcept
{
    const std::string* value = std::get_if<std::string>(&m_value);
    return value ? std::string_view(*value) : defaultValue;
}

const CborByteArray& CBORValue::to_byte_array() const noexcept
{
    static const CborByteArray empty;
    const CborByteArray* value = std::get_if<CborByteArray>(&m_value);
    return value ? *value : empty;
}

const CBORArray& CBORValue::to_array() const noexcept
{
    static const CBORArray empty;
    const CBORArray* value = std::get_if<CBORArray>(&m_value);
    return value ? *value : empty;
}

const CBORMap& CBORValue::to_map() const noexcept
{
    static const CBORMap empty;
    const CBORMap* value = std::get_if<CBORMap>(&m_value);
    return value ? *value : empty;
}

std::uint64_t CBORValue::tag(std::uint64_t defaultValue) const noexcept
{
    const Tagged* value = std::get_if<Tagged>(&m_value);
    return value ? value->tag : defaultValue;
}

const CBORValue& CBORValue::tagged_value() const noexcept
{
    const Tagged* value = std::get_if<Tagged>(&m_value);
    return value ? value->value.at(0) : undefined_value();
}

const CBORValue& CBORValue::operator[](std::string_view key) const noexcept
{
    return to_map().value(key);
}

const CBORValue& CBORValue::operator[](std::size_t i) const noexcept
{
    return to_array().at(i);
}

bool CBORValue::operator==(const CBORValue& other) const
{
    return m_value == other.m_value;
}

CBORValue CBORValue::from_json_value(const JSONValue& value)
{
    switch (value.type()) {
        case JSONValue::Null:
            return nullptr;
        case JSONValue::Bool:
            return value.to_bool();
        case JSONValue::Double:
            return value.is_integer() ? CBORValue(value.to_integer()) : CBORValue(value.to_double());
        case JSONValue::String:
            return value.to_string();
        case JSONValue::Array:
            return CBORArray::from_json_array(value.to_array());
        case JSONValue::Object:
            return CBORMap::from_json_object(value.to_object());
        case JSONValue::Undefined:
            break;
    }
    return {};
}

JSONValue CBORValue::to_json_value() const
{
    switch (type()) {
        case Integer:
            return to_integer();
        case ByteArray:
            return to_base64(to_byte_array(), true);
        case String:
            return to_string();
        case Array:
            return to_array().to_json_array();
        case Map:
            return to_map().to_json_object();
        case Tag: {
            const CBORValue& content = tagged_value();
            if (content.is_byte_array() && (tag() == 22 || tag() == 23)) {
                return tag() == 22 ? to_base64(content.to_byte_array()) : to_hex(content.to_byte_array());
            }
            return content.to_json_value();
        }
        case False:
            return false;
        case True:
            return true;
        case Null:
        case Undefined:
            return nullptr;
        case Double:
            return to_double();
    }
    return nullptr;
}

CborByteArray CBORValue::to_cbor() const
{
    CborByteArray out;
    Encoder(out).value(*this);
    return out;
}

CBORValue CBORValue::from_cbor(std::span<const std::byte> data, CBORParseError* error)
{
    Decoder decoder(data);
    CBORValue value = decoder.value(0);
    if (!decoder.failed() && decoder.pos() != data.size()) {
        decoder.error = {decoder.pos(), CBORParseError::GarbageAtEnd};
    }
    if (error) {
        *error = decoder.error;
    }
    return decoder.failed() ? CBORValue() : value;
}

const CBORValue& CBORValue::undefined_value() noexcept
{
    static const CBORValue undefined;
    return undefined;
}
