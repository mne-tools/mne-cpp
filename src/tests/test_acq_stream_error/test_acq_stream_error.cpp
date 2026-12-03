//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_acq_stream_error.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests for the mne_acq error catalogue and StreamExpected.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/stream_error.h>
#include <mne/acq/acq_global.h>
#include <mne/acq/sample_format.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

class TestStreamError : public QObject
{
    Q_OBJECT

private slots:
    void testCatalogueIsComplete();
    void testUnknownCodeMapsToInternal();
    void testContextAndText();
    void testExpectedValueAndError();
    void testExpectedMoveOnly();
    void testSampleFormatNamesAndBuildInfo();
};

//=============================================================================================================

void TestStreamError::testCatalogueIsComplete()
{
    std::set<std::string_view> names;
    std::set<std::string_view> anchors;
    std::size_t entries = 0;
    for (int v = 0; v <= 0xFFFF; ++v) {
        const auto code = static_cast<StreamErrorCode>(v);
        const StreamErrorInfo& info = stream_error_info(code);
        if (info.code != code) {
            continue;
        }
        ++entries;
        QVERIFY2(!info.name.empty(), qPrintable(QString("code %1 has no name").arg(v)));
        QVERIFY2(!info.message.empty(), info.name.data());
        QVERIFY2(code == StreamErrorCode::None || !info.fix.empty(), info.name.data());
        // Anchors resolve on the generated page doc/website/docs/manual/acq-errors.mdx.
        constexpr std::string_view kPage = "acq-errors#";
        QVERIFY2(info.docAnchor.starts_with(kPage) && info.docAnchor.size() > kPage.size(), info.name.data());
        QVERIFY2(anchors.insert(info.docAnchor).second, info.name.data());
        QVERIFY2(names.insert(info.name).second, info.name.data());
    }
    // None, 8 data-path codes and 20 control-path codes; update when codes are added.
    QCOMPARE(entries, std::size_t(29));
}

//=============================================================================================================

void TestStreamError::testUnknownCodeMapsToInternal()
{
    const StreamErrorInfo& info = stream_error_info(static_cast<StreamErrorCode>(4242));
    QCOMPARE(info.code, StreamErrorCode::Internal);
}

//=============================================================================================================

void TestStreamError::testContextAndText()
{
    const StreamError plain(StreamErrorCode::Timeout);
    QVERIFY(!plain.ok());
    QVERIFY(plain.context().empty());
    QVERIFY(plain == StreamErrorCode::Timeout);

    const StreamError withContext(StreamErrorCode::UnknownScheme, "foo://bar");
    QVERIFY(withContext.context() == "foo://bar");
    const std::string text = withContext.text();
    QVERIFY(text.find("foo://bar") != std::string::npos);
    QVERIFY(text.find(std::string(withContext.info().message)) != std::string::npos);
    QVERIFY(text.find(std::string(withContext.info().fix)) != std::string::npos);

    StreamError copy = withContext;
    QVERIFY(copy.context() == withContext.context());
    copy = StreamError();
    QVERIFY(copy.ok());
    QVERIFY(withContext.context() == "foo://bar");
}

//=============================================================================================================

void TestStreamError::testExpectedValueAndError()
{
    StreamExpected<int> value(42);
    QVERIFY(value.hasValue());
    QCOMPARE(*value, 42);
    QVERIFY(value.error().ok());

    StreamExpected<int> error(StreamErrorCode::Overrun);
    QVERIFY(!error);
    QVERIFY(error.error() == StreamErrorCode::Overrun);

    StreamExpected<int> copy = value;
    copy = error;
    QVERIFY(!copy.hasValue());
    copy = value;
    QCOMPARE(*copy, 42);

    StreamExpected<std::string> text(std::string("abc"));
    QCOMPARE(text->size(), std::size_t(3));
}

//=============================================================================================================

void TestStreamError::testExpectedMoveOnly()
{
    StreamExpected<std::unique_ptr<int>> owned(std::make_unique<int>(7));
    StreamExpected<std::unique_ptr<int>> moved(std::move(owned));
    QVERIFY(moved.hasValue());
    QCOMPARE(**moved, 7);
    std::unique_ptr<int> out = std::move(moved).value();
    QCOMPARE(*out, 7);

    // A move-only value is taken straight out of a temporary result, as in *stream.reader(mode).
    auto make = [] {
        return StreamExpected<std::unique_ptr<int>>(std::make_unique<int>(9));
    };
    std::unique_ptr<int> direct = *make();
    QCOMPARE(*direct, 9);

    // A named value is copied in once, not twice.
    const std::string name = "abc";
    StreamExpected<std::string> copied(name);
    QCOMPARE(*copied, name);
}

//=============================================================================================================

void TestStreamError::testSampleFormatNamesAndBuildInfo()
{
    QVERIFY(sample_format_name(SampleFormat::Int16) == "int16");
    QVERIFY(sample_format_name(SampleFormat::Int24Packed) == "int24");
    QVERIFY(sample_format_name(SampleFormat::Int32) == "int32");
    QVERIFY(sample_format_name(SampleFormat::Float32) == "float32");
    QVERIFY(sample_format_name(SampleFormat::Float64) == "float64");
    QVERIFY(sample_format_name(SampleFormat::ComplexInt16) == "cint16");
    QVERIFY(sample_format_name(SampleFormat::ComplexFloat32) == "cfloat32");
    QVERIFY(sample_format_name(static_cast<SampleFormat>(0)) == "unknown");
    QCOMPARE(bytes_per_sample(static_cast<SampleFormat>(0)), std::size_t(0));
    QVERIFY(is_complex(SampleFormat::ComplexInt16) && !is_complex(SampleFormat::Float64));
    Int24 negative{{0xFF, 0xFF, 0xFF}};
    QCOMPARE(negative.value(), -1);
    QVERIFY(std::strlen(acq_build_date_time()) > 0 && std::strlen(acq_build_hash()) > 0 && std::strlen(acq_build_hash_long()) > 0);
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestStreamError)
#include "test_acq_stream_error.moc"
