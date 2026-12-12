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

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/json.h>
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
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/process.h>
#include <mne/base/byte_stream.h>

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
#include <string>
#include <filesystem>
#include <utility>
#include <memory>
#include <cstdint>
#include <string_view>
#include <regex>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

/** @return The big-endian number at @p data, as qFromBigEndian(). */
template<typename T>
T fromBigEndian(const void* data)
{
    std::array<unsigned char, sizeof(T)> bytes{};
    std::memcpy(bytes.data(), data, sizeof(T));
    std::make_unsigned_t<T> value = 0;
    for (const unsigned char byte : bytes) {
        value = static_cast<std::make_unsigned_t<T>>((value << 8) | byte);
    }
    return static_cast<T>(value);
}

/** Writes @p value big-endian to @p data, as qToBigEndian(). */
template<typename T>
void toBigEndian(T value, void* data)
{
    auto bits = static_cast<std::make_unsigned_t<T>>(value);
    std::array<unsigned char, sizeof(T)> bytes{};
    for (std::size_t i = sizeof(T); i-- > 0;) {
        bytes[i] = static_cast<unsigned char>(bits & 0xFFU);
        bits = static_cast<std::make_unsigned_t<T>>(bits >> 8);
    }
    std::memcpy(data, bytes.data(), sizeof(T));
}

/** @return @p text without leading and trailing whitespace and with single spaces inside, as QString::simplified(). */
std::string simplified(std::string_view text)
{
    std::string out;
    for (const std::string_view word : mne::split_whitespace(text)) {
        out += out.empty() ? "" : " ";
        out += word;
    }
    return out;
}

/** @return The bytes of the tags @p write puts on a FIFF stream. */
template<typename Write>
std::string tagBytes(Write&& write)
{
    auto bytes = std::make_unique<mne::MemoryByteStream>();
    const mne::MemoryByteStream& written = *bytes;
    FIFFStream stream(std::move(bytes));
    write(stream);
    return std::string(reinterpret_cast<const char*>(written.data().data()), static_cast<std::size_t>(written.size())); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): raw bytes
}

/** Writes all of @p block to @p socket. */
bool writeAll(mne::TCPSocket& socket, const std::string& block)
{
    return !socket.write(std::as_bytes(std::span(block.data(), static_cast<std::size_t>(block.size()))));
}

/** @return @p utf8 as big-endian UTF-16, as QDataStream writes the characters of a QString. */
std::string utf16BigEndian(std::string_view utf8)
{
    std::string out;
    const auto put = [&out](std::uint32_t unit) {
        out += static_cast<char>((unit >> 8) & 0xFFU);
        out += static_cast<char>(unit & 0xFFU);
    };
    for (std::size_t i = 0; i < utf8.size();) {
        const auto first = static_cast<unsigned char>(utf8[i]);
        const int extra = first >= 0xF0 ? 3 : first >= 0xE0 ? 2
            : first >= 0xC0                                 ? 1
                                                            : 0;
        std::uint32_t code = extra == 0 ? first : first & (0x3FU >> extra);
        for (int k = 1; k <= extra && i + static_cast<std::size_t>(k) < utf8.size(); ++k) {
            code = (code << 6) | (static_cast<unsigned char>(utf8[i + static_cast<std::size_t>(k)]) & 0x3FU);
        }
        i += static_cast<std::size_t>(extra) + 1;
        if (code > 0xFFFF) {
            put(0xD800 + ((code - 0x10000) >> 10));
            put(0xDC00 + ((code - 0x10000) & 0x3FF));
        } else {
            put(code);
        }
    }
    return out;
}

/** @return Big-endian UTF-16 as UTF-8, as QDataStream reads the characters of a QString. */
std::string utf8FromUtf16BigEndian(std::string_view utf16)
{
    std::string out;
    const auto unitAt = [&utf16](std::size_t at) {
        return (static_cast<std::uint32_t>(static_cast<unsigned char>(utf16[at])) << 8) | static_cast<unsigned char>(utf16[at + 1]);
    };
    for (std::size_t i = 0; i + 1 < utf16.size(); i += 2) {
        std::uint32_t code = unitAt(i);
        if (code >= 0xD800 && code < 0xDC00 && i + 3 < utf16.size()) {
            code = 0x10000 + ((code - 0xD800) << 10) + (unitAt(i + 2) - 0xDC00);
            i += 2;
        }
        if (code < 0x80) {
            out += static_cast<char>(code);
        } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | (code >> 6));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
            out += static_cast<char>(0xE0 | (code >> 12));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (code >> 18));
            out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        }
    }
    return out;
}

/**
 * @return The bytes of @p line framed as mne_rt_server frames commands and replies: a std::uint16_t size and the
 *         string as QDataStream (Qt 6) writes a QString, its byte count as std::uint32_t and big-endian UTF-16.
 */
std::string frame(const std::string& line)
{
    const std::string text = utf16BigEndian(line);
    std::string block(6, '\0');
    toBigEndian<std::uint16_t>(static_cast<std::uint16_t>(4 + text.size()), block.data());
    toBigEndian<std::uint32_t>(static_cast<std::uint32_t>(text.size()), block.data() + 2);
    return block + text;
}

/** @return The string of the next frame on @p socket, or nothing if none arrives within @p timeout. */
std::optional<std::string> readFrame(mne::TCPSocket& socket, std::chrono::milliseconds timeout)
{
    std::array<std::byte, 2> size{};
    if (socket.read(size, timeout)) {
        return std::nullopt;
    }
    std::string block(fromBigEndian<std::uint16_t>(size.data()), '\0');
    if (socket.read(std::as_writable_bytes(std::span(block.data(), static_cast<std::size_t>(block.size()))), timeout)) {
        return std::nullopt;
    }
    // A QString as QDataStream writes it: its byte count (0xFFFFFFFF for a null string) and big-endian UTF-16
    if (block.size() < 4) {
        return std::string();
    }
    const std::uint32_t length = fromBigEndian<std::uint32_t>(block.data());
    if (length == 0xFFFFFFFFU) {
        return std::string();
    }
    return utf8FromUtf16BigEndian(std::string_view(block).substr(4, length));
}

/** @return The reply of the server's command port to @p line, framed as mne_rt_server frames its commands. */
std::string send(mne::TCPSocket& socket, const std::string& line)
{
    if (!writeAll(socket, frame(line))) {
        return std::string();
    }
    return readFrame(socket, std::chrono::milliseconds(10000)).value_or(std::string());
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
        for (std::uint16_t port = 40217; port < 40417 && m_port == 0; port += 2) {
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

    [[nodiscard]] std::uint16_t port() const
    {
        return m_port;
    }

    /** Answers the client in this thread until it has the measurement info. */
    void serve()
    {
        auto command_socket = m_commands.accept(std::chrono::milliseconds(5000));
        MNE_VERIFY(command_socket);
        auto data_socket = m_data.accept(std::chrono::milliseconds(5000));
        MNE_VERIFY(data_socket);
        // Closing a socket with unread data (the alias) resets the connection, so both stay open until the end
        m_command_socket = std::move(*command_socket);
        m_data_socket = std::move(*data_socket);
        // The id request: a command tag of 20 bytes; then the alias tag
        std::array<std::byte, 20> request{};
        MNE_VERIFY(!m_data_socket.read(request, std::chrono::milliseconds(5000)));
        MNE_VERIFY(writeAll(m_data_socket, tagBytes([](FIFFStream& out) {
                                const fiff_int_t id = 1;
                                out.write_int(FIFF_MNE_RT_CLIENT_ID, &id);
                            })));
        while (const std::optional<std::string> line = readFrame(m_command_socket, std::chrono::milliseconds(5000))) {
            if (*line == std::string("measinfo 1")) {
                MNE_VERIFY(writeAll(m_data_socket, m_info));
            }
            MNE_VERIFY(writeAll(m_command_socket, frame(std::string("ok"))));
            if (line->starts_with(std::string("measinfo"))) {
                break;
            }
        }
    }

private:
    mne::TCPServer m_commands;
    mne::TCPServer m_data;
    mne::TCPSocket m_command_socket;
    mne::TCPSocket m_data_socket;
    std::string m_info;
    std::uint16_t m_port = 0;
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
std::string binDir()
{
    return mne::utf8_from_path(mne::executable_dir()) + "/../bin";
}

/** @return The recording the tests replay. */
std::string testFile()
{
    return mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
}

/** @return The bytes of the FIFF simulator's configuration, which running the server must leave alone. */
std::string simulatorConfig()
{
    const std::optional<std::string> file = mne::test::read_file(mne::utf8_from_path(mne::executable_dir()) + "/../resources/mne_rt_server/plugins/fiffsimulator/FiffSimulation.cfg");
    return file.value_or(std::string("<no FiffSimulation.cfg>"));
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
    std::int32_t kind = 0;
    std::int32_t type = 0;
    std::string data;
    std::string bytes; /**< Header and payload as received. */

    [[nodiscard]] std::int32_t intAt(int offset) const
    {
        return fromBigEndian<std::int32_t>(data.data() + offset);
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
    tag.kind = fromBigEndian<std::int32_t>(header.data());
    tag.type = fromBigEndian<std::int32_t>(header.data() + 4);
    tag.data = std::string(fromBigEndian<std::int32_t>(header.data() + 8), '\0');
    if (socket.read(std::as_writable_bytes(std::span(tag.data.data(), static_cast<std::size_t>(tag.data.size()))), std::chrono::milliseconds(5000))) {
        return std::nullopt;
    }
    tag.bytes = std::string(reinterpret_cast<const char*>(header.data()), 16) + tag.data;
    return tag;
}

/** @return A tag of @p kind with @p payload, as a client writes it to the data port. */
std::string wireTag(std::int32_t kind, const std::string& payload)
{
    std::string tag(16, '\0');
    toBigEndian<std::int32_t>(kind, tag.data());
    toBigEndian<std::int32_t>(0, tag.data() + 4); // void
    toBigEndian<std::int32_t>(static_cast<std::int32_t>(payload.size()), tag.data() + 8);
    toBigEndian<std::int32_t>(0, tag.data() + 12);
    return tag + payload;
}

/** @return A data port command: FIFF_MNE_RT_COMMAND with the command id and its text. */
std::string rtCommand(std::int32_t command, const std::string& text = {})
{
    std::string payload(4, '\0');
    toBigEndian<std::int32_t>(command, payload.data());
    return wireTag(FIFF_MNE_RT_COMMAND, payload + text);
}

/** @return The channels x samples matrix of a FIFF_DATA_BUFFER of floats, which holds the samples one after another. */
Eigen::MatrixXf bufferOf(const WireTag& tag, int nchan)
{
    const auto values = static_cast<int>(tag.data.size() / 4);
    Eigen::MatrixXf buffer(nchan, values / nchan);
    for (int i = 0; i < values; ++i) {
        const std::uint32_t bits = fromBigEndian<std::uint32_t>(tag.data.data() + 4 * i);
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

    ~RtServer() = default; // m_process ends the server if it still runs

    /** Starts the server with @p arguments; @return its command port, 0 if it does not listen. */
    std::uint16_t start(const mne::StringList& arguments)
    {
        m_process = std::make_unique<mne::test::ChildProcess>(mne::path_from_utf8(binDir() + "/mne_rt_server"), arguments);
        if (!m_process->wait_for_started(std::chrono::milliseconds(10000))) {
            return 0;
        }
        m_process->wait_for_output("fiff data port", std::chrono::milliseconds(30000));
        // The line of the data port in full
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
        std::smatch command;
        std::smatch data;
        std::string out = output();
        const std::regex commandPort("command port:\\s*(\\d+)");
        const std::regex dataPort("fiff data port:\\s*(\\d+)\\s");
        while (!std::regex_search(out, data, dataPort) && std::chrono::steady_clock::now() < deadline &&
               m_process->wait_for_more_output(out.size(), std::chrono::milliseconds(100))) {
            out = output();
        }
        out = output();
        if (!std::regex_search(out, command, commandPort) || !std::regex_search(out, data, std::regex("fiff data port:\\s*(\\d+)")) ||
            mne::to_int(data.str(1)).value_or(0) != mne::to_int(command.str(1)).value_or(0) + 1) {
            return 0; // clients find the data port next to the command port
        }
        return static_cast<std::uint16_t>(mne::to_int(command.str(1)).value_or(0));
    }

    /** Runs the server with @p arguments to its end; @return its exit code, -1 if it does not end by itself. */
    int run(const mne::StringList& arguments)
    {
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(20000);
        const mne::ProcessResult result = mne::test::run_process_merged(mne::path_from_utf8(binDir() + "/mne_rt_server"), arguments, options);
        m_output += result.std_out;
        if (!result.started || result.timed_out || result.crashed) {
            return -1;
        }
        return result.exit_code;
    }

    /** Sends "close" over @p command; @return the exit code of the server, -1 if it does not exit normally. */
    int close(mne::TCPSocket& command)
    {
        if (!writeAll(command, frame(std::string("close"))) || !m_process->wait_for_finished(std::chrono::milliseconds(20000))) {
            return -1;
        }
        const mne::ProcessResult result = m_process->result();
        return result.started && !result.crashed && !result.cancelled ? result.exit_code : -1;
    }

    /** @return Everything the server printed so far. */
    std::string output()
    {
        return m_output + (m_process ? m_process->output() : std::string());
    }

private:
    std::unique_ptr<mne::test::ChildProcess> m_process;
    std::string m_output; /**< The output of run(). */
};

/** @return A connection to @p port of this computer. */
std::optional<mne::TCPSocket> connectTo(std::uint16_t port)
{
    auto socket = mne::TCPSocket::connect("127.0.0.1", port, std::chrono::milliseconds(5000));
    return socket ? std::optional<mne::TCPSocket>(std::move(*socket)) : std::nullopt;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestRtServerFiffReplay
 */
class TestRtServerFiffReplay
{
public:
    void initTestCase();
    void readsTheMeasurementInfo_data();
    void readsTheMeasurementInfo();
    void streamsTheFile();
    void answersTheCommandPort();
    void servesTheDataPort();
    void refusesBadArguments();
    void cleanupTestCase();

private:
    std::string m_config; /**< FiffSimulation.cfg before the tests. */
};

//=============================================================================================================

void TestRtServerFiffReplay::initTestCase()
{
    m_config = simulatorConfig();
}

//=============================================================================================================

void TestRtServerFiffReplay::readsTheMeasurementInfo_data()
{
    mne::test::add_column<bool>("withProjector");
    mne::test::new_row("ctf compensators") << false;
    mne::test::new_row("ctf compensators + projector") << true;
}

void TestRtServerFiffReplay::readsTheMeasurementInfo()
{
    // What the server writes of a measurement info reaches the client field by field
    MNE_FETCH(bool, withProjector);
    Raw rawData = read_raw_fif(std::string(MNE_CTF_COMP_DATA_DIR "/ctf_grade1_raw.fif")).value();
    Info info = rawData.info;
    MNE_COMPARE(info.nchan, 36);
    MNE_COMPARE(info.comps.size(), 5);
    MNE_COMPARE(info.dig.size(), 3);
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
    MNE_VERIFY(server.port() > 0);
    MNE_VERIFY(mne::register_rtserver_scheme().ok());
    mne::StreamExpected<mne::AcquisitionDevice> device = mne::StreamError(mne::StreamErrorCode::Timeout);
    std::thread client([&] { device = mne::AcquisitionDevice::open(std::format("rtserver://127.0.0.1:{}?timeout=5", server.port())); });
    server.serve();
    client.join();
    MNE_VERIFY2(device, device ? "" : device.error().text().c_str());
    const auto converted = mne::to_info(*device->stream().info());
    MNE_VERIFY2(converted, converted ? "" : converted.error().text().c_str());
    const Info& got = *converted;

    MNE_COMPARE(got.nchan, info.nchan);
    MNE_COMPARE(got.ch_names, info.ch_names);
    for (int k = 0; k < info.nchan; ++k) {
        MNE_COMPARE(got.chs[k].kind, info.chs[k].kind);
        MNE_COMPARE(got.chs[k].cal, 1.0F); // the server sends calibrated values
        MNE_COMPARE(got.chs[k].unit, info.chs[k].unit);
        MNE_VERIFY(got.chs[k].chpos.r0 == info.chs[k].chpos.r0);
    }
    MNE_COMPARE(got.sfreq, info.sfreq);
    MNE_COMPARE(got.highpass, info.highpass);
    MNE_COMPARE(got.lowpass, info.lowpass);
    MNE_COMPARE(got.linefreq, info.linefreq);
    MNE_COMPARE(got.meas_date[0], info.meas_date[0]);
    MNE_COMPARE(got.meas_date[1], info.meas_date[1]);
    MNE_COMPARE(got.experimenter, info.experimenter);
    MNE_COMPARE(got.description, info.description);
    MNE_COMPARE(got.proj_name, info.proj_name);
    MNE_COMPARE(got.proj_id, info.proj_id);
    MNE_COMPARE(got.gantry_angle, info.gantry_angle);
    MNE_COMPARE(got.utc_offset, info.utc_offset);
    MNE_COMPARE(got.acq_pars, info.acq_pars);
    MNE_COMPARE(got.acq_stim, info.acq_stim);
    MNE_COMPARE(got.bads, info.bads);
    MNE_VERIFY(got.dev_head_t.trans == info.dev_head_t.trans);
    MNE_COMPARE(got.dig.size(), info.dig.size());
    for (int k = 0; k < std::ssize(info.dig); ++k) {
        MNE_COMPARE(got.dig[k].ident, info.dig[k].ident);
        MNE_COMPARE(got.dig[k].r[0], info.dig[k].r[0]);
    }
    MNE_COMPARE(got.projs.size(), info.projs.size());
    for (int p = 0; p < std::ssize(info.projs); ++p) {
        MNE_COMPARE(got.projs[p].desc, info.projs[p].desc);
        MNE_COMPARE(got.projs[p].kind, info.projs[p].kind);
        MNE_COMPARE(got.projs[p].active, info.projs[p].active);
        MNE_COMPARE(got.projs[p].data.col_names, info.projs[p].data.col_names);
        MNE_VERIFY(got.projs[p].data.data.isApprox(info.projs[p].data.data, 1e-6));
    }
    MNE_COMPARE(got.comps.size(), info.comps.size());
    for (int c = 0; c < std::ssize(info.comps); ++c) {
        MNE_COMPARE(got.comps[c].kind, info.comps[c].kind);
        MNE_COMPARE(got.comps[c].save_calibrated, info.comps[c].save_calibrated);
        MNE_COMPARE(got.comps[c].data.row_names, info.comps[c].data.row_names);
        MNE_COMPARE(got.comps[c].data.col_names, info.comps[c].data.col_names);
        MNE_VERIFY(got.comps[c].data.data.isApprox(info.comps[c].data.data, 1e-6));
    }
}

//=============================================================================================================

void TestRtServerFiffReplay::streamsTheFile()
{
    // The FIFF simulator of a server started without a file replays the one a client names
    const std::string file = testFile();
    if (!std::filesystem::exists(mne::path_from_utf8(file))) {
        MNE_SKIP("MNE-CPP test data not found");
    }
    RtServer server;
    const std::uint16_t port = server.start({"--port", "0"});
    MNE_VERIFY2(port > 0, server.output().data());
    MNE_VERIFY2(server.output().contains("Fiff File Simulator"), server.output().data());

    auto connected = connectTo(port);
    MNE_VERIFY(connected);
    mne::TCPSocket& command = *connected;

    // A file the simulator cannot read is refused, and the simulator still accepts the next one.
    mne::TemporaryDirectory dir;
    const std::string notFiff = mne::utf8_from_path(dir.file_path("not_fiff.fif"));
    MNE_VERIFY(mne::test::write_file(notFiff, "not a FIFF file"));
    MNE_VERIFY(mne::register_rtserver_scheme().ok());
    auto refused = mne::AcquisitionDevice::open(std::format("rtserver://127.0.0.1:{}?simfile={}", port, notFiff));
    MNE_VERIFY(!refused);
    MNE_COMPARE(refused.error().code(), mne::StreamErrorCode::InvalidParameter);
    MNE_COMPARE(send(command, std::string("accel 100")), std::string("\tSet acceleration factor to 100.000\r\n\n"));

    const int bufsize = 100;
    auto device = mne::AcquisitionDevice::open(std::format("rtserver://127.0.0.1:{}?simfile={}&buffer={}", port, file, bufsize));
    MNE_VERIFY2(device, device ? "" : device.error().text().c_str());
    MNE_COMPARE(send(command, std::string("getbufsize")), std::format("\t{}\r\n\n", bufsize));

    // The measurement info the client gets is the file's, at the accelerated rate and calibrated
    Raw raw = read_raw_fif(file).value();
    const auto converted = mne::to_info(*device->stream().info());
    MNE_VERIFY2(converted, converted ? "" : converted.error().text().c_str());
    const Info& got = *converted;
    MNE_COMPARE(got.nchan, raw.info.nchan);
    MNE_COMPARE(got.ch_names, raw.info.ch_names);
    for (int k = 0; k < raw.info.nchan; ++k) {
        MNE_COMPARE(got.chs[k].kind, raw.info.chs[k].kind);
        MNE_COMPARE(got.chs[k].unit, raw.info.chs[k].unit);
        MNE_COMPARE(got.chs[k].chpos.coil_type, raw.info.chs[k].chpos.coil_type);
        MNE_VERIFY(got.chs[k].chpos.r0 == raw.info.chs[k].chpos.r0);
        MNE_COMPARE(got.chs[k].cal, 1.0F);
    }
    MNE_COMPARE(got.sfreq, raw.info.sfreq * 100.0F); // the acceleration factor scales the advertised rate
    MNE_COMPARE(got.highpass, raw.info.highpass);
    MNE_COMPARE(got.lowpass, raw.info.lowpass);
    MNE_COMPARE(got.meas_date[0], raw.info.meas_date[0]);
    MNE_COMPARE(got.meas_date[1], raw.info.meas_date[1]);
    MNE_COMPARE(got.bads, raw.info.bads);
    MNE_VERIFY(got.dev_head_t.trans == raw.info.dev_head_t.trans);
    MNE_COMPARE(got.dig.size(), raw.info.dig.size());
    MNE_COMPARE(got.projs.size(), raw.info.projs.size());
    for (int p = 0; p < std::ssize(raw.info.projs); ++p) {
        MNE_COMPARE(got.projs[p].desc, raw.info.projs[p].desc);
        MNE_COMPARE(got.projs[p].active, raw.info.projs[p].active);
    }

    // The reader gates the stream, so the client stops reading the socket once the reader stops reading
    mne::StreamReaderOptions gating;
    gating.gating = true;
    auto reader = device->stream().reader(mne::StreamReader::ReadMode::Lossless, gating);
    MNE_VERIFY(reader);
    MNE_VERIFY(device->start().ok());
    // Buffers go out calibrated, as read_raw_segment returns them, and follow each other without gaps. A client
    // joins a running stream, so the first buffer it receives may lie anywhere in the file.
    const int buffers = (raw.last_samp - raw.first_samp + 1) / bufsize;
    int offset = -1;
    Eigen::MatrixXd received(raw.info.nchan, bufsize);
    // At 100 times real time a buffer is due every 1.7 ms, faster than the server polls its socket.
    for (int b = 0; b < 30; ++b) {
        const auto read = reader->read(mne::StridedMatrixRef<double>::columnMajor(received.data(), std::size_t(received.rows()), std::size_t(bufsize)),
                                       std::chrono::seconds(10));
        MNE_VERIFY2(read, read ? "" : read.error().text().c_str());
        for (int k = 0; offset < 0 && k < buffers; ++k) {
            if (received == segment(raw, k, bufsize).cast<double>()) {
                offset = k;
            }
        }
        MNE_VERIFY2(offset >= 0, "the received buffer is no segment of the file");
        MNE_VERIFY(received == segment(raw, (offset + b) % buffers, bufsize).cast<double>());
    }
    // A client that stops reading must not keep the server from answering commands.
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    const auto reply = std::chrono::steady_clock::now();
    MNE_COMPARE(send(command, std::string("stop-all")), std::string("\tstop all FiffStreamClients from receiving raw buffers\r\n\n"));
    const auto replied = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - reply).count();
    MNE_VERIFY2(replied < 2000, std::format("stop-all took {} ms", replied));
    device->close();
    MNE_COMPARE(server.close(command), 0);
}

//=============================================================================================================

void TestRtServerFiffReplay::answersTheCommandPort()
{
    // Every command is answered in the dialect of the request, also one with invalid parameters
    const std::string file = testFile();
    if (!std::filesystem::exists(mne::path_from_utf8(file))) {
        MNE_SKIP("MNE-CPP test data not found");
    }
    RtServer server;
    const std::uint16_t port = server.start({"--port", "0", "--file", file});
    MNE_VERIFY2(port > 0, server.output().data());
    MNE_VERIFY2(server.output().contains("Streaming file " + file), server.output().data());
    auto connected = connectTo(port);
    MNE_VERIFY(connected);
    mne::TCPSocket& command = *connected;

    // The JSON help lists the vocabulary; the text help lists the same commands, parameters and descriptions in
    // aligned columns, the descriptions wrapped onto continuation lines.
    const mne::JSONDocument jsonHelp = mne::JSONDocument::from_json(send(command, std::string("{\"commands\":{\"help\":{}}}")));
    const mne::JSONObject commands = jsonHelp.object().value(std::string("commands")).to_object();
    MNE_COMPARE(commands.size(), std::size_t(kVocabulary.size()));
    for (const auto& [name, parameters] : kVocabulary) {
        const mne::JSONObject entry = commands.value(std::string(name)).to_object();
        MNE_VERIFY2(!entry.empty(), name);
        std::string described;
        const mne::JSONObject parameterObjects = entry.value(std::string("parameters")).to_object();
        for (const auto& parameter : parameterObjects) {
            described += "[" + parameter.value().to_object().value(std::string("description")).to_std_string() + "]";
        }
        MNE_COMPARE(described, std::string(parameters));
    }
    MNE_COMPARE(commands.value(std::string("selcon")).to_object().value(std::string("parameters")).to_object().value(std::string("ConID")).to_object().value(std::string("type")).to_std_string(),
                std::string("int"));
    MNE_COMPARE(commands.value(std::string("bufsize")).to_object().value(std::string("parameters")).to_object().value(std::string("samples")).to_object().value(std::string("type")).to_std_string(),
                std::string("uint"));

    // As QString::split("\n\r")
    mne::StringList lines;
    const std::string help = send(command, std::string("help"));
    for (std::size_t start = 0;;) {
        const std::size_t end = help.find("\n\r", start);
        lines.push_back(help.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) {
            break;
        }
        start = end + 2;
    }
    const std::string last = lines.back();
    lines.pop_back();
    MNE_COMPARE(last, std::string());
    std::ptrdiff_t found = -1; // where the descriptions start: the indentation of the continuation lines
    for (const std::string& line : lines) {
        if (line.starts_with(std::string("\t "))) {
            const std::size_t at = line.find_first_not_of(" \t");
            found = at == std::string::npos ? -1 : static_cast<std::ptrdiff_t>(at);
            break;
        }
    }
    MNE_VERIFY(found > 0);
    const auto column = static_cast<std::size_t>(found);
    std::map<std::string, std::string> helped; // name and parameters -> description
    std::string current;
    for (const std::string& line : lines) {
        MNE_VERIFY2(line.starts_with('\t') && line.size() > column, line);
        if (line.at(1) != ' ') {
            current = simplified(line.substr(0, column));
        } else {
            MNE_COMPARE(std::string(mne::trimmed(line.substr(0, column))), std::string());
        }
        helped[current] += line.substr(column);
    }
    MNE_COMPARE(helped.size(), kVocabulary.size());
    for (const auto& [name, parameters] : kVocabulary) {
        const std::string key = std::string(mne::trimmed((std::string(name) + " " + std::string(parameters))));
        MNE_VERIFY2(helped.contains(key), key);
        MNE_COMPARE(helped[key], commands.value(std::string(name)).to_object().value(std::string("description")).to_std_string());
    }

    // Connectors
    const std::string connectors = std::string("  *  (1) Fiff File Simulator\r\n\r\n");
    MNE_COMPARE(send(command, std::string("conlist")), connectors);
    const mne::JSONObject jsonConnectors = mne::JSONDocument::from_json(send(command, std::string("{\"commands\":{\"conlist\":{}}}"))).object();
    const mne::JSONObject simulator = jsonConnectors.value(std::string("connectors")).to_object().value(std::string("Fiff File Simulator")).to_object();
    MNE_COMPARE(simulator.value(std::string("id")).to_int(), 1);
    MNE_COMPARE(simulator.value(std::string("active")).to_bool(), true);
    MNE_COMPARE(send(command, std::string("selcon 1")), connectors); // already active
    MNE_COMPARE(send(command, std::string("selcon 7")), connectors); // no such connector: the active one stays
    MNE_COMPARE(mne::JSONDocument::from_json(send(command, std::string("{\"commands\":{\"selcon\":{\"ConID\":\"1\"}}}"))).object(), jsonConnectors);

    // Invalid parameters are refused with the expected ones; before, the client waited in vain for a reply
    MNE_COMPARE(send(command, std::string("selcon abc")), std::string("\tselcon needs [Connector ID]\r\n\n"));
    MNE_COMPARE(send(command, std::string("bufsize -3")), std::string("\tbufsize needs [samples]\r\n\n"));
    MNE_COMPARE(send(command, std::string("start")), std::string("\tstart needs [ID/Alias]\r\n\n"));
    MNE_COMPARE(send(command, std::string("no_such_command")), std::string("command unknown\r\n"));

    // FIFF stream clients: none is connected
    const std::string noClient = std::string("\twarning: requested FiffStreamClient not available\r\n\n");
    MNE_COMPARE(send(command, std::string("clist")), std::string("\tID\tAlias\r\n\n"));
    MNE_COMPARE(send(command, std::string("measinfo 5")), noClient);
    MNE_COMPARE(send(command, std::string("measinfo nobody")), noClient); // before, an alias was taken for client 0
    MNE_COMPARE(send(command, std::string("stop 3")), noClient);
    MNE_COMPARE(send(command, std::string("start 3")), noClient); // starts the replay nevertheless

    // The simulator's settings, changed while it replays
    MNE_COMPARE(send(command, std::string("getbufsize")), std::string("\t200\r\n\n"));
    MNE_COMPARE(send(command, std::string("bufsize 0")), std::string("Buffer size not set\r\n"));
    MNE_COMPARE(send(command, std::string("bufsize 64")), std::string("\tSet Fiff File Simulator buffer sample size to 64 samples\r\n\n"));
    MNE_COMPARE(send(command, std::string("getbufsize")), std::string("\t64\r\n\n"));
    MNE_COMPARE(mne::JSONDocument::from_json(send(command, std::string("{\"commands\":{\"getbufsize\":{}}}"))).object().value(std::string("bufsize")).to_int(), 64);
    MNE_COMPARE(send(command, std::string("getaccel")), std::string("\t1.000\r\n\n"));
    MNE_COMPARE(send(command, std::string("accel 0")), std::string("Acceleration facor not set\r\n"));
    MNE_COMPARE(send(command, std::string("accel 2.5")), std::string("\tSet acceleration factor to 2.500\r\n\n"));
    MNE_COMPARE(mne::JSONDocument::from_json(send(command, std::string("{\"commands\":{\"getaccel\":{}}}"))).object().value(std::string("accel")).to_double(), 2.5);
    MNE_COMPARE(send(command, std::string("stop-all")), std::string("\tstop all FiffStreamClients from receiving raw buffers\r\n\n"));

    // Simulation files; the name travels as UTF-16, so characters beyond the BMP arrive intact
    mne::TemporaryDirectory dir;
    const std::string notFiff = mne::utf8_from_path(dir.file_path("not_fiff.fif"));
    MNE_VERIFY(mne::test::write_file(notFiff, "not a FIFF file"));
    const std::string notSet = std::string("Simulation file not set.\r\n");
    MNE_COMPARE(send(command, "simfile " + mne::utf8_from_path(dir.file_path("missing_\u00e4\u20ac\U0001F600.fif"))), notSet);
    MNE_COMPARE(send(command, "simfile " + notFiff), notSet);
    MNE_COMPARE(send(command, "simfile " + file), std::string("New simulation file set succefully.\r\n"));

    // Frames without a command are skipped: an empty string, a null string and one that is too large
    std::string nullString(6, '\0');
    toBigEndian<std::uint16_t>(4, nullString.data());
    toBigEndian<std::uint32_t>(0xFFFFFFFFU, nullString.data() + 2);
    MNE_VERIFY(writeAll(command, frame(std::string("")) + nullString));
    MNE_COMPARE(send(command, std::string("getbufsize")), std::string("\t64\r\n\n"));
    std::string tooLarge(2, '\0');
    toBigEndian<std::uint16_t>(65000, tooLarge.data());
    MNE_VERIFY(writeAll(command, tooLarge));
    // The server drops what it has received with the oversized frame, so a command may be lost; one gets through.
    std::string answer;
    for (int attempt = 0; attempt < 20 && answer.empty(); ++attempt) {
        if (writeAll(command, frame(std::string("getbufsize")))) {
            answer = readFrame(command, std::chrono::milliseconds(500)).value_or(std::string());
        }
    }
    MNE_COMPARE(answer, std::string("\t64\r\n\n"));

    // A second command client gets its own replies
    auto second = connectTo(port);
    MNE_VERIFY(second);
    MNE_VERIFY(writeAll(command, frame(std::string("getaccel"))));
    MNE_VERIFY(writeAll(*second, frame(std::string("getbufsize"))));
    MNE_COMPARE(readFrame(*second, std::chrono::milliseconds(10000)).value_or(std::string()), std::string("\t64\r\n\n"));
    MNE_COMPARE(readFrame(command, std::chrono::milliseconds(10000)).value_or(std::string()), std::string("\t2.500\r\n\n"));
    second->close();

    MNE_COMPARE(server.close(command), 0);
    MNE_COMPARE(simulatorConfig(), m_config); // --file is for this run; before, it rewrote the configuration
}

//=============================================================================================================

void TestRtServerFiffReplay::servesTheDataPort()
{
    // A client of the data port gets its id, its alias, the measurement info of the file, bit for bit, and the
    // calibrated samples of the file in FIFF_DATA_BUFFER tags inside a raw data block
    const std::string file = testFile();
    if (!std::filesystem::exists(mne::path_from_utf8(file))) {
        MNE_SKIP("MNE-CPP test data not found");
    }
    RtServer server;
    const std::uint16_t port = server.start({"--file", file, "--port", "0"});
    MNE_VERIFY2(port > 0, server.output().data());
    auto commandSocket = connectTo(port);
    auto dataSocket = connectTo(port + 1);
    MNE_VERIFY(commandSocket && dataSocket);
    mne::TCPSocket& command = *commandSocket;
    mne::TCPSocket& data = *dataSocket;
    constexpr std::chrono::milliseconds kWait(10000);

    // Data port commands; what it does not know it skips: an unknown command, one without an id, another tag
    MNE_VERIFY(writeAll(data, rtCommand(99) + wireTag(FIFF_MNE_RT_COMMAND, std::string("ab")) + wireTag(FIFF_NCHAN, std::string("abcd")) + rtCommand(1)));
    const std::optional<WireTag> id = readTag(data, kWait);
    MNE_VERIFY(id);
    MNE_COMPARE(id->kind, FIFF_MNE_RT_CLIENT_ID);
    MNE_COMPARE(id->intAt(0), 0); // the first client
    const std::string alias = std::string("B\u00e4r\u20ac\U0001F600");
    MNE_VERIFY(writeAll(data, rtCommand(2, alias)));
    const std::string name = std::string(alias);
    std::string list;
    for (int attempt = 0; attempt < 50 && !list.contains(name); ++attempt) { // the data port sets the alias by itself
        list = send(command, std::string("clist"));
    }
    MNE_COMPARE(list, "\tID\tAlias\r\n\t0\t" + name + "\r\n\n");

    const std::string selected = "\tconvert alias '" + name + "' => 0\r\n\tselect FiffStreamClient 0\r\n";
    MNE_COMPARE(send(command, "measinfo " + name), selected + "\tsend measurement info to FiffStreamClient (ID: 0)\r\n\n");
    Raw raw = read_raw_fif(file).value();
    const std::string expectedInfo = tagBytes([&raw](FIFFStream& out) { write_meas_info(out, raw.info); });
    // Tag by tag the bytes of write_meas_info(), but for the time of the new block id, taken when written
    std::string info;
    while (info.size() < expectedInfo.size()) {
        const std::optional<WireTag> tag = readTag(data, kWait);
        MNE_VERIFY(tag);
        info += tag->bytes;
    }
    MNE_COMPARE(info.size(), expectedInfo.size());
    for (std::size_t at = 0; at < info.size();) {
        const std::int32_t kind = fromBigEndian<std::int32_t>(expectedInfo.data() + at);
        const std::size_t size = 16 + fromBigEndian<std::int32_t>(expectedInfo.data() + at + 8);
        const std::size_t compared = kind == FIFF_BLOCK_ID ? 16 + 12 : size; // version and machine id, not the time
        MNE_VERIFY2(info.substr(at, compared) == expectedInfo.substr(at, compared), std::format("tag {} at byte {}", kind, at));
        at += size;
    }

    const int bufsize = 50;
    MNE_COMPARE(send(command, std::format("bufsize {}", bufsize)), std::format("\tSet Fiff File Simulator buffer sample size to {} samples\r\n\n", bufsize));
    MNE_COMPARE(send(command, std::string("accel 4")), std::string("\tSet acceleration factor to 4.000\r\n\n"));
    MNE_COMPARE(send(command, "start " + name), selected + "\tFiffStreamClient (ID: 0) is now set to accept raw buffers\r\n\n");
    std::optional<WireTag> tag = readTag(data, kWait);
    MNE_VERIFY(tag);
    MNE_COMPARE(tag->kind, FIFF_BLOCK_START);
    MNE_COMPARE(tag->intAt(0), FIFFB_RAW_DATA);
    const int buffers = (raw.last_samp - raw.first_samp + 1) / bufsize;
    int offset = -1;
    for (int b = 0; b < 12; ++b) {
        tag = readTag(data, kWait);
        MNE_VERIFY(tag);
        MNE_COMPARE(tag->kind, FIFF_DATA_BUFFER);
        MNE_COMPARE(tag->type, FIFFT_FLOAT);
        MNE_COMPARE(tag->data.size(), std::size_t(4) * raw.info.nchan * bufsize);
        const Eigen::MatrixXf received = bufferOf(*tag, raw.info.nchan);
        for (int k = 0; offset < 0 && k < buffers; ++k) {
            if (received == segment(raw, k, bufsize)) {
                offset = k;
            }
        }
        MNE_VERIFY2(offset >= 0, "the received buffer is no segment of the file");
        MNE_VERIFY(received == segment(raw, (offset + b) % buffers, bufsize));
    }

    // After stop, the raw data block ends and no buffer follows, although the replay goes on
    MNE_COMPARE(send(command, std::string("stop 0")), std::string("\tselect FiffStreamClient 0\r\n\tstop FiffStreamClient (ID: 0) from receiving raw Buffers.\r\n\n"));
    do {
        tag = readTag(data, kWait);
        MNE_VERIFY(tag);
    } while (tag->kind == FIFF_DATA_BUFFER);
    MNE_COMPARE(tag->kind, FIFF_BLOCK_END);
    MNE_COMPARE(tag->intAt(0), FIFFB_RAW_DATA);
    MNE_VERIFY(!readTag(data, std::chrono::milliseconds(500)));

    MNE_COMPARE(send(command, std::string("stop-all")), std::string("\tstop all FiffStreamClients from receiving raw buffers\r\n\n"));
    data.close();
    MNE_COMPARE(server.close(command), 0);
    MNE_COMPARE(simulatorConfig(), m_config);
}

//=============================================================================================================

void TestRtServerFiffReplay::refusesBadArguments()
{
    {
        RtServer server;
        MNE_COMPARE(server.run({"--port", "70000"}), 1);
        MNE_VERIFY2(server.output().contains("--port needs a port 0..65534"), server.output().data());
    }
    {
        // A taken command port; before, the server waited forever without a port
        auto taken = mne::TCPServer::listen("0.0.0.0", 0);
        MNE_VERIFY(taken);
        RtServer server;
        MNE_COMPARE(server.run({"--port", std::to_string(taken->port())}), 1);
        MNE_VERIFY2(server.output().contains("Unable to start the command server"), server.output().data());
    }
    {
        // A taken data port: the next one of a free command port
        std::optional<mne::TCPServer> taken;
        for (int attempt = 0; attempt < 20 && !taken; ++attempt) {
            auto data = mne::TCPServer::listen("0.0.0.0", 0);
            MNE_VERIFY(data);
            if (data->port() > 1 && mne::TCPServer::listen("0.0.0.0", static_cast<std::uint16_t>(data->port() - 1))) {
                taken = std::move(*data);
            }
        }
        MNE_VERIFY(taken);
        RtServer server;
        MNE_COMPARE(server.run({"--port", std::to_string(taken->port() - 1)}), 1);
        MNE_VERIFY2(server.output().contains("Unable to start the fiff stream server"), server.output().data());
    }
    {
        // A file that does not exist: the server falls back to its configured file
        RtServer server;
        mne::TemporaryDirectory missing;
        const std::uint16_t port = server.start({"-f", mne::utf8_from_path(missing.file_path("no_such_raw.fif")), "-p", "0"});
        MNE_VERIFY2(port > 0, server.output().data());
        MNE_VERIFY2(server.output().contains("Provided file does not exist. Falling back to default one."), server.output().data());
        auto command = connectTo(port);
        MNE_VERIFY(command);
        MNE_COMPARE(send(*command, std::string("conlist")), std::string("  *  (1) Fiff File Simulator\r\n\r\n"));
        MNE_COMPARE(server.close(*command), 0);
    }
    MNE_COMPARE(simulatorConfig(), m_config);
}

//=============================================================================================================

void TestRtServerFiffReplay::cleanupTestCase()
{
    MNE_COMPARE(simulatorConfig(), m_config);
}
MNE_TEST_MAIN(TestRtServerFiffReplay, MNE_TEST_DATA(readsTheMeasurementInfo), MNE_TEST(streamsTheFile), MNE_TEST(answersTheCommandPort), MNE_TEST(servesTheDataPort), MNE_TEST(refusesBadArguments))
