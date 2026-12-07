//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_ui_endpoint.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanUIEndpoint: ui.inspect, ui.screenshot, ui.invoke and ui.commands of the MNE Scan window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_ui_endpoint.h"

#include "scan_window.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdio>
#include <format>
#include <future>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

JSONObject object_schema(JSONObject properties, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

JSONObject result_schema(std::string_view description)
{
    return JSONObject{{"type", "object"}, {"description", std::string(description)}};
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<std::uint8_t> mne::scan_png_of(const viz::Image& image)
{
    RasterImage rgb(image.width, image.height);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const viz::Color c = image.pixel(x, y);
            rgb.set_pixel(x, y, {c.r, c.g, c.b});
        }
    }
    return rgb.encode_png({{"Software", "MNE Scan"}});
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ScanUIEndpoint::ScanUIEndpoint(ScanWindow& window)
: m_window(window)
{
    register_commands();
}

//=============================================================================================================

ScanUIEndpoint::~ScanUIEndpoint()
{
    close();
}

//=============================================================================================================

CommandRegistry& ScanUIEndpoint::registry() noexcept
{
    return m_registry;
}

//=============================================================================================================

const ApplicationInstance& ScanUIEndpoint::instance() const noexcept
{
    return m_instance;
}

//=============================================================================================================

ControlServer* ScanUIEndpoint::server() noexcept
{
    return m_server.get();
}

//=============================================================================================================

EngineExpected<ApplicationInstance> ScanUIEndpoint::open(const std::string& version)
{
    if (m_server) {
        return m_instance;
    }
    ControlServer::Options options;
    options.application = kApplication;
    options.version = version;
    auto started = ControlServer::start(m_registry, std::move(options));
    if (!started) {
        return std::unexpected(started.error());
    }
    m_server = std::move(*started);
    m_instance = ApplicationInstance{};
    m_instance.application = kApplication;
    m_instance.version = version;
    m_instance.pid = current_process_id();
    m_instance.host = m_server->address();
    m_instance.port = m_server->port();
    m_instance.token = m_server->token();
    m_instance.started = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()), true);
    if (auto written = write_instance_file(m_instance); !written) {
        m_server->stop();
        m_server.reset();
        return std::unexpected(written.error());
    }
    return m_instance;
}

//=============================================================================================================

void ScanUIEndpoint::close()
{
    if (!m_server) {
        return;
    }
    remove_instance_file(m_instance);
    m_server->stop();
    m_server.reset();
}

//=============================================================================================================

CommandOutcome ScanUIEndpoint::on_window(const std::function<CommandOutcome()>& task, std::chrono::milliseconds timeout)
{
    auto promise = std::make_shared<std::promise<CommandOutcome>>();
    std::future<CommandOutcome> future = promise->get_future();
    // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): the window owns the task until it ran
    m_window.post([promise, task]() { promise->set_value(task()); });
    if (future.wait_for(timeout) != std::future_status::ready) {
        return std::unexpected(CommandError{"timeout", "the window did not answer in time", "the window updates while its host runs; is it frozen or closed?"});
    }
    return future.get();
}

//=============================================================================================================

void ScanUIEndpoint::register_commands()
{
    std::vector<CommandEntry> entries;
    entries.push_back(CommandEntry{
        .id = "ui.inspect",
        .label = "Inspect the window",
        .group = "Window",
        .description = "The MNE Scan window as JSON: connection, workflow step, theme, setup, tiles with what their views show, side panel, inspector, dialog, toasts, "
                       "alerts, recording and agent access.",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject{{"tile", JSONObject{{"type", "string"}, {"description", "Only this tile; empty for the whole window."}}}}),
        .result = result_schema("{\"step\", \"theme\", \"tiles\": [...], ...}"),
        .effects = EffectObserve,
        .examples = {JSONObject{}, JSONObject{{"tile", "raw"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string tile(params["tile"].to_string());
            return on_window([this, tile]() -> CommandOutcome {
                const JSONObject all = m_window.inspect();
                if (tile.empty()) {
                    return JSONValue(all);
                }
                for (const JSONValue& t : all["tiles"].to_array()) {
                    if (t["id"].to_string() == tile) {
                        return t;
                    }
                }
                return std::unexpected(CommandError{"unknown_tile", std::format("the window has no tile '{}'", tile), "ui.inspect lists the tiles"});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.screenshot",
        .label = "Screenshot",
        .group = "Window",
        .description = "Draws the window or one of its tiles offscreen through mne_viz and returns it as PNG (base64), or writes it to a file.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"tile", JSONObject{{"type", "string"}, {"description", "A tile; empty for the whole window."}}},
                                           {"width", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 8192}, {"default", 0}}},
                                           {"height", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 8192}, {"default", 0}}},
                                           {"scale", JSONObject{{"type", "number"}, {"minimum", 0.5}, {"maximum", 4.0}, {"default", 1.0}}},
                                           {"theme", JSONObject{{"type", "string"}, {"enum", JSONArray{"", "light", "dark"}}, {"default", ""}}},
                                           {"file", JSONObject{{"type", "string"}, {"description", "A PNG file to write; empty returns the image as base64."}}}}),
        .result = result_schema("{\"width\", \"height\", \"png\" (base64) or \"file\"}"),
        .effects = EffectObserve,
        .examples = {JSONObject{{"tile", "raw"}, {"width", 800}, {"height", 600}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            // A whole window drawn in software takes long on a loaded machine
            constexpr auto kScreenshotTimeout = std::chrono::seconds(120);
            return on_window([this, params]() -> CommandOutcome {
                const std::string theme(params["theme"].to_string());
                const bool dark = m_window.theme().is_dark;
                if (!theme.empty()) {
                    m_window.set_dark(theme == "dark");
                }
                const std::optional<viz::Image> image =
                    m_window.screenshot(std::string(params["tile"].to_string()), params["width"].to_int(0), params["height"].to_int(0), params["scale"].to_double(1.0));
                if (!theme.empty()) {
                    m_window.set_dark(dark);
                }
                if (!image) {
                    return std::unexpected(CommandError{"unknown_tile", std::format("the window has no tile '{}'", params["tile"].to_string()), "ui.inspect lists the tiles"});
                }
                const std::vector<std::uint8_t> png = scan_png_of(*image);
                JSONObject result{{"width", image->width}, {"height", image->height}, {"bytes", static_cast<std::int64_t>(png.size())}};
                const std::string file(params["file"].to_string());
                if (!file.empty()) {
                    std::FILE* out = std::fopen(file.c_str(), "wb"); // NOLINT(cppcoreguidelines-owning-memory): closed below
                    if (out == nullptr || std::fwrite(png.data(), 1, png.size(), out) != png.size()) {
                        if (out != nullptr) {
                            std::fclose(out);
                        }
                        return std::unexpected(CommandError{"failed", std::format("cannot write {}", file), "choose a folder the window may write to"});
                    }
                    std::fclose(out);
                    result.insert("file", file);
                } else {
                    result.insert("png", to_base64(std::as_bytes(std::span(png))));
                }
                return JSONValue(result);
            },
                             kScreenshotTimeout);
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.invoke",
        .label = "Run a window command",
        .group = "Window",
        .description = "Runs a command of the window, the palette or a menu as the user would, e.g. \"step.devices\", \"view.add.spectrum\", \"theme.toggle\" or a "
                       "service command such as \"scan.start\" (which the window confirms where it would ask the user).",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"command", JSONObject{{"type", "string"}, {"description", "The command id (ui.commands)."}}}}, {"command"}),
        .result = result_schema("{\"command\", \"step\", \"dialog\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"command", "step.devices"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string command(params["command"].to_string());
            return on_window([this, command]() -> CommandOutcome {
                m_window.trigger(command);
                const JSONObject state = m_window.inspect();
                return JSONValue(JSONObject{{"command", command}, {"step", state["step"]}, {"dialog", state["dialog"]}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.commands",
        .label = "Window commands",
        .group = "Window",
        .description = "The commands ui.invoke runs: the window's own commands and the service's palette entries, with labels, groups and shortcuts.",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject()),
        .result = result_schema("{\"commands\": [{\"id\", \"label\", \"group\", \"shortcut\", \"enabled\"}]}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            return on_window([this]() -> CommandOutcome {
                JSONArray list;
                for (const viz::PaletteEntry& entry : m_window.commands().palette_entries()) {
                    list.append(JSONObject{{"id", entry.id}, {"label", entry.label}, {"group", entry.group}, {"shortcut", entry.shortcut}, {"enabled", entry.enabled}});
                }
                return JSONValue(JSONObject{{"commands", list}});
            });
        },
    });
    for (CommandEntry& entry : entries) {
        entry.source = "application";
    }
    if (const EngineExpected<void> added = m_registry.add_all(std::move(entries)); !added) {
        std::fputs(std::format("mne_scan: the window's commands clash with the registry: {}\n", added.error().message).c_str(), stderr);
    }
}
