//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_json.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests the JSON classes against what Qt's gave for the same input (Qt 6.12, frozen when the test left Qt Test,
 *           TASK 26) and the stream parser on input split at every byte.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/json.h>
#include <mne/base/json_stream_parser.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <tuple>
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

/** Records the tokens of a stream as text, and whether strings were handed out without a copy. */
class Recorder : public JSONHandler
{
public:
    void on_start_object() override
    {
        m_events += '{';
    }
    void on_end_object() override
    {
        m_events += '}';
    }
    void on_start_array() override
    {
        m_events += '[';
    }
    void on_end_array() override
    {
        m_events += ']';
    }
    void on_key(std::string_view key) override
    {
        m_events += "k:" + std::string(key) + ' ';
    }
    void on_string(std::string_view value) override
    {
        m_events += "s:" + std::string(value) + ' ';
        m_lastString = value.data();
    }
    void on_integer(std::int64_t value) override
    {
        m_events += "i:" + std::to_string(value) + ' ';
    }
    void on_number(double value) override
    {
        m_events += "d:" + std::to_string(value) + ' ';
    }
    void on_bool(bool value) override
    {
        m_events += value ? "true " : "false ";
    }
    void on_null() override
    {
        m_events += "null ";
    }
    void on_end_document() override
    {
        m_events += '|';
    }

    std::string m_events;
    const char* m_lastString = nullptr;
};

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestBaseJson
 *
 * @brief Tests the classes in base/json.h and base/json_stream_parser.h.
 */
class TestBaseJson
{
public:
    void round_trip_matches_qt_data();
    void round_trip_matches_qt();
    void errors_match_qt_data();
    void errors_match_qt();
    void strict_where_qt_is_lenient_data();
    void strict_where_qt_is_lenient();
    void writer_matches_qt();
    void unicode_escapes_become_utf8();
    void integers_keep_all_digits();
    void getters_fall_back_like_qt();
    void missing_data_is_undefined();
    void objects_stay_sorted_and_unique();
    void arrays_edit_safely();
    void string_lists_and_key_filters_match_qt();
    void stream_yields_the_same_at_every_split();
    void stream_takes_one_byte_at_a_time();
    void handler_gets_tokens_without_copies();
    void callback_receives_documents();
    void depth_is_limited();
    void buffers_are_limited();
    void reset_recovers_from_errors();
    void finish_reports_truncation();
};

//=============================================================================================================

void TestBaseJson::round_trip_matches_qt_data()
{
    // The compact and the indented text of QJsonDocument::fromJson(json)
    mne::test::add_column<std::string>("json");
    mne::test::add_column<std::string>("compact");
    mne::test::add_column<std::string>("indented");
    mne::test::new_row("empty object") << std::string("{}") << std::string("{}") << std::string("{\n}\n");
    mne::test::new_row("empty array") << std::string(" [ ] ") << std::string("[]") << std::string("[\n]\n");
    mne::test::new_row("scalars") << std::string(R"([null, true, false, 0, -1, 42, 1.5, -0.25, 3.0, 1e-7, 0.1, 123456789012])") << std::string("[null,true,false,0,-1,42,1.5,-0.25,3,1e-07,0.1,123456789012]") << std::string("[\n    null,\n    true,\n    false,\n    0,\n    -1,\n    42,\n    1.5,\n    -0.25,\n    3,\n    1e-07,\n    0.1,\n    123456789012\n]\n");
    mne::test::new_row("nested") << std::string(R"({"b": {"y": [1, {"z": []}], "x": {}}, "a": [[[]]]})") << std::string("{\"a\":[[[]]],\"b\":{\"x\":{},\"y\":[1,{\"z\":[]}]}}") << std::string("{\n    \"a\": [\n        [\n            [\n            ]\n        ]\n    ],\n    \"b\": {\n        \"x\": {\n        },\n        \"y\": [\n            1,\n            {\n                \"z\": [\n                ]\n            }\n        ]\n    }\n}\n");
    mne::test::new_row("strings") << std::string(R"(["", "plain", "esc\"aped\\", "\/\b\f\n\r\t", "\u0041\u00e9\u20ac", "caf\u00e9 ✓"])") << std::string("[\"\",\"plain\",\"esc\\\"aped\\\\\",\"/\\b\\f\\n\\r\\t\",\"A\xC3\xA9\xE2\x82\xAC\",\"caf\xC3\xA9 \xE2\x9C\x93\"]") << std::string("[\n    \"\",\n    \"plain\",\n    \"esc\\\"aped\\\\\",\n    \"/\\b\\f\\n\\r\\t\",\n    \"A\xC3\xA9\xE2\x82\xAC\",\n    \"caf\xC3\xA9 \xE2\x9C\x93\"\n]\n");
    mne::test::new_row("surrogates") << std::string(R"({"emoji": "\ud83d\ude00", "raw": "😀"})") << std::string("{\"emoji\":\"\xF0\x9F\x98\x80\",\"raw\":\"\xF0\x9F\x98\x80\"}") << std::string("{\n    \"emoji\": \"\xF0\x9F\x98\x80\",\n    \"raw\": \"\xF0\x9F\x98\x80\"\n}\n");
    mne::test::new_row("controls") << std::string(R"(["\u0001\u001f"])") << std::string("[\"\\u0001\\u001f\"]") << std::string("[\n    \"\\u0001\\u001f\"\n]\n");
    mne::test::new_row("duplicate keys") << std::string(R"({"a": 1, "a": 2, "b": 3})") << std::string("{\"a\":2,\"b\":3}") << std::string("{\n    \"a\": 2,\n    \"b\": 3\n}\n");
    mne::test::new_row("unsorted keys") << std::string(R"({"zeta": 1, "Alpha": 2, "alpha": 3, "": 4})") << std::string("{\"\":4,\"Alpha\":2,\"alpha\":3,\"zeta\":1}") << std::string("{\n    \"\": 4,\n    \"Alpha\": 2,\n    \"alpha\": 3,\n    \"zeta\": 1\n}\n");
    mne::test::new_row("whitespace") << std::string("\t\r\n{ \"a\" :\n[ 1 ,2 ] }\n\n") << std::string("{\"a\":[1,2]}") << std::string("{\n    \"a\": [\n        1,\n        2\n    ]\n}\n");
    mne::test::new_row("byte order mark") << std::string("\xEF\xBB\xBF{\"a\":1}") << std::string("{\"a\":1}") << std::string("{\n    \"a\": 1\n}\n");
}

void TestBaseJson::round_trip_matches_qt()
{
    MNE_FETCH(std::string, json);
    MNE_FETCH(std::string, compact);
    MNE_FETCH(std::string, indented);
    JSONParseError error;
    const JSONDocument document = JSONDocument::from_json(json, &error);
    MNE_COMPARE(error.error, JSONParseError::NoError);
    MNE_COMPARE(error.error_string(), std::string_view("no error occurred"));
    MNE_VERIFY(!document.is_null());
    MNE_COMPARE(document.to_json(JSONDocument::Compact), compact);
    MNE_COMPARE(document.to_json(), indented);
    MNE_COMPARE(JSONDocument::from_json(document.to_json()), document);
}

//=============================================================================================================

void TestBaseJson::errors_match_qt_data()
{
    // The error and its text that QJsonDocument::fromJson reported
    mne::test::add_column<std::string>("json");
    mne::test::add_column<int>("error");
    mne::test::add_column<std::string>("message");
    const std::vector<std::tuple<const char*, int, const char*>> rows = {
        {"", 5, "illegal value"},
        {"  ", 5, "illegal value"},
        {"42", 5, "illegal value"},
        {"\"s\"", 5, "illegal value"},
        {"{", 1, "unterminated object"},
        {"[", 3, "unterminated array"},
        {"{\"a\"", 2, "missing name separator"},
        {"{\"a\":", 1, "unterminated object"},
        {"{\"a\":1", 1, "unterminated object"},
        {"{\"a\" 1}", 2, "missing name separator"},
        {"{\"a\":1 \"b\":2}", 1, "unterminated object"},
        {"[1 2]", 4, "missing value separator"},
        {"{\"a\":1,}", 11, "object is missing after a comma"},
        {"[1,]", 11, "object is missing after a comma"},
        {"[-]", 7, "illegal number"},
        {"[1e]", 7, "illegal number"},
        {"[tru]", 5, "illegal value"},
        {"[nul]", 5, "illegal value"},
        {"[\"\xFF\"]", 9, "invalid UTF8 string"},
        {"[\"\xC0\xAF\"]", 9, "invalid UTF8 string"},
        {"{} x", 14, "garbage at the end of the document"},
        {"{}{}", 14, "garbage at the end of the document"},
        {"[1e400]", 7, "illegal number"},
        {"[1e-400]", 7, "illegal number"},
        {"[\"abc", 10, "unterminated string"},
        {"{1:2}", 1, "unterminated object"},
        {"[}", 11, "object is missing after a comma"},
        {"{]", 1, "unterminated object"},
        {"[1", 3, "unterminated array"},
        {"[,1]", 5, "illegal value"},
    };
    for (const auto& [json, error, message] : rows) {
        mne::test::new_row(json) << std::string(json) << error << std::string(message);
    }
}

void TestBaseJson::errors_match_qt()
{
    MNE_FETCH(std::string, json);
    MNE_FETCH(int, error);
    MNE_FETCH(std::string, message);
    JSONParseError result;
    const JSONDocument document = JSONDocument::from_json(json, &result);
    MNE_VERIFY(document.is_null());
    MNE_COMPARE(int(result.error), error);
    MNE_COMPARE(std::string(result.error_string()), message);
}

//=============================================================================================================

void TestBaseJson::strict_where_qt_is_lenient_data()
{
    mne::test::add_column<std::string>("json");
    mne::test::add_column<int>("error");
    mne::test::new_row("leading zero") << std::string("[01]") << int(JSONParseError::IllegalNumber);
    mne::test::new_row("bare point") << std::string("[1.]") << int(JSONParseError::IllegalNumber);
    mne::test::new_row("unknown escape") << std::string("[\"\\x\"]") << int(JSONParseError::IllegalEscapeSequence);
    mne::test::new_row("short unicode escape") << std::string("[\"\\u12\"]") << int(JSONParseError::IllegalEscapeSequence);
    mne::test::new_row("truncated UTF-8") << std::string("[\"\xc3\"]") << int(JSONParseError::IllegalUTF8String);
    mne::test::new_row("encoded surrogate") << std::string("[\"\xed\xa0\x80\"]") << int(JSONParseError::IllegalUTF8String);
}

void TestBaseJson::strict_where_qt_is_lenient()
{
    MNE_FETCH(std::string, json);
    MNE_FETCH(int, error);
    JSONParseError result;
    MNE_VERIFY(JSONDocument::from_json(json, &result).is_null());
    MNE_COMPARE(int(result.error), error);
}

//=============================================================================================================

void TestBaseJson::writer_matches_qt()
{
    const std::vector<double> numbers = {1.5, 100.0, 1e20, 1e21, 0.0001, 0.00012, 1e-5, 123456789.0, 1e-7, 3.0e15, 1.0 / 3, -0.0,
                                         1e16, 1e16 + 2, 1.5e17, 1234567890123456800.0, 0.001, 5e-324, 1e300};
    JSONArray array;
    for (const double number : numbers) {
        array.append(number);
    }
    array << JSONValue() << true << "x\n\"\x01/\xc3\xa9" << std::numeric_limits<double>::quiet_NaN();

    JSONObject object{{"b", 1}, {"a", array}, {"e", JSONObject()}, {"f", JSONArray()}, {"n", JSONObject{{"k", JSONArray{JSONObject{{"z", 1}}}}}}};
    // What QJsonDocument wrote for the same object
    const std::string indented = "{\n    \"a\": [\n        1.5,\n        100,\n        1e+20,\n        1e+21,\n        1e-04,\n        0.00012,\n        1e-05,\n        123456789,\n        1e-07,\n        3000000000000000,\n        0.3333333333333333,\n        0,\n        1e+16,\n        10000000000000002,\n        1.5e+17,\n        1234567890123456800,\n        0.001,\n        5e-324,\n        1e+300,\n        null,\n        true,\n        \"x\\n\\\"\\u0001/\xC3\xA9\",\n        null\n    ],\n    \"b\": 1,\n    \"e\": {\n    },\n    \"f\": [\n    ],\n    \"n\": {\n        \"k\": [\n            {\n                \"z\": 1\n            }\n        ]\n    }\n}\n";
    const std::string compact = "{\"a\":[1.5,100,1e+20,1e+21,1e-04,0.00012,1e-05,123456789,1e-07,3000000000000000,0.3333333333333333,0,1e+16,10000000000000002,1.5e+17,1234567890123456800,0.001,5e-324,1e+300,null,true,\"x\\n\\\"\\u0001/\xC3\xA9\",null],\"b\":1,\"e\":{},\"f\":[],\"n\":{\"k\":[{\"z\":1}]}}";

    MNE_COMPARE(JSONDocument(object).to_json(), indented);
    MNE_COMPARE(JSONDocument(object).to_json(JSONDocument::Compact), compact);
    MNE_COMPARE(JSONDocument(JSONArray()).to_json(), std::string("[\n]\n"));
    MNE_COMPARE(JSONDocument().to_json(), std::string());
}

//=============================================================================================================

void TestBaseJson::unicode_escapes_become_utf8()
{
    const JSONDocument document = JSONDocument::from_json(R"(["\u00e9", "\ud83d\ude00", "\ud800", "\ud800x", "\udc00", "\ud800\u0041", "\ud800\n", "a\u0000b"])");
    MNE_COMPARE(document[0].to_string(), std::string_view("\xc3\xa9"));
    MNE_COMPARE(document[1].to_string(), std::string_view("\xf0\x9f\x98\x80"));
    // Lone surrogates have no UTF-8 form and become U+FFFD.
    MNE_COMPARE(document[2].to_string(), std::string_view("\xef\xbf\xbd"));
    MNE_COMPARE(document[3].to_string(), std::string_view("\xef\xbf\xbdx"));
    MNE_COMPARE(document[4].to_string(), std::string_view("\xef\xbf\xbd"));
    MNE_COMPARE(document[5].to_string(), std::string_view("\xef\xbf\xbd"
                                                          "A"));
    MNE_COMPARE(document[6].to_string(), std::string_view("\xef\xbf\xbd\n"));
    MNE_COMPARE(document[7].to_string(), std::string_view("a\0b", 3));
}

//=============================================================================================================

void TestBaseJson::integers_keep_all_digits()
{
    const JSONDocument document = JSONDocument::from_json("[9007199254740993, -9223372036854775808, 9223372036854775807, 9223372036854775808, 2.0]");
    MNE_VERIFY(document[0].is_integer() && document[0].is_double());
    MNE_COMPARE(document[0].type(), JSONValue::Double);
    MNE_COMPARE(document[0].to_integer(), std::int64_t(9007199254740993));
    MNE_COMPARE(document[1].to_integer(), std::numeric_limits<std::int64_t>::min());
    MNE_COMPARE(document[2].to_integer(), std::numeric_limits<std::int64_t>::max());
    MNE_VERIFY(!document[3].is_integer());
    MNE_COMPARE(document[3].to_double(), 9223372036854775808.0);
    MNE_COMPARE(document[3].to_integer(-1), std::int64_t(-1));
    MNE_VERIFY(!document[4].is_integer());
    MNE_COMPARE(document[4].to_integer(), std::int64_t(2));
    MNE_COMPARE(document.to_json(JSONDocument::Compact), std::string("[9007199254740993,-9223372036854775808,9223372036854775807,9223372036854776000,2]"));
    MNE_COMPARE(JSONValue(std::numeric_limits<std::uint64_t>::max()).to_double(), 18446744073709551615.0);

    JSONArray values;
    values.append(std::int64_t{9007199254740993});
    values.append(std::numeric_limits<std::uint64_t>::max());
    values.append(true);
    MNE_COMPARE(values[0].to_integer(), std::int64_t{9007199254740993});
    MNE_VERIFY(!values[1].is_integer() && values[1].to_double() == 18446744073709551615.0);
    MNE_VERIFY(values[2].is_bool() && values[2].to_bool());
}

//=============================================================================================================

void TestBaseJson::getters_fall_back_like_qt()
{
    const JSONDocument document = JSONDocument::from_json(R"({"b": true, "i": 3, "big": 3000000000, "d": 2.5, "w": 3.0, "s": "text", "n": null, "a": [1], "o": {"k": 1}})");
    // What QJsonValue returned for each key: type, toBool(), toBool(true), toInt(-7), toInteger(-7), toDouble(-7.0),
    // toString("fallback") and the sizes of toArray() and toObject()
    struct QtValue
    {
        const char* key;
        int type;
        bool toBool;
        bool toBoolTrue;
        int toInt;
        std::int64_t toInteger;
        double toDouble;
        const char* toString;
        std::size_t arraySize;
        std::size_t objectSize;
    };
    const std::vector<QtValue> expected = {
        QtValue{"b", 1, true, true, -7, -7, -7, "fallback", 0, 0},
        QtValue{"i", 2, false, true, 3, 3, 3, "fallback", 0, 0},
        QtValue{"big", 2, false, true, -7, 3000000000, 3000000000, "fallback", 0, 0},
        QtValue{"d", 2, false, true, -7, -7, 2.5, "fallback", 0, 0},
        QtValue{"w", 2, false, true, 3, 3, 3, "fallback", 0, 0},
        QtValue{"s", 3, false, true, -7, -7, -7, "text", 0, 0},
        QtValue{"n", 0, false, true, -7, -7, -7, "fallback", 0, 0},
        QtValue{"a", 4, false, true, -7, -7, -7, "fallback", 1, 0},
        QtValue{"o", 5, false, true, -7, -7, -7, "fallback", 0, 1},
        QtValue{"missing", 128, false, true, -7, -7, -7, "fallback", 0, 0},
    };
    for (const QtValue& qt : expected) {
        const JSONValue& value = document[qt.key];
        MNE_COMPARE(int(value.type()), qt.type);
        MNE_COMPARE(value.to_bool(), qt.toBool);
        MNE_COMPARE(value.to_bool(true), qt.toBoolTrue);
        MNE_COMPARE(value.to_int(-7), qt.toInt);
        MNE_COMPARE(value.to_integer(-7), qt.toInteger);
        MNE_COMPARE(value.to_double(-7.0), qt.toDouble);
        MNE_COMPARE(std::string(value.to_string("fallback")), std::string(qt.toString));
        MNE_COMPARE(value.to_array().size(), qt.arraySize);
        MNE_COMPARE(value.to_object().size(), qt.objectSize);
    }
    MNE_COMPARE(JSONValue(1), JSONValue(1.0));
    MNE_VERIFY(!(JSONValue(1) == JSONValue(true)));
    MNE_VERIFY(!(JSONValue() == JSONValue(JSONValue::Undefined)));
}

//=============================================================================================================

void TestBaseJson::missing_data_is_undefined()
{
    const JSONDocument document = JSONDocument::from_json(R"({"list": [1, 2], "value": 5})");
    MNE_VERIFY(document["missing"].is_undefined());
    MNE_VERIFY(!document["missing"].is_null());
    MNE_VERIFY(document["list"][2].is_undefined());
    MNE_VERIFY(document["list"]["key"].is_undefined());
    MNE_VERIFY(document["value"][0].is_undefined());
    MNE_VERIFY(document[0].is_undefined());
    MNE_VERIFY(document["missing"]["deeper"][3].is_undefined());
    MNE_COMPARE(document["list"][1].to_int(), 2);
    MNE_VERIFY(JSONArray().first().is_undefined() && JSONArray().last().is_undefined());
}

//=============================================================================================================

void TestBaseJson::objects_stay_sorted_and_unique()
{
    JSONObject object{{"c", 3}, {"a", 1}, {"b", 2}, {"a", 10}};
    MNE_COMPARE(object.keys(), std::vector<std::string>({"a", "b", "c"}));
    MNE_COMPARE(object["a"].to_int(), 10);

    MNE_COMPARE(object.insert("b", "two")->value().to_string(), std::string_view("two"));
    object["aa"] = JSONArray{1, 2};
    object["d"];
    MNE_COMPARE(object.keys(), std::vector<std::string>({"a", "aa", "b", "c", "d"}));
    MNE_VERIFY(object.value("d").is_null());
    MNE_COMPARE(object.take("c").to_int(), 3);
    object.remove("a");
    object.remove("nothing");
    MNE_VERIFY(object.take("nothing").is_undefined());
    MNE_COMPARE(object.size(), std::size_t(3));
    MNE_VERIFY(object.contains("aa") && !object.contains("a"));

    std::string keys;
    for (auto& [key, value] : object) {
        keys += key;
        value = JSONValue(1);
    }
    MNE_COMPARE(keys, std::string("aabd"));
    for (const auto& member : object) {
        MNE_COMPARE(member.value().to_int(), 1);
    }
    object.erase(object.find("b"));
    MNE_COMPARE(object, (JSONObject{{"d", 1}, {"aa", 1}}));
}

//=============================================================================================================

void TestBaseJson::arrays_edit_safely()
{
    JSONArray array{1, "two"};
    array.prepend(0);
    array.append(JSONObject{{"k", true}});
    array.insert(99, 4);
    array.insert(1, 0.5);
    MNE_COMPARE(JSONDocument(array).to_json(JSONDocument::Compact), std::string(R"([0,0.5,1,"two",{"k":true},4])"));
    array.remove_at(1);
    array.remove_at(99);
    array.remove_first();
    array.remove_last();
    MNE_COMPARE(array.take_at(0).to_int(), 1);
    MNE_VERIFY(array.take_at(5).is_undefined());
    array.replace(0, "2");
    array.replace(9, "ignored");
    MNE_VERIFY(array.contains(JSONValue("2")));
    array[7] = JSONValue(1); // dropped, not a crash
    array[0] = JSONValue(nullptr);
    MNE_COMPARE(JSONDocument(array).to_json(JSONDocument::Compact), std::string(R"([null,{"k":true}])"));
    int count = 0;
    for (const JSONValue& value : array) {
        count += value.is_null() || value.is_object();
    }
    MNE_COMPARE(count, 2);
}

//=============================================================================================================

void TestBaseJson::string_lists_and_key_filters_match_qt()
{
    const std::vector<std::string> list{"MEG 0113", "", "\xC2\xB5V"};
    const JSONArray array = JSONArray::from_string_list(list);
    // As QJsonArray::fromStringList wrote it
    MNE_COMPARE(JSONDocument(array).to_json(JSONDocument::Compact), std::string("[\"MEG 0113\",\"\",\"\xC2\xB5V\"]"));
    MNE_COMPARE(array.to_string_list(), list);
    MNE_COMPARE((JSONArray{"a", 1, nullptr}.to_string_list()), (std::vector<std::string>{"a", "", ""}));

    const JSONObject object{{"a", 1}, {"b", 2}, {"c", JSONArray{3}}};
    MNE_COMPARE(JSONDocument(object.without({"b", "missing"})).to_json(JSONDocument::Compact), std::string(R"({"a":1,"c":[3]})"));
    MNE_COMPARE(object.without({}), object);
    MNE_VERIFY(object.without({"a", "b", "c"}).empty());
}

//=============================================================================================================

void TestBaseJson::stream_yields_the_same_at_every_split()
{
    const std::string stream = "{\"event\":1,\"name\":\"caf\xc3\xa9 \\u00e9\\ud83d\\ude00\",\"v\":[-1.25e-3,true,null]}\n"
                               "[{\"a\":{}},[],\"x\"]{\"event\":2,\"big\":12345678901234}  \r\n{}";
    std::vector<std::string> expected;
    {
        JSONStreamParser parser;
        MNE_VERIFY(parser.feed(stream) && parser.finish());
        while (parser.has_document()) {
            expected.push_back(parser.take_document().to_json(JSONDocument::Compact));
        }
    }
    MNE_COMPARE(expected.size(), std::size_t(4));
    MNE_COMPARE(expected[2], std::string(R"({"big":12345678901234,"event":2})"));

    for (std::size_t first = 0; first <= stream.size(); ++first) {
        for (std::size_t second = first; second <= stream.size(); second += 7) {
            JSONStreamParser parser;
            MNE_VERIFY(parser.feed(std::string_view(stream).substr(0, first)));
            MNE_VERIFY(parser.feed(std::string_view(stream).substr(first, second - first)));
            MNE_VERIFY(parser.feed(std::string_view(stream).substr(second)));
            MNE_VERIFY(parser.finish());
            MNE_COMPARE(parser.document_count(), expected.size());
            for (const std::string& json : expected) {
                MNE_COMPARE(parser.take_document().to_json(JSONDocument::Compact), json);
            }
        }
    }
}

//=============================================================================================================

void TestBaseJson::stream_takes_one_byte_at_a_time()
{
    const std::string stream = "{\"s\":\"a\\\"b\\\\c\\u20ac\\ud834\\udd1e\",\"n\":-0.5e+2}\n[123456789,false]";
    Recorder whole;
    JSONStreamParser parser;
    parser.set_handler(&whole);
    MNE_VERIFY(parser.feed(stream));

    Recorder bytes;
    JSONStreamParser byteParser;
    byteParser.set_handler(&bytes);
    for (const char c : stream) {
        MNE_VERIFY(byteParser.feed(std::span<const std::byte>(reinterpret_cast<const std::byte*>(&c), 1)));
    }
    MNE_VERIFY(byteParser.finish());
    MNE_COMPARE(bytes.m_events, whole.m_events);
    MNE_COMPARE(bytes.m_events, std::string("{k:s s:a\"b\\c\xe2\x82\xac\xf0\x9d\x84\x9e k:n d:-50.000000 }|[i:123456789 false ]|"));
    MNE_COMPARE(byteParser.bytes_fed(), stream.size());
    MNE_VERIFY(!byteParser.has_document());
}

//=============================================================================================================

void TestBaseJson::handler_gets_tokens_without_copies()
{
    Recorder recorder;
    JSONStreamParser parser;
    parser.set_handler(&recorder);
    const std::string chunk = R"({"telemetry":[1,2.5,"plain"]})";
    MNE_VERIFY(parser.feed(chunk));
    // An unescaped string within one chunk is a view into that chunk.
    MNE_COMPARE(recorder.m_lastString, chunk.data() + chunk.find("plain"));
    MNE_COMPARE(recorder.m_events, std::string("{k:telemetry [i:1 d:2.500000 s:plain ]}|"));
    MNE_COMPARE(parser.depth(), std::size_t(0));
    MNE_VERIFY(parser.is_idle());

    parser.set_handler(nullptr);
    MNE_VERIFY(parser.feed(chunk));
    MNE_COMPARE(parser.take_document()["telemetry"][2].to_string(), std::string_view("plain"));
}

//=============================================================================================================

void TestBaseJson::callback_receives_documents()
{
    std::vector<int> events;
    JSONStreamParser parser;
    parser.set_document_callback([&](JSONDocument&& document) { events.push_back(document["event"].to_int()); });
    MNE_VERIFY(parser.feed(R"({"event":1}{"ev)"));
    MNE_COMPARE(events, std::vector<int>({1}));
    MNE_VERIFY(!parser.is_idle());
    MNE_VERIFY(parser.feed(R"(ent":2}   {"event":3})"));
    MNE_COMPARE(events, std::vector<int>({1, 2, 3}));
    MNE_VERIFY(!parser.has_document());

    JSONStreamParser::Options options;
    options.singleDocument = true;
    JSONStreamParser single(options);
    MNE_VERIFY(single.feed("{}  "));
    MNE_VERIFY(!single.feed("{}"));
    MNE_COMPARE(single.error().error, JSONParseError::GarbageAtEnd);
    MNE_COMPARE(single.error().offset, std::size_t(4));
    MNE_VERIFY(single.has_document());
}

//=============================================================================================================

void TestBaseJson::depth_is_limited()
{
    JSONStreamParser::Options options;
    options.maxDepth = 3;
    JSONStreamParser parser(options);
    MNE_VERIFY(parser.feed("[[[]]]"));
    MNE_VERIFY(!parser.feed("[[[{"));
    MNE_COMPARE(parser.error().error, JSONParseError::DeepNesting);
    MNE_COMPARE(parser.error().offset, std::size_t(9));
    MNE_VERIFY(!parser.feed("}]]]")); // ignored until reset()

    MNE_VERIFY(!JSONStreamParser().feed(std::string(65, '[')));
    MNE_VERIFY(JSONStreamParser().feed(std::string(64, '[')));

    JSONParseError error;
    MNE_VERIFY(JSONDocument::from_json(std::string(1025, '[') + std::string(1025, ']'), &error).is_null());
    MNE_COMPARE(error.error, JSONParseError::DeepNesting);
    MNE_VERIFY(!JSONDocument::from_json(std::string(1024, '[') + std::string(1024, ']')).is_null());
}

//=============================================================================================================

void TestBaseJson::buffers_are_limited()
{
    JSONStreamParser::Options options;
    options.maxBufferSize = 8;
    options.maxDocumentSize = 40;

    JSONStreamParser split(options);
    MNE_VERIFY(split.feed(R"(["12345)"));
    MNE_VERIFY(split.feed(R"(678"])")); // eight bytes buffered across chunks
    MNE_VERIFY(split.feed(R"(["1234)"));
    MNE_VERIFY(!split.feed(R"(56789"])"));
    MNE_COMPARE(split.error().error, JSONParseError::DocumentTooLarge);

    JSONStreamParser whole(options);
    MNE_VERIFY(whole.feed(R"(["a string longer than the buffer"])")); // a view of the chunk needs no buffer
    MNE_VERIFY(!JSONStreamParser(options).feed(R"(["escaped\n string"])"));

    JSONStreamParser large(options);
    MNE_VERIFY(large.feed(R"([1,2,3,4,5,6,7,8,9,10,)"));
    MNE_VERIFY(!large.feed(R"(11,12,13,14,15,16,17,18,19)"));
    MNE_COMPARE(large.error().error, JSONParseError::DocumentTooLarge);
}

//=============================================================================================================

void TestBaseJson::reset_recovers_from_errors()
{
    JSONStreamParser parser;
    MNE_VERIFY(parser.feed("{\"ok\":1}\n"));
    MNE_VERIFY(!parser.feed("{\"broken\":tru}\n"));
    MNE_COMPARE(parser.error().error, JSONParseError::IllegalValue);
    MNE_COMPARE(parser.error().offset, std::size_t(22)); // the "}" after "tru"
    MNE_VERIFY(parser.has_error());
    parser.reset();
    MNE_VERIFY(!parser.has_error());
    MNE_COMPARE(parser.bytes_fed(), std::size_t(0));
    MNE_VERIFY(parser.feed("{\"ok\":2}"));
    MNE_COMPARE(parser.document_count(), std::size_t(2));
    MNE_COMPARE(parser.take_document()["ok"].to_int(), 1);
    MNE_COMPARE(parser.take_document()["ok"].to_int(), 2);
    MNE_VERIFY(parser.take_document().is_null());
}

//=============================================================================================================

void TestBaseJson::finish_reports_truncation()
{
    const std::vector<std::pair<std::string, JSONParseError::ParseError>> cases = {
        {"", JSONParseError::NoError},
        {" \n", JSONParseError::NoError},
        {"{\"a\":1}", JSONParseError::NoError},
        {"{\"a\":\"x", JSONParseError::UnterminatedString},
        {"{\"a\":\"\\u12", JSONParseError::UnterminatedString},
        {"{\"a\"", JSONParseError::MissingNameSeparator},
        {"{\"a\":tr", JSONParseError::IllegalValue},
        {"{\"a\":[1", JSONParseError::UnterminatedArray},
        {"{\"a\":[1],", JSONParseError::UnterminatedObject},
    };
    for (const auto& [json, error] : cases) {
        JSONStreamParser parser;
        MNE_VERIFY(parser.feed(json));
        MNE_COMPARE(parser.finish(), error == JSONParseError::NoError);
        MNE_COMPARE(parser.error().error, error);
        if (error != JSONParseError::NoError) {
            MNE_COMPARE(parser.error().offset, json.size());
        }
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestBaseJson, MNE_TEST_DATA(round_trip_matches_qt), MNE_TEST_DATA(errors_match_qt), MNE_TEST_DATA(strict_where_qt_is_lenient), MNE_TEST(writer_matches_qt), MNE_TEST(unicode_escapes_become_utf8), MNE_TEST(integers_keep_all_digits), MNE_TEST(getters_fall_back_like_qt), MNE_TEST(missing_data_is_undefined), MNE_TEST(objects_stay_sorted_and_unique), MNE_TEST(arrays_edit_safely), MNE_TEST(string_lists_and_key_filters_match_qt), MNE_TEST(stream_yields_the_same_at_every_split), MNE_TEST(stream_takes_one_byte_at_a_time), MNE_TEST(handler_gets_tokens_without_copies), MNE_TEST(callback_receives_documents), MNE_TEST(depth_is_limited), MNE_TEST(buffers_are_limited), MNE_TEST(reset_recovers_from_errors), MNE_TEST(finish_reports_truncation))
