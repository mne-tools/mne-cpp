//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_network.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests of the transports of mne_network against loopback peers and a pseudo-terminal.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/acq/devices/serial_port.h>
#include <mne/base/temporary_directory.h>
#include <mne/network/tcp_server.h>
#include <mne/network/tcp_socket.h>
#include <mne/network/udp_socket.h>
#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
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
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>
#include <format>
#include <utility>
#include <cstdint>
#include <cstddef>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

#ifndef _WIN32
/** A listening loopback socket that accepts one peer. */
class Listener
{
public:
    Listener()
    {
        m_fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in tcp{};
        tcp.sin_family = AF_INET;
        tcp.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(tcp);
        if (::bind(m_fd, reinterpret_cast<sockaddr*>(&tcp), sizeof(tcp)) == 0 && ::listen(m_fd, 1) == 0 &&
            ::getsockname(m_fd, reinterpret_cast<sockaddr*>(&tcp), &length) == 0) {
            m_port = ntohs(tcp.sin_port);
        }
    }

    ~Listener()
    {
        ::close(m_fd);
    }

    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;

    [[nodiscard]] std::uint16_t port() const
    {
        return m_port;
    }

    /** @return The accepted peer's descriptor. */
    [[nodiscard]] int accept() const
    {
        return ::accept(m_fd, nullptr, nullptr);
    }

private:
    int m_fd = -1;
    std::uint16_t m_port = 0;
};

std::span<const std::byte> bytes(std::string_view text)
{
    return std::as_bytes(std::span(text));
}

std::string text(std::span<const std::byte> data)
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}
#endif

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestNetwork
 */
class TestNetwork
{
public:
    void tcpExchangesBytes();
    void tcpReadTimesOutWithoutConsuming();
    void tcpReportsAHalfAnswerAndAClosedPeer();
    void tcpConnectFails();
    void tcpServerAcceptsAndReadsWhatArrived();
    void tcpWriteTimesOutWhenThePeerDoesNotRead();
    void tcpWriteFailsWhenThePeerIsGone();
    void udpReceivesDatagrams();
    void udpSharesAMulticastGroup();
    void udpBindFails();
    void udpAnswersTheSender();
    void udpSharesAPortAndBroadcasts();
    void serialExchangesBytes();
    void serialOpenFails();
    void serialDrainsOnClose();
    void socketsMove();
};

//=============================================================================================================

void TestNetwork::tcpExchangesBytes()
{
#ifdef _WIN32
    MNE_SKIP("the peer uses POSIX sockets");
#else
    Listener listener;
    MNE_VERIFY(listener.port() > 0);
    auto socket = TCPSocket::connect("127.0.0.1", listener.port(), 1s);
    MNE_VERIFY(socket);
    const int peer = listener.accept();
    MNE_VERIFY(peer >= 0);

    MNE_VERIFY(!socket->write(bytes("ping")));
    std::array<char, 4> got{};
    MNE_COMPARE(::recv(peer, got.data(), got.size(), MSG_WAITALL), ssize_t(4));
    MNE_COMPARE(std::string(got.data(), 4), std::string("ping"));

    // Two sends arrive as one read of their total size
    ::send(peer, "po", 2, 0);
    std::thread later([peer] {
        std::this_thread::sleep_for(20ms);
        ::send(peer, "ng", 2, 0);
    });
    std::array<std::byte, 4> answer{};
    MNE_VERIFY(!socket->read(answer, 1s));
    later.join();
    MNE_COMPARE(text(answer), std::string("pong"));
    ::close(peer);
#endif
}

//=============================================================================================================

void TestNetwork::tcpReadTimesOutWithoutConsuming()
{
#ifdef _WIN32
    MNE_SKIP("the peer uses POSIX sockets");
#else
    Listener listener;
    auto socket = TCPSocket::connect("127.0.0.1", listener.port(), 1s);
    MNE_VERIFY(socket);
    const int peer = listener.accept();
    std::array<std::byte, 2> answer{};
    MNE_VERIFY(socket->read(answer, 20ms) == std::errc::timed_out);
    ::send(peer, "ok", 2, 0);
    MNE_VERIFY(!socket->read(answer, 1s));
    MNE_COMPARE(text(answer), std::string("ok"));
    ::close(peer);
#endif
}

//=============================================================================================================

void TestNetwork::tcpReportsAHalfAnswerAndAClosedPeer()
{
#ifdef _WIN32
    MNE_SKIP("the peer uses POSIX sockets");
#else
    Listener listener;
    auto socket = TCPSocket::connect("127.0.0.1", listener.port(), 1s);
    MNE_VERIFY(socket);
    const int peer = listener.accept();
    ::send(peer, "ab", 2, 0);
    std::array<std::byte, 4> answer{};
    MNE_VERIFY(socket->read(answer, 50ms) == std::errc::io_error);
    ::close(peer);
    MNE_VERIFY(socket->read(answer, 1s) == std::errc::connection_reset);

    // Abortive close delivers a reset instead of EOF. Exercise both read contracts on fresh connections.
    for (const bool partial : {false, true}) {
        auto client = TCPSocket::connect("127.0.0.1", listener.port(), 1s);
        MNE_VERIFY(client);
        const int sender = listener.accept();
        MNE_VERIFY(sender >= 0);
        const linger reset{1, 0};
        const int configured = ::setsockopt(sender, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset));
        ::close(sender);
        MNE_VERIFY(configured == 0);
        if (partial) {
            const auto received = client->read_some(answer, 1s);
            MNE_VERIFY(!received && received.error() == std::errc::connection_reset);
        } else {
            MNE_VERIFY(client->read(answer, 1s) == std::errc::connection_reset);
        }
    }
#endif
}

//=============================================================================================================

void TestNetwork::tcpConnectFails()
{
    auto refused = TCPSocket::connect("127.0.0.1", 1, 5s); // Windows retries a refused connection for about 2 s
    MNE_VERIFY(!refused);
    MNE_VERIFY(refused.error() == std::errc::connection_refused);
    auto unknown = TCPSocket::connect("no-such-host.invalid", 4217, 1s);
    MNE_VERIFY(!unknown);
    MNE_VERIFY(unknown.error() == std::errc::host_unreachable);
}

//=============================================================================================================

void TestNetwork::tcpServerAcceptsAndReadsWhatArrived()
{
    auto server = TCPServer::listen("127.0.0.1", 0);
    MNE_VERIFY2(server, server ? "" : server.error().message().c_str());
    MNE_VERIFY(server->port() > 0);
    MNE_VERIFY(server->accept(0ms).error() == std::errc::timed_out);
    MNE_VERIFY(TCPServer::listen("localhost", 0).error() == std::errc::invalid_argument);

    auto client = TCPSocket::connect("127.0.0.1", server->port(), 1s);
    MNE_VERIFY(client);
    auto peer = server->accept(1s);
    MNE_VERIFY2(peer, peer ? "" : peer.error().message().c_str());
    MNE_VERIFY(peer->is_open());

    // read_some takes what has arrived, not a fixed size
    const std::string_view hello = "hello";
    MNE_VERIFY(!client->write(std::as_bytes(std::span(hello))));
    std::array<std::byte, 64> buffer{};
    std::size_t total = 0;
    while (total < hello.size()) {
        const auto got = peer->read_some(std::span(buffer).subspan(total), 1s);
        MNE_VERIFY2(got, got ? "" : got.error().message().c_str());
        total += *got;
    }
    MNE_COMPARE(total, hello.size());
    MNE_COMPARE(std::string(reinterpret_cast<const char*>(buffer.data()), total), std::string(hello));
    MNE_VERIFY(peer->read_some(buffer, 0ms).error() == std::errc::timed_out);

    // Both directions; a closed peer is reported, a closed socket is no longer open
    MNE_VERIFY(!peer->write(std::as_bytes(std::span(hello))));
    std::array<std::byte, 5> answer{};
    MNE_VERIFY(!client->read(answer, 1s));
    client->close();
    MNE_VERIFY(!client->is_open());
    MNE_VERIFY(peer->read_some(buffer, 1s).error() == std::errc::connection_reset);
}

//=============================================================================================================

void TestNetwork::tcpWriteTimesOutWhenThePeerDoesNotRead()
{
    auto server = TCPServer::listen("127.0.0.1", 0);
    MNE_VERIFY(server);
    auto client = TCPSocket::connect("127.0.0.1", server->port(), 1s);
    MNE_VERIFY(client);
    auto peer = server->accept(1s);
    MNE_VERIFY(peer);

    // More than the socket buffers of both ends hold; the peer never reads
    const std::vector<std::byte> data(std::size_t{64} << 20);
    const auto start = std::chrono::steady_clock::now();
    MNE_VERIFY(client->write(data, 200ms) == std::errc::timed_out);
    const auto took = std::chrono::steady_clock::now() - start;
    MNE_VERIFY2(took >= 150ms && took < 5s, std::format("{}", std::chrono::duration_cast<std::chrono::milliseconds>(took).count()));

    // Without time left, a full buffer ends the write at once
    MNE_VERIFY(client->write(data, 0ms) == std::errc::timed_out);

    // A new write can complete once the peer drains the partial payload. Check the stream boundary,
    // not how many bytes a particular platform buffered before the timeout.
    const std::array marker{std::byte{0x5a}, std::byte{0xa5}};
    std::vector<std::byte> received;
    std::jthread drain([&] {
        std::array<std::byte, 16384> block{};
        while (const auto n = peer->read_some(block, 5s)) {
            received.insert(received.end(), block.data(), block.data() + *n);
        }
    });
    const auto resumed = client->write(marker, 10s);
    client->close();
    drain.join();
    MNE_VERIFY(!resumed);
    MNE_VERIFY(received.size() > marker.size());
    MNE_VERIFY(std::equal(marker.begin(), marker.end(), received.end() - marker.size()));
    MNE_VERIFY(std::all_of(received.begin(), received.end() - marker.size(), [](std::byte b) { return b == std::byte{}; }));

    // What fits is still sent at once
    std::array<std::byte, 4> small{};
    auto reader = TCPSocket::connect("127.0.0.1", server->port(), 1s);
    MNE_VERIFY(reader);
    auto other = server->accept(1s);
    MNE_VERIFY(other);
    MNE_VERIFY(!reader->write(small, 0ms));
    MNE_VERIFY(!other->read(small, 1s));
}

//=============================================================================================================

void TestNetwork::tcpWriteFailsWhenThePeerIsGone()
{
    auto server = TCPServer::listen("127.0.0.1", 0);
    MNE_VERIFY(server);
    auto client = TCPSocket::connect("127.0.0.1", server->port(), 1s);
    MNE_VERIFY(client);
    {
        auto peer = server->accept(1s);
        MNE_VERIFY(peer);
    } // the peer closes; what the client sends next is answered with a reset

    const std::vector<std::byte> data(std::size_t{1} << 20);
    std::error_code error;
    for (int i = 0; i < 64 && !error; ++i) {
        error = client->write(data);
    }
    MNE_VERIFY(error);
    MNE_VERIFY(error != std::errc::timed_out);
}

//=============================================================================================================

void TestNetwork::udpReceivesDatagrams()
{
#ifdef _WIN32
    MNE_SKIP("the sender uses POSIX sockets");
#else
    auto socket = UDPSocket::bind("127.0.0.1", 0);
    MNE_VERIFY(socket);
    MNE_VERIFY(socket->port() > 0);
    std::array<std::byte, 8> buffer{};
    MNE_VERIFY(socket->receive(buffer, 20ms).error() == std::errc::timed_out);

    const int sender = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(socket->port());
    ::inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
    for (const std::string_view datagram : {std::string_view("one"), std::string_view("a longer datagram")}) {
        ::sendto(sender, datagram.data(), datagram.size(), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    }
    ::close(sender);

    // Datagrams keep their bounds; a longer one is cut to the buffer
    auto size = socket->receive(buffer, 1s);
    MNE_VERIFY(size);
    MNE_COMPARE(*size, std::size_t(3));
    MNE_COMPARE(text(std::span(buffer).first(3)), std::string("one"));
    size = socket->receive(buffer, 1s);
    MNE_VERIFY(size);
    MNE_COMPARE(*size, buffer.size());
    MNE_COMPARE(text(buffer), std::string("a longer"));
#endif
}

//=============================================================================================================

void TestNetwork::udpSharesAMulticastGroup()
{
    // Two members of a group on one port both receive what a sender on this machine sends to the group
    const std::string group = "239.255.43.21";
    auto first = UDPSocket::bind(group, 0);
    MNE_VERIFY2(first, first ? "" : first.error().message().c_str());
    auto second = UDPSocket::bind(group, first->port());
    MNE_VERIFY2(second, second ? "" : second.error().message().c_str());
    auto sender = UDPSocket::bind("0.0.0.0", 0);
    MNE_VERIFY(sender);
    const std::array datagram = {std::byte{1}, std::byte{2}, std::byte{3}};
    const std::error_code sent = sender->send_to(datagram, group, first->port());
    if (sent == std::errc::network_unreachable || sent == std::errc::host_unreachable || sent == std::errc::address_not_available) {
        MNE_SKIP("this host has no route for multicast");
    }
    MNE_VERIFY2(!sent, sent.message().c_str());
    std::array<std::byte, 8> buffer{};
    for (UDPSocket* member : {&*first, &*second}) {
        const auto size = member->receive(buffer, 1s);
        MNE_VERIFY2(size, size ? "" : size.error().message().c_str());
        MNE_COMPARE(*size, datagram.size());
        MNE_VERIFY(std::equal(datagram.begin(), datagram.end(), buffer.begin()));
    }

    // Unicast too, and a destination that is no address
    auto plain = UDPSocket::bind("127.0.0.1", 0);
    MNE_VERIFY(plain);
    MNE_VERIFY(!sender->send_to(datagram, "127.0.0.1", plain->port()));
    MNE_VERIFY(plain->receive(buffer, 1s));
    MNE_VERIFY(sender->send_to(datagram, "localhost", plain->port()) == std::errc::invalid_argument);
}

//=============================================================================================================

void TestNetwork::udpBindFails()
{
    MNE_VERIFY(UDPSocket::bind("localhost", 0).error() == std::errc::invalid_argument); // an address, not a name
    auto taken = UDPSocket::bind("127.0.0.1", 0);
    MNE_VERIFY(taken);
    MNE_VERIFY(UDPSocket::bind("127.0.0.1", taken->port()).error() == std::errc::address_in_use);
}

//=============================================================================================================

void TestNetwork::udpAnswersTheSender()
{
    auto server = UDPSocket::bind("127.0.0.1", 0);
    auto client = UDPSocket::bind("127.0.0.1", 0);
    MNE_VERIFY(server && client);
    // An oversized IPv4 datagram must fail atomically. The next query is the first thing received.
    const std::vector<std::byte> oversized(65536);
    MNE_VERIFY(client->send_to(oversized, "127.0.0.1", server->port()));
    const std::array query = {std::byte{'?'}};
    MNE_VERIFY(!client->send_to(query, "127.0.0.1", server->port()));
    std::array<std::byte, 8> buffer{};
    const auto datagram = server->receive_from(buffer, 1s);
    MNE_VERIFY2(datagram, datagram ? "" : datagram.error().message().c_str());
    MNE_COMPARE(datagram->size, std::size_t(1));
    MNE_COMPARE(datagram->address, std::string("127.0.0.1"));
    MNE_COMPARE(datagram->port, client->port());

    const std::array reply = {std::byte{'!'}, std::byte{'!'}};
    MNE_VERIFY(!server->send_to(reply, datagram->address, datagram->port));
    const auto size = client->receive(buffer, 1s);
    MNE_VERIFY(size);
    MNE_COMPARE(*size, reply.size());
    MNE_VERIFY(server->receive_from(buffer, 0ms).error() == std::errc::timed_out);
}

//=============================================================================================================

void TestNetwork::udpSharesAPortAndBroadcasts()
{
    // Services on one machine share a port they all listen on, each a member of the group
    const std::string group = "239.255.43.22";
    auto first = UDPSocket::bind("0.0.0.0", 0, true);
    MNE_VERIFY2(first, first ? "" : first.error().message().c_str());
    auto second = UDPSocket::bind("0.0.0.0", first->port(), true);
    MNE_VERIFY2(second, second ? "" : second.error().message().c_str());
    MNE_VERIFY(UDPSocket::bind("0.0.0.0", first->port()).error() == std::errc::address_in_use);
    // The default unicast and multicast routes can select different adapters on a multihomed host.
    // Exercise automatic membership too, then use one explicit interface for local delivery.
    const std::string loopback = "127.0.0.1";
    for (UDPSocket* member : {&*first, &*second}) {
        MNE_VERIFY(!member->join_group("239.255.43.23"));
        MNE_VERIFY(!member->join_group(group, loopback));
    }
    MNE_VERIFY(first->join_group("10.0.0.1") == std::errc::invalid_argument); // no group
    MNE_VERIFY(first->join_group(group, "nowhere") == std::errc::invalid_argument);

    auto sender = UDPSocket::bind("0.0.0.0", 0);
    MNE_VERIFY(sender);
    MNE_VERIFY(!sender->set_multicast_interface());
    MNE_VERIFY(sender->set_multicast_interface("nowhere") == std::errc::invalid_argument);
    MNE_VERIFY(!sender->set_multicast_interface(loopback));
    const std::array datagram = {std::byte{4}, std::byte{2}};
    const std::error_code sent = sender->send_to(datagram, group, first->port());
    if (sent == std::errc::network_unreachable || sent == std::errc::host_unreachable || sent == std::errc::address_not_available) {
        MNE_SKIP("this host has no route for multicast");
    }
    MNE_VERIFY2(!sent, sent.message().c_str());
    std::array<std::byte, 8> buffer{};
    for (UDPSocket* member : {&*first, &*second}) {
        const auto got = member->receive_from(buffer, 1s);
        MNE_VERIFY2(got, got ? "" : got.error().message().c_str());
        MNE_COMPARE(got->size, datagram.size());
        MNE_VERIFY(std::equal(datagram.begin(), datagram.end(), buffer.begin()));
        MNE_VERIFY(!got->address.empty()); // the port may differ where a network filter relays multicast
    }

    // Check limited broadcast independently of the multicast sender pinned to loopback.
    auto broadcaster = UDPSocket::bind("0.0.0.0", 0);
    MNE_VERIFY2(broadcaster, broadcaster ? "" : broadcaster.error().message().c_str());
    const auto broadcast = broadcaster->send_to(datagram, "255.255.255.255", first->port());
    MNE_VERIFY2(!broadcast, std::format("IPv4 broadcast failed ({}): {}", broadcast.value(), broadcast.message()).c_str());
}

//=============================================================================================================

void TestNetwork::serialExchangesBytes()
{
#ifdef _WIN32
    MNE_SKIP("the device end uses a POSIX pseudo-terminal");
#else
    const int device = ::posix_openpt(O_RDWR | O_NOCTTY);
    MNE_VERIFY(device >= 0 && ::grantpt(device) == 0 && ::unlockpt(device) == 0);
    auto port = SerialPort::open(::ptsname(device), 115200);
    MNE_VERIFY2(port, port ? "" : port.error().message().c_str());
    MNE_VERIFY(port->is_open());

    std::array<char, 16> buffer{};
    MNE_VERIFY(port->read(buffer, 20ms).error() == std::errc::timed_out);
    MNE_VERIFY(!port->write("C\r"));
    std::array<char, 2> command{};
    MNE_COMPARE(::read(device, command.data(), command.size()), ssize_t(2));
    MNE_COMPARE(std::string(command.data(), 2), std::string("C\r"));

    MNE_COMPARE(::write(device, "01 1.0\r\n", 8), ssize_t(8));
    auto got = port->read(buffer, 1s);
    MNE_VERIFY(got);
    MNE_COMPARE(std::string(buffer.data(), *got), std::string("01 1.0\r\n"));
    ::close(device);
#endif
}

//=============================================================================================================

void TestNetwork::serialOpenFails()
{
    MNE_VERIFY(SerialPort::open("/no/such/port", 9600).error() == std::errc::no_such_file_or_directory);
#ifndef _WIN32
    MNE_VERIFY(SerialPort::open("/dev/null", 12345).error() == std::errc::invalid_argument);
    const mne::TemporaryDirectory directory("test_network");
    MNE_VERIFY(directory.is_valid());
    const std::filesystem::path file = directory.file_path("not_a_port");
    std::ofstream(file) << "text";
    MNE_VERIFY(SerialPort::open(file.string(), 9600).error() == std::errc::inappropriate_io_control_operation);
#endif
}

//=============================================================================================================

void TestNetwork::serialDrainsOnClose()
{
#ifdef _WIN32
    MNE_SKIP("the device end uses a POSIX pseudo-terminal");
#else
    // The last command, e.g. the one that stops the device, must reach it although the port closes right after
    const int device = ::posix_openpt(O_RDWR | O_NOCTTY);
    MNE_VERIFY(device >= 0 && ::grantpt(device) == 0 && ::unlockpt(device) == 0);
    char command = 0;
    ssize_t got = 0;
    std::thread reader;
    {
        auto port = SerialPort::open(::ptsname(device), 9600);
        MNE_VERIFY(port);
        MNE_VERIFY(!port->write("P"));
        reader = std::thread([&] { got = ::read(device, &command, 1); }); // a pseudo-terminal drains as it is read
    }
    reader.join();
    MNE_COMPARE(got, ssize_t(1));
    MNE_COMPARE(command, 'P');
    ::close(device);
#endif
}

//=============================================================================================================

void TestNetwork::socketsMove()
{
    auto first = UDPSocket::bind("127.0.0.1", 0);
    MNE_VERIFY(first);
    const std::uint16_t port = first->port();
    UDPSocket moved = std::move(*first);
    MNE_COMPARE(moved.port(), port);
    UDPSocket assigned;
    assigned = std::move(moved);
    MNE_COMPARE(assigned.port(), port);
    // Neither former owner can reconfigure multicast on the transferred socket.
    MNE_VERIFY(first->join_group("239.255.0.1", "127.0.0.1"));
    MNE_VERIFY(moved.set_multicast_interface("127.0.0.1"));
    // The moved-from socket closed nothing: the port is still taken
    MNE_VERIFY(UDPSocket::bind("127.0.0.1", port).error() == std::errc::address_in_use);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestNetwork, MNE_TEST(tcpExchangesBytes), MNE_TEST(tcpReadTimesOutWithoutConsuming), MNE_TEST(tcpReportsAHalfAnswerAndAClosedPeer), MNE_TEST(tcpConnectFails), MNE_TEST(tcpServerAcceptsAndReadsWhatArrived), MNE_TEST(tcpWriteTimesOutWhenThePeerDoesNotRead), MNE_TEST(tcpWriteFailsWhenThePeerIsGone), MNE_TEST(udpReceivesDatagrams), MNE_TEST(udpSharesAMulticastGroup), MNE_TEST(udpBindFails), MNE_TEST(udpAnswersTheSender), MNE_TEST(udpSharesAPortAndBroadcasts), MNE_TEST(serialExchangesBytes), MNE_TEST(serialOpenFails), MNE_TEST(serialDrainsOnClose), MNE_TEST(socketsMove))
