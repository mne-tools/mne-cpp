//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_window_private.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Parts of ScanWindow shared by its source files: the root view with the drawn menu bar, the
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
