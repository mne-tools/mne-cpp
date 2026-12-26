//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_repository.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A repository of MNE Launcher for tests (archives, a manifest signed with a key made at test time) and a
 *           loopback HTTP server with byte ranges that can cut a transfer short.
 */

#ifndef MNE_TESTS_LAUNCHER_REPOSITORY_H
#define MNE_TESTS_LAUNCHER_REPOSITORY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "tar_writer.h"
#include <mne/base/byte_stream.h>
#include <mne/base/ed25519.h>
#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/engine/launcher/component_manifest.h>
#include <mne/engine/launcher/install_layout.h>
#include <mne/network/tcp_server.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::test
//=============================================================================================================

namespace mne::test
{

/** @return A new random private key: the test key, made at test time and never stored. */
inline Ed25519Seed make_test_key()
{
    std::random_device device;
    Ed25519Seed seed{};
    for (std::byte& b : seed) {
        b = static_cast<std::byte>(device() & 0xffU);
    }
    return seed;
}

/** @return The public half of @p seed as a trusted key. */
inline TrustedKey trusted(const Ed25519Seed& seed)
{
    const Ed25519PublicKey key = ed25519_public_key(seed);
    return TrustedKey{.id = launcher_key_id(key), .key = key, .source = "test"};
}

/** A synthetic UBM release: two tiny files, never any published weights or licence records. */
inline JSONObject ubm_metadata(std::string size, const std::string& revision, const std::string& config, const std::string& checkpoint)
{
    const auto bytes = static_cast<std::int64_t>(checkpoint.size());
    const JSONObject lfs{{"size", bytes}, {"sha256", to_hex(SHA256::hash(checkpoint))}};
    const JSONArray files{JSONObject{{"rfilename", "config.json"}, {"size", static_cast<std::int64_t>(config.size())}},
                          JSONObject{{"rfilename", "model.safetensors"}, {"size", bytes}, {"lfs", lfs}}};
    return JSONObject{{"id", "facebook/universal-brain-" + size}, {"sha", revision}, {"gated", false}, {"cardData", JSONObject{{"license", "cc-by-nc-4.0"}}}, {"siblings", files}};
}

/** A component version to publish. */
struct FakeComponent
{
    std::string id;
    std::string version;
    std::string kind = "tool";
    std::vector<std::pair<std::string, std::string>> files{};
    std::vector<std::pair<std::string, std::string>> dependencies{};
    std::vector<std::string> exports{};
    std::vector<std::string> executables{};
    bool suite = false;
    std::string sha256{};                   /**< A SHA-256 to publish instead of the archive's (a tampered download). */
    std::optional<Ed25519Seed> signed_by{}; /**< Signs the archive's SHA-256 with this key. */
    std::string platform{};                 /**< The archive's platform; empty: this one. */
};

/**
 * Writes the archives of @p components into <repo>/archives and the manifest with its signature into <repo>.
 *
 * @return The path of manifest.json.
 */
inline std::filesystem::path publish(const std::filesystem::path& repo, const std::vector<FakeComponent>& components, std::int64_t serial, const Ed25519Seed& seed,
                                     const std::string& channel = "stable", const std::string& min_launcher = "")
{
    std::filesystem::create_directories(repo / "archives");
    JSONArray list;
    for (const FakeComponent& component : components) {
        TarWriter writer;
        for (const auto& [name, content] : component.files) {
            writer.add_file(name, content, name.starts_with("bin/") ? 0755 : 0644);
        }
        const std::string file = std::format("{}-{}.tar.gz", component.id, component.version);
        writer.write(repo / "archives" / file);
        const std::vector<std::byte> bytes = read_file_bytes(repo / "archives" / file).value_or(std::vector<std::byte>{});
        JSONArray dependencies;
        for (const auto& [id, version] : component.dependencies) {
            dependencies.append(JSONObject{{"id", id}, {"version", version}});
        }
        const std::string platform = component.platform.empty() ? std::string(launcher_platform()) : component.platform;
        const JSONObject archive{{"platform", platform},
                                 {"arch", platform == "any" ? std::string("any") : launcher_architecture()},
                                 {"url", "archives/" + file},
                                 {"size", static_cast<std::int64_t>(bytes.size())},
                                 {"sha256", component.sha256.empty() ? to_hex(SHA256::hash(bytes)) : component.sha256}};
        JSONObject signedArchive = archive;
        if (component.signed_by) {
            const SHA256::Digest digest = SHA256::hash(bytes);
            signedArchive.insert("signature", to_base64(ed25519_sign(*component.signed_by, digest)));
        }
        list.append(JSONObject{{"id", component.id},
                               {"name", "Fake " + component.id},
                               {"description", "A component of a test."},
                               {"kind", component.kind},
                               {"version", component.version},
                               {"archives", JSONArray{signedArchive}},
                               {"dependencies", dependencies},
                               {"exports", JSONArray::from_string_list(component.exports)},
                               {"executables", JSONArray::from_string_list(component.executables)},
                               {"suite", component.suite}});
    }
    const JSONObject manifest{{"schema", "mne-cpp.launcher-manifest/1"},
                              {"channel", channel},
                              {"serial", serial},
                              {"published", "2026-12-13T10:00:00Z"},
                              {"min_launcher_version", min_launcher},
                              {"release_notes_url", "https://mne-cpp.github.io/release-notes"},
                              {"components", list}};
    const std::string text = JSONDocument(manifest).to_json();
    std::ignore = write_text_file(repo / "manifest.json", text);
    const std::vector<Ed25519Seed> seeds{seed};
    std::ignore = write_text_file(repo / "manifest.json.sig", sign_manifest(text, seeds));
    return repo / "manifest.json";
}

//=============================================================================================================
/**
 * @brief Serves the files of a folder over HTTP/1.1 on 127.0.0.1 and a free port, one connection at a time, with
 * byte ranges ("Range: bytes=N-"); cut() makes the next transfer of a file stop after some bytes.
 */
class TestHttpServer
{
public:
    explicit TestHttpServer(std::filesystem::path root)
    : m_root(std::move(root))
    {
        auto listening = TCPServer::listen("127.0.0.1", 0);
        if (!listening) {
            return;
        }
        m_server = std::move(*listening);
        m_thread = std::thread([this]() { serve(); });
    }

    ~TestHttpServer()
    {
        m_stop.store(true);
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    TestHttpServer(const TestHttpServer&) = delete;
    TestHttpServer& operator=(const TestHttpServer&) = delete;
    TestHttpServer(TestHttpServer&&) = delete;
    TestHttpServer& operator=(TestHttpServer&&) = delete;

    [[nodiscard]] bool listening() const
    {
        return m_thread.joinable();
    }

    [[nodiscard]] std::string url(const std::string& path) const
    {
        return std::format("http://127.0.0.1:{}/{}", m_server.port(), path);
    }

    /** The next transfer of @p path sends only @p bytes of the body and closes the connection. */
    void cut(const std::string& path, std::size_t bytes)
    {
        const std::scoped_lock lock(m_mutex);
        m_cuts[path] = bytes;
    }

    /** @return Every request so far: "GET /path" and its byte range, if any ("GET /path bytes=10-"). */
    [[nodiscard]] std::vector<std::string> requests() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_requests;
    }

private:
    void serve()
    {
        while (!m_stop.load()) {
            auto client = m_server.accept(std::chrono::milliseconds(100));
            if (!client) {
                continue;
            }
            answer(*client);
            client->close();
        }
    }

    void answer(TCPSocket& client)
    {
        std::string request;
        std::array<std::byte, 4096> buffer{};
        while (request.find("\r\n\r\n") == std::string::npos && request.size() < 65536) {
            auto got = client.read_some(buffer, std::chrono::milliseconds(5000));
            if (!got || *got == 0) {
                return;
            }
            for (std::size_t i = 0; i < *got; ++i) {
                request.push_back(std::to_integer<char>(buffer[i]));
            }
        }
        const std::size_t firstSpace = request.find(' ');
        const std::size_t secondSpace = request.find(' ', firstSpace + 1);
        if (firstSpace == std::string::npos || secondSpace == std::string::npos || secondSpace < firstSpace + 2) {
            return;
        }
        const std::string path = request.substr(firstSpace + 2, secondSpace - firstSpace - 2);
        std::string range;
        const std::string lower = to_lower(request);
        if (const std::size_t at = lower.find("\r\nrange: bytes="); at != std::string::npos) {
            const std::size_t start = at + 15;
            range = request.substr(start, request.find("\r\n", start) - start);
        }
        std::size_t cutAt = std::string::npos;
        {
            const std::scoped_lock lock(m_mutex);
            m_requests.push_back("GET /" + path + (range.empty() ? std::string() : " bytes=" + range));
            if (const auto cut = m_cuts.find(path); cut != m_cuts.end()) {
                cutAt = cut->second;
                m_cuts.erase(cut);
            }
        }
        const auto body = read_file_bytes(m_root / path_from_utf8(path));
        if (!body) {
            send(client, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            return;
        }
        const std::size_t offset = range.empty() ? 0 : static_cast<std::size_t>(to_int(range.substr(0, range.find('-'))).value_or(0));
        if (offset > body->size()) {
            send(client, std::format("HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */{}\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", body->size()));
            return;
        }
        const std::size_t length = body->size() - offset;
        std::string header = range.empty() ? std::string("HTTP/1.1 200 OK\r\n")
                                           : std::format("HTTP/1.1 206 Partial Content\r\nContent-Range: bytes {}-{}/{}\r\n", offset, body->size() - 1, body->size());
        header += std::format("Content-Length: {}\r\nContent-Type: application/octet-stream\r\nConnection: close\r\n\r\n", length);
        send(client, header);
        const std::size_t sent = std::min(length, cutAt);
        std::ignore = client.write(std::span<const std::byte>(*body).subspan(offset, sent), std::chrono::milliseconds(5000));
    }

    static void send(TCPSocket& client, const std::string& text)
    {
        std::ignore = client.write(std::as_bytes(std::span(text)), std::chrono::milliseconds(5000));
    }

    std::filesystem::path m_root;
    TCPServer m_server;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    mutable std::mutex m_mutex;
    std::map<std::string, std::size_t> m_cuts;
    std::vector<std::string> m_requests;
};

} // namespace mne::test

#endif // MNE_TESTS_LAUNCHER_REPOSITORY_H
