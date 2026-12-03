//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_rt_server_fiff_replay.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Loopback test of mne_rt_server's FIFF simulator: the buffers a client receives equal the file.
 *
 * Starts mne_rt_server on a free pair of ports, drives its command port and its FIFF data port and compares the
 * replies with the command vocabulary, the measurement info with the file and the received buffers with
 * read_raw_segment of the same samples. Every server is closed with the "close" command and must exit with 0.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/acq/acquisition_device.h>
#include <mne/acq/devices/device_schemes.h>
#include <mne/acq/fiff/stream_info_conversion.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/network/tcp_server.h>
#include <mne/network/tcp_socket.h>
#include <mne/io/fiff/fiff_info_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QDataStream>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QtEndian>
#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

/** @return The bytes of the tags @p write puts on a FIFF stream. */
template<typename Write>
QByteArray tagBytes(Write&& write)
{
    auto bytes = std::make_unique<mne::MemoryByteStream>();
    const mne::MemoryByteStream& written = *bytes;
    FIFFStream stream(std::move(bytes));
    write(stream);
    return QByteArray(reinterpret_cast<const char*>(written.data().data()), static_cast<qsizetype>(written.size()));
}

/** Writes all of @p block to @p socket. */
bool writeAll(mne::TCPSocket& socket, const QByteArray& block)
{
    return !socket.write(std::as_bytes(std::span(block.constData(), static_cast<std::size_t>(block.size()))));
}

/** @return The bytes of @p line framed as mne_rt_server frames commands and replies: a quint16 size and the string. */
QByteArray frame(const QString& line)
{
    QByteArray block;
    QDataStream out(&block, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << quint16(0) << line;
    out.device()->seek(0);
    out << quint16(block.size() - sizeof(quint16));
    return block;
}

/** @return The string of the next frame on @p socket, or nothing if none arrives within @p timeout. */
std::optional<QString> readFrame(mne::TCPSocket& socket, std::chrono::milliseconds timeout)
{
    std::array<std::byte, 2> size{};
    if (socket.read(size, timeout)) {
        return std::nullopt;
    }
    QByteArray block(qFromBigEndian<quint16>(size.data()), Qt::Uninitialized);
    if (socket.read(std::as_writable_bytes(std::span(block.data(), static_cast<std::size_t>(block.size()))), timeout)) {
        return std::nullopt;
    }
    QDataStream in(block);
    in.setVersion(QDataStream::Qt_6_0);
    QString line;
    in >> line;
    return line;
}

/** @return The reply of the server's command port to @p line, framed as mne_rt_server frames its commands. */
QString send(mne::TCPSocket& socket, const QString& line)
{
    if (!writeAll(socket, frame(line))) {
        return QString();
    }
    return readFrame(socket, std::chrono::milliseconds(10000)).value_or(QString());
}

/**
 * Serves @p info as mne_rt_server does on two consecutive local ports: the data client gets id 1, "measinfo 1"
 * the bytes of write_meas_info(), every command the reply "ok".
 */
class MeasInfoServer
{
public:
    explicit MeasInfoServer(const Info& info)
    {
        m_info = tagBytes([&info](FIFFStream& out) { write_meas_info(out, info); });
        for (quint16 port = 40217; port < 40417 && m_port == 0; port += 2) {
            auto commands = mne::TCPServer::listen("127.0.0.1", port);
            if (!commands) {
                continue;
            }
            auto data = mne::TCPServer::listen("127.0.0.1", static_cast<std::uint16_t>(port + 1));
            if (data) {
                m_commands = std::move(*commands);
                m_data = std::move(*data);
                m_port = port;
            }
        }
    }

    [[nodiscard]] quint16 port() const
    {
        return m_port;
    }

    /** Answers the client in this thread until it has the measurement info. */
    void serve()
    {
        auto command_socket = m_commands.accept(std::chrono::milliseconds(5000));
        QVERIFY(command_socket);
        auto data_socket = m_data.accept(std::chrono::milliseconds(5000));
        QVERIFY(data_socket);
        // Closing a socket with unread data (the alias) resets the connection, so both stay open until the end
        m_command_socket = std::move(*command_socket);
        m_data_socket = std::move(*data_socket);
        // The id request: a command tag of 20 bytes; then the alias tag
        std::array<std::byte, 20> request{};
        QVERIFY(!m_data_socket.read(request, std::chrono::milliseconds(5000)));
        QVERIFY(writeAll(m_data_socket, tagBytes([](FIFFStream& out) {
                             const fiff_int_t id = 1;
                             out.write_int(FIFF_MNE_RT_CLIENT_ID, &id);
                         })));
        while (const std::optional<QString> line = readFrame(m_command_socket, std::chrono::milliseconds(5000))) {
            if (*line == QStringLiteral("measinfo 1")) {
                QVERIFY(writeAll(m_data_socket, m_info));
            }
            QVERIFY(writeAll(m_command_socket, frame(QStringLiteral("ok"))));
            if (line->startsWith(QStringLiteral("measinfo"))) {
                break;
            }
        }
    }

private:
    mne::TCPServer m_commands;
    mne::TCPServer m_data;
    mne::TCPSocket m_command_socket;
    mne::TCPSocket m_data_socket;
    QByteArray m_info;
    quint16 m_port = 0;
};

/** The commands of mne_rt_server and its FIFF simulator, with the parameter descriptions of each. */
constexpr std::array<std::pair<const char*, const char*>, 14> kVocabulary{{{"accel", "[acceleration factor]"},
                                                                           {"bufsize", "[samples]"},
                                                                           {"clist", ""},
                                                                           {"close", ""},
                                                                           {"conlist", ""},
                                                                           {"getaccel", ""},
                                                                           {"getbufsize", ""},
                                                                           {"help", ""},
                                                                           {"measinfo", "[ID/Alias]"},
                                                                           {"selcon", "[Connector ID]"},
                                                                           {"simfile", "[file]"},
                                                                           {"start", "[ID/Alias]"},
                                                                           {"stop", "[ID/Alias]"},
                                                                           {"stop-all", ""}}};

/** @return The directory of the built binaries. */
QString binDir()
{
    return QCoreApplication::applicationDirPath() + "/../bin";
}

/** @return The recording the tests replay. */
QString testFile()
{
    return QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
}

/** @return The bytes of the FIFF simulator's configuration, which running the server must leave alone. */
QByteArray simulatorConfig()
{
    QFile file(QCoreApplication::applicationDirPath() + "/../resources/mne_rt_server/plugins/fiffsimulator/FiffSimulation.cfg");
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<no FiffSimulation.cfg>");
}

/** @return Samples @p b * @p bufsize ... of @p raw as the server sends them: calibrated, as float. */
Eigen::MatrixXf segment(const Raw& raw, int b, int bufsize)
{
    Eigen::MatrixXd data, times;
    const fiff_int_t first = raw.first_samp + b * bufsize;
    return raw.read_raw_segment(data, times, first, first + bufsize - 1) ? Eigen::MatrixXf(data.cast<float>()) : Eigen::MatrixXf();
}

/** A tag as it arrives on the data port: the header fields and the payload in network byte order. */
struct WireTag
{
    qint32 kind = 0;
    qint32 type = 0;
    QByteArray data;
    QByteArray bytes; /**< Header and payload as received. */

    [[nodiscard]] qint32 intAt(int offset) const
    {
        return qFromBigEndian<qint32>(data.constData() + offset);
    }
};

/** @return The next tag on @p socket, or nothing if none arrives within @p timeout. */
std::optional<WireTag> readTag(mne::TCPSocket& socket, std::chrono::milliseconds timeout)
{
    std::array<std::byte, 16> header{};
    if (socket.read(header, timeout)) {
        return std::nullopt;
    }
    WireTag tag;
    tag.kind = qFromBigEndian<qint32>(header.data());
    tag.type = qFromBigEndian<qint32>(header.data() + 4);
    tag.data = QByteArray(qFromBigEndian<qint32>(header.data() + 8), Qt::Uninitialized);
    if (socket.read(std::as_writable_bytes(std::span(tag.data.data(), static_cast<std::size_t>(tag.data.size()))), std::chrono::milliseconds(5000))) {
        return std::nullopt;
    }
    tag.bytes = QByteArray(reinterpret_cast<const char*>(header.data()), 16) + tag.data;
    return tag;
}

/** @return A tag of @p kind with @p payload, as a client writes it to the data port. */
QByteArray wireTag(qint32 kind, const QByteArray& payload)
{
    QByteArray tag(16, Qt::Uninitialized);
    qToBigEndian<qint32>(kind, tag.data());
    qToBigEndian<qint32>(0, tag.data() + 4); // void
    qToBigEndian<qint32>(static_cast<qint32>(payload.size()), tag.data() + 8);
    qToBigEndian<qint32>(0, tag.data() + 12);
    return tag + payload;
}

/** @return A data port command: FIFF_MNE_RT_COMMAND with the command id and its text. */
QByteArray rtCommand(qint32 command, const QByteArray& text = {})
{
    QByteArray payload(4, Qt::Uninitialized);
    qToBigEndian<qint32>(command, payload.data());
    return wireTag(FIFF_MNE_RT_COMMAND, payload + text);
}

/** @return The channels x samples matrix of a FIFF_DATA_BUFFER of floats, which holds the samples one after another. */
Eigen::MatrixXf bufferOf(const WireTag& tag, int nchan)
{
    const auto values = static_cast<int>(tag.data.size() / 4);
    Eigen::MatrixXf buffer(nchan, values / nchan);
    for (int i = 0; i < values; ++i) {
        const quint32 bits = qFromBigEndian<quint32>(tag.data.constData() + 4 * i);
        std::memcpy(buffer.data() + i, &bits, sizeof(float));
    }
    return buffer;
}

/** mne_rt_server as a subprocess on a free pair of ports. */
class RtServer
{
public:
    RtServer() = default;
    RtServer(const RtServer&) = delete;
    RtServer& operator=(const RtServer&) = delete;

    ~RtServer()
    {
        if (m_process.state() != QProcess::NotRunning) {
            m_process.kill();
            m_process.waitForFinished(10000);
        }
    }

    /** Starts the server with @p arguments; @return its command port, 0 if it does not listen. */
    quint16 start(const QStringList& arguments)
    {
        m_process.setProcessChannelMode(QProcess::MergedChannels);
        m_process.start(binDir() + "/mne_rt_server", arguments);
        if (!m_process.waitForStarted(10000)) {
            return 0;
        }
        while (!m_output.contains("fiff data port") && m_process.waitForReadyRead(30000)) {
            m_output += m_process.readAll();
        }
        const QRegularExpressionMatch command = QRegularExpression(QStringLiteral("command port:\\s*(\\d+)")).match(QString::fromUtf8(m_output));
        const QRegularExpressionMatch data = QRegularExpression(QStringLiteral("fiff data port:\\s*(\\d+)")).match(QString::fromUtf8(m_output));
        if (!command.hasMatch() || !data.hasMatch() || data.captured(1).toInt() != command.captured(1).toInt() + 1) {
            return 0; // clients find the data port next to the command port
        }
        return command.captured(1).toUShort();
    }

    /** Runs the server with @p arguments to its end; @return its exit code, -1 if it does not end by itself. */
    int run(const QStringList& arguments)
    {
        m_process.setProcessChannelMode(QProcess::MergedChannels);
        m_process.start(binDir() + "/mne_rt_server", arguments);
        if (!m_process.waitForFinished(20000) || m_process.exitStatus() != QProcess::NormalExit) {
            return -1;
        }
        m_output += m_process.readAll();
        return m_process.exitCode();
    }

    /** Sends "close" over @p command; @return the exit code of the server, -1 if it does not exit normally. */
    int close(mne::TCPSocket& command)
    {
        if (!writeAll(command, frame(QStringLiteral("close"))) || !m_process.waitForFinished(20000)) {
            return -1;
        }
        m_output += m_process.readAll();
        return m_process.exitStatus() == QProcess::NormalExit ? m_process.exitCode() : -1;
    }

    /** @return Everything the server printed so far. */
    QByteArray output()
    {
        m_output += m_process.readAll();
        return m_output;
    }

private:
    QProcess m_process;
    QByteArray m_output;
};

/** @return A connection to @p port of this computer. */
std::optional<mne::TCPSocket> connectTo(quint16 port)
{
    auto socket = mne::TCPSocket::connect("127.0.0.1", port, std::chrono::milliseconds(5000));
    return socket ? std::optional<mne::TCPSocket>(std::move(*socket)) : std::nullopt;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestRtServerFiffReplay
 */
class TestRtServerFiffReplay : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void readsTheMeasurementInfo_data();
    void readsTheMeasurementInfo();
    void streamsTheFile();
    void answersTheCommandPort();
    void servesTheDataPort();
    void refusesBadArguments();
    void cleanupTestCase();

private:
    QByteArray m_config; /**< FiffSimulation.cfg before the tests. */
};

//=============================================================================================================

void TestRtServerFiffReplay::initTestCase()
{
    m_config = simulatorConfig();
}

//=============================================================================================================

void TestRtServerFiffReplay::readsTheMeasurementInfo_data()
{
    QTest::addColumn<bool>("withProjector");
    QTest::newRow("ctf compensators") << false;
    QTest::newRow("ctf compensators + projector") << true;
}

void TestRtServerFiffReplay::readsTheMeasurementInfo()
{
    // What the server writes of a measurement info reaches the client field by field
    QFETCH(bool, withProjector);
    Raw rawData = read_raw_fif(QStringLiteral(MNE_CTF_COMP_DATA_DIR "/ctf_grade1_raw.fif").toStdString()).value();
    Info info = rawData.info;
    QCOMPARE(info.nchan, 36);
    QCOMPARE(info.comps.size(), 5);
    QCOMPARE(info.dig.size(), 3);
    if (withProjector) {
        Eigen::MatrixXd vec(2, 3);
        vec << 0.6, 0.8, 0.0, 0.0, 0.6, -0.8;
        NamedMatrix vectors(2, 3, {}, StringList(info.ch_names.begin(), info.ch_names.begin() + 3), vec);
        info.projs.push_back(Projection(FIFFV_PROJ_ITEM_FIELD, true, "PCA-v1", vectors));
    }
    info.experimenter = "rt test";
    info.description = "wire round trip";
    info.proj_name = "rt";
    info.proj_id = 7;
    info.utc_offset = "+02:00";
    info.acq_pars = "ACQch001 110113";
    info.acq_stim = "STI 014";
    info.bads = {info.ch_names.front()};

    MeasInfoServer server(info);
    QVERIFY(server.port() > 0);
    QVERIFY(mne::register_rtserver_scheme().ok());
    mne::StreamExpected<mne::AcquisitionDevice> device = mne::StreamError(mne::StreamErrorCode::Timeout);
    std::thread client([&] { device = mne::AcquisitionDevice::open(std::format("rtserver://127.0.0.1:{}?timeout=5", server.port())); });
    server.serve();
    client.join();
    QVERIFY2(device, device ? "" : device.error().text().c_str());
    const auto converted = mne::to_info(*device->stream().info());
    QVERIFY2(converted, converted ? "" : converted.error().text().c_str());
    const Info& got = *converted;

    QCOMPARE(got.nchan, info.nchan);
    QCOMPARE(got.ch_names, info.ch_names);
    for (int k = 0; k < info.nchan; ++k) {
        QCOMPARE(got.chs[k].kind, info.chs[k].kind);
        QCOMPARE(got.chs[k].cal, 1.0F); // the server sends calibrated values
        QCOMPARE(got.chs[k].unit, info.chs[k].unit);
        QVERIFY(got.chs[k].chpos.r0 == info.chs[k].chpos.r0);
    }
    QCOMPARE(got.sfreq, info.sfreq);
    QCOMPARE(got.highpass, info.highpass);
    QCOMPARE(got.lowpass, info.lowpass);
    QCOMPARE(got.linefreq, info.linefreq);
    QCOMPARE(got.meas_date[0], info.meas_date[0]);
    QCOMPARE(got.meas_date[1], info.meas_date[1]);
    QCOMPARE(got.experimenter, info.experimenter);
    QCOMPARE(got.description, info.description);
    QCOMPARE(got.proj_name, info.proj_name);
    QCOMPARE(got.proj_id, info.proj_id);
    QCOMPARE(got.gantry_angle, info.gantry_angle);
    QCOMPARE(got.utc_offset, info.utc_offset);
    QCOMPARE(got.acq_pars, info.acq_pars);
    QCOMPARE(got.acq_stim, info.acq_stim);
    QCOMPARE(got.bads, info.bads);
    QVERIFY(got.dev_head_t.trans == info.dev_head_t.trans);
    QCOMPARE(got.dig.size(), info.dig.size());
    for (int k = 0; k < std::ssize(info.dig); ++k) {
        QCOMPARE(got.dig[k].ident, info.dig[k].ident);
        QCOMPARE(got.dig[k].r[0], info.dig[k].r[0]);
    }
    QCOMPARE(got.projs.size(), info.projs.size());
    for (int p = 0; p < std::ssize(info.projs); ++p) {
        QCOMPARE(got.projs[p].desc, info.projs[p].desc);
        QCOMPARE(got.projs[p].kind, info.projs[p].kind);
        QCOMPARE(got.projs[p].active, info.projs[p].active);
        QCOMPARE(got.projs[p].data.col_names, info.projs[p].data.col_names);
        QVERIFY(got.projs[p].data.data.isApprox(info.projs[p].data.data, 1e-6));
    }
    QCOMPARE(got.comps.size(), info.comps.size());
    for (int c = 0; c < std::ssize(info.comps); ++c) {
        QCOMPARE(got.comps[c].kind, info.comps[c].kind);
        QCOMPARE(got.comps[c].save_calibrated, info.comps[c].save_calibrated);
        QCOMPARE(got.comps[c].data.row_names, info.comps[c].data.row_names);
        QCOMPARE(got.comps[c].data.col_names, info.comps[c].data.col_names);
        QVERIFY(got.comps[c].data.data.isApprox(info.comps[c].data.data, 1e-6));
    }
}

//=============================================================================================================

void TestRtServerFiffReplay::streamsTheFile()
{
    // The FIFF simulator of a server started without a file replays the one a client names
    const QString file = testFile();
    if (!QFile::exists(file)) {
        QSKIP("MNE-CPP test data not found");
    }
    RtServer server;
    const quint16 port = server.start({"--port", "0"});
    QVERIFY2(port > 0, server.output().constData());
    QVERIFY2(server.output().contains("Fiff File Simulator"), server.output().constData());

    auto connected = connectTo(port);
    QVERIFY(connected);
    mne::TCPSocket& command = *connected;

    // A file the simulator cannot read is refused, and the simulator still accepts the next one.
    QTemporaryDir dir;
    QFile notFiff(dir.filePath(QStringLiteral("not_fiff.fif")));
    QVERIFY(notFiff.open(QIODevice::WriteOnly));
    notFiff.write("not a FIFF file");
    notFiff.close();
    QVERIFY(mne::register_rtserver_scheme().ok());
    auto refused = mne::AcquisitionDevice::open(std::format("rtserver://127.0.0.1:{}?simfile={}", port, notFiff.fileName().toStdString()));
    QVERIFY(!refused);
    QCOMPARE(refused.error().code(), mne::StreamErrorCode::InvalidParameter);
    QCOMPARE(send(command, QStringLiteral("accel 100")), QStringLiteral("\tSet acceleration factor to 100.000\r\n\n"));

    const int bufsize = 100;
    auto device = mne::AcquisitionDevice::open(std::format("rtserver://127.0.0.1:{}?simfile={}&buffer={}", port, file.toStdString(), bufsize));
    QVERIFY2(device, device ? "" : device.error().text().c_str());
    QCOMPARE(send(command, QStringLiteral("getbufsize")), QStringLiteral("\t%1\r\n\n").arg(bufsize));

    // The measurement info the client gets is the file's, at the accelerated rate and calibrated
    Raw raw = read_raw_fif(file.toStdString()).value();
    const auto converted = mne::to_info(*device->stream().info());
    QVERIFY2(converted, converted ? "" : converted.error().text().c_str());
    const Info& got = *converted;
    QCOMPARE(got.nchan, raw.info.nchan);
    QCOMPARE(got.ch_names, raw.info.ch_names);
    for (int k = 0; k < raw.info.nchan; ++k) {
        QCOMPARE(got.chs[k].kind, raw.info.chs[k].kind);
        QCOMPARE(got.chs[k].unit, raw.info.chs[k].unit);
        QCOMPARE(got.chs[k].chpos.coil_type, raw.info.chs[k].chpos.coil_type);
        QVERIFY(got.chs[k].chpos.r0 == raw.info.chs[k].chpos.r0);
        QCOMPARE(got.chs[k].cal, 1.0F);
    }
    QCOMPARE(got.sfreq, raw.info.sfreq * 100.0F); // the acceleration factor scales the advertised rate
    QCOMPARE(got.highpass, raw.info.highpass);
    QCOMPARE(got.lowpass, raw.info.lowpass);
    QCOMPARE(got.meas_date[0], raw.info.meas_date[0]);
    QCOMPARE(got.meas_date[1], raw.info.meas_date[1]);
    QCOMPARE(got.bads, raw.info.bads);
    QVERIFY(got.dev_head_t.trans == raw.info.dev_head_t.trans);
    QCOMPARE(got.dig.size(), raw.info.dig.size());
    QCOMPARE(got.projs.size(), raw.info.projs.size());
    for (int p = 0; p < std::ssize(raw.info.projs); ++p) {
        QCOMPARE(got.projs[p].desc, raw.info.projs[p].desc);
        QCOMPARE(got.projs[p].active, raw.info.projs[p].active);
    }

    // The reader gates the stream, so the client stops reading the socket once the reader stops reading
    mne::StreamReaderOptions gating;
    gating.gating = true;
    auto reader = device->stream().reader(mne::StreamReader::ReadMode::Lossless, gating);
    QVERIFY(reader);
    QVERIFY(device->start().ok());
    // Buffers go out calibrated, as read_raw_segment returns them, and follow each other without gaps. A client
    // joins a running stream, so the first buffer it receives may lie anywhere in the file.
    const int buffers = (raw.last_samp - raw.first_samp + 1) / bufsize;
    int offset = -1;
    Eigen::MatrixXd received(raw.info.nchan, bufsize);
    // At 100 times real time a buffer is due every 1.7 ms, faster than the server polls its socket.
    for (int b = 0; b < 30; ++b) {
        const auto read = reader->read(mne::StridedMatrixRef<double>::columnMajor(received.data(), std::size_t(received.rows()), std::size_t(bufsize)),
                                       std::chrono::seconds(10));
        QVERIFY2(read, read ? "" : read.error().text().c_str());
        for (int k = 0; offset < 0 && k < buffers; ++k) {
            if (received == segment(raw, k, bufsize).cast<double>()) {
                offset = k;
            }
        }
        QVERIFY2(offset >= 0, "the received buffer is no segment of the file");
        QVERIFY(received == segment(raw, (offset + b) % buffers, bufsize).cast<double>());
    }
    // A client that stops reading must not keep the server from answering commands.
    QThread::msleep(1000);
    QElapsedTimer reply;
    reply.start();
    QCOMPARE(send(command, QStringLiteral("stop-all")), QStringLiteral("\tstop all FiffStreamClients from receiving raw buffers\r\n\n"));
    QVERIFY2(reply.elapsed() < 2000, qPrintable(QStringLiteral("stop-all took %1 ms").arg(reply.elapsed())));
    device->close();
    QCOMPARE(server.close(command), 0);
}

//=============================================================================================================

void TestRtServerFiffReplay::answersTheCommandPort()
{
    // Every command is answered in the dialect of the request, also one with invalid parameters
    const QString file = testFile();
    if (!QFile::exists(file)) {
        QSKIP("MNE-CPP test data not found");
    }
    RtServer server;
    const quint16 port = server.start({"--port", "0", "--file", file});
    QVERIFY2(port > 0, server.output().constData());
    QVERIFY2(server.output().contains(("Streaming file " + file).toUtf8()), server.output().constData());
    auto connected = connectTo(port);
    QVERIFY(connected);
    mne::TCPSocket& command = *connected;

    // The JSON help lists the vocabulary; the text help lists the same commands, parameters and descriptions in
    // aligned columns, the descriptions wrapped onto continuation lines.
    const QJsonDocument jsonHelp = QJsonDocument::fromJson(send(command, QStringLiteral("{\"commands\":{\"help\":{}}}")).toUtf8());
    const QJsonObject commands = jsonHelp.object().value(QStringLiteral("commands")).toObject();
    QCOMPARE(commands.size(), qsizetype(kVocabulary.size()));
    for (const auto& [name, parameters] : kVocabulary) {
        const QJsonObject entry = commands.value(QLatin1String(name)).toObject();
        QVERIFY2(!entry.isEmpty(), name);
        QString described;
        const QJsonObject parameterObjects = entry.value(QStringLiteral("parameters")).toObject();
        for (const auto& parameter : parameterObjects) {
            described += "[" + parameter.toObject().value(QStringLiteral("description")).toString() + "]";
        }
        QCOMPARE(described, QString::fromLatin1(parameters));
    }
    QCOMPARE(commands.value(QStringLiteral("selcon")).toObject().value(QStringLiteral("parameters")).toObject().value(QStringLiteral("ConID")).toObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("int"));
    QCOMPARE(commands.value(QStringLiteral("bufsize")).toObject().value(QStringLiteral("parameters")).toObject().value(QStringLiteral("samples")).toObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("uint"));

    QStringList lines = send(command, QStringLiteral("help")).split(QStringLiteral("\n\r"));
    QCOMPARE(lines.takeLast(), QString());
    qsizetype column = -1; // where the descriptions start: the indentation of the continuation lines
    for (const QString& line : lines) {
        if (line.startsWith(QStringLiteral("\t "))) {
            column = line.indexOf(QRegularExpression(QStringLiteral("[^ \t]")));
            break;
        }
    }
    QVERIFY(column > 0);
    std::map<QString, QString> helped; // name and parameters -> description
    QString current;
    for (const QString& line : lines) {
        QVERIFY2(line.startsWith('\t') && line.size() > column, qPrintable(line));
        if (line.at(1) != ' ') {
            current = line.left(column).simplified();
        } else {
            QCOMPARE(line.left(column).trimmed(), QString());
        }
        helped[current] += line.mid(column);
    }
    QCOMPARE(helped.size(), kVocabulary.size());
    for (const auto& [name, parameters] : kVocabulary) {
        const QString key = (QLatin1String(name) + " " + QLatin1String(parameters)).trimmed();
        QVERIFY2(helped.contains(key), qPrintable(key));
        QCOMPARE(helped[key], commands.value(QLatin1String(name)).toObject().value(QStringLiteral("description")).toString());
    }

    // Connectors
    const QString connectors = QStringLiteral("  *  (1) Fiff File Simulator\r\n\r\n");
    QCOMPARE(send(command, QStringLiteral("conlist")), connectors);
    const QJsonObject jsonConnectors = QJsonDocument::fromJson(send(command, QStringLiteral("{\"commands\":{\"conlist\":{}}}")).toUtf8()).object();
    const QJsonObject simulator = jsonConnectors.value(QStringLiteral("connectors")).toObject().value(QStringLiteral("Fiff File Simulator")).toObject();
    QCOMPARE(simulator.value(QStringLiteral("id")).toInt(), 1);
    QCOMPARE(simulator.value(QStringLiteral("active")).toBool(), true);
    QCOMPARE(send(command, QStringLiteral("selcon 1")), connectors); // already active
    QCOMPARE(send(command, QStringLiteral("selcon 7")), connectors); // no such connector: the active one stays
    QCOMPARE(QJsonDocument::fromJson(send(command, QStringLiteral("{\"commands\":{\"selcon\":{\"ConID\":\"1\"}}}")).toUtf8()).object(), jsonConnectors);

    // Invalid parameters are refused with the expected ones; before, the client waited in vain for a reply
    QCOMPARE(send(command, QStringLiteral("selcon abc")), QStringLiteral("\tselcon needs [Connector ID]\r\n\n"));
    QCOMPARE(send(command, QStringLiteral("bufsize -3")), QStringLiteral("\tbufsize needs [samples]\r\n\n"));
    QCOMPARE(send(command, QStringLiteral("start")), QStringLiteral("\tstart needs [ID/Alias]\r\n\n"));
    QCOMPARE(send(command, QStringLiteral("no_such_command")), QStringLiteral("command unknown\r\n"));

    // FIFF stream clients: none is connected
    const QString noClient = QStringLiteral("\twarning: requested FiffStreamClient not available\r\n\n");
    QCOMPARE(send(command, QStringLiteral("clist")), QStringLiteral("\tID\tAlias\r\n\n"));
    QCOMPARE(send(command, QStringLiteral("measinfo 5")), noClient);
    QCOMPARE(send(command, QStringLiteral("measinfo nobody")), noClient); // before, an alias was taken for client 0
    QCOMPARE(send(command, QStringLiteral("stop 3")), noClient);
    QCOMPARE(send(command, QStringLiteral("start 3")), noClient); // starts the replay nevertheless

    // The simulator's settings, changed while it replays
    QCOMPARE(send(command, QStringLiteral("getbufsize")), QStringLiteral("\t200\r\n\n"));
    QCOMPARE(send(command, QStringLiteral("bufsize 0")), QStringLiteral("Buffer size not set\r\n"));
    QCOMPARE(send(command, QStringLiteral("bufsize 64")), QStringLiteral("\tSet Fiff File Simulator buffer sample size to 64 samples\r\n\n"));
    QCOMPARE(send(command, QStringLiteral("getbufsize")), QStringLiteral("\t64\r\n\n"));
    QCOMPARE(QJsonDocument::fromJson(send(command, QStringLiteral("{\"commands\":{\"getbufsize\":{}}}")).toUtf8()).object().value(QStringLiteral("bufsize")).toInt(), 64);
    QCOMPARE(send(command, QStringLiteral("getaccel")), QStringLiteral("\t1.000\r\n\n"));
    QCOMPARE(send(command, QStringLiteral("accel 0")), QStringLiteral("Acceleration facor not set\r\n"));
    QCOMPARE(send(command, QStringLiteral("accel 2.5")), QStringLiteral("\tSet acceleration factor to 2.500\r\n\n"));
    QCOMPARE(QJsonDocument::fromJson(send(command, QStringLiteral("{\"commands\":{\"getaccel\":{}}}")).toUtf8()).object().value(QStringLiteral("accel")).toDouble(), 2.5);
    QCOMPARE(send(command, QStringLiteral("stop-all")), QStringLiteral("\tstop all FiffStreamClients from receiving raw buffers\r\n\n"));

    // Simulation files; the name travels as UTF-16, so characters beyond the BMP arrive intact
    QTemporaryDir dir;
    QFile notFiff(dir.filePath(QStringLiteral("not_fiff.fif")));
    QVERIFY(notFiff.open(QIODevice::WriteOnly));
    notFiff.write("not a FIFF file");
    notFiff.close();
    const QString notSet = QStringLiteral("Simulation file not set.\r\n");
    QCOMPARE(send(command, "simfile " + dir.filePath(QStringLiteral("missing_\u00e4\u20ac\U0001F600.fif"))), notSet);
    QCOMPARE(send(command, "simfile " + notFiff.fileName()), notSet);
    QCOMPARE(send(command, "simfile " + file), QStringLiteral("New simulation file set succefully.\r\n"));

    // Frames without a command are skipped: an empty string, a null string and one that is too large
    QByteArray nullString(6, Qt::Uninitialized);
    qToBigEndian<quint16>(4, nullString.data());
    qToBigEndian<quint32>(0xFFFFFFFFU, nullString.data() + 2);
    QVERIFY(writeAll(command, frame(QStringLiteral("")) + nullString));
    QCOMPARE(send(command, QStringLiteral("getbufsize")), QStringLiteral("\t64\r\n\n"));
    QByteArray tooLarge(2, Qt::Uninitialized);
    qToBigEndian<quint16>(65000, tooLarge.data());
    QVERIFY(writeAll(command, tooLarge));
    // The server drops what it has received with the oversized frame, so a command may be lost; one gets through.
    QString answer;
    for (int attempt = 0; attempt < 20 && answer.isEmpty(); ++attempt) {
        if (writeAll(command, frame(QStringLiteral("getbufsize")))) {
            answer = readFrame(command, std::chrono::milliseconds(500)).value_or(QString());
        }
    }
    QCOMPARE(answer, QStringLiteral("\t64\r\n\n"));

    // A second command client gets its own replies
    auto second = connectTo(port);
    QVERIFY(second);
    QVERIFY(writeAll(command, frame(QStringLiteral("getaccel"))));
    QVERIFY(writeAll(*second, frame(QStringLiteral("getbufsize"))));
    QCOMPARE(readFrame(*second, std::chrono::milliseconds(10000)).value_or(QString()), QStringLiteral("\t64\r\n\n"));
    QCOMPARE(readFrame(command, std::chrono::milliseconds(10000)).value_or(QString()), QStringLiteral("\t2.500\r\n\n"));
    second->close();

    QCOMPARE(server.close(command), 0);
    QCOMPARE(simulatorConfig(), m_config); // --file is for this run; before, it rewrote the configuration
}

//=============================================================================================================

void TestRtServerFiffReplay::servesTheDataPort()
{
    // A client of the data port gets its id, its alias, the measurement info of the file, bit for bit, and the
    // calibrated samples of the file in FIFF_DATA_BUFFER tags inside a raw data block
    const QString file = testFile();
    if (!QFile::exists(file)) {
        QSKIP("MNE-CPP test data not found");
    }
    RtServer server;
    const quint16 port = server.start({"--file", file, "--port", "0"});
    QVERIFY2(port > 0, server.output().constData());
    auto commandSocket = connectTo(port);
    auto dataSocket = connectTo(port + 1);
    QVERIFY(commandSocket && dataSocket);
    mne::TCPSocket& command = *commandSocket;
    mne::TCPSocket& data = *dataSocket;
    constexpr std::chrono::milliseconds kWait(10000);

    // Data port commands; what it does not know it skips: an unknown command, one without an id, another tag
    QVERIFY(writeAll(data, rtCommand(99) + wireTag(FIFF_MNE_RT_COMMAND, QByteArray("ab")) + wireTag(FIFF_NCHAN, QByteArray("abcd")) + rtCommand(1)));
    const std::optional<WireTag> id = readTag(data, kWait);
    QVERIFY(id);
    QCOMPARE(id->kind, FIFF_MNE_RT_CLIENT_ID);
    QCOMPARE(id->intAt(0), 0); // the first client
    const QByteArray alias = QStringLiteral("B\u00e4r\u20ac\U0001F600").toUtf8();
    QVERIFY(writeAll(data, rtCommand(2, alias)));
    const QString name = QString::fromUtf8(alias);
    QString list;
    for (int attempt = 0; attempt < 50 && !list.contains(name); ++attempt) { // the data port sets the alias by itself
        list = send(command, QStringLiteral("clist"));
    }
    QCOMPARE(list, "\tID\tAlias\r\n\t0\t" + name + "\r\n\n");

    const QString selected = "\tconvert alias '" + name + "' => 0\r\n\tselect FiffStreamClient 0\r\n";
    QCOMPARE(send(command, "measinfo " + name), selected + "\tsend measurement info to FiffStreamClient (ID: 0)\r\n\n");
    Raw raw = read_raw_fif(file.toStdString()).value();
    const QByteArray expectedInfo = tagBytes([&raw](FIFFStream& out) { write_meas_info(out, raw.info); });
    // Tag by tag the bytes of write_meas_info(), but for the time of the new block id, taken when written
    QByteArray info;
    while (info.size() < expectedInfo.size()) {
        const std::optional<WireTag> tag = readTag(data, kWait);
        QVERIFY(tag);
        info += tag->bytes;
    }
    QCOMPARE(info.size(), expectedInfo.size());
    for (qsizetype at = 0; at < info.size();) {
        const qint32 kind = qFromBigEndian<qint32>(expectedInfo.constData() + at);
        const qsizetype size = 16 + qFromBigEndian<qint32>(expectedInfo.constData() + at + 8);
        const qsizetype compared = kind == FIFF_BLOCK_ID ? 16 + 12 : size; // version and machine id, not the time
        QVERIFY2(info.mid(at, compared) == expectedInfo.mid(at, compared), qPrintable(QStringLiteral("tag %1 at byte %2").arg(kind).arg(at)));
        at += size;
    }

    const int bufsize = 50;
    QCOMPARE(send(command, QStringLiteral("bufsize %1").arg(bufsize)), QStringLiteral("\tSet Fiff File Simulator buffer sample size to %1 samples\r\n\n").arg(bufsize));
    QCOMPARE(send(command, QStringLiteral("accel 4")), QStringLiteral("\tSet acceleration factor to 4.000\r\n\n"));
    QCOMPARE(send(command, "start " + name), selected + "\tFiffStreamClient (ID: 0) is now set to accept raw buffers\r\n\n");
    std::optional<WireTag> tag = readTag(data, kWait);
    QVERIFY(tag);
    QCOMPARE(tag->kind, FIFF_BLOCK_START);
    QCOMPARE(tag->intAt(0), FIFFB_RAW_DATA);
    const int buffers = (raw.last_samp - raw.first_samp + 1) / bufsize;
    int offset = -1;
    for (int b = 0; b < 12; ++b) {
        tag = readTag(data, kWait);
        QVERIFY(tag);
        QCOMPARE(tag->kind, FIFF_DATA_BUFFER);
        QCOMPARE(tag->type, FIFFT_FLOAT);
        QCOMPARE(tag->data.size(), qsizetype(4) * raw.info.nchan * bufsize);
        const Eigen::MatrixXf received = bufferOf(*tag, raw.info.nchan);
        for (int k = 0; offset < 0 && k < buffers; ++k) {
            if (received == segment(raw, k, bufsize)) {
                offset = k;
            }
        }
        QVERIFY2(offset >= 0, "the received buffer is no segment of the file");
        QVERIFY(received == segment(raw, (offset + b) % buffers, bufsize));
    }

    // After stop, the raw data block ends and no buffer follows, although the replay goes on
    QCOMPARE(send(command, QStringLiteral("stop 0")), QStringLiteral("\tselect FiffStreamClient 0\r\n\tstop FiffStreamClient (ID: 0) from receiving raw Buffers.\r\n\n"));
    do {
        tag = readTag(data, kWait);
        QVERIFY(tag);
    } while (tag->kind == FIFF_DATA_BUFFER);
    QCOMPARE(tag->kind, FIFF_BLOCK_END);
    QCOMPARE(tag->intAt(0), FIFFB_RAW_DATA);
    QVERIFY(!readTag(data, std::chrono::milliseconds(500)));

    QCOMPARE(send(command, QStringLiteral("stop-all")), QStringLiteral("\tstop all FiffStreamClients from receiving raw buffers\r\n\n"));
    data.close();
    QCOMPARE(server.close(command), 0);
    QCOMPARE(simulatorConfig(), m_config);
}

//=============================================================================================================

void TestRtServerFiffReplay::refusesBadArguments()
{
    {
        RtServer server;
        QCOMPARE(server.run({"--port", "70000"}), 1);
        QVERIFY2(server.output().contains("--port needs a port 0..65534"), server.output().constData());
    }
    {
        // A taken command port; before, the server waited forever without a port
        auto taken = mne::TCPServer::listen("0.0.0.0", 0);
        QVERIFY(taken);
        RtServer server;
        QCOMPARE(server.run({"--port", QString::number(taken->port())}), 1);
        QVERIFY2(server.output().contains("Unable to start the command server"), server.output().constData());
    }
    {
        // A taken data port: the next one of a free command port
        std::optional<mne::TCPServer> taken;
        for (int attempt = 0; attempt < 20 && !taken; ++attempt) {
            auto data = mne::TCPServer::listen("0.0.0.0", 0);
            QVERIFY(data);
            if (data->port() > 1 && mne::TCPServer::listen("0.0.0.0", static_cast<std::uint16_t>(data->port() - 1))) {
                taken = std::move(*data);
            }
        }
        QVERIFY(taken);
        RtServer server;
        QCOMPARE(server.run({"--port", QString::number(taken->port() - 1)}), 1);
        QVERIFY2(server.output().contains("Unable to start the fiff stream server"), server.output().constData());
    }
    {
        // A file that does not exist: the server falls back to its configured file
        RtServer server;
        QTemporaryDir missing;
        const quint16 port = server.start({"-f", missing.filePath("no_such_raw.fif"), "-p", "0"});
        QVERIFY2(port > 0, server.output().constData());
        QVERIFY2(server.output().contains("Provided file does not exist. Falling back to default one."), server.output().constData());
        auto command = connectTo(port);
        QVERIFY(command);
        QCOMPARE(send(*command, QStringLiteral("conlist")), QStringLiteral("  *  (1) Fiff File Simulator\r\n\r\n"));
        QCOMPARE(server.close(*command), 0);
    }
    QCOMPARE(simulatorConfig(), m_config);
}

//=============================================================================================================

void TestRtServerFiffReplay::cleanupTestCase()
{
    QCOMPARE(simulatorConfig(), m_config);
}
QTEST_GUILESS_MAIN(TestRtServerFiffReplay)
#include "test_rt_server_fiff_replay.moc"
