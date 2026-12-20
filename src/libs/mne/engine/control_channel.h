//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     control_channel.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ControlServer and ControlClient: the control channel of a running application, JSON-RPC 2.0 over loopback
 *           TCP, generated from its CommandRegistry.
 *
 * T15.6, D40. A running application (the acquisition service mne_scan --headless, later MNE Analyze and Browse)
 * opens a control channel on request (--control); it is off otherwise. The channel serves the application's
 * CommandRegistry: every entry is a JSON-RPC method of the same id ("scan.start", "pipeline/average/averages"), its
 * parameters the entry's parameter object, its result the entry's result. Windows, scripts and the `mne mcp`
 * gateway are clients of the same interface.
 *
 * Wire format: JSON-RPC 2.0 messages, one per line (UTF-8 JSON without line breaks, terminated by "\n"), over TCP on
 * the loopback address. The first request of a connection must be
 *
 *     {"jsonrpc":"2.0","id":1,"method":"control.hello",
 *      "params":{"token":"<from the instance file>","client":{"name":"mne_scan window","kind":"operator"}}}
 *
 * A wrong token closes the connection. Built-in methods besides the registry's entries:
 *
 * | Method | Who | Does |
 * |---|---|---|
 * | control.hello | any | Presents the token, names the client and its kind ("operator" or "agent"); result: client id, access, server |
 * | control.registry | any | The registry as JSON (CommandRegistry::to_json()) |
 * | control.subscribe, control.unsubscribe | any | {"topics": [...]}: notifications to receive; "*" for all |
 * | control.clients | any | The connected clients |
 * | control.grant, control.revoke | operator | Lets agents act in this session, or makes them observe-only again; {"always": true} remembers the grant for the application, or forgets it |
 * | control.remember | operator | {"always": true} remembers the grant for the application, false forgets it, without changing this session (set_remembered()) |
 *
 * Notifications are JSON-RPC messages without an id: "registry.changed" ({"version"}) when entries appear or
 * disappear, and whatever the application publishes (ControlServer::publish(), e.g. "observe.status",
 * "events.appended").
 *
 * Errors carry the registry's structured error in their data: {"code", "message", "hint"}. JSON-RPC codes: -32700
 * parse error, -32600 invalid request, -32601 unknown method, -32602 invalid parameters, -32000 the command failed,
 * -32001 unauthorized (no or a wrong control.hello), -32003 forbidden (an agent without act access).
 *
 * Agent safety (D40, D67). Agents are observe-only by default: they may call only entries whose effects are observe,
 * and nothing at all while the administrator's policy or the consent switch refuses agents;
 * an operator client grants act for the session (control.grant), or the application does (grant_agents()), or the
 * grant is remembered for the application (AgentGrant: never stimulation; the policy and the consent switch first).
 * Entries with EffectConsent (what agents may do) are an operator's only, whatever the grant. Every
 * successful call that changes something, from any client, is reported to the application
 * (set_change_listener()), which writes it into its event log and, while recording, into the recording. This is a
 * safety mode against mistakes of agents, not a security boundary: any program of the same user can read the token
 * from the instance file and claim to be an operator.
 */

#ifndef ENGINE_CONTROL_CHANNEL_H
#define ENGINE_CONTROL_CHANNEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "agent_grant.h"
#include "command_registry.h"
#include "engine_error.h"
#include "engine_global.h"
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
struct ApplicationInstance;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Who is on the other side of a control connection.
 *
 * @since 3.0.0
 */
enum class ControlClientKind : std::uint8_t
{
    Operator, /**< A person's user interface, e.g. the MNE Scan window: may call every command. */
    Agent     /**< A program acting on its own, e.g. an agent through `mne mcp`: observe-only unless granted. */
};

//=============================================================================================================
/**
 * @param[in] kind   A client kind.
 *
 * @return "operator" or "agent".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(ControlClientKind kind) noexcept;

//=============================================================================================================
/**
 * @brief A client of a control channel: its id, name, kind and whether it may act.
 *
 * @snippet ex_engine_live/main.cpp engine_live_control_channel
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT ControlClientInfo
{
    std::uint64_t id = 0;                              /**< Unique within the server. */
    std::string name{};                                /**< What the client calls itself, e.g. "mne_scan window". */
    ControlClientKind kind = ControlClientKind::Agent; /**< Operator or agent. */
    bool may_act = false;                              /**< Whether it may call commands that change something. */

    /** @return The client as JSON: {"id", "name", "kind", "access": "act" or "observe"}. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief The client whose call the control channel runs on this thread, and the grant of agents at that moment.
 *
 * A command that runs other commands on behalf of its caller (ui.invoke runs window commands as the user would) asks
 * for it with ControlServer::calling_client() and refuses what the caller may not do (agent_refusal()).
 *
 * @snippet ex_engine_live/main.cpp engine_live_agent_grant
 *
 * @since 3.0.0
 */
struct ControlCaller
{
    ControlClientInfo client{}; /**< Who calls. */
    AgentGrant grant{};         /**< What agents may do now. */
};

//=============================================================================================================
/**
 * Why an agent may not run a command, as the control channel answers it: the effect consent (granting, revoking or
 * remembering what agents may do) never, everything else as the grant allows; worded by what the command does.
 *
 * @param[in] method    The command, as the refusal names it.
 * @param[in] effects   Its effects (CommandEffect bits).
 * @param[in] grant     What agents may do now.
 *
 * @return The error "forbidden" with a hint, or nothing when an agent may run it.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::optional<CommandError> agent_refusal(std::string_view method, std::uint32_t effects, const AgentGrant& grant);

//=============================================================================================================
/**
 * @brief A successful call of a command that changes something, as the server reports it to the application.
 *
 * @snippet ex_engine_live/main.cpp engine_live_control_channel
 *
 * @since 3.0.0
 */
struct ControlChange
{
    ControlClientInfo client{}; /**< Who called it. */
    std::string method{};       /**< The registry entry. */
    JSONObject params{};        /**< Its parameters, as validated. */
    JSONValue result{};         /**< Its result. */
    std::uint32_t effects = 0;  /**< Bits of CommandEffect of the entry. */
};

//=============================================================================================================
/**
 * The server side of a control channel: listens on loopback TCP, authenticates clients by token, serves the
 * registry's entries and the built-in control.* methods, pushes notifications to subscribers, and applies the agent
 * policy. Every connection has a thread of its own; registry handlers run on it.
 *
 * @brief JSON-RPC 2.0 control channel of an application over its CommandRegistry, with token, client kinds and
 *        subscriptions.
 *
 * @snippet ex_engine_live/main.cpp engine_live_control_channel
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT ControlServer
{
public:
    /** @brief Where the server listens and how it introduces itself. */
    struct Options
    {
        std::string application{};        /**< Name in control.hello's result, e.g. "mne_scan". */
        std::string version{};            /**< Version in control.hello's result. */
        std::string address{"127.0.0.1"}; /**< Address to listen on; loopback by design. */
        std::uint16_t port = 0;           /**< Port; 0 lets the system choose one. */
        std::string token{};              /**< Token clients present; empty for a random one (random_token()). */
        bool agents_may_act = false;      /**< Whether the operator granted agents to act in this session from the start (e.g. --grant-agents). */
        bool refused = false;             /**< Whether the administrator's policy or the consent switch refuses agents (read_agent_grant()). @since 3.0.0 */
        bool remembered = false;          /**< Whether the grant of the application is remembered (read_agent_grant()). @since 3.0.0 */
    };

    /** Called after a successful call that changes something; on the client's thread. */
    using ChangeListener = std::function<void(const ControlChange& change)>;

    /** Called when a client has said hello (connected true) and when it is gone (false); on the client's thread. */
    using ClientListener = std::function<void(const ControlClientInfo& client, bool connected)>;

    //=========================================================================================================
    /**
     * Opens the channel.
     *
     * @param[in] registry   The application's registry; it must outlive the server.
     * @param[in] options    Address, port, token and the name of the application.
     *
     * @return The listening server, or Failed (the port cannot be opened).
     */
    [[nodiscard]] static EngineExpected<std::unique_ptr<ControlServer>> start(CommandRegistry& registry, Options options);

    /** Closes every connection and the channel; equals stop(). */
    ~ControlServer();

    ControlServer(const ControlServer&) = delete;
    ControlServer& operator=(const ControlServer&) = delete;
    ControlServer(ControlServer&&) = delete;
    ControlServer& operator=(ControlServer&&) = delete;

    /** Closes every connection and the channel and waits for their threads; idempotent. */
    void stop();

    /** @return The port the server listens on. */
    [[nodiscard]] std::uint16_t port() const noexcept;

    /** @return The address the server listens on. */
    [[nodiscard]] const std::string& address() const noexcept;

    /** @return The token clients present. */
    [[nodiscard]] const std::string& token() const noexcept;

    //=========================================================================================================
    /**
     * Sends a notification to every client subscribed to @p topic (or to "*"); a client that does not take it
     * within a short time is disconnected, so a stalled client never holds the application.
     *
     * @param[in] topic    The notification's method, e.g. "observe.status".
     * @param[in] params   Its parameters.
     *
     * @return Clients it was sent to.
     */
    std::size_t publish(std::string_view topic, const JSONObject& params);

    /** @param[in] listener   Receives every change a client made; null for none. */
    void set_change_listener(ChangeListener listener);

    /** @param[in] listener   Receives clients that connect and disconnect; null for none. */
    void set_client_listener(ClientListener listener);

    //=========================================================================================================
    /**
     * Lets agents act in this session, or makes them observe-only again (also with a remembered grant); with
     * @p always the grant is remembered for the application, or forgotten. What an operator's control.grant and
     * control.revoke ({"always": true}) do. Applies to connected and future agents. Refused by the policy or the
     * consent switch, nothing is granted.
     *
     * @param[in] act       Whether agents may call commands that change something.
     * @param[in] always    Whether the grant is remembered (act) or forgotten (not act) as well; the application stores
     *                      it (set_remember_listener()).
     */
    void grant_agents(bool act, bool always = false);

    /** @return Whether agents may act (the remembered or the session grant). */
    [[nodiscard]] bool agents_may_act() const noexcept;

    /**
     * Remembers the grant for the application, or forgets it, without changing this session's decision; what the
     * operator's "Always allow agents to act" setting does. Refused by the policy or the consent switch, nothing is
     * remembered.
     *
     * @param[in] always    Whether agents may act in every new instance of the application.
     *
     * @return Whether it was set (not refused).
     *
     * @since 3.0.0
     */
    bool set_remembered(bool always);

    /** @return The grant: refused, remembered, the session's decision, the level and what it allows. @since 3.0.0 */
    [[nodiscard]] AgentGrant agent_grant() const;

    /**
     * @param[in] listener  Called when the operator remembers the grant (true) or forgets it (false), to store it
     *                      (write_remembered_grant()); null for none.
     *
     * @since 3.0.0
     */
    void set_remember_listener(std::function<void(bool always)> listener);

    /** @return The connected clients that have said hello. */
    [[nodiscard]] std::vector<ControlClientInfo> clients() const;

    /**
     * @return The client whose call a control channel runs on this thread (in a command's handler), with the grant
     *         of agents at that moment; nothing outside such a call (the window, a test, a job).
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::optional<ControlCaller> calling_client();

    /** @return A new random token of 32 hexadecimal digits. */
    [[nodiscard]] static std::string random_token();

private:
    struct Impl;
    explicit ControlServer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

//=============================================================================================================
/**
 * The client side of a control channel: connects, says hello with the token, calls methods and waits for their
 * results, and receives notifications on a thread of its own. Calls may come from several threads.
 *
 * @brief JSON-RPC 2.0 client of a control channel: hello, calls with timeouts, subscriptions and notifications.
 *
 * @snippet ex_engine_live/main.cpp engine_live_control_channel
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT ControlClient
{
public:
    /** Receives a notification: its method and parameters; on the client's reader thread. */
    using NotificationHandler = std::function<void(std::string_view method, const JSONObject& params)>;

    //=========================================================================================================
    /**
     * Connects and says hello.
     *
     * @param[in] host      Address of the server, e.g. "127.0.0.1".
     * @param[in] port      Its port.
     * @param[in] token     Its token.
     * @param[in] name      What this client calls itself.
     * @param[in] kind      Operator or agent.
     * @param[in] timeout   Longest wait for the connection and the hello.
     *
     * @return The connected client, or Source (no connection) or Failed (the hello was refused: the message says
     *         why).
     */
    [[nodiscard]] static EngineExpected<std::unique_ptr<ControlClient>> connect(const std::string& host, std::uint16_t port, std::string_view token,
                                                                                std::string_view name, ControlClientKind kind,
                                                                                std::chrono::milliseconds timeout = std::chrono::seconds(5));

    //=========================================================================================================
    /**
     * Connects to the application an instance file describes and says hello with its token.
     *
     * @param[in] instance   The instance (find_instances()).
     * @param[in] name       What this client calls itself.
     * @param[in] kind       Operator or agent.
     * @param[in] timeout    Longest wait for the connection and the hello.
     *
     * @return As connect().
     */
    [[nodiscard]] static EngineExpected<std::unique_ptr<ControlClient>> connect(const ApplicationInstance& instance, std::string_view name,
                                                                                ControlClientKind kind,
                                                                                std::chrono::milliseconds timeout = std::chrono::seconds(5));

    /** Closes the connection; equals close(). */
    ~ControlClient();

    ControlClient(const ControlClient&) = delete;
    ControlClient& operator=(const ControlClient&) = delete;
    ControlClient(ControlClient&&) = delete;
    ControlClient& operator=(ControlClient&&) = delete;

    //=========================================================================================================
    /**
     * Calls a method and waits for its result; thread-safe.
     *
     * @param[in] method    A registry entry or a control.* method.
     * @param[in] params    Its parameters.
     * @param[in] timeout   Longest wait for the result.
     *
     * @return The result, or the server's error ({"code", "message", "hint"}), or "timeout" / "disconnected".
     */
    [[nodiscard]] CommandOutcome call(std::string_view method, const JSONObject& params = {},
                                      std::chrono::milliseconds timeout = std::chrono::seconds(30));

    //=========================================================================================================
    /**
     * Subscribes to notifications (control.subscribe).
     *
     * @param[in] topics   Notification methods, e.g. {"registry.changed", "observe.status"}; "*" for all.
     *
     * @return The topics the client is subscribed to now, or the error.
     */
    [[nodiscard]] CommandOutcome subscribe(const std::vector<std::string>& topics);

    /** @param[in] handler   Receives notifications; null to drop them. */
    void set_notification_handler(NotificationHandler handler);

    /** @return The result of control.hello: {"client": {...}, "server": {...}, "protocol"}. */
    [[nodiscard]] const JSONObject& welcome() const noexcept;

    /** @return Whether the connection is open. */
    [[nodiscard]] bool connected() const noexcept;

    /** Closes the connection; pending calls fail with "disconnected". Idempotent. */
    void close();

private:
    struct Impl;
    explicit ControlClient(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

} // namespace mne

#endif // ENGINE_CONTROL_CHANNEL_H
