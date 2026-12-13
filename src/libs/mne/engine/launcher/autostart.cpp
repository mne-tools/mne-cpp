//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     autostart.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherAutostart: the launch agent, XDG autostart entry or Run key of MNE Launcher's background process.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "autostart.h"

#include "install_layout.h"
#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>
#include <mne/engine/user_settings.h>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#if defined(_MSC_VER)
#pragma comment(lib, "advapi32.lib")
#endif
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <string>
#include <system_error>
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

constexpr const char* kRunKey = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";

std::filesystem::path environment_path(const char* name)
{
    const char* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read-only
    return value == nullptr || *value == '\0' ? std::filesystem::path() : path_from_utf8(value);
}

std::string xml_escaped(std::string_view text)
{
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            default:
                out += c;
        }
    }
    return out;
}

std::string xml_unescaped(std::string_view text)
{
    static constexpr std::array<std::pair<std::string_view, char>, 5> kEntities{{{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}}};
    std::string out;
    std::size_t i = 0;
    while (i < text.size()) {
        const auto entity = std::ranges::find_if(kEntities, [&](const auto& candidate) { return text.substr(i).starts_with(candidate.first); });
        if (entity != kEntities.end()) {
            out += entity->second;
            i += entity->first.size();
        } else {
            out += text[i];
            ++i;
        }
    }
    return out;
}

/** The arguments of the Exec key of a desktop entry, quoted as the Desktop Entry Specification asks. */
std::string desktop_exec(const std::vector<std::string>& command)
{
    std::string exec;
    for (const std::string& argument : command) {
        if (!exec.empty()) {
            exec += ' ';
        }
        bool quote = argument.empty();
        for (const char c : argument) {
            if (std::string_view(" \t\n\"'\\><~|&;$*?#()`").find(c) != std::string_view::npos) {
                quote = true;
            }
        }
        std::string quoted;
        for (const char c : argument) {
            if (quote && (c == '"' || c == '`' || c == '$' || c == '\\')) {
                quoted += '\\';
            }
            quoted += c == '%' ? std::string("%%") : std::string(1, c);
        }
        exec += quote ? "\"" + quoted + "\"" : quoted;
    }
    // The key file escapes the backslashes once more
    std::string escaped;
    for (const char c : exec) {
        escaped += c == '\\' ? std::string("\\\\") : std::string(1, c);
    }
    return escaped;
}

std::vector<std::string> desktop_arguments(std::string_view value)
{
    std::string exec;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && i + 1 < value.size()) {
            ++i;
            exec += value[i] == 's' ? ' ' : (value[i] == 'n' ? '\n' : (value[i] == 't' ? '\t' : value[i]));
        } else {
            exec += value[i];
        }
    }
    std::vector<std::string> arguments;
    std::string current;
    bool inQuotes = false;
    bool started = false;
    for (std::size_t i = 0; i < exec.size(); ++i) {
        const char c = exec[i];
        if (inQuotes) {
            if (c == '\\' && i + 1 < exec.size()) {
                current += exec[++i];
            } else if (c == '%' && i + 1 < exec.size() && exec[i + 1] == '%') {
                current += '%';
                ++i;
            } else if (c == '"') {
                inQuotes = false;
            } else {
                current += c;
            }
        } else if (c == '"') {
            inQuotes = true;
            started = true;
        } else if (c == ' ' || c == '\t') {
            if (started) {
                arguments.push_back(std::exchange(current, {}));
                started = false;
            }
        } else if (c == '%' && i + 1 < exec.size() && exec[i + 1] == '%') {
            current += '%';
            ++i;
            started = true;
        } else {
            current += c;
            started = true;
        }
    }
    if (started) {
        arguments.push_back(current);
    }
    return arguments;
}

/** A command line as CommandLineToArgvW splits it again. */
std::string windows_command_line(const std::vector<std::string>& command)
{
    std::string line;
    for (const std::string& argument : command) {
        if (!line.empty()) {
            line += ' ';
        }
        if (!argument.empty() && argument.find_first_of(" \t\"") == std::string::npos) {
            line += argument;
            continue;
        }
        line += '"';
        std::size_t backslashes = 0;
        for (const char c : argument) {
            if (c == '\\') {
                ++backslashes;
                continue;
            }
            line.append(c == '"' ? backslashes * 2 + 1 : backslashes, '\\');
            backslashes = 0;
            line += c;
        }
        line.append(backslashes * 2, '\\');
        line += '"';
    }
    return line;
}

std::vector<std::string> windows_arguments(std::string_view line)
{
    std::vector<std::string> arguments;
    std::string current;
    bool inQuotes = false;
    bool started = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '\\') {
            std::size_t backslashes = 0;
            while (i < line.size() && line[i] == '\\') {
                ++backslashes;
                ++i;
            }
            if (i < line.size() && line[i] == '"') {
                current.append(backslashes / 2, '\\');
                if (backslashes % 2 == 1) {
                    current += '"';
                } else {
                    inQuotes = !inQuotes;
                }
            } else {
                current.append(backslashes, '\\');
                --i;
            }
            started = true;
        } else if (c == '"') {
            inQuotes = !inQuotes;
            started = true;
        } else if ((c == ' ' || c == '\t') && !inQuotes) {
            if (started) {
                arguments.push_back(std::exchange(current, {}));
                started = false;
            }
        } else {
            current += c;
            started = true;
        }
    }
    if (started) {
        arguments.push_back(current);
    }
    return arguments;
}

bool uses_registry(AutostartMechanism mechanism, const AutostartOptions& options) noexcept
{
    return mechanism == AutostartMechanism::RunKey && options.root.empty();
}

#if defined(_WIN32)
std::wstring wide_of(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

std::string utf8_of(std::wstring_view text)
{
    if (text.empty()) {
        return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string narrow(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(), length, nullptr, nullptr);
    return narrow;
}
#endif

std::optional<std::string> read_registration(AutostartMechanism mechanism, const std::filesystem::path& location, bool registry)
{
    if (mechanism != AutostartMechanism::RunKey) {
        auto text = read_text_file(location);
        return text ? std::optional<std::string>(std::move(*text)) : std::nullopt;
    }
    if (!registry) {
        const JSONObject values = read_settings_object(location);
        return values[LauncherAutostart::kRunValue].is_string() ? std::optional<std::string>(values[LauncherAutostart::kRunValue].to_std_string()) : std::nullopt;
    }
#if defined(_WIN32)
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, wide_of(kRunKey).c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    const std::wstring name = wide_of(LauncherAutostart::kRunValue);
    DWORD type = 0;
    DWORD bytes = 0;
    std::optional<std::string> value;
    if (RegQueryValueExW(key, name.c_str(), nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
        std::wstring buffer(bytes / sizeof(wchar_t) + 1, L'\0');
        if (RegQueryValueExW(key, name.c_str(), nullptr, &type, reinterpret_cast<LPBYTE>(buffer.data()), &bytes) == ERROR_SUCCESS) { // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the registry's bytes
            buffer.resize(wcsnlen(buffer.c_str(), buffer.size()));
            value = utf8_of(buffer);
        }
    }
    RegCloseKey(key);
    return value;
#else
    return std::nullopt;
#endif
}

Expected<void> write_registration(AutostartMechanism mechanism, const std::filesystem::path& file, bool registry, const std::string& text)
{
    std::error_code ec;
    if (!registry) {
        std::filesystem::create_directories(file.parent_path(), ec);
        if (mechanism != AutostartMechanism::RunKey) {
            return write_text_file(file, text);
        }
        JSONObject values = read_settings_object(file);
        values.insert(LauncherAutostart::kRunValue, text);
        return write_json_object_file(file, values);
    }
#if defined(_WIN32)
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, wide_of(kRunKey).c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return fail(ErrorCode::Io, "cannot open HKEY_CURRENT_USER\\{}", kRunKey);
    }
    const std::wstring value = wide_of(text);
    const LSTATUS set = RegSetValueExW(key, wide_of(LauncherAutostart::kRunValue).c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the registry's bytes
                                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (set != ERROR_SUCCESS) {
        return fail(ErrorCode::Io, "cannot write the value \"{}\" of HKEY_CURRENT_USER\\{}", LauncherAutostart::kRunValue, kRunKey);
    }
    return {};
#else
    return fail(ErrorCode::Unsupported, "the Run key exists only on Windows; give a root for a test");
#endif
}

Expected<void> remove_registration(AutostartMechanism mechanism, const std::filesystem::path& file, bool registry)
{
    std::error_code ec;
    if (!registry) {
        if (mechanism != AutostartMechanism::RunKey) {
            std::filesystem::remove(file, ec);
            if (ec) {
                return fail(ErrorCode::Io, "cannot remove {}: {}", utf8_from_path(file), ec.message());
            }
            return {};
        }
        JSONObject values = read_settings_object(file);
        if (!values.contains(LauncherAutostart::kRunValue)) {
            return {};
        }
        values.remove(LauncherAutostart::kRunValue);
        return write_json_object_file(file, values);
    }
#if defined(_WIN32)
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, wide_of(kRunKey).c_str(), 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
        return {};
    }
    const LSTATUS removed = RegDeleteValueW(key, wide_of(LauncherAutostart::kRunValue).c_str());
    RegCloseKey(key);
    if (removed != ERROR_SUCCESS && removed != ERROR_FILE_NOT_FOUND) {
        return fail(ErrorCode::Io, "cannot remove the value \"{}\" of HKEY_CURRENT_USER\\{}", LauncherAutostart::kRunValue, kRunKey);
    }
    return {};
#else
    return fail(ErrorCode::Unsupported, "the Run key exists only on Windows; give a root for a test");
#endif
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::autostart_mechanism_name(AutostartMechanism mechanism) noexcept
{
    switch (mechanism) {
        case AutostartMechanism::XdgAutostart:
            return "xdg_autostart";
        case AutostartMechanism::RunKey:
            return "run_key";
        case AutostartMechanism::LaunchAgent:
            break;
    }
    return "launch_agent";
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject AutostartEntry::to_json() const
{
    return JSONObject{{"mechanism", std::string(autostart_mechanism_name(mechanism))},
                      {"location", utf8_from_path(location)},
                      {"registered", registered},
                      {"command", JSONArray::from_string_list(command)},
                      {"changed", changed},
                      {"dry_run", dry_run}};
}

//=============================================================================================================

LauncherAutostart::LauncherAutostart(AutostartOptions options)
: m_options(std::move(options))
{
    if (m_options.platform.empty()) {
        m_options.platform = std::string(launcher_platform());
    }
    if (m_options.platform == "windows") {
        m_mechanism = AutostartMechanism::RunKey;
    } else if (m_options.platform == "macos") {
        m_mechanism = AutostartMechanism::LaunchAgent;
    } else {
        m_mechanism = AutostartMechanism::XdgAutostart;
    }
    if (!m_options.root.empty()) {
        m_options.home = m_options.root;
        m_options.config = m_options.root / ".config";
    }
    if (m_options.home.empty()) {
        m_options.home = environment_path(m_options.platform == "windows" ? "USERPROFILE" : "HOME");
    }
    if (m_options.config.empty()) {
        m_options.config = environment_path("XDG_CONFIG_HOME");
        if (m_options.config.empty()) {
            m_options.config = m_options.home / ".config";
        }
    }
}

//=============================================================================================================

AutostartMechanism LauncherAutostart::mechanism() const noexcept
{
    return m_mechanism;
}

//=============================================================================================================


//=============================================================================================================

std::filesystem::path LauncherAutostart::location() const
{
    switch (m_mechanism) {
        case AutostartMechanism::LaunchAgent:
            return m_options.home / "Library" / "LaunchAgents" / (std::string(kLabel) + ".plist");
        case AutostartMechanism::XdgAutostart:
            return m_options.config / "autostart" / (std::string(kLabel) + ".desktop");
        case AutostartMechanism::RunKey:
            break;
    }
    if (!m_options.root.empty()) {
        return m_options.root / "registry" / "HKCU-Run.json";
    }
    return path_from_utf8(std::string("HKEY_CURRENT_USER\\") + kRunKey);
}

//=============================================================================================================

std::string LauncherAutostart::content(const std::vector<std::string>& command) const
{
    switch (m_mechanism) {
        case AutostartMechanism::LaunchAgent: {
            std::string arguments;
            for (const std::string& argument : command) {
                arguments += std::format("        <string>{}</string>\n", xml_escaped(argument));
            }
            return std::format("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                               "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                               "<plist version=\"1.0\">\n"
                               "<dict>\n"
                               "    <key>Label</key>\n"
                               "    <string>{}</string>\n"
                               "    <key>ProgramArguments</key>\n"
                               "    <array>\n"
                               "{}"
                               "    </array>\n"
                               "    <key>RunAtLoad</key>\n"
                               "    <true/>\n"
                               "    <key>KeepAlive</key>\n"
                               "    <dict>\n"
                               "        <key>SuccessfulExit</key>\n"
                               "        <false/>\n"
                               "    </dict>\n"
                               "    <key>ProcessType</key>\n"
                               "    <string>Interactive</string>\n"
                               "    <key>LimitLoadToSessionType</key>\n"
                               "    <string>Aqua</string>\n"
                               "</dict>\n"
                               "</plist>\n",
                               kLabel, arguments);
        }
        case AutostartMechanism::XdgAutostart:
            return std::format("[Desktop Entry]\n"
                               "Type=Application\n"
                               "Name=MNE Launcher\n"
                               "Comment=Update checks, background downloads and the MCP gateway of MNE-CPP\n"
                               "Exec={}\n"
                               "Icon=mne_launcher\n"
                               "Terminal=false\n"
                               "NoDisplay=true\n"
                               "X-GNOME-Autostart-enabled=true\n",
                               desktop_exec(command));
        case AutostartMechanism::RunKey:
            break;
    }
    return windows_command_line(command);
}

//=============================================================================================================

std::vector<std::string> LauncherAutostart::command_of(std::string_view text) const
{
    switch (m_mechanism) {
        case AutostartMechanism::LaunchAgent: {
            std::vector<std::string> arguments;
            const std::size_t key = text.find("<key>ProgramArguments</key>");
            const std::size_t open = key == std::string_view::npos ? key : text.find("<array>", key);
            const std::size_t close = open == std::string_view::npos ? open : text.find("</array>", open);
            if (close == std::string_view::npos) {
                return arguments;
            }
            std::string_view array = text.substr(open, close - open);
            for (std::size_t at = array.find("<string>"); at != std::string_view::npos; at = array.find("<string>", at)) {
                at += 8;
                const std::size_t end = array.find("</string>", at);
                if (end == std::string_view::npos) {
                    break;
                }
                arguments.push_back(xml_unescaped(array.substr(at, end - at)));
                at = end;
            }
            return arguments;
        }
        case AutostartMechanism::XdgAutostart:
            for (const std::string& line : split(text, '\n')) {
                if (line.starts_with("Exec=")) {
                    return desktop_arguments(std::string_view(line).substr(5));
                }
            }
            return {};
        case AutostartMechanism::RunKey:
            break;
    }
    return windows_arguments(text);
}


//=============================================================================================================

AutostartEntry LauncherAutostart::state() const
{
    AutostartEntry entry;
    entry.mechanism = m_mechanism;
    entry.location = location();
    entry.dry_run = m_options.dry_run;
    if (const std::optional<std::string> text = read_registration(m_mechanism, entry.location, uses_registry(m_mechanism, m_options))) {
        entry.command = command_of(*text);
        entry.registered = !entry.command.empty();
    }
    return entry;
}

//=============================================================================================================

Expected<AutostartEntry> LauncherAutostart::enable(const std::filesystem::path& program, const std::vector<std::string>& arguments)
{
    std::vector<std::string> command{utf8_from_path(program)};
    command.insert(command.end(), arguments.begin(), arguments.end());
    AutostartEntry entry = state();
    entry.changed = !entry.registered || entry.command != command;
    entry.registered = true;
    entry.command = command;
    if (entry.changed && !m_options.dry_run) {
        if (Expected<void> written = write_registration(m_mechanism, location(), uses_registry(m_mechanism, m_options), content(command)); !written) {
            return std::unexpected(written.error());
        }
    }
    return entry;
}

//=============================================================================================================

Expected<AutostartEntry> LauncherAutostart::disable()
{
    AutostartEntry entry = state();
    entry.changed = entry.registered;
    if (entry.changed && !m_options.dry_run) {
        if (Expected<void> removed = remove_registration(m_mechanism, location(), uses_registry(m_mechanism, m_options)); !removed) {
            return std::unexpected(removed.error());
        }
    }
    entry.registered = false;
    entry.command.clear();
    return entry;
}
