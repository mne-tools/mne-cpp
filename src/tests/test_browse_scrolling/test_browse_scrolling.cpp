//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_browse_scrolling.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MNE Browse moving through the MNE sample data as a person does - a jump to 240 s through the overview bar,
 *           the wheel and the scroll bar back to the start, pages forward through the whole file, a drag through the
 *           overview end to end - with the time the window's thread spends on every frame.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <browse_commands.h>
#include <browse_sample_cache.h>
#include <browse_session.h>
#include <browse_window.h>

#include <mne/base/json.h>
#include <mne/base/temporary_directory.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/gpu/gpu_frame.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/trace_browser_client.h>
#include <mne/viz/views/input_event.h>
#include <mne/viz/views/trace_browser.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

double now_ms()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** What the window's thread did in a part of the walk. */
struct Phase
{
    std::string name;
    std::vector<double> frames; // ms per frame, the input event of the frame included
    int unloaded = 0;           // frames that showed samples not there yet
    std::uint64_t computedNow = 0;
};

double percentile(std::vector<double> values, double p)
{
    if (values.empty()) {
        return 0.0;
    }
    std::ranges::sort(values);
    return values[std::min(values.size() - 1, static_cast<std::size_t>(std::ceil(p * static_cast<double>(values.size()))) - 1)];
}

/**
 * Drives the window as its host does: an input event, then a frame (the animations ticked, the posted tasks run, the
 * traces' frame built at a device pixel ratio of 2), every 16 ms in real time, so that the threads of the window
 * compute meanwhile as they would.
 */
class Walk
{
public:
    Walk(ApplicationFrame& frame, BrowseWindow& window, BrowseSession& session)
    : m_frame(frame)
    , m_window(window)
    , m_session(session)
    , m_client(window.traces().client())
    {
        RenderSurfaceSize size;
        size.width = size.pixel_width = 1000;
        size.height = size.pixel_height = 700;
        m_client.resize(size);
        m_target.pixel_width = 2 * size.width;
        m_target.pixel_height = 2 * size.height;
        m_target.device_pixel_ratio = 2.0;
    }

    void begin(const std::string& name)
    {
        m_phases.push_back(Phase{name, {}, 0, m_window.traces().sample_cache().computed_now()});
    }

    /** One frame with @p event before it. */
    void frame(const std::function<void()>& event = {})
    {
        const double start = now_ms();
        if (event) {
            event();
        }
        const double a = now_ms();
        m_clock += 16;
        m_client.tick(m_clock);
        const double b = now_ms();
        m_frame.update(m_clock);
        const double c = now_ms();
        [[maybe_unused]] const GPUFrame drawn = m_client.frame(m_target);
        const double took = now_ms() - start;
        if (took > 16.0 && std::getenv("MNE_TEST_SLOW_FRAMES") != nullptr) { // NOLINT(concurrency-mt-unsafe): read-only
            std::fprintf(stderr, "slow frame: event %.1f ms, tick %.1f ms, posted tasks %.1f ms, frame %.1f ms\n", a - start, b - a, c - b, now_ms() - c);
        }
        Phase& phase = m_phases.back();
        phase.frames.push_back(took);
        const auto [loadedFirst, loadedLast] = m_window.traces().loaded();
        const int shown = m_client.first_visible_sample();
        const int last = std::min(shown + m_client.visible_sample_count() - 1, m_session.last_sample());
        const bool coming = shown < loadedFirst || last > loadedLast;
        phase.unloaded += coming ? 1 : 0;
        if (coming && !m_standInSaved && FigureWriter::enabled()) {
            // Where the samples are still coming, the overview of the recording stands in for them
            SoftwareRenderer renderer;
            FigureWriter::save(renderer.render(m_client.frame(m_target), m_client.resources()), "browse_samples_coming",
                               "MNE Browse: the overview stands in for the samples still coming");
            m_standInSaved = true;
        }
        std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(std::max(0.0, 16.0 - took)));
    }

    void frames(int count)
    {
        for (int k = 0; k < count; ++k) {
            frame();
        }
    }

    PointerEvent pointer(PointerEvent::Type type, double x, double y) const
    {
        PointerEvent e;
        e.type = type;
        e.x = x;
        e.y = y;
        e.button = type == PointerEvent::Type::Move ? MouseButton::None : MouseButton::Left;
        e.buttons = type == PointerEvent::Type::Release ? MouseButtons::None : MouseButtons::Left;
        e.timestamp_ms = m_clock;
        return e;
    }

    /** @return The x of the overview bar where a click shows @p seconds at the left edge. */
    double overview_x(double seconds) const
    {
        const Rect& bar = m_client.layout().overview;
        const double fraction = (seconds * m_session.sfreq() + m_client.visible_sample_count() * 0.5) / (m_session.last_sample() - m_session.first_sample());
        return bar.x + bar.width * fraction;
    }

    double shown_seconds() const
    {
        return (m_client.first_visible_sample() - m_session.first_sample()) / m_session.sfreq();
    }

    /** @return The parts of the walk. */
    const std::vector<Phase>& phases() const
    {
        return m_phases;
    }

    /** Ends a part of the walk and prints what the window's thread did in it. */
    void close_phase()
    {
        Phase& phase = m_phases.back();
        phase.computedNow = m_window.traces().sample_cache().computed_now() - phase.computedNow;
        std::printf("%-22s %4zu frames: p50 %5.1f ms, p99 %5.1f ms, max %5.1f ms; %3d frames with samples still coming; %llu blocks computed on the "
                    "window's thread\n",
                    phase.name.c_str(), phase.frames.size(), percentile(phase.frames, 0.5), percentile(phase.frames, 0.99), percentile(phase.frames, 1.0),
                    phase.unloaded, static_cast<unsigned long long>(phase.computedNow));
        std::fflush(stdout);
    }

    TraceBrowserClient& client()
    {
        return m_client;
    }

private:
    ApplicationFrame& m_frame;
    BrowseWindow& m_window;
    BrowseSession& m_session;
    TraceBrowserClient& m_client;
    GPUFrameTarget m_target;
    std::int64_t m_clock = 1'000'000;
    std::vector<Phase> m_phases;
    bool m_standInSaved = false;
};

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const TemporaryDirectory dir("test_browse_scrolling");
    Application application(browse_application_description(), dir.path() / "settings");
    BrowseSession session;
    BrowseCommands commands(application, session);
    std::unique_ptr<BrowseWindow> owner;
    ApplicationFrame frame(application, ApplicationFrame::Options{});
    owner = std::make_unique<BrowseWindow>(frame, application, session, commands);
    BrowseWindow& window = *owner;
    frame.start();
    frame.update(static_cast<std::int64_t>(now_ms()));
    const double opening = now_ms();
    CHECK(window.chrome_command("welcome.preset.sample") && session.is_open());
    if (!session.is_open()) {
        std::fprintf(stderr, "the MNE sample data are not there\n");
        return 1;
    }
    std::printf("opening sample_audvis_raw.fif: %.0f ms\n", now_ms() - opening);
    const BrowseSampleCache& cache = window.traces().sample_cache();
    std::printf("sample cache: at most %.0f MiB, blocks of %d samples, %d windows ahead and %d behind\n", static_cast<double>(cache.max_bytes()) / (1 << 20),
                BrowseSampleCache::block_samples, BrowseSampleCache::ahead_windows, BrowseSampleCache::behind_windows);

    Walk walk(frame, window, session);
    TraceBrowserClient& client = walk.client();
    // The overview of the whole recording is computed first, as after opening a file
    walk.begin("open");
    for (int k = 0; k < 600 && !window.traces().overview_ready(); ++k) {
        walk.frame();
    }
    CHECK(window.traces().overview_ready());
    walk.frames(30);
    walk.close_phase();

    // A click on the overview bar at 240 s glides there
    walk.begin("jump to 240 s");
    const Rect overview = client.layout().overview;
    const double y = overview.y + overview.height / 2.0;
    walk.frame([&]() {
        client.handle_pointer(walk.pointer(PointerEvent::Type::Press, walk.overview_x(240.0), y));
        client.handle_pointer(walk.pointer(PointerEvent::Type::Release, walk.overview_x(240.0), y));
    });
    walk.frames(30);
    CHECK(std::abs(walk.shown_seconds() - 240.0) < 0.01 && std::abs(session.view().start - walk.shown_seconds()) < 0.01);
    walk.close_phase();

    // The wheel over the time axis back to 120 s, a notch every 50 ms
    walk.begin("wheel back to 120 s");
    WheelEvent wheel;
    wheel.x = client.layout().ruler.x + 300.0;
    wheel.y = client.layout().ruler.y + 5.0;
    wheel.angle_delta_y = 120.0;
    for (int notch = 0; notch < 400 && walk.shown_seconds() > 120.0; ++notch) {
        walk.frame([&]() { client.handle_wheel(wheel); });
        walk.frames(2);
    }
    walk.frames(20);
    CHECK(walk.shown_seconds() <= 120.0 && std::abs(session.view().start - walk.shown_seconds()) < 0.01);
    walk.close_phase();

    // The time scroll bar's track left of the thumb pages back to the start, a click every 200 ms
    walk.begin("scroll bar back to 0 s");
    const Rect track = client.layout().time_scrollbar;
    for (int click = 0; click < 60 && client.first_visible_sample() > session.first_sample(); ++click) {
        walk.frame([&]() {
            client.handle_pointer(walk.pointer(PointerEvent::Type::Press, track.x + 2.0, track.y + track.height / 2.0));
            client.handle_pointer(walk.pointer(PointerEvent::Type::Release, track.x + 2.0, track.y + track.height / 2.0));
        });
        walk.frames(11);
    }
    // The last fraction of a page under the thumb: a notch of the wheel
    for (int notch = 0; notch < 20 && client.first_visible_sample() > session.first_sample(); ++notch) {
        walk.frame([&]() { client.handle_wheel(wheel); });
        walk.frames(10);
    }
    walk.frames(20);
    CHECK(client.first_visible_sample() == session.first_sample() && session.view().start == 0.0);
    walk.close_phase();

    // Page Down through the whole file, a page every 250 ms
    walk.begin("pages to the end");
    int pages = 0;
    for (; pages < 60 && session.view().start + session.view().duration < session.samples() / session.sfreq() - 1e-3; ++pages) {
        walk.frame([&]() { frame.trigger("browse.page.next"); });
        walk.frames(14);
    }
    CHECK(pages >= 27 && client.first_visible_sample() + client.visible_sample_count() - 1 >= session.last_sample() - 1);
    walk.close_phase();

    // A drag through the overview bar from the start to the end in 2 s
    CHECK(application.run("browse.view", JSONObject{{"start", 0.0}, {"duration", 10.0}}).has_value());
    walk.frames(30);
    walk.begin("drag end to end");
    const double from = overview.x + 2.0;
    const double to = overview.right() - 2.0;
    walk.frame([&]() { client.handle_pointer(walk.pointer(PointerEvent::Type::Press, from, y)); });
    for (int move = 1; move <= 120; ++move) {
        walk.frame([&]() { client.handle_pointer(walk.pointer(PointerEvent::Type::Move, from + (to - from) * move / 120.0, y)); });
    }
    walk.frame([&]() { client.handle_pointer(walk.pointer(PointerEvent::Type::Release, to, y)); });
    walk.frames(30);
    CHECK(client.first_visible_sample() + client.visible_sample_count() - 1 >= session.last_sample() - 1);
    walk.close_phase();

    // The window's thread computed no samples while the person moved: the cache had them or they came later; the
    // cache stays within its bound
    const std::vector<Phase>& phases = walk.phases();
    for (std::size_t k = 1; k < phases.size(); ++k) {
        CHECK(phases[k].computedNow == 0);
        if (phases[k].computedNow != 0) {
            std::fprintf(stderr, "%s: %llu blocks computed on the window's thread\n", phases[k].name.c_str(), static_cast<unsigned long long>(phases[k].computedNow));
        }
    }
    CHECK(cache.bytes() <= cache.max_bytes() && cache.block_count() > 0);
    std::printf("sample cache: %d blocks, %.0f MiB\n", cache.block_count(), static_cast<double>(cache.bytes()) / (1 << 20));

    // The samples shown are those of the session
    const TraceSource* source = client.source();
    const int first = client.first_visible_sample();
    const Eigen::MatrixXd samples = session.segment(first, first + client.visible_sample_count() - 1);
    double worst = 0.0;
    for (int ch = 0; source != nullptr && ch < static_cast<int>(samples.rows()); ch += 5) {
        for (int s = 0; s < samples.cols(); s += 11) {
            worst = std::max(worst, std::abs(source->value_at(ch, first + s) - samples(ch, s)) / std::max(std::abs(samples(ch, s)), 1e-30));
        }
    }
    CHECK(source != nullptr && worst < 1e-6);

    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_browse_scrolling: all checks passed\n");
    return 0;
}
