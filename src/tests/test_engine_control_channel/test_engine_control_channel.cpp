//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_control_channel.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of the control channel (T15.6, D40): the JSON-RPC protocol and its errors, the token, client kinds and
 *           the observe-only policy for agents with the operator's grant, subscriptions and notifications; instance
 *           files; display rings in named shared memory, read by this process and by a second one.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>
#include <mne/engine/nodes/display_output.h>
#include <mne/engine/shared_display_memory.h>
#include <mne/network/tcp_socket.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::string_view kRingReader = "--ring-reader";

/** The value of channel @p c at sample @p s in the rings of these tests. */
double ring_value(Eigen::Index c, std::uint64_t s)
{
    return static_cast<double>(c * 1000) + static_cast<double>(s);
}

/** What this executable does with --ring-reader <segment> <frames>: attaches, reads and checks every frame. */
int ring_reader(const char* segment, const char* frames)
{
    auto memory = SharedDisplayMemory::attach(segment);
    if (!memory) {
        return 2;
    }
    auto ring = DisplayRing::attach(*memory);
    if (!ring) {
        return 3;
    }
    Eigen::MatrixXd data;
    std::vector<std::uint64_t> samples;
    const Eigen::Index read = (*ring)->read(data, samples);
    if (read != std::stoll(frames)) {
        return 4;
    }
    for (Eigen::Index f = 0; f < read; ++f) {
        for (Eigen::Index c = 0; c < data.rows(); ++c) {
            if (data(c, f) != ring_value(c, samples[static_cast<std::size_t>(f)])) {
                return 5;
            }
        }
    }
    return 0;
}

/** A registry with an observing command, a configuring command and a parameter. */
void fill(CommandRegistry& registry)
{
    CommandEntry echo;
    echo.id = "test.echo";
    echo.kind = CommandKind::Command;
    echo.params = JSONObject{{"type", "object"},
                             {"properties", JSONObject{{"text", JSONObject{{"type", "string"}}}}},
                             {"required", JSONArray{"text"}},
                             {"additionalProperties", false}};
    echo.effects = EffectObserve;
    echo.handler = [](const JSONObject& params) -> CommandOutcome {
        return JSONValue(JSONObject{{"echo", params["text"]}});
    };
    QVERIFY(registry.add(std::move(echo)));

    CommandEntry set;
    set.id = "test.set";
    set.kind = CommandKind::Instant;
    set.effects = EffectConfigure;
    set.handler = [](const JSONObject&) -> CommandOutcome {
        return JSONValue(JSONObject{{"set", true}});
    };
    QVERIFY(registry.add(std::move(set)));

    CommandEntry fail;
    fail.id = "test.fail";
    fail.effects = EffectObserve;
    fail.handler = [](const JSONObject&) -> CommandOutcome {
        return std::unexpected(CommandError{"busy", "not now", "later"});
    };
    QVERIFY(registry.add(std::move(fail)));

    auto value = std::make_shared<std::atomic<double>>(1.0);
    CommandEntry gain;
    gain.id = "devices/amp/gain";
    gain.kind = CommandKind::Parameter;
    gain.effects = EffectConfigure;
    gain.params = JSONObject{{"type", "object"}, {"properties", JSONObject{{"value", JSONObject{{"type", "number"}}}}}, {"additionalProperties", false}};
    gain.handler = [value](const JSONObject& params) -> CommandOutcome {
        if (params.contains("value")) {
            value->store(params["value"].to_double());
        }
        return JSONValue(JSONObject{{"value", value->load()}});
    };
    QVERIFY(registry.add(std::move(gain)));
}

/** Sends one raw line and reads one reply line. */
JSONObject exchange(TCPSocket& socket, const std::string& line)
{
    const std::string framed = line + "\n";
    if (socket.write(std::as_bytes(std::span<const char>(framed.data(), framed.size())))) {
        return {};
    }
    std::string received;
    std::array<std::byte, 4096> buffer{};
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (received.find('\n') == std::string::npos && std::chrono::steady_clock::now() < deadline) {
        auto count = socket.read_some(buffer, 100ms);
        if (count) {
            received.append(reinterpret_cast<const char*>(buffer.data()), *count);
        } else if (count.error() != std::errc::timed_out) {
            break;
        }
    }
    return JSONDocument::from_json(received.substr(0, received.find('\n'))).object();
}

/** @return The JSON-RPC error code of a reply. */
int code_of(const JSONObject& reply)
{
    return reply["error"]["code"].to_int(0);
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests the control channel, instance files and shared display rings.
 */
class TestEngineControlChannel : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void refusesWrongTokensAndBadRequests();
    void callsTheRegistry();
    void keepsAgentsObservingUntilTheOperatorGrants();
    void notifiesSubscribers();
    void reportsClientsAndStops();
    void writesFindsAndRemovesInstanceFiles();
    void sharesDisplayRingsWithAnotherProcess();

private:
    QTemporaryDir m_settings;
};

//=============================================================================================================

void TestEngineControlChannel::initTestCase()
{
    QVERIFY(m_settings.isValid());
    qputenv("MNE_CPP_SETTINGS_DIR", m_settings.path().toUtf8());
}

//=============================================================================================================

void TestEngineControlChannel::refusesWrongTokensAndBadRequests()
{
    CommandRegistry registry;
    fill(registry);
    auto server = ControlServer::start(registry, ControlServer::Options{.application = "test", .version = "1", .address = "127.0.0.1", .port = 0, .token = "secret", .agents_may_act = false});
    QVERIFY2(server, server ? "" : server.error().message.c_str());
    QCOMPARE((*server)->token(), std::string("secret"));
    QCOMPARE((*server)->address(), std::string("127.0.0.1"));

    const auto wrong = ControlClient::connect("127.0.0.1", (*server)->port(), "guess", "intruder", ControlClientKind::Operator, 2s);
    QVERIFY(!wrong);
    QCOMPARE(wrong.error().code, EngineErrorCode::Failed);
    QVERIFY(QString::fromStdString(wrong.error().message).contains("wrong token"));
    QVERIFY(!ControlClient::connect("127.0.0.1", 1, "secret", "nobody", ControlClientKind::Operator, 500ms));

    auto socket = TCPSocket::connect("127.0.0.1", (*server)->port(), 2s);
    QVERIFY(socket);
    QCOMPARE(code_of(exchange(*socket, R"({"jsonrpc":"2.0","id":1,"method":"test.echo","params":{"text":"x"}})")), -32001);
    QCOMPARE(code_of(exchange(*socket, "this is no json")), -32700);
    QCOMPARE(code_of(exchange(*socket, R"({"jsonrpc":"1.0","id":2,"method":"test.echo"})")), -32600);
    QCOMPARE(code_of(exchange(*socket, R"({"jsonrpc":"2.0","id":3,"method":"test.echo","params":[1]})")), -32602);
    const JSONObject hello = exchange(*socket, R"({"jsonrpc":"2.0","id":4,"method":"control.hello","params":{"token":"secret","client":{"name":"raw","kind":"agent"}}})");
    QCOMPARE(hello["result"]["protocol"].to_std_string(), std::string("mne-cpp.control/1"));
    QCOMPARE(hello["result"]["client"]["kind"].to_std_string(), std::string("agent"));
    QCOMPARE(hello["result"]["client"]["access"].to_std_string(), std::string("observe"));
    QCOMPARE(hello["result"]["server"]["application"].to_std_string(), std::string("test"));
    const JSONObject echoed = exchange(*socket, R"({"jsonrpc":"2.0","id":"five","method":"test.echo","params":{"text":"hi"}})");
    QCOMPARE(echoed["id"].to_std_string(), std::string("five"));
    QCOMPARE(echoed["result"]["echo"].to_std_string(), std::string("hi"));
    QCOMPARE(code_of(exchange(*socket, R"({"jsonrpc":"2.0","id":6,"method":"no.such"})")), -32601);
    QCOMPARE(exchange(*socket, R"({"jsonrpc":"2.0","id":7,"method":"no.such"})")["error"]["data"]["code"].to_std_string(), std::string("unknown_command"));
}

//=============================================================================================================

void TestEngineControlChannel::callsTheRegistry()
{
    CommandRegistry registry;
    fill(registry);
    auto server = ControlServer::start(registry, ControlServer::Options{});
    QVERIFY(server);
    QCOMPARE((*server)->token().size(), std::size_t{32});
    auto client = ControlClient::connect("127.0.0.1", (*server)->port(), (*server)->token(), "window", ControlClientKind::Operator);
    QVERIFY2(client, client ? "" : client.error().message.c_str());
    QVERIFY((*client)->connected());
    QCOMPARE((*client)->welcome()["client"]["access"].to_std_string(), std::string("act"));

    const CommandOutcome echoed = (*client)->call("test.echo", JSONObject{{"text", "hello"}});
    QVERIFY(echoed);
    QCOMPARE(echoed->to_object()["echo"].to_std_string(), std::string("hello"));
    const CommandOutcome invalid = (*client)->call("test.echo", JSONObject{{"words", 3}});
    QVERIFY(!invalid);
    QCOMPARE(invalid.error().code, std::string("invalid_params"));
    const CommandOutcome unknown = (*client)->call("test.unknown");
    QVERIFY(!unknown);
    QCOMPARE(unknown.error().code, std::string("unknown_command"));
    const CommandOutcome failed = (*client)->call("test.fail");
    QVERIFY(!failed);
    QCOMPARE(failed.error().code, std::string("busy"));
    QCOMPARE(failed.error().hint, std::string("later"));
    QVERIFY((*client)->call("test.set"));

    const CommandOutcome described = (*client)->call("control.registry");
    QVERIFY(described);
    QCOMPARE(described->to_object()["schema"].to_std_string(), std::string("mne-cpp.command-registry/1"));
    QCOMPARE(described->to_object()["commands"].to_array().size(), registry.size());
    const CommandOutcome clients = (*client)->call("control.clients");
    QVERIFY(clients);
    QCOMPARE(clients->to_object()["clients"].to_array().size(), std::size_t{1});
    QCOMPARE(clients->to_object()["clients"][0]["name"].to_std_string(), std::string("window"));
}

//=============================================================================================================

void TestEngineControlChannel::keepsAgentsObservingUntilTheOperatorGrants()
{
    // What the listeners and handlers write outlives the server and the clients, whose threads call them
    std::mutex mutex;
    std::vector<ControlChange> changes;
    CommandRegistry registry;
    fill(registry);
    auto server = ControlServer::start(registry, ControlServer::Options{});
    QVERIFY(server);
    (*server)->set_change_listener([&](const ControlChange& change) {
        const std::lock_guard lock(mutex);
        changes.push_back(change);
    });
    auto agent = ControlClient::connect("127.0.0.1", (*server)->port(), (*server)->token(), "assistant", ControlClientKind::Agent);
    auto operatorClient = ControlClient::connect("127.0.0.1", (*server)->port(), (*server)->token(), "window", ControlClientKind::Operator);
    QVERIFY(agent && operatorClient);

    QVERIFY((*agent)->call("test.echo", JSONObject{{"text", "look"}}));
    QVERIFY((*agent)->call("devices/amp/gain")); // reading a parameter observes
    const CommandOutcome refused = (*agent)->call("test.set");
    QVERIFY(!refused);
    QCOMPARE(refused.error().code, std::string("forbidden"));
    QVERIFY(!refused.error().hint.empty());
    QCOMPARE((*agent)->call("devices/amp/gain", JSONObject{{"value", 3.0}}).error().code, std::string("forbidden"));
    QCOMPARE((*agent)->call("control.grant").error().code, std::string("forbidden"));
    QVERIFY(!(*server)->agents_may_act());

    QVERIFY((*operatorClient)->call("control.grant"));
    QVERIFY((*server)->agents_may_act());
    QVERIFY((*agent)->call("test.set"));
    const CommandOutcome gain = (*agent)->call("devices/amp/gain", JSONObject{{"value", 3.0}});
    QVERIFY(gain);
    QCOMPARE(gain->to_object()["value"].to_double(), 3.0);
    QVERIFY((*operatorClient)->call("control.revoke"));
    QCOMPARE((*agent)->call("test.set").error().code, std::string("forbidden"));
    (*server)->grant_agents(true);
    QVERIFY((*agent)->call("test.set"));
    (*server)->grant_agents(false);

    const std::lock_guard lock(mutex);
    // control.grant, test.set and the gain by the agent, control.revoke, the application's grant, test.set, its revoke
    QCOMPARE(changes.size(), std::size_t{7});
    QCOMPARE(changes[0].method, std::string("control.grant"));
    QCOMPARE(changes[0].client.kind, ControlClientKind::Operator);
    QCOMPARE(changes[1].method, std::string("test.set"));
    QCOMPARE(changes[1].client.name, std::string("assistant"));
    QCOMPARE(changes[1].client.kind, ControlClientKind::Agent);
    QCOMPARE(changes[2].params["value"].to_double(), 3.0);
    QCOMPARE(changes[2].effects, std::uint32_t{EffectConfigure});
}

//=============================================================================================================

void TestEngineControlChannel::notifiesSubscribers()
{
    std::mutex mutex;
    std::vector<std::string> received;
    std::vector<std::string> all;
    CommandRegistry registry;
    fill(registry);
    auto server = ControlServer::start(registry, ControlServer::Options{});
    QVERIFY(server);
    auto client = ControlClient::connect("127.0.0.1", (*server)->port(), (*server)->token(), "window", ControlClientKind::Operator);
    auto everything = ControlClient::connect("127.0.0.1", (*server)->port(), (*server)->token(), "logger", ControlClientKind::Agent);
    QVERIFY(client && everything);
    (*client)->set_notification_handler([&](std::string_view method, const JSONObject& params) {
        const std::lock_guard lock(mutex);
        received.push_back(std::format("{}:{}", method, params["n"].to_int(-1)));
    });
    (*everything)->set_notification_handler([&](std::string_view method, const JSONObject&) {
        const std::lock_guard lock(mutex);
        all.emplace_back(method);
    });
    const CommandOutcome topics = (*client)->subscribe({"custom.topic", "registry.changed"});
    QVERIFY(topics);
    QCOMPARE(topics->to_object()["topics"].to_array().size(), std::size_t{2});
    QVERIFY((*everything)->subscribe({"*"}));

    QCOMPARE((*server)->publish("custom.topic", JSONObject{{"n", 1}}), std::size_t{2});
    QCOMPARE((*server)->publish("other.topic", JSONObject{{"n", 2}}), std::size_t{1});
    CommandEntry added;
    added.id = "test.added";
    added.handler = [](const JSONObject&) -> CommandOutcome {
        return JSONValue(JSONObject());
    };
    QVERIFY(registry.add(std::move(added)));
    QTRY_VERIFY_WITH_TIMEOUT(
        [&] {
            const std::lock_guard lock(mutex);
            return received.size() == 2 && all.size() == 3;
        }(),
        5000);
    {
        const std::lock_guard lock(mutex);
        QCOMPARE(received[0], std::string("custom.topic:1"));
        QCOMPARE(received[1], std::string("registry.changed:-1"));
    }
    QVERIFY((*client)->call("control.unsubscribe", JSONObject{{"topics", JSONArray{"custom.topic"}}}));
    QCOMPARE((*server)->publish("custom.topic", JSONObject{{"n", 3}}), std::size_t{1});
}

//=============================================================================================================

void TestEngineControlChannel::reportsClientsAndStops()
{
    std::mutex mutex;
    std::vector<std::string> events;
    CommandRegistry registry;
    fill(registry);
    auto server = ControlServer::start(registry, ControlServer::Options{});
    QVERIFY(server);
    (*server)->set_client_listener([&](const ControlClientInfo& client, bool connected) {
        const std::lock_guard lock(mutex);
        events.push_back(std::format("{} {} {}", client.name, to_string(client.kind), connected ? "in" : "out"));
    });
    {
        auto client = ControlClient::connect("127.0.0.1", (*server)->port(), (*server)->token(), "brief", ControlClientKind::Agent);
        QVERIFY(client);
        QCOMPARE((*server)->clients().size(), std::size_t{1});
        QCOMPARE((*server)->clients().front().to_json()["access"].to_std_string(), std::string("observe"));
    }
    QTRY_VERIFY_WITH_TIMEOUT(
        [&] {
            const std::lock_guard lock(mutex);
            return events.size() == 2;
        }(),
        5000);
    {
        const std::lock_guard lock(mutex);
        QCOMPARE(events[0], std::string("brief agent in"));
        QCOMPARE(events[1], std::string("brief agent out"));
    }
    auto client = ControlClient::connect("127.0.0.1", (*server)->port(), (*server)->token(), "stays", ControlClientKind::Operator);
    QVERIFY(client);
    (*server)->stop();
    (*server)->stop();
    QTRY_VERIFY_WITH_TIMEOUT(!(*client)->connected(), 5000);
    const CommandOutcome after = (*client)->call("test.echo", JSONObject{{"text", "x"}}, 1s);
    QVERIFY(!after);
    QCOMPARE(after.error().code, std::string("disconnected"));
    (*client)->close();
    (*client)->close();
}

//=============================================================================================================

void TestEngineControlChannel::writesFindsAndRemovesInstanceFiles()
{
    QCOMPARE(instances_dir(), path_from_utf8(m_settings.path().toStdString()) / "instances");
    CommandRegistry registry;
    fill(registry);
    auto server = ControlServer::start(registry, ControlServer::Options{});
    QVERIFY(server);

    ApplicationInstance instance;
    instance.application = "test_app";
    instance.version = "3.0.0";
    instance.pid = current_process_id();
    instance.port = (*server)->port();
    instance.token = (*server)->token();
    instance.devices = {"meg", "eeg"};
    instance.setup = "auditory";
    instance.started = "2026-12-06T10:00:00.000Z";
    const auto file = write_instance_file(instance);
    QVERIFY2(file, file ? "" : file.error().message.c_str());
    QCOMPARE(file->filename().string(), std::format("test_app-{}.json", instance.pid));
    QCOMPARE(instance.file, *file);
#ifndef _WIN32
    const auto perms = std::filesystem::status(*file).permissions();
    QVERIFY((perms & (std::filesystem::perms::group_all | std::filesystem::perms::others_all)) == std::filesystem::perms::none);
#endif
    ApplicationInstance bad;
    QCOMPARE(write_instance_file(bad).error().code, EngineErrorCode::InvalidParameter);

    // A file whose process is gone is stale
    ApplicationInstance stale = instance;
    stale.pid = 2147483000;
    QVERIFY(write_instance_file(stale));
    QVERIFY(std::filesystem::exists(stale.file));
    {
        std::ofstream(instances_dir() / "broken.json") << "{ not json";
    }

    const std::vector<ApplicationInstance> found = find_instances("test_app");
    QCOMPARE(found.size(), std::size_t{1});
    QCOMPARE(found.front().pid, instance.pid);
    QCOMPARE(found.front().port, instance.port);
    QCOMPARE(found.front().token, instance.token);
    QCOMPARE(found.front().devices, instance.devices);
    QCOMPARE(found.front().setup, std::string("auditory"));
    QCOMPARE(found.front().protocol, std::string("mne-cpp.control/1"));
    QVERIFY(!std::filesystem::exists(stale.file));
    QVERIFY(find_instances("other_app").empty());
    QCOMPARE(find_instances().size(), std::size_t{1});

    auto client = ControlClient::connect(found.front(), "finder", ControlClientKind::Agent);
    QVERIFY2(client, client ? "" : client.error().message.c_str());
    QVERIFY((*client)->call("test.echo", JSONObject{{"text", "found"}}));

    QVERIFY(remove_instance_file(instance));
    QVERIFY(!remove_instance_file(instance));
    QVERIFY(find_instances("test_app").empty());
}

//=============================================================================================================

void TestEngineControlChannel::sharesDisplayRingsWithAnotherProcess()
{
    const auto provider = std::make_shared<SharedDisplayMemoryProvider>(std::format("mnet{}", current_process_id()));
    QCOMPARE(provider->allocated(), std::size_t{0});
    QVERIFY(SharedDisplayMemoryProvider().prefix().starts_with("mne"));
    QCOMPARE(SharedDisplayMemoryProvider("a-very-long-prefix-beyond-the-limit").prefix().size(), std::size_t{18});

    DisplayOutput display(DisplayOutput::Settings{.decimation = 1, .picks = {}, .seconds = 1.0, .name = "test/view", .memory = provider});
    const std::vector<SignalInfo> inputs{{.channels = 3, .sfreq = 100.0, .info = nullptr, .geometry = {}}};
    QVERIFY(display.prepare(inputs, 10));
    QCOMPARE(provider->allocated(), std::size_t{1});
    const std::shared_ptr<DisplayRing> ring = display.ring();
    QVERIFY(ring);
    const std::string segment(ring->memory()->name());
    QVERIFY(segment.starts_with(provider->prefix()));

    Eigen::MatrixXd block(3, 10);
    std::uint64_t first = 0;
    for (int b = 0; b < 4; ++b, first += 10) {
        for (Eigen::Index s = 0; s < 10; ++s) {
            for (Eigen::Index c = 0; c < 3; ++c) {
                block(c, s) = ring_value(c, first + static_cast<std::uint64_t>(s));
            }
        }
        const std::vector<BlockView> views{BlockView(block.data(), 3, 10, first, 100.0)};
        QVERIFY(display.process(views, {}));
    }
    QCOMPARE(ring->written(), std::uint64_t{40});

    // Another process maps the segment by its name, attaches and reads every frame
    const ProcessResult reader = run_process(path_from_utf8(QCoreApplication::applicationFilePath().toStdString()),
                                             std::vector<std::string>{std::string(kRingReader), segment, "40"});
    QVERIFY2(reader.ok(), std::format("reader exit code {}: {}", reader.exit_code, reader.std_err).c_str());
    QCOMPARE(ring->available(), Eigen::Index{0});

    // And this process too, through the same name
    for (Eigen::Index s = 0; s < 10; ++s) {
        for (Eigen::Index c = 0; c < 3; ++c) {
            block(c, s) = ring_value(c, 40 + static_cast<std::uint64_t>(s));
        }
    }
    const std::vector<BlockView> views{BlockView(block.data(), 3, 10, 40, 100.0)};
    QVERIFY(display.process(views, {}));
    auto memory = SharedDisplayMemory::attach(segment);
    QVERIFY(memory);
    QCOMPARE(std::string((*memory)->name()), segment);
    auto attached = DisplayRing::attach(*memory);
    QVERIFY(attached);
    Eigen::MatrixXd frames;
    std::vector<std::uint64_t> samples;
    QCOMPARE((*attached)->read(frames, samples), Eigen::Index{10});
    QCOMPARE(samples.front(), std::uint64_t{40});
    QCOMPARE(frames(2, 9), ring_value(2, 49));

    const auto missing = SharedDisplayMemory::attach(std::format("mnet{}-none", current_process_id()));
    QVERIFY(!missing);
    QCOMPARE(missing.error().code, EngineErrorCode::UnknownData);
    QCOMPARE(SharedDisplayMemory::create("bad name", 64).error().code, EngineErrorCode::Failed);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (argc > 3 && std::string_view(argv[1]) == kRingReader) {
        return ring_reader(argv[2], argv[3]);
    }
    QCoreApplication app(argc, argv);
    TestEngineControlChannel test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_engine_control_channel.moc"
