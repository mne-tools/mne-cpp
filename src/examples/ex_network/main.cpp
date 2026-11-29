//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Network library: receive datagrams and talk to a TCP server with timeouts.
 *
 * Runs on this machine only: it sends itself a datagram and connects to a port nothing listens on. Every step
 * checks its result and the example exits non-zero on a mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/devices/serial_port.h>
#include <mne/network/tcp_server.h>
#include <mne/network/tcp_socket.h>
#include <mne/network/udp_socket.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX // keep std::min/std::max usable
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <numbers>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

/** Sends @p text as one datagram to @p port on this machine, as a device on the network would. */
void send_datagram(std::uint16_t port, std::string_view text)
{
    const auto s = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    ::inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
#ifdef _WIN32
    ::sendto(s, text.data(), static_cast<int>(text.size()), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    ::closesocket(s);
#else
    ::sendto(s, text.data(), text.size(), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    ::close(s);
#endif
}

//=============================================================================================================
/** Draws @p panel into @p figure with its top-left corner at (@p x, @p y); the figure grows to hold it. */
void place(viz::DisplayList& figure, const viz::DisplayList& panel, double x, double y)
{
    figure.width = std::max(figure.width, x + panel.width);
    figure.height = std::max(figure.height, y + panel.height);
    figure.background = figure.background ? figure.background : panel.background;
    const viz::Transform shift = viz::Transform::translation(x, y);
    figure.commands.reserve(figure.commands.size() + panel.commands.size());
    for (viz::Command command : panel.commands) {
        command.transform = command.transform * shift;
        for (viz::Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        figure.commands.push_back(std::move(command));
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    bool ok = true;

    std::println("UDP: a device sends datagrams to a port");
    //! [udp_usage]
    auto udp = UdpSocket::bind("127.0.0.1", 0); // 0: the system chooses the port
    if (!udp) {
        std::println("cannot receive: {}", udp.error().message());
        return EXIT_FAILURE;
    }
    send_datagram(udp->port(), "sample block");
    std::array<std::byte, 1500> datagram{};
    const auto size = udp->receive(datagram, 1s);
    //! [udp_usage]
    ok &= expect(size && *size == 12, "one datagram of 12 bytes arrives");
    ok &= expect(udp->receive(datagram, 50ms).error() == std::errc::timed_out, "no second one: timed_out");

    std::println("TCP: serve a client and answer what it sends");
    //! [tcp_server_usage]
    auto listening = TcpServer::listen("127.0.0.1", 0); // 0: the system chooses the port
    auto client = TcpSocket::connect("127.0.0.1", listening ? listening->port() : 0, 500ms);
    auto connection = listening ? listening->accept(500ms) : std::unexpected(listening.error());
    std::size_t request = 0;
    if (client && connection && !client->write(std::as_bytes(std::span(std::string_view("hello"))))) {
        std::array<std::byte, 64> buffer{};
        const auto got = connection->read_some(buffer, 500ms); // what has arrived, at most 64 bytes
        request = got ? *got : 0;
    }
    //! [tcp_server_usage]
    ok &= expect(request > 0 && request <= 5, "the server read the request of its client");

    std::println("UDP: answer whoever sent a datagram");
    //! [udp_reply_usage]
    auto service = UdpSocket::bind("127.0.0.1", 0);
    auto asking = UdpSocket::bind("127.0.0.1", 0);
    std::string answer;
    if (service && asking && !asking->send_to(std::as_bytes(std::span(std::string_view("?"))), "127.0.0.1", service->port())) {
        std::array<std::byte, 64> query{};
        const auto from = service->receive_from(query, 500ms); // size, address and port of the sender
        if (from && !service->send_to(std::as_bytes(std::span(std::string_view("here"))), from->address, from->port)) {
            std::array<std::byte, 64> reply{};
            const auto replySize = asking->receive(reply, 500ms);
            answer.assign(reinterpret_cast<const char*>(reply.data()), replySize ? *replySize : 0);
        }
    }
    //! [udp_reply_usage]
    ok &= expect(answer == "here", "the service answered the sender of the query");

    std::println("TCP: nothing serves port 1 of this machine");
    //! [tcp_usage]
    auto server = TcpSocket::connect("127.0.0.1", 1, 500ms);
    if (!server) {
        std::println("no server: {}", server.error().message());
    }
    //! [tcp_usage]
    ok &= expect(!server, "connecting fails with the system's reason");
    ok &= expect(TcpSocket::connect("no-such-host.invalid", 4217, 500ms).error() == std::errc::host_unreachable,
                 "an unknown host is host_unreachable");

    std::println("Serial ports of this machine, USB-serial adapters first:");
    //! [serial_usage]
    for (const std::string& name : list_serial_ports()) {
        std::println("  {}", name);
    }
    ok &= expect(SerialPort::open("/no/such/port", 9600).error() == std::errc::no_such_file_or_directory,
                 "a missing port is no_such_file_or_directory");
    //! [serial_usage]

    std::println("UDP: a device streams 200 numbered samples over loopback");
    //! [udp_stream_figure]
    // One sample per datagram: a 4-byte sequence number and an 8-byte value, decoded as each datagram arrives
    constexpr int kMessages = 200;
    auto receiver = UdpSocket::bind("127.0.0.1", 0);
    auto device = UdpSocket::bind("127.0.0.1", 0);
    std::vector<double> sequence(kMessages);
    std::vector<double> sent(kMessages);
    std::vector<double> received(kMessages, 0.0);
    std::vector<double> delay(kMessages, 0.0);
    int arrived = 0;
    for (int i = 0; receiver && device && i < kMessages; ++i) {
        const auto k = static_cast<std::size_t>(i);
        sequence[k] = i;
        sent[k] = std::sin(2.0 * std::numbers::pi * 2.0 * i / kMessages) + 0.3 * std::sin(2.0 * std::numbers::pi * 11.0 * i / kMessages);
        std::array<std::byte, 12> message{};
        const auto number = static_cast<std::uint32_t>(i);
        std::memcpy(message.data(), &number, sizeof(number));
        std::memcpy(message.data() + 4, &sent[k], sizeof(double));
        const auto start = std::chrono::steady_clock::now();
        if (device->send_to(message, "127.0.0.1", receiver->port())) {
            continue;
        }
        std::array<std::byte, 64> buffer{};
        const auto got = receiver->receive(buffer, 500ms);
        const auto stop = std::chrono::steady_clock::now();
        std::uint32_t gotNumber = 0;
        if (got && *got == message.size()) {
            std::memcpy(&gotNumber, buffer.data(), sizeof(gotNumber));
        }
        if (got && *got == message.size() && gotNumber < static_cast<std::uint32_t>(kMessages)) {
            std::memcpy(&received[gotNumber], buffer.data() + 4, sizeof(double));
            delay[gotNumber] = std::chrono::duration<double, std::micro>(stop - start).count();
            if (gotNumber == number && received[gotNumber] == sent[k]) {
                ++arrived;
            }
        }
    }
    ok &= expect(arrived == kMessages, std::format("{} of {} datagrams arrived in order with the value sent", arrived, kMessages));
    if (arrived > 0) {
        const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
        const viz::Font font{"", 0.0, 13.0};
        viz::LineChart values;
        values.set_title("Values sent and received over UDP loopback");
        values.set_x_label("sequence number");
        values.set_y_label("value");
        values.add_series(sequence, sent, "sent", viz::Color{70, 130, 180});
        values.add_series(sequence, received, "received", viz::Color{200, 60, 40}, viz::LineStyle::Dash);
        viz::LineChart delays;
        delays.set_title("Time from send_to() until receive() returned the datagram");
        delays.set_x_label("sequence number");
        delays.set_y_label("delay (\xC2\xB5s)");
        delays.add_series(sequence, delay, "delay", viz::Color{85, 168, 104});
        viz::DisplayList figure = values.render(900, 420, metrics, font);
        place(figure, delays.render(900, 300, metrics, font), 0.0, 420.0);
        std::vector<double> sorted = delay;
        std::sort(sorted.begin(), sorted.end());
        viz::FigureWriter::save(figure, "udp_loopback",
                                std::format("{} samples sent as numbered UDP datagrams over loopback (blue) and the values decoded by "
                                            "the receiver (red dashed), with the delay of each datagram below (median {:.0f} \xC2\xB5s).",
                                            arrived, sorted[sorted.size() / 2]));
    }
    //! [udp_stream_figure]

    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
