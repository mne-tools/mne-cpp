//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_cbor.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests the CBOR classes against Qt's: encoded bytes, decoding, JSON conversion and malformed input.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/cbor.h>
#include <mne/base/json.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCborArray>
#include <QCborMap>
#include <QCborValue>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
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

CborByteArray bytes(const QByteArray& data)
{
    const auto* first = reinterpret_cast<const std::byte*>(data.constData());
    return CborByteArray(first, first + data.size());
}

QByteArray qbytes(const CborByteArray& data)
{
    return QByteArray(reinterpret_cast<const char*>(data.data()), qsizetype(data.size()));
}

/** The same tree built with Qt and with mne_base. */
struct Pair
{
    QCborValue qt;
    CBORValue ours;
};

std::vector<Pair> samples()
{
    const QByteArray blob("\x00\x01\xfe\xff", 4);
    QCborMap qMap;
    qMap[QStringLiteral("zeta")] = 1;
    qMap[QStringLiteral("alpha")] = QStringLiteral("\u00b5V");
    qMap[QStringLiteral("nested")] = QCborArray{QCborValue(true), QCborValue(nullptr), QCborValue(2.5)};
    CBORMap map;
    map["zeta"] = 1;
    map["alpha"] = "\xC2\xB5V";
    map["nested"] = CBORArray{true, nullptr, 2.5};

    std::vector<Pair> pairs{
        {QCborValue(0), 0},
        {QCborValue(23), 23},
        {QCborValue(24), 24},
        {QCborValue(255), 255},
        {QCborValue(256), 256},
        {QCborValue(65535), 65535},
        {QCborValue(65536), 65536},
        {QCborValue(qint64(4294967296LL)), std::int64_t{4294967296LL}},
        {QCborValue(-1), -1},
        {QCborValue(-25), -25},
        {QCborValue(std::numeric_limits<qint64>::min()), std::numeric_limits<std::int64_t>::min()},
        {QCborValue(std::numeric_limits<qint64>::max()), std::numeric_limits<std::int64_t>::max()},
        {QCborValue(0.5), 0.5},
        {QCborValue(-1e300), -1e300},
        {QCborValue(true), true},
        {QCborValue(false), false},
        {QCborValue(nullptr), nullptr},
        {QCborValue(), CBORValue()},
        {QCborValue(QString()), ""},
        {QCborValue(QStringLiteral("text with \u65e5\u672c")), "text with \xE6\x97\xA5\xE6\x9C\xAC"},
        {QCborValue(blob), bytes(blob)},
        {QCborValue(QByteArray()), CborByteArray{}},
        {QCborValue(QCborTag(0), QStringLiteral("2026-01-01T12:00:00.000Z")), CBORValue::tagged(0, "2026-01-01T12:00:00.000Z")},
        {QCborValue(QCborTag(22), blob), CBORValue::tagged(22, bytes(blob))},
        {QCborValue(QCborTag(23), blob), CBORValue::tagged(23, bytes(blob))},
        {QCborValue(qMap), map},
        {QCborValue(QCborArray{QCborValue(qMap), QCborValue(blob), QCborArray{}}), CBORArray{map, bytes(blob), CBORArray{}}},
    };
    return pairs;
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests mne::CBORValue, CBORArray and CBORMap against QCborValue, QCborArray and QCborMap.
 */
class TestBaseCbor : public QObject
{
    Q_OBJECT

private slots:
    void encodingMatchesQt();
    void decodingRoundTripsQtBytes();
    void decodingAcceptsEveryEncodingForm();
    void jsonConversionMatchesQt();
    void mapsKeepInsertionOrderAndLookUpKeys();
    void stringListsAndKeyFiltersMatchQt();
    void malformedInputIsRejected();
};

//=============================================================================================================

void TestBaseCbor::encodingMatchesQt()
{
    for (const auto& [qt, ours] : samples()) {
        QCOMPARE(qbytes(ours.to_cbor()).toHex(), qt.toCbor().toHex());
    }
}

//=============================================================================================================

void TestBaseCbor::decodingRoundTripsQtBytes()
{
    for (const auto& [qt, ours] : samples()) {
        CBORParseError error;
        const CBORValue decoded = CBORValue::from_cbor(bytes(qt.toCbor()), &error);
        QCOMPARE(error.error, CBORParseError::NoError);
        QVERIFY2(decoded == ours, qt.toCbor().toHex().constData());
        QCOMPARE(qbytes(decoded.to_cbor()), qt.toCbor());
    }
}

//=============================================================================================================

void TestBaseCbor::decodingAcceptsEveryEncodingForm()
{
    // Indefinite-length strings, arrays and maps, long integer heads and 16- and 32-bit floats, as RFC 8949
    // appendix A; each must decode to the same value as Qt decodes it to
    const QList<QByteArray> inputs{
        QByteArray::fromHex("7f657374726561646d696e67ff"), // (_ "strea", "ming")
        QByteArray::fromHex("5f42010243030405ff"),         // (_ h'0102', h'030405')
        QByteArray::fromHex("9f018202039f0405ffff"),       // [_ 1, [2, 3], [_ 4, 5]]
        QByteArray::fromHex("bf61610161629f0203ffff"),     // {_ "a": 1, "b": [_ 2, 3]}
        QByteArray::fromHex("1b000000e8d4a51000"),         // 1000000000000
        QByteArray::fromHex("f93c00"),                     // 1.0 as half float
        QByteArray::fromHex("f97bff"),                     // 65504.0
        QByteArray::fromHex("f90001"),                     // smallest half subnormal
        QByteArray::fromHex("f97c00"),                     // infinity
        QByteArray::fromHex("fa47c35000"),                 // 100000.0 as single float
        QByteArray::fromHex("f7"),                         // undefined
    };
    for (const QByteArray& input : inputs) {
        CBORParseError error;
        const CBORValue decoded = CBORValue::from_cbor(bytes(input), &error);
        QCOMPARE(error.error, CBORParseError::NoError);
        const QCborValue qt = QCborValue::fromCbor(input);
        QCOMPARE(qbytes(decoded.to_cbor()).toHex(), qt.toCbor().toHex());
    }
    // Integer keys become their decimal text, as QCborMap::toJsonObject() writes them
    QCOMPARE(CBORValue::from_cbor(bytes(QByteArray::fromHex("a201020304"))).to_map().keys(), (std::vector<std::string>{"1", "3"}));
    // Integers beyond std::int64_t become doubles; Qt wraps -2^64 to 0
    QCOMPARE(CBORValue::from_cbor(bytes(QByteArray::fromHex("3bffffffffffffffff"))).to_double(), -18446744073709551616.0);
    QCOMPARE(CBORValue::from_cbor(bytes(QByteArray::fromHex("1bffffffffffffffff"))).to_double(), 18446744073709551615.0);
}

//=============================================================================================================

void TestBaseCbor::jsonConversionMatchesQt()
{
    for (const auto& [qt, ours] : samples()) {
        const QByteArray expected = QJsonDocument(QJsonObject{{"v", qt.toJsonValue()}}).toJson(QJsonDocument::Compact);
        const std::string actual = JSONDocument(JSONObject{{"v", ours.to_json_value()}}).to_json(JSONDocument::Compact);
        QCOMPARE(QByteArray::fromStdString(actual), expected);
    }

    const QByteArray json = R"({"b":[1,2.5,"x",null,true],"a":{"n":-7,"big":9007199254740993}})";
    const QCborValue qt = QCborValue::fromJsonValue(QJsonDocument::fromJson(json).object());
    const CBORValue ours = CBORValue::from_json_value(JSONDocument::from_json(json.toStdString()).object());
    QCOMPARE(qbytes(ours.to_cbor()).toHex(), qt.toCbor().toHex());
    QCOMPARE(ours.to_map().to_json_object(), JSONDocument::from_json(json.toStdString()).object());
}

//=============================================================================================================

void TestBaseCbor::mapsKeepInsertionOrderAndLookUpKeys()
{
    CBORMap map{{"b", 1}, {"a", "two"}};
    map.insert("b", 3);
    map["c"] = CborByteArray{std::byte{7}};
    QCOMPARE(map.keys(), (std::vector<std::string>{"b", "a", "c"}));
    QCOMPARE(map.value("b").to_integer(), std::int64_t{3});
    QVERIFY(map.value("missing").is_undefined());
    QCOMPARE(CBORValue(map)["a"].to_string(), std::string_view("two"));
    QCOMPARE(map["c"].to_byte_array().size(), std::size_t{1});
    map.remove("a");
    QVERIFY(!map.contains("a") && map.size() == 2);
    const CBORValue date = CBORValue::tagged(0, "2026-01-01T00:00:00Z");
    QCOMPARE(date.tag(), std::uint64_t{0});
    QCOMPARE(date.tagged_value().to_string(), std::string_view("2026-01-01T00:00:00Z"));
    QCOMPARE(CBORValue(2).to_double(), 2.0);
    QVERIFY(CBORValue("x").to_array().empty());
}

//=============================================================================================================

void TestBaseCbor::stringListsAndKeyFiltersMatchQt()
{
    const std::vector<std::string> list{"-u", "", "\xC2\xB5V"};
    const QStringList qtList{"-u", "", QString::fromUtf8("\xC2\xB5V")};
    QCOMPARE(CBORValue(CBORArray::from_string_list(list)).to_cbor(), bytes(QCborValue(QCborArray::fromStringList(qtList)).toCbor()));

    CBORMap map{{"id", "run-01"}, {"data", CborByteArray{std::byte{1}, std::byte{2}}}, {"n", 3}};
    const JSONObject json = map.to_json_object({"data"});
    QCOMPARE(json.keys(), (std::vector<std::string>{"id", "n"}));
    QCOMPARE(map.to_json_object(), CBORMap(map).to_json_object({}));
    QCOMPARE(map.to_json_object()["data"].to_string(), std::string_view("AQI")); // base64url, like Qt
}

//=============================================================================================================

void TestBaseCbor::malformedInputIsRejected()
{
    // Each input is rejected by Qt too, except trailing bytes, which Qt ignores, and keys Qt accepts but JSON cannot
    // hold; the codes are Qt's where both detect the same problem first
    const QList<std::pair<QByteArray, CBORParseError::Code>> inputs{
        {QByteArray(), CBORParseError::EndOfFile},
        {QByteArray::fromHex("1a0001"), CBORParseError::EndOfFile},  // truncated integer
        {QByteArray::fromHex("63616263"), CBORParseError::NoError},  // valid control case
        {QByteArray::fromHex("6361"), CBORParseError::DataTooLarge}, // text longer than the input
        {QByteArray::fromHex("0102"), CBORParseError::GarbageAtEnd}, // two values
        {QByteArray::fromHex("ff"), CBORParseError::UnexpectedBreak},
        {QByteArray::fromHex("1c"), CBORParseError::UnknownType},       // reserved additional info
        {QByteArray::fromHex("1f"), CBORParseError::IllegalNumber},     // indefinite integer
        {QByteArray::fromHex("7f4100ff"), CBORParseError::IllegalType}, // byte chunk in a text string
        {QByteArray::fromHex("62c328"), CBORParseError::InvalidUtf8String},
        {QByteArray::fromHex("5bffffffffffffff00"), CBORParseError::DataTooLarge}, // length beyond the input
        {QByteArray::fromHex("9bffffffffffffff00"), CBORParseError::DataTooLarge}, // element count beyond the input
        {QByteArray::fromHex("f81f"), CBORParseError::IllegalSimpleType},          // two-byte simple value below 32
        {QByteArray::fromHex("a18001"), CBORParseError::UnsupportedType},          // array as key
        {QByteArray(2000, '\x81') + QByteArray(1, '\x00'), CBORParseError::NestingTooDeep},
    };
    for (const auto& [input, code] : inputs) {
        CBORParseError error;
        const CBORValue decoded = CBORValue::from_cbor(bytes(input), &error);
        QVERIFY2(error.error == code, qPrintable(input.left(16).toHex() + " -> " + QString::number(error.error)));
        QCOMPARE(decoded.is_undefined(), code != CBORParseError::NoError);
        if (code != CBORParseError::NoError && code != CBORParseError::UnsupportedType && code != CBORParseError::GarbageAtEnd) {
            QCborParserError qtError;
            QCborValue::fromCbor(input, &qtError);
            QVERIFY2(qtError.error != QCborError::NoError, input.left(16).toHex().constData());
        }
        QVERIFY(!error.error_string().empty());
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestBaseCbor)
#include "test_base_cbor.moc"
