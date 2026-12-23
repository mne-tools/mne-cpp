//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     command_registry.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    CommandRegistry: every action of an application, as one entry shape for menus, palettes, panels and agents.
 *
 * T15.1, D40: every command, setting and status value an application offers is one CommandEntry in a CommandRegistry:
 * the user interface generates its menus, shortcuts, command palette and settings panels from it, the control channel
 * and the MCP gateway publish it, and invoking an entry runs the same code whoever asks. Entries are static
 * (application commands, the operations of the OperationRegistry) or live (the controls of an opened device, the
 * parameters of the nodes of a running graph); live entries appear and disappear at run time, and a version counter
 * with listeners keeps clients current.
 *
 * Three adapters fill a registry besides the application's own add(): add_operations() (OperationSchema, run through an
 * Engine), add_device_controls() (DeviceControlInfo of an opened AcquisitionDevice: "devices/<device>/<control>") and
 * add_node_parameters() (the live parameters and published results of the nodes a BlockExecutor runs:
 * "pipeline/<node>/<parameter>", through the graph's mailbox). Parameters and results are JSON Schema 2020-12
 * (command_schema.h); invoke() validates the parameters, fills in defaults and returns a structured result or a
 * structured error with a code, a message and a hint.
 */

#ifndef ENGINE_COMMAND_REGISTRY_H
#define ENGINE_COMMAND_REGISTRY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_global.h"
#include "node_parameter.h"
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class AcquisitionDevice;
class BlockExecutor;
class Engine;
class OperationRegistry;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * What an entry is.
 *
 * @since 3.0.0
 */
enum class CommandKind : std::uint8_t
{
    Parameter,   /**< A value that is read and set: a device control, a node parameter, a setting. */
    Command,     /**< An operation with arguments and a result. */
    Status,      /**< A value that is only read: a temperature, a buffer fill, a published result. */
    Instant,     /**< An application command that acts at once, e.g. "recording.start". */
    Dialog,      /**< An application command that asks for its arguments in a dialog. */
    Interactive, /**< An application command that hands control to a tool, e.g. picking in a 3-D view. */
    Job          /**< A long command with progress that can be cancelled. */
};

//=============================================================================================================
/**
 * The effects of invoking an entry, encoded as bits of CommandEntry::effects and used to grant agent permissions.
 *
 * @since 3.0.0
 */
enum CommandEffect : std::uint32_t
{
    EffectObserve = 1U << 0U,   /**< Reads state; changes nothing. */
    EffectConfigure = 1U << 1U, /**< Changes a setting of the application, a device or the processing. */
    EffectAcquire = 1U << 2U,   /**< Starts or stops acquisition. */
    EffectRecord = 1U << 3U,    /**< Starts or stops a recording. */
    EffectStimulate = 1U << 4U, /**< Drives an output to a person. */
    EffectWriteFile = 1U << 5U, /**< Writes files. */
    EffectNetwork = 1U << 6U,   /**< Talks to the network. */
    EffectConsent = 1U << 7U    /**< Changes what agents may do (grants, revokes, remembers it): only an operator may, never an agent. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @param[in] kind   An entry kind.
 *
 * @return Its name in the registry's JSON, e.g. "parameter", "instant".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(CommandKind kind) noexcept;

//=============================================================================================================
/**
 * @param[in] effects   Bits of CommandEffect.
 *
 * @return Their names in the registry's JSON, e.g. {"observe", "write_file"}.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::vector<std::string> effect_names(std::uint32_t effects);

//=============================================================================================================
/**
 * @brief Why an invocation failed: a stable code for programs, a message and a hint for people and agents.
 *
 * @snippet ex_engine_live/main.cpp engine_live_registry
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT CommandError
{
    std::string code{};    /**< Stable code: unknown_command, invalid_params, disabled, busy, failed, ... */
    std::string message{}; /**< What went wrong. */
    std::string hint{};    /**< What to do about it; empty if nothing helps. */

    /** @return The error as JSON: {"code", "message", "hint"}. */
    [[nodiscard]] JSONObject to_json() const;
};

/** @brief The result of an invocation: a JSON value matching the entry's result schema, or a CommandError. @since 3.0.0 */
using CommandOutcome = std::expected<JSONValue, CommandError>;

//=============================================================================================================
/**
 * One command, setting or status value, in the shape of the Automation Architecture's registry table. Everything but
 * the handler and the enabled predicate is data, exported by CommandRegistry::to_json().
 *
 * @brief One registry entry: identity, user-interface fields, kind, JSON Schemas, state, effects, apply and handler.
 *
 * @snippet ex_engine_live/main.cpp engine_live_registry
 *
 * @since 3.0.0
 */
struct ENGINESHARED_EXPORT CommandEntry
{
    /** Runs the entry with its validated parameters, defaults filled in. */
    using Handler = std::function<CommandOutcome(const JSONObject& params)>;

    std::string id{};                                 /**< Stable path, e.g. "scan.start", "devices/meg/hpi/enabled", "pipeline/average/averages". */
    std::string label{};                              /**< Short name for menus and the palette. */
    std::string group{};                              /**< Group of a palette or panel, e.g. "Filter". */
    std::string menu_path{};                          /**< Menu path, e.g. "Acquisition/Start"; empty if it has no menu item. */
    std::string default_shortcut{};                   /**< Default key sequence, e.g. "Ctrl+R"; empty if none. */
    std::string description{};                        /**< What it does, for help and agents. */
    CommandKind kind = CommandKind::Command;          /**< What it is. */
    JSONObject params{};                              /**< JSON Schema of the parameters object; empty: no parameters. */
    JSONObject result{};                              /**< JSON Schema of the result. */
    JSONObject ui_hints{};                            /**< Slider ranges, log scale, widgets for generated panels. */
    std::string when{};                               /**< States in which it may be used, e.g. "opened|running"; empty: always. */
    std::function<bool()> enabled{};                  /**< Whether it applies now, e.g. a file is open; null: always. */
    std::uint32_t effects = EffectObserve;            /**< Bits of CommandEffect. */
    ParameterApply apply = ParameterApply::Immediate; /**< When a change takes effect. */
    std::vector<JSONObject> examples{};               /**< Valid parameter objects, checked against params by CommandRegistry::add(). */
    std::string version = "1";                        /**< Contract version, for deprecation. */
    std::string binding = "internal";                 /**< "internal", "cli" (an external program) or "script". */
    std::string source{};                             /**< What added it: "application", "operation", "device" or "pipeline". */
    Handler handler{};                                /**< Runs it; null for an entry that only describes. */

    //=========================================================================================================
    /**
     * @return The entry as JSON, without the handler; "enabled" is the value of the predicate now.
     */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * The shared command registry of an application. Thread-safe: the user interface, the control channel and agents
 * use it at the same time; handlers run on the invoking thread, outside the registry's lock, so a handler may change
 * the registry (e.g. a command that opens a device adds its controls).
 *
 * @brief The command registry: add, find, list, invoke with validation, notify, export as JSON.
 *
 * @snippet ex_engine_live/main.cpp engine_live_registry
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT CommandRegistry
{
public:
    /** Called after the registry changed, with its new version; on the thread that changed it, outside the lock. */
    using Listener = std::function<void(std::uint64_t version)>;

    /**
     * Decides whether the registry takes an entry: nothing admits it, an error withholds it and is the answer to
     * invoking it, e.g. the read-only profile of an application that withholds every command writing files.
     *
     * @since 3.0.0
     */
    using Admission = std::function<std::optional<CommandError>(const CommandEntry& entry)>;

    /** An empty registry. */
    CommandRegistry();
    ~CommandRegistry();
    CommandRegistry(const CommandRegistry&) = delete;
    CommandRegistry& operator=(const CommandRegistry&) = delete;
    CommandRegistry(CommandRegistry&&) = delete;
    CommandRegistry& operator=(CommandRegistry&&) = delete;

    //=========================================================================================================
    /**
     * Adds an entry, or replaces the entry of the same id if @p replace.
     *
     * @param[in] entry     The entry.
     * @param[in] replace   Whether an entry of the same id may be replaced.
     *
     * @return Nothing, or InvalidParameter (an empty or taken id, an example that does not match the parameter
     *         schema).
     */
    EngineExpected<void> add(CommandEntry entry, bool replace = false);

    //=========================================================================================================
    /**
     * Adds entries with one notification, e.g. all controls of a device; all or none.
     *
     * @param[in] entries   The entries.
     * @param[in] replace   Whether entries of the same ids may be replaced.
     *
     * @return Nothing, or the first entry's error.
     */
    EngineExpected<void> add_all(std::vector<CommandEntry> entries, bool replace = false);

    //=========================================================================================================
    /**
     * Sets which entries the registry takes, for every entry added from now on and those it has: an entry the
     * admission withholds is removed, or skipped by add() and add_all(), which succeed for the others; find(),
     * list() and to_json() do not see it, and invoke() answers with the admission's error instead of
     * unknown_command. So a profile of an application (e.g. one that only reads files) is a registry of fewer
     * commands, whatever registers them and whenever.
     *
     * @param[in] admission     Decides for each entry; empty admits every entry again (withheld ones stay gone).
     *
     * @since 3.0.0
     */
    void set_admission(Admission admission);

    //=========================================================================================================
    /**
     * @param[in] id    An entry id.
     *
     * @return The error the admission gave the entry of this id when it withheld it; nullopt for an entry it took
     *         or one never added.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<CommandError> withheld(std::string_view id) const;

    /** @param[in] id   An entry id. @return Whether an entry was removed. */
    bool remove(std::string_view id);

    //=========================================================================================================
    /**
     * Removes every entry whose id starts with @p prefix, e.g. "devices/meg/" when the device closes.
     *
     * @param[in] prefix   The prefix.
     *
     * @return Entries removed.
     */
    std::size_t remove_prefix(std::string_view prefix);

    /** @param[in] id   An entry id. @return A copy of the entry, or nullopt. */
    [[nodiscard]] std::optional<CommandEntry> find(std::string_view id) const;

    /** @param[in] prefix   A prefix of ids; empty for all. @return The entries in ascending order of their ids. */
    [[nodiscard]] std::vector<CommandEntry> list(std::string_view prefix = {}) const;

    /** @param[in] group   A group. @return Its entries in ascending order of their ids. */
    [[nodiscard]] std::vector<CommandEntry> list_group(std::string_view group) const;

    /** @return Entries. */
    [[nodiscard]] std::size_t size() const;

    //=========================================================================================================
    /**
     * Runs an entry: checks that it exists, has a handler and is enabled, validates the parameters against its schema,
     * fills in defaults and calls the handler on this thread.
     *
     * @param[in] id       An entry id.
     * @param[in] params   The parameters; an empty object for none.
     *
     * @return The handler's result, or a CommandError: unknown_command, not_invocable, disabled, invalid_params (the
     *         problems in the message) or the handler's error.
     */
    [[nodiscard]] CommandOutcome invoke(std::string_view id, const JSONObject& params = {}) const;

    /** @return Increases with every change of the entries. */
    [[nodiscard]] std::uint64_t version() const;

    //=========================================================================================================
    /**
     * @param[in] listener   Called after every change.
     *
     * @return A handle for unsubscribe().
     */
    std::uint64_t subscribe(Listener listener);

    /** @param[in] handle   What subscribe() returned. */
    void unsubscribe(std::uint64_t handle);

    //=========================================================================================================
    /**
     * @return The registry as JSON: {"schema": "mne-cpp.command-registry/1", "version", "commands": [...]}, the entries
     *         in ascending order of their ids; validated in CI by scripts/validate_command_registry.py.
     */
    [[nodiscard]] JSONObject to_json() const;

private:
    void notify(std::uint64_t version);

    mutable std::mutex m_mutex;
    std::map<std::string, CommandEntry, std::less<>> m_entries;
    Admission m_admission;
    std::map<std::string, CommandError, std::less<>> m_withheld; /**< The entries the admission withheld, with its error. */
    std::map<std::uint64_t, Listener> m_listeners;
    std::uint64_t m_version = 0;
    std::uint64_t m_nextListener = 1;
};

//=============================================================================================================
/**
 * @param[in] error   An engine error.
 *
 * @return The same error for a client: its code in snake case ("invalid_parameter", "busy"), its message, and a hint
 *         where one helps.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT CommandError command_error(const EngineError& error);

//=============================================================================================================
/**
 * Adds one entry per operation of an OperationRegistry, "operations/<op_type>", run through @p engine
 * (Engine::dispatch()): parameters {"attributes": {...}, "inputs": {"<port>": "<data handle>"}, "id"}, result
 * {"id", "outputs": {"<port>": "<data handle>"}}.
 *
 * @param[in] registry     The registry.
 * @param[in] operations   The operations.
 * @param[in] engine       The engine that runs them; it must outlive the entries.
 *
 * @return Entries added, or the registry's error.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT EngineExpected<std::size_t> add_operations(CommandRegistry& registry, const OperationRegistry& operations, Engine& engine);

//=============================================================================================================
/**
 * Adds one entry per control of an opened device, "devices/<device>/<control id>": a parameter is read when invoked
 * without "value" and written with it, a command takes "arguments", a status is read. Remove them with
 * remove_prefix("devices/<device>/") before the device closes.
 *
 * @param[in] registry   The registry.
 * @param[in] device     A name of the device in the application, e.g. "meg".
 * @param[in] opened     The opened device; the entries hold it weakly and fail once it is gone.
 *
 * @return Entries added, or the registry's error.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT EngineExpected<std::size_t> add_device_controls(CommandRegistry& registry, std::string_view device,
                                                                    const std::shared_ptr<AcquisitionDevice>& opened);

//=============================================================================================================
/**
 * Adds one entry per live parameter of every node of the graph an executor runs, "<prefix>/<node>/<parameter>": read
 * when invoked without "value", set with it through the graph's mailbox at a block boundary or, for a restart
 * parameter, by a rebuilt graph (BlockExecutor::set_parameter()), from the sample "at" ("now" or a sample index). And
 * one status entry per published result, "<prefix>/<node>/results/<name>" (Node::result_summary()). Call it again
 * after remove_prefix("<prefix>/") when the graph's nodes change.
 *
 * @param[in] registry   The registry.
 * @param[in] executor   The executor; the entries hold it weakly and fail once it is gone.
 * @param[in] prefix     First part of the ids.
 *
 * @return Entries added, or the registry's error.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT EngineExpected<std::size_t> add_node_parameters(CommandRegistry& registry, const std::shared_ptr<BlockExecutor>& executor,
                                                                    std::string_view prefix = "pipeline");

} // namespace mne

#endif // ENGINE_COMMAND_REGISTRY_H
