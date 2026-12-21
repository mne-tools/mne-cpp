//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     project_links.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    project_links(), find_component_links(), diagnostic_text() and new_issue_url() definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "project_links.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/utsname.h>
#endif
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdio>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::string_view kIssues = "https://github.com/mne-tools/mne-cpp/issues/new";

// The pages of MNE-CPP, in the order of the Help menu and the link buttons; checked to answer (verified Dec 2026)
constexpr std::array<ProjectLink, 10> kLinks{{
    {"website", "Website", "https://mne-cpp.github.io", "MNE-CPP's website: downloads, news and the documentation."},
    {"documentation", "Documentation", "https://mne-cpp.github.io/docs/manual/intro", "The manual of the applications and tools."},
    {"release_notes", "Release notes", "https://github.com/mne-tools/mne-cpp/blob/main/CHANGELOG.md", "What changed in each version (the changelog)."},
    {"report_issue", "Report an issue", kIssues, "A new issue on GitHub, prefilled with the version, commit, operating system and backend."},
    {"forum", "Forum", "https://mne.discourse.group", "Questions and answers of the MNE community."},
    {"github", "GitHub", "https://github.com/mne-tools/mne-cpp", "The source code, issues and pull requests."},
    {"releases", "Releases", "https://github.com/mne-tools/mne-cpp/releases", "Every release with its downloads."},
    {"cite", "How to cite", "https://mne-cpp.github.io/docs/cite", "How to cite MNE-CPP in a publication."},
    {"licence", "Licence", "https://github.com/mne-tools/mne-cpp/blob/main/LICENSE", "MNE-CPP's licence, BSD-3-Clause."},
    {"third_party", "Third-party licences", "https://mne-cpp.github.io/docs/development/soup", "The software of others MNE-CPP contains (SOUP) and its licences."},
}};

// The components of MNE Launcher's catalog (make_manifest.py)
constexpr std::array<ComponentLinks, 13> kComponents{{
    {"mne_analyze", "https://mne-cpp.github.io/docs/manual/analyze", "https://github.com/mne-tools/mne-cpp/tree/staging/src/apps/mne_analyze"},
    {"mne_anonymize", "https://mne-cpp.github.io/docs/manual/anonymize", "https://github.com/mne-tools/mne-cpp/tree/staging/src/apps/mne_anonymize"},
    {"mne_browse", "https://mne-cpp.github.io/docs/manual/browse-raw", "https://github.com/mne-tools/mne-cpp/tree/staging/src/apps/mne_browse"},
    {"mne_digitize", "https://mne-cpp.github.io/docs/manual/digitize", "https://github.com/mne-tools/mne-cpp/tree/staging/src/apps/mne_digitize"},
    {"mne_inspect", "https://mne-cpp.github.io/docs/manual/inspect", "https://github.com/mne-tools/mne-cpp/tree/staging/src/apps/mne_inspect"},
    {"mne_scan", "https://mne-cpp.github.io/docs/manual/scan", "https://github.com/mne-tools/mne-cpp/tree/staging/src/apps/mne_scan"},
    {"launcher", "https://mne-cpp.github.io/docs/manual/launcher", "https://github.com/mne-tools/mne-cpp/tree/staging/src/apps/mne_launcher"},
    {"tools", "https://mne-cpp.github.io/docs/manual/tools-overview", "https://github.com/mne-tools/mne-cpp/tree/staging/src/tools"},
    {"sdk", "https://mne-cpp.github.io/docs/sdk", "https://github.com/mne-tools/mne-cpp/tree/staging/src/libs"},
    {"runtime", "https://mne-cpp.github.io/docs/sdk", "https://github.com/mne-tools/mne-cpp/tree/staging/src/libs"},
    {"sample-data", "https://mne-cpp.github.io/docs/manual/sample-dataset", ""},
    {"models", "", "https://github.com/mne-tools/mne-cpp/tree/staging/src/libs/mne/ml"},
    {"python-env", "", "https://github.com/mne-tools/mne-cpp/tree/staging/src/libs/mne/pybridge"},
}};

/** @return @p text with every byte but the unreserved ones of RFC 3986 as %XX, for a query of a URL. */
std::string percent_encoded(std::string_view text)
{
    std::string out;
    out.reserve(text.size() * 3);
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(c);
        } else {
            out += std::format("%{:02X}", byte);
        }
    }
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::span<const ProjectLink> mne::project_links() noexcept
{
    return kLinks;
}

//=============================================================================================================

const ProjectLink* mne::find_project_link(std::string_view id) noexcept
{
    const auto found = std::ranges::find(kLinks, id, &ProjectLink::id);
    return found == kLinks.end() ? nullptr : &*found;
}

//=============================================================================================================

const ComponentLinks* mne::find_component_links(std::string_view id) noexcept
{
    const auto found = std::ranges::find(kComponents, id, &ComponentLinks::id);
    return found == kComponents.end() ? nullptr : &*found;
}

//=============================================================================================================

std::string mne::build_platform()
{
#if defined(__aarch64__) || defined(_M_ARM64)
    constexpr std::string_view kArchitecture = "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    constexpr std::string_view kArchitecture = "x86_64";
#elif defined(__EMSCRIPTEN__)
    constexpr std::string_view kArchitecture = "wasm";
#else
    constexpr std::string_view kArchitecture = "unknown";
#endif
#if defined(_WIN32)
    // The version Windows reports to every program regardless of its manifest
    std::string version;
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"); ntdll != nullptr) {
        using RtlGetVersion = LONG(WINAPI*)(OSVERSIONINFOW*);
        if (const auto get = reinterpret_cast<RtlGetVersion>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion"))); get != nullptr) {
            OSVERSIONINFOW info{};
            info.dwOSVersionInfoSize = sizeof(info);
            if (get(&info) == 0) {
                version = std::format(" {}.{} (build {})", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber);
            }
        }
    }
    return std::format("Windows{} ({})", version, kArchitecture);
#elif defined(__EMSCRIPTEN__)
    return std::format("WebAssembly ({})", kArchitecture);
#else
    struct utsname name{};
    if (uname(&name) != 0) {
#if defined(__APPLE__)
        return std::format("macOS ({})", kArchitecture);
#else
        return std::format("Linux ({})", kArchitecture);
#endif
    }
#if defined(__APPLE__)
    // The version people know, e.g. "15.2"; Darwin's own only if macOS does not say
    std::array<char, 64> product{};
    std::size_t size = product.size();
    if (sysctlbyname("kern.osproductversion", product.data(), &size, nullptr, 0) == 0 && size > 1) {
        return std::format("macOS {} ({})", std::string_view(product.data(), size - 1), kArchitecture);
    }
    return std::format("macOS, Darwin {} ({})", static_cast<const char*>(name.release), kArchitecture);
#else
    return std::format("{} {} ({})", static_cast<const char*>(name.sysname), static_cast<const char*>(name.release), kArchitecture);
#endif
#endif
}

//=============================================================================================================

std::string mne::diagnostic_text(const DiagnosticFacts& facts)
{
    const std::array<std::pair<std::string_view, const std::string*>, 9> rows{{{"Application", &facts.application},
                                                                               {"Version", &facts.version},
                                                                               {"Commit", &facts.commit},
                                                                               {"Built", &facts.built},
                                                                               {"Platform", &facts.platform},
                                                                               {"Backend", &facts.backend},
                                                                               {"Channel", &facts.channel},
                                                                               {"Installation", &facts.installation},
                                                                               {"Location", &facts.location}}};
    std::string text;
    for (const auto& [name, value] : rows) {
        if (!value->empty()) {
            text += std::format("{}: {}\n", name, *value);
        }
    }
    return text;
}

//=============================================================================================================

std::string mne::new_issue_url(const DiagnosticFacts& facts)
{
    // The location stays out: a folder may name the person
    DiagnosticFacts shared = facts;
    shared.location.clear();
    const std::string body = std::format("**What happened**\n\n\n**What you expected**\n\n\n**Steps to reproduce**\n\n1. \n\n**Environment**\n\n```\n{}```\n",
                                         diagnostic_text(shared));
    return std::format("{}?body={}", kIssues, percent_encoded(body));
}
