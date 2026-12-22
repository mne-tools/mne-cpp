//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_mac_menus.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The menu bar of macOS for SDLHost: the application's menus arranged as Apple's guidelines expect them
 *           (mac_menu_bar(), portable and exported for its tests, which run without AppKit) and shown with AppKit
 *           (MacMenuBarView); internal to mne_viz_sdl.
 */

#ifndef VIZ_SDL_SDL_MAC_MENUS_H
#define VIZ_SDL_SDL_MAC_MENUS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/sdl/viz_sdl_global.h>
#include <mne/viz/workbench/popup_menu.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::sdl::detail
//=============================================================================================================

namespace mne::viz::sdl::detail
{

/**
 * @brief A standard entry of the macOS menus that AppKit carries out, or that stands for a key of the window.
 *
 * @since 3.0.0
 */
enum class MacMenuRole
{
    None,            /**< A command of the application. */
    Services,        /**< The Services submenu of the application menu. */
    Hide,            /**< Hide followed by the application's name (⌘H). */
    HideOthers,      /**< Hide Others (⌥⌘H). */
    ShowAll,         /**< Show All. */
    Cut,             /**< Cut (⌘X) of the focused text field. */
    Copy,            /**< Copy (⌘C) of the focused text field. */
    Paste,           /**< Paste (⌘V) into the focused text field. */
    SelectAll,       /**< Select All (⌘A) of the focused text field. */
    Minimize,        /**< Minimize (⌘M) the key window. */
    Zoom,            /**< Zoom the key window. */
    BringAllToFront, /**< Bring All to Front. */
};

/**
 * @brief What a top-level menu is to AppKit.
 *
 * @since 3.0.0
 */
enum class MacMenuKind
{
    Plain,       /**< A menu of the application, e.g. File or View. */
    Application, /**< The application menu, titled with its name. */
    Window,      /**< The Window menu: AppKit adds the list of windows. */
    Help         /**< The Help menu: macOS adds its search field. */
};

/**
 * @brief The key equivalent of a menu item: a key and the modifiers held with it.
 *
 * @since 3.0.0
 */
struct MacKeyEquivalent
{
    char32_t key = 0;     /**< The character AppKit compares: a lower-case letter, a digit or sign, or one of AppKit's function-key characters (NSF1FunctionKey, ...). */
    bool command = false; /**< ⌘, from "Ctrl" of the portable form. */
    bool shift = false;   /**< ⇧. */
    bool option = false;  /**< ⌥, from "Alt". */
    bool control = false; /**< ⌃, from "Meta". */

    bool operator==(const MacKeyEquivalent&) const = default;
};

/**
 * @brief An item of the macOS menu bar.
 *
 * @since 3.0.0
 */
struct MacMenuItem
{
    std::string title;                     /**< Shown text; of a top-level menu its title. */
    std::string command;                   /**< Command id the item runs; empty for roles, separators and submenus. */
    MacMenuRole role = MacMenuRole::None;  /**< A standard entry, carried out by AppKit or the host. */
    MacMenuKind kind = MacMenuKind::Plain; /**< Of a top-level menu: what it is to AppKit. */
    std::optional<MacKeyEquivalent> key;   /**< Its key equivalent; none for none. */
    bool enabled = true;                   /**< Whether it can be chosen. */
    bool checkable = false;                /**< Whether it shows a check mark state. */
    bool checked = false;                  /**< Whether its check mark is set. */
    bool separator = false;                /**< Whether it is a separator line. */
    std::vector<MacMenuItem> children;     /**< Entries of a submenu or a top-level menu. */

    bool operator==(const MacMenuItem&) const = default;
};

/**
 * @brief The menu bar of macOS made from an application's menus.
 *
 * @since 3.0.0
 */
struct MacMenuBar
{
    std::vector<MacMenuItem> menus;     /**< The top-level menus, the application menu first. */
    std::vector<std::string> conflicts; /**< Commands whose shortcut macOS reserves for a standard entry: they keep no key equivalent. */
};

//=============================================================================================================
/**
 * Maps a shortcut in portable form to a key equivalent of AppKit: "Ctrl" is ⌘ on macOS, "Meta" ⌃, "Alt" ⌥.
 *
 * @param[in] shortcut  E.g. "Ctrl+Shift+Z", "Ctrl+.", "Ctrl++", "F5" or "Ctrl+Right".
 *
 * @return The key equivalent; none for an empty or unknown shortcut and for a key without ⌘, ⌃ or ⌥ that is no
 *         function key (e.g. "M" or "Space"): a menu would take it from every text field, so the window keeps it.
 *
 * @since 3.0.0
 */
VIZSDLSHARED_EXPORT std::optional<MacKeyEquivalent> mac_key_equivalent(std::string_view shortcut);

//=============================================================================================================
/**
 * Arranges an application's menus as Apple's Human Interface Guidelines expect them: the application menu (About,
 * Settings… ⌘, if the application has settings, Services, Hide ⌘H, Hide Others ⌥⌘H, Show All, Quit ⌘Q), the
 * application's menus in their order with Edit after File (Undo and Redo of the application, then Cut, Copy, Paste and
 * Select All of text fields), then Window (Minimize ⌘M, Zoom, the application's Window entries, Bring All to Front;
 * AppKit lists the windows) and Help last (macOS adds its search field). About comes from the command app.about (or
 * help.about), Check for Updates… below it from app.update.check, Settings from a command whose id ends in "settings" or
 * "preferences", Quit from app.quit; they leave the menus they were in; a menu left empty goes. Separators are never doubled, first or last.
 *
 * @param[in] menus         The application's menus, as WorkbenchHost::set_menus() gets them.
 * @param[in] application   Its name, e.g. "MNE Browse".
 *
 * @return The menu bar.
 *
 * @since 3.0.0
 */
VIZSDLSHARED_EXPORT MacMenuBar mac_menu_bar(const std::vector<MenuItemDescription>& menus, std::string_view application);

//=============================================================================================================
/**
 * @param[in] a     A menu bar.
 * @param[in] b     Another.
 *
 * @return Whether both have the same items, titles, roles and keys, so that b is shown by updating the enabled and
 *         checked state of a's items.
 *
 * @since 3.0.0
 */
VIZSDLSHARED_EXPORT bool same_menu_structure(const std::vector<MacMenuItem>& a, const std::vector<MacMenuItem>& b);

/**
 * @brief The menu bar of macOS shown with AppKit (sdl_mac_menus_appkit.mm); elsewhere it shows nothing.
 *
 * @since 3.0.0
 */
class VIZSDLSHARED_EXPORT MacMenuBarView
{
public:
    /** What the menu bar asks the host for: a command to run on the application's thread, or a key of a text field ('X', 'C', 'V', 'A' with ⌘). */
    struct Callbacks
    {
        std::function<void(const std::string& command)> command; /**< Runs a command of the application. */
        std::function<void(char32_t key)> edit_key;              /**< Sends ⌘ and a key to the focused window. */
    };

    explicit MacMenuBarView(Callbacks callbacks);
    ~MacMenuBarView();

    MacMenuBarView(const MacMenuBarView&) = delete;
    MacMenuBarView& operator=(const MacMenuBarView&) = delete;

    /** @return Whether this platform has a native menu bar shown by it (macOS). */
    static bool available();

    /**
     * Shows a menu bar: the items are made anew when its structure changed, else their state is updated.
     *
     * @param[in] bar   The menu bar.
     *
     * @return Whether the items were made anew.
     */
    bool show(const MacMenuBar& bar);

private:
    struct Native;
    Callbacks m_callbacks;
    std::vector<MacMenuItem> m_shown;
    std::unique_ptr<Native> m_native;
};

} // namespace mne::viz::sdl::detail

#endif // VIZ_SDL_SDL_MAC_MENUS_H
