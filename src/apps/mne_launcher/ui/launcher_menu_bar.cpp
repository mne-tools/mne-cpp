//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_menu_bar.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherMenuBar: MNE-CPP's icon in the menu bar or the tray while the window is open.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_menu_bar.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

// The images of the icon compiled in by mne_embed_resource() (ui/CMakeLists.txt): mne_base reads RGB PNGs, so the
// coverage comes in a second, grey PNG (scripts/packaging/make_launcher_icons.py)
namespace mne
{
std::span<const std::uint8_t> launcher_menubar_mask_png();
std::span<const std::uint8_t> launcher_tray_png();
std::span<const std::uint8_t> launcher_tray_mask_png();
} // namespace mne

namespace
{

constexpr viz::Color kBadge{0, 100, 140}; // the accent of the logo (ThemeAccent::Logo)

/** The coverage of a disc of radius @p r around (@p cx, @p cy) in pixel (@p x, @p y), with 4 x 4 samples. */
double disc(int x, int y, double cx, double cy, double r)
{
    int hits = 0;
    for (int sy = 0; sy < 4; ++sy) {
        for (int sx = 0; sx < 4; ++sx) {
            const double px = x + (sx + 0.5) / 4.0 - cx;
            const double py = y + (sy + 0.5) / 4.0 - cy;
            hits += px * px + py * py <= r * r ? 1 : 0;
        }
    }
    return hits / 16.0;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

bool mne::launcher_tray_monochrome() noexcept
{
#if defined(__APPLE__)
    return true;
#else
    return false;
#endif
}

//=============================================================================================================

viz::Image mne::launcher_tray_image(bool badge, bool monochrome)
{
    const Expected<RasterImage> mask = RasterImage::decode_png(monochrome ? launcher_menubar_mask_png() : launcher_tray_mask_png());
    const Expected<RasterImage> colour = RasterImage::decode_png(launcher_tray_png());
    if (!mask || !colour) {
        return {};
    }
    const int side = mask->width();
    viz::Image image = viz::Image::transparent(side, mask->height());
    // The dot in the upper right corner, cut out of the icon by a ring
    const double cx = side * 0.82;
    const double cy = side * 0.18;
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            double a = mask->pixel(x, y).r / 255.0;
            double r = 0.0;
            double g = 0.0;
            double b = 0.0;
            if (!monochrome && a > 0.0) {
                // The colour was composed on white: taken off again
                const RGB c = colour->pixel(x, y);
                r = std::clamp((c.r - (1.0 - a) * 255.0) / a, 0.0, 255.0);
                g = std::clamp((c.g - (1.0 - a) * 255.0) / a, 0.0, 255.0);
                b = std::clamp((c.b - (1.0 - a) * 255.0) / a, 0.0, 255.0);
            }
            if (badge) {
                const double ring = disc(x, y, cx, cy, side * 0.17);
                const double dot = disc(x, y, cx, cy, side * 0.12);
                if (monochrome) {
                    a = a * (1.0 - ring) + dot;
                } else if (const double covered = a * (1.0 - ring) + ring; covered > 0.0) {
                    // The accent of the logo in a white ring, composed premultiplied
                    r = (r * a * (1.0 - ring) + 255.0 * (ring - dot) + kBadge.r * dot) / covered;
                    g = (g * a * (1.0 - ring) + 255.0 * (ring - dot) + kBadge.g * dot) / covered;
                    b = (b * a * (1.0 - ring) + 255.0 * (ring - dot) + kBadge.b * dot) / covered;
                    a = covered;
                }
            }
            if (a > 0.0) {
                image.set_pixel(x, y,
                                viz::Color{static_cast<std::uint8_t>(std::lround(r)), static_cast<std::uint8_t>(std::lround(g)), static_cast<std::uint8_t>(std::lround(b)),
                                           static_cast<std::uint8_t>(std::lround(std::min(a, 1.0) * 255.0))});
            }
        }
    }
    return image;
}

//=============================================================================================================

viz::TrayIconOptions mne::launcher_tray_options(const LauncherMenuState& state)
{
    viz::TrayIconOptions options;
    options.tooltip = launcher_tooltip(state);
    options.monochrome = launcher_tray_monochrome();
    options.icon = launcher_tray_image(state.updates > 0 || !state.self_update.empty(), options.monochrome);
    for (const BackgroundMenuItem& item : launcher_menu(state)) {
        options.menu.push_back(viz::TrayMenuItem{.id = item.id, .label = item.label, .enabled = item.enabled});
    }
    return options;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

LauncherMenuBar::LauncherMenuBar(std::span<const viz::TrayBackend> trays, std::shared_ptr<const LauncherBackgroundControl> background, Choose choose)
: m_trays(trays.begin(), trays.end())
, m_background(std::move(background))
, m_choose(std::move(choose))
{
}

//=============================================================================================================

LauncherMenuBar::~LauncherMenuBar() = default;

//=============================================================================================================

bool LauncherMenuBar::background_runs() const
{
    return m_background && LauncherBackgroundState::read(m_background->state_file).running();
}

//=============================================================================================================

void LauncherMenuBar::show()
{
    const viz::TrayIconOptions options = launcher_tray_options(m_state);
    for (const viz::TrayBackend& backend : m_trays) {
        if (backend.make != nullptr && (m_icon = backend.make(options))) {
            m_menu = launcher_menu(m_state);
            return;
        }
    }
}

//=============================================================================================================

void LauncherMenuBar::set_state(LauncherMenuState state)
{
    m_state = std::move(state);
    if (!m_icon) {
        return;
    }
    // An open menu closes when its entries are replaced: only when they change
    const viz::TrayIconOptions options = launcher_tray_options(m_state);
    std::vector<BackgroundMenuItem> menu = launcher_menu(m_state);
    const auto same = [](const BackgroundMenuItem& a, const BackgroundMenuItem& b) {
        return a.id == b.id && a.label == b.label && a.enabled == b.enabled;
    };
    if (!std::ranges::equal(menu, m_menu, same)) {
        m_icon->set_menu(options.menu);
        m_icon->set_icon(options.icon);
        m_menu = std::move(menu);
    }
    m_icon->set_tooltip(options.tooltip);
}

//=============================================================================================================

void LauncherMenuBar::update(std::int64_t now_ms)
{
    if (m_looked == std::numeric_limits<std::int64_t>::min() || now_ms - m_looked >= 1000) {
        m_looked = now_ms;
        const bool background = background_runs();
        if (background && m_icon) {
            m_icon.reset();
        } else if (!background && !m_icon) {
            show();
        }
    }
    while (m_icon) {
        const std::optional<std::string> chosen = m_icon->wait(std::chrono::milliseconds{0});
        if (!chosen) {
            break;
        }
        m_choose(*chosen);
    }
}

//=============================================================================================================

bool LauncherMenuBar::shown() const noexcept
{
    return m_icon != nullptr;
}

//=============================================================================================================

void LauncherMenuBar::show_windows()
{
    if (m_icon) {
        m_icon->show_windows();
    }
}

//=============================================================================================================

bool LauncherMenuBar::leave()
{
    if (!m_icon) {
        return false;
    }
    // Never two icons: this one goes before the background process shows its own
    m_icon.reset();
    if (!m_background || background_runs() || !LauncherBackgroundSettings::read(m_background->settings_file, m_background->policy_files).enabled) {
        return false;
    }
    const Expected<std::int64_t> started = m_background->start ? m_background->start(m_background->program, m_background->arguments)
                                                               : start_detached_process(m_background->program, m_background->arguments);
    return started.has_value();
}
