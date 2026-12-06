//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_window_private.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Parts of ScanWindow shared by its source files: the root view with the drawn application menu, the
 *           description of a tile, the generated form of a node, and formatting helpers.
 */

#ifndef MNE_SCAN_WINDOW_PRIVATE_H
#define MNE_SCAN_WINDOW_PRIVATE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_window.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The client a host without native menus shows: the shell, and the application menu drawn over it when the
 * brand in the top bar is clicked.
 *
 * @since 3.0.0
 */
class ScanWindow::RootView : public viz::RenderSurfaceClient
{
public:
    /** @param[in] window    The window. @since 3.0.0 */
    explicit RootView(ScanWindow& window);
    ~RootView() override;
    RootView(const RootView&) = delete;
    RootView& operator=(const RootView&) = delete;

    /** @return Whether the last frame had no damage. @since 3.0.0 */
    [[nodiscard]] bool unchanged() const
    {
        return m_unchanged;
    }

    /** Opens the application menu below the brand. @since 3.0.0 */
    void open_menu();

    /** @return Whether the application menu is open. @since 3.0.0 */
    [[nodiscard]] bool menu_open() const
    {
        return m_menu.is_open();
    }

    void attach(viz::RenderSurface* surface) override;
    void resize(const viz::RenderSurfaceSize& size) override;
    bool handle_pointer(const viz::PointerEvent& event) override;
    bool handle_wheel(const viz::WheelEvent& event) override;
    bool handle_key(const viz::KeyEvent& event) override;
    bool handle_text_editing(const viz::TextEditingEvent& event) override;
    bool tick(std::int64_t now_ms) override;
    void set_text_metrics(const viz::TextMetrics* metrics) override;
    std::string tooltip(double x, double y) const override;
    viz::GPUFrame frame(const viz::GPUFrameTarget& target) override;
    const viz::GPUResources& resources() const override;

private:
    [[nodiscard]] viz::Rect brand_rect() const;
    void request();

    ScanWindow& m_window;
    viz::EmbeddedSurface m_embedded;
    viz::SurfaceCompositor m_compositor;
    viz::PopupMenu m_menu;
    viz::ApproximateTextMetrics m_approximate;
    const viz::TextMetrics* m_metrics = &m_approximate;
    double m_width = 0.0;
    double m_height = 0.0;
    std::uint64_t m_revision = 1;
    bool m_unchanged = false;
};

//=============================================================================================================
/**
 * @brief A tile to open: the view it shows and where it goes.
 *
 * @since 3.0.0
 */
struct ScanWindow::TileSpec
{
    std::string id;                            /**< Tile id. */
    std::string kind;                          /**< View kind, e.g. "traces", "evoked". */
    std::string target;                        /**< Tile it is placed next to; empty for the whole layout. */
    viz::DockSide side = viz::DockSide::Right; /**< Where. */
    int condition = 0;                         /**< Condition of an evoked view. */
    int view_kind = 0;                         /**< The tile's view kind (switcher). */
};

//=============================================================================================================
/**
 * @brief The generated controls of a node or a device: its form, the view in the inspector or a tile, and the
 * registry prefix of its live entries.
 *
 * @since 3.0.0
 */
struct ScanWindow::NodeForm
{
    std::string prefix;                      /**< "pipeline/<node>/" or "devices/<device>/". */
    std::unique_ptr<viz::SettingsForm> form; /**< The controls. */
    std::unique_ptr<viz::FormView> view;     /**< Their view. */
    std::vector<std::string> ids;            /**< Live entries shown. */
};

//=============================================================================================================
/**
 * @param[in] theme      The window's theme.
 * @param[in] inspector  Whether the form lies in the inspector (on the surface) or in a tile (on a sunken well).
 *
 * @return The theme of a generated form.
 *
 * @since 3.0.0
 */
viz::Theme scan_panel_theme(const viz::Theme& theme, bool inspector);

/** @param[in] seconds   A duration. @return It as "hh:mm:ss". @since 3.0.0 */
std::string scan_clock_text(double seconds);

/** @param[in] bytes     A size. @return It as "1.84 GB". @since 3.0.0 */
std::string scan_bytes_text(double bytes);

//=============================================================================================================
/** @return The recently loaded setups, newest first, from <settings>/mne_scan/recent.json. @since 3.0.0 */
std::vector<std::string> scan_read_recent_setups();

/** @param[in] files     Recent setups, newest first, written to <settings>/mne_scan/recent.json. @since 3.0.0 */
void scan_write_recent_setups(const std::vector<std::string>& files);

//=============================================================================================================
/**
 * @param[in] uri   The URI of a source, e.g. "fiff:///data/sub-01/run_raw.fif?realtime=1".
 *
 * @return What the window shows of it: the scheme and the file name ("fiff://run_raw.fif") for a URI with a path, so
 *         no local folder appears on screen; the URI as it is otherwise ("synthetic://?eeg=32").
 *
 * @since 3.0.0
 */
std::string scan_source_label(std::string_view uri);

//=============================================================================================================
/**
 * @param[in] setup     A setup of an MNA project, as JSON.
 *
 * @return The modality the setup acquires, from its sources and nodes, as ScanWindow::modality() names it: "mri",
 *         "rtfmri", "fnirs", "fus", "hpi", "meg" or "eeg".
 *
 * @since 3.0.0
 */
std::string scan_setup_modality(const JSONObject& setup);

//=============================================================================================================
/**
 * @param[in] file  An MNA project.
 *
 * @return Its entry on the welcome screen: the setup's name and description, the modalities as tags, the time the
 *         file was changed.
 *
 * @since 3.0.0
 */
viz::RecentSetup scan_describe_setup(const std::string& file);

} // namespace mne

#endif // MNE_SCAN_WINDOW_PRIVATE_H
