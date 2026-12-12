//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fake_window_host.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A WorkbenchHost without a toolkit for the tests of undocked tiles (T18.12, D61): windows with a
 *           screen, a position and a size, screens that can be disconnected, the user closing a window, and
 *           posted tasks run when the test says so.
 *
 * @code
 * mne::test::FakeWindowHost host;
 * const mne::test::HostConnection connection(frame.window_layout(), host);
 * MNE_VERIFY(frame.window_layout().undock("brain"));
 * host.user_closes(host.detached_tile_window("brain"));
 * host.run_posted();
 * @endcode
 */

#ifndef MNE_TESTS_FAKE_WINDOW_HOST_H
#define MNE_TESTS_FAKE_WINDOW_HOST_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/host/render_surface.h>
#include <mne/viz/workbench/window_layout.h>
#include <mne/viz/workbench/workbench_host.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::test
//=============================================================================================================

namespace mne::test
{

//=============================================================================================================
/**
 * A host whose windows are records: the client each shows, its title and where it lies. Two screens by default,
 * "Built-in Display" and "DELL U2720Q".
 *
 * @since 3.0.0
 */
class FakeWindowHost : public mne::viz::WorkbenchHost
{
public:
    /** The surface of a window: counts the frames its client asks for. */
    struct Surface : public mne::viz::RenderSurface
    {
        void request_update() override
        {
            ++updates;
        }

        std::int64_t now_ms() const override
        {
            return 0;
        }

        int updates = 0;
    };

    /** A window of open_window(). */
    struct Window
    {
        mne::viz::RenderSurfaceClient* client = nullptr;
        std::string title;
        mne::viz::WindowPlacement placement;
        std::unique_ptr<Surface> surface;
    };

    FakeWindowHost()
    : connected{"Built-in Display", "DELL U2720Q"}
    {
    }

    ~FakeWindowHost() override
    {
        for (auto& [id, window] : windows) {
            if (window.client) {
                window.client->attach(nullptr);
            }
        }
    }

    FakeWindowHost(const FakeWindowHost&) = delete;
    FakeWindowHost& operator=(const FakeWindowHost&) = delete;
    FakeWindowHost(FakeWindowHost&&) = delete;
    FakeWindowHost& operator=(FakeWindowHost&&) = delete;

    bool is_open() const override
    {
        return true;
    }

    const std::string& error() const override
    {
        return m_error;
    }

    std::string renderer_name() const override
    {
        return "fake";
    }

    bool native_menus() const override
    {
        return false;
    }

    void set_menus(const std::vector<mne::viz::MenuItemDescription>& /*menus*/) override
    {
    }

    int run(mne::viz::RenderSurfaceClient& /*root*/, const std::function<void(std::int64_t now_ms)>& /*tick*/) override
    {
        return 0;
    }

    void close() override
    {
    }

    /** Opens a window on the first screen, 80 by 60 from its corner, as a toolkit would. */
    int open_window(mne::viz::RenderSurfaceClient& client, const std::string& title, int width, int height) override
    {
        if (refuse_windows) {
            return 0;
        }
        const int id = m_next++;
        Window& window = windows[id];
        window.client = &client;
        window.title = title;
        window.placement = mne::viz::WindowPlacement{connected.empty() ? std::string() : connected.front(), 80, 60, width, height};
        window.surface = std::make_unique<Surface>();
        client.attach(window.surface.get());
        return id;
    }

    void close_window(int id) override
    {
        const auto it = windows.find(id);
        if (it == windows.end()) {
            return;
        }
        if (it->second.client) {
            it->second.client->attach(nullptr);
        }
        m_closed[id] = it->second.placement;
        windows.erase(it);
    }

    std::vector<std::string> screens() const override
    {
        return connected;
    }

    std::optional<mne::viz::WindowPlacement> window_placement(int id) const override
    {
        if (const auto it = windows.find(id); it != windows.end()) {
            return it->second.placement;
        }
        const auto closed = m_closed.find(id);
        return closed == m_closed.end() ? std::nullopt : std::optional<mne::viz::WindowPlacement>(closed->second);
    }

    bool place_window(int id, const mne::viz::WindowPlacement& placement) override
    {
        const auto it = windows.find(id);
        const bool known = std::ranges::find(connected, placement.screen) != connected.end();
        if (it == windows.end() || !known) {
            return false;
        }
        it->second.placement = placement;
        return true;
    }

    /** Keeps the task until run_posted(), as a toolkit runs it after the current event. */
    void post(std::function<void()> task) override
    {
        m_posted.push_back(std::move(task));
    }

    double last_frame_ms() const override
    {
        return 1.0;
    }

    std::int64_t frame_count() const override
    {
        return 0;
    }

    /** Runs the posted tasks, also those they post. */
    void run_posted()
    {
        while (!m_posted.empty()) {
            std::vector<std::function<void()>> tasks;
            tasks.swap(m_posted);
            for (const std::function<void()>& task : tasks) {
                task();
            }
        }
    }

    /** The person moves a window, e.g. onto the other screen. */
    void move(int id, const mne::viz::WindowPlacement& placement)
    {
        if (const auto it = windows.find(id); it != windows.end()) {
            it->second.placement = placement;
        }
    }

    /** The person closes a window with its close button. */
    void user_closes(int id)
    {
        const auto it = windows.find(id);
        if (it == windows.end()) {
            return;
        }
        if (it->second.client) {
            it->second.client->attach(nullptr);
        }
        m_closed[id] = it->second.placement;
        windows.erase(it);
        window_closed(id);
    }

    /** @return The window showing @p client, or 0. */
    int window_of(const mne::viz::RenderSurfaceClient* client) const
    {
        for (const auto& [id, window] : windows) {
            if (window.client == client) {
                return id;
            }
        }
        return 0;
    }

    std::vector<std::string> connected;
    std::map<int, Window> windows;
    bool refuse_windows = false;

private:
    std::string m_error;
    std::map<int, mne::viz::WindowPlacement> m_closed;
    std::vector<std::function<void()>> m_posted;
    int m_next = 1;
};

//=============================================================================================================
/**
 * Connects a host to the layout of a window while it lives (WindowLayout::set_host()) and disconnects it before the
 * host goes, also when a check returns early.
 *
 * @since 3.0.0
 */
class HostConnection
{
public:
    HostConnection(mne::viz::WindowLayout& layout, mne::viz::WorkbenchHost& host)
    : m_layout(layout)
    {
        m_layout.set_host(&host);
    }

    ~HostConnection()
    {
        m_layout.set_host(nullptr);
    }

    HostConnection(const HostConnection&) = delete;
    HostConnection& operator=(const HostConnection&) = delete;
    HostConnection(HostConnection&&) = delete;
    HostConnection& operator=(HostConnection&&) = delete;

private:
    mne::viz::WindowLayout& m_layout;
};

} // namespace mne::test

#endif // MNE_TESTS_FAKE_WINDOW_HOST_H
