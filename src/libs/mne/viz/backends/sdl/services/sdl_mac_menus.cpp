//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_mac_menus.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mac_menu_bar() and mac_key_equivalent(): the macOS menu bar of an application's menus, without AppKit.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sdl_mac_menus.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <tuple>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::sdl::detail;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

// AppKit's characters of the function keys (NSEvent.h: NSUpArrowFunctionKey, ...)
constexpr char32_t kUpArrow = 0xF700;
constexpr char32_t kDownArrow = 0xF701;
constexpr char32_t kLeftArrow = 0xF702;
constexpr char32_t kRightArrow = 0xF703;
constexpr char32_t kF1 = 0xF704;
constexpr char32_t kF35 = 0xF726;
constexpr char32_t kInsert = 0xF727;
constexpr char32_t kForwardDelete = 0xF728;
constexpr char32_t kHome = 0xF729;
constexpr char32_t kEnd = 0xF72B;
constexpr char32_t kPageUp = 0xF72C;
constexpr char32_t kPageDown = 0xF72D;

std::string lower_case(std::string_view text)
{
    std::string result(text);
    std::ranges::transform(result, result.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

bool ends_with(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

/** @return The character of a named key; 0 for an unknown name. */
char32_t named_key(const std::string& name)
{
    struct Named
    {
        std::string_view name;
        char32_t key;
    };
    static constexpr std::array<Named, 18> kNames{{{"left", kLeftArrow},
                                                   {"right", kRightArrow},
                                                   {"up", kUpArrow},
                                                   {"down", kDownArrow},
                                                   {"home", kHome},
                                                   {"end", kEnd},
                                                   {"pgup", kPageUp},
                                                   {"pageup", kPageUp},
                                                   {"pgdown", kPageDown},
                                                   {"pagedown", kPageDown},
                                                   {"del", kForwardDelete},
                                                   {"delete", kForwardDelete},
                                                   {"ins", kInsert},
                                                   {"insert", kInsert},
                                                   {"backspace", U'\b'},
                                                   {"return", U'\r'},
                                                   {"enter", U'\r'},
                                                   {"tab", U'\t'}}};
    for (const Named& named : kNames) {
        if (named.name == name) {
            return named.key;
        }
    }
    if (name == "esc" || name == "escape") {
        return 0x1B;
    }
    if (name == "space") {
        return U' ';
    }
    // F1 to F35
    if (name.size() >= 2 && name.size() <= 3 && name[0] == 'f' && std::ranges::all_of(name.substr(1), [](char c) { return c >= '0' && c <= '9'; })) {
        const int number = std::stoi(name.substr(1));
        if (number >= 1 && number <= 35) {
            return kF1 + static_cast<char32_t>(number - 1);
        }
    }
    return 0;
}

MacMenuItem separator_item()
{
    MacMenuItem item;
    item.separator = true;
    return item;
}

MacMenuItem role_item(std::string title, MacMenuRole role, std::optional<MacKeyEquivalent> key = std::nullopt)
{
    MacMenuItem item;
    item.title = std::move(title);
    item.role = role;
    item.key = key;
    return item;
}

MacKeyEquivalent command_key(char32_t key, bool shift = false, bool option = false)
{
    MacKeyEquivalent equivalent;
    equivalent.key = key;
    equivalent.command = true;
    equivalent.shift = shift;
    equivalent.option = option;
    return equivalent;
}

MacMenuItem item_of(const MenuItemDescription& description)
{
    MacMenuItem item;
    item.title = description.label;
    item.separator = description.separator;
    item.enabled = description.enabled;
    item.checkable = description.checkable;
    item.checked = description.checked;
    if (description.children.empty()) {
        item.command = description.id;
        item.key = mac_key_equivalent(description.shortcut);
    }
    for (const MenuItemDescription& child : description.children) {
        item.children.push_back(item_of(child));
    }
    return item;
}

/** Takes the first command item (at any depth) for which @p matches holds out of @p items. */
template<typename Predicate>
std::optional<MacMenuItem> take(std::vector<MacMenuItem>& items, const Predicate& matches)
{
    for (auto it = items.begin(); it != items.end(); ++it) {
        if (!it->separator && it->children.empty() && !it->command.empty() && matches(*it)) {
            MacMenuItem taken = std::move(*it);
            items.erase(it);
            return taken;
        }
        if (std::optional<MacMenuItem> inner = take(it->children, matches)) {
            return inner;
        }
    }
    return std::nullopt;
}

/** Takes the top-level menu titled @p title out of @p menus. */
std::optional<MacMenuItem> take_menu(std::vector<MacMenuItem>& menus, std::string_view title)
{
    const auto it = std::ranges::find_if(menus, [title](const MacMenuItem& menu) { return !menu.children.empty() && menu.title == title; });
    if (it == menus.end()) {
        return std::nullopt;
    }
    MacMenuItem menu = std::move(*it);
    menus.erase(it);
    return menu;
}

/** Leaves no separator first, last or after another, and no empty submenu, at any depth. */
void tidy(std::vector<MacMenuItem>& items)
{
    std::vector<MacMenuItem> kept;
    for (MacMenuItem& item : items) {
        if (item.separator) {
            if (!kept.empty() && !kept.back().separator) {
                kept.push_back(std::move(item));
            }
            continue;
        }
        tidy(item.children);
        kept.push_back(std::move(item));
    }
    while (!kept.empty() && kept.back().separator) {
        kept.pop_back();
    }
    items = std::move(kept);
}

/** Collects the command items of @p items, at any depth. */
void command_items(std::vector<MacMenuItem>& items, std::vector<MacMenuItem*>& out)
{
    for (MacMenuItem& item : items) {
        if (!item.command.empty()) {
            out.push_back(&item);
        }
        command_items(item.children, out);
    }
}

bool same_structure(const MacMenuItem& a, const MacMenuItem& b)
{
    return a.title == b.title && a.command == b.command && a.role == b.role && a.kind == b.kind && a.key == b.key && a.checkable == b.checkable &&
        a.separator == b.separator && same_menu_structure(a.children, b.children);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::optional<MacKeyEquivalent> mne::viz::sdl::detail::mac_key_equivalent(std::string_view shortcut)
{
    if (shortcut.empty()) {
        return std::nullopt;
    }
    // The key after the last '+'; "Ctrl++" ends in the key '+'
    std::string_view keyName;
    std::string_view modifiers;
    if (shortcut.size() >= 2 && ends_with(shortcut, "++")) {
        keyName = "+";
        modifiers = shortcut.substr(0, shortcut.size() - 2);
    } else if (const std::size_t plus = shortcut.rfind('+'); plus != std::string_view::npos && plus + 1 < shortcut.size()) {
        keyName = shortcut.substr(plus + 1);
        modifiers = shortcut.substr(0, plus);
    } else {
        keyName = shortcut;
    }
    MacKeyEquivalent equivalent;
    while (!modifiers.empty()) {
        const std::size_t plus = modifiers.find('+');
        const std::string modifier = lower_case(modifiers.substr(0, plus));
        modifiers = plus == std::string_view::npos ? std::string_view() : modifiers.substr(plus + 1);
        if (modifier == "ctrl") {
            equivalent.command = true;
        } else if (modifier == "shift") {
            equivalent.shift = true;
        } else if (modifier == "alt") {
            equivalent.option = true;
        } else if (modifier == "meta") {
            equivalent.control = true;
        } else {
            return std::nullopt;
        }
    }
    if (keyName.size() == 1 && static_cast<unsigned char>(keyName[0]) >= 0x21 && static_cast<unsigned char>(keyName[0]) < 0x7F) {
        equivalent.key = static_cast<char32_t>(std::tolower(static_cast<unsigned char>(keyName[0])));
    } else {
        equivalent.key = named_key(lower_case(keyName));
    }
    if (equivalent.key == 0) {
        return std::nullopt;
    }
    // A plain key stays with the window, else no text field could take it; function keys are no text
    const bool functionKey = equivalent.key >= kF1 && equivalent.key <= kF35;
    if (!equivalent.command && !equivalent.option && !equivalent.control && !functionKey) {
        return std::nullopt;
    }
    return equivalent;
}

//=============================================================================================================

MacMenuBar mne::viz::sdl::detail::mac_menu_bar(const std::vector<MenuItemDescription>& menus, std::string_view application)
{
    const std::string app(application);
    std::vector<MacMenuItem> rest;
    rest.reserve(menus.size());
    for (const MenuItemDescription& menu : menus) {
        rest.push_back(item_of(menu));
    }

    // The standard commands move to the application menu
    std::optional<MacMenuItem> about = take(rest, [](const MacMenuItem& item) { return item.command == "app.about" || item.command == "help.about"; });
    std::optional<MacMenuItem> updates = take(rest, [](const MacMenuItem& item) { return item.command == "app.update.check"; });
    std::optional<MacMenuItem> settings = take(rest, [](const MacMenuItem& item) {
        const std::string id = lower_case(item.command);
        return ends_with(id, "settings") || ends_with(id, "preferences");
    });
    std::optional<MacMenuItem> quit = take(rest, [](const MacMenuItem& item) { return item.command == "app.quit"; });

    std::vector<MacMenuItem*> commands;
    command_items(rest, commands);

    MacMenuItem appMenu;
    appMenu.title = app;
    appMenu.kind = MacMenuKind::Application;
    if (about) {
        about->title = std::format("About {}", app);
        about->key.reset();
        appMenu.children.push_back(std::move(*about));
    }
    if (updates) {
        updates->title = "Check for Updates\xE2\x80\xA6";
        appMenu.children.push_back(std::move(*updates));
    }
    appMenu.children.push_back(separator_item());
    if (settings) {
        settings->title = "Settings\xE2\x80\xA6";
        settings->key = command_key(U',');
        appMenu.children.push_back(std::move(*settings));
        appMenu.children.push_back(separator_item());
    }
    MacMenuItem services = role_item("Services", MacMenuRole::Services);
    appMenu.children.push_back(std::move(services));
    appMenu.children.push_back(separator_item());
    appMenu.children.push_back(role_item(std::format("Hide {}", app), MacMenuRole::Hide, command_key(U'h')));
    appMenu.children.push_back(role_item("Hide Others", MacMenuRole::HideOthers, command_key(U'h', false, true)));
    appMenu.children.push_back(role_item("Show All", MacMenuRole::ShowAll));
    appMenu.children.push_back(separator_item());
    if (quit) {
        quit->title = std::format("Quit {}", app);
        quit->key = command_key(U'q');
        appMenu.children.push_back(std::move(*quit));
    } else {
        // Without a quit command of its own the application ends as closing its window does
        MacMenuItem close;
        close.title = std::format("Quit {}", app);
        close.command = "window.close";
        close.key = command_key(U'q');
        appMenu.children.push_back(std::move(close));
    }

    // Edit: the application's Undo and Redo, the text fields' Cut, Copy, Paste and Select All, the application's others
    MacMenuItem edit = take_menu(rest, "Edit").value_or(MacMenuItem{});
    edit.title = "Edit";
    std::vector<MacMenuItem> editRest = std::move(edit.children);
    edit.children.clear();
    for (const std::string_view id : {std::string_view("edit.undo"), std::string_view("edit.redo")}) {
        if (std::optional<MacMenuItem> item = take(editRest, [id](const MacMenuItem& candidate) { return candidate.command == id; })) {
            edit.children.push_back(std::move(*item));
        }
    }
    edit.children.push_back(separator_item());
    const auto key_taken = [&editRest](char32_t key) {
        std::vector<MacMenuItem*> own;
        command_items(editRest, own);
        return std::ranges::any_of(own, [key](const MacMenuItem* item) { return item->key && *item->key == command_key(key); });
    };
    for (const auto& [title, role, key] : {std::tuple{"Cut", MacMenuRole::Cut, U'x'},
                                           std::tuple{"Copy", MacMenuRole::Copy, U'c'},
                                           std::tuple{"Paste", MacMenuRole::Paste, U'v'},
                                           std::tuple{"Select All", MacMenuRole::SelectAll, U'a'}}) {
        if (!key_taken(key)) {
            edit.children.push_back(role_item(title, role, command_key(key)));
        }
    }
    edit.children.push_back(separator_item());
    for (MacMenuItem& item : editRest) {
        edit.children.push_back(std::move(item));
    }

    // Window: Minimize and Zoom, the application's entries, Bring All to Front; AppKit lists the windows below
    std::optional<MacMenuItem> ownWindow = take_menu(rest, "Window");
    MacMenuItem window;
    window.title = "Window";
    window.kind = MacMenuKind::Window;
    window.children.push_back(role_item("Minimize", MacMenuRole::Minimize, command_key(U'm')));
    window.children.push_back(role_item("Zoom", MacMenuRole::Zoom));
    window.children.push_back(separator_item());
    if (ownWindow) {
        for (MacMenuItem& item : ownWindow->children) {
            window.children.push_back(std::move(item));
        }
    }
    window.children.push_back(separator_item());
    window.children.push_back(role_item("Bring All to Front", MacMenuRole::BringAllToFront));

    // Help: macOS adds its search field before the application's entries; the manual has ⌘? as in every Mac application
    MacMenuItem help = take_menu(rest, "Help").value_or(MacMenuItem{});
    help.title = "Help";
    help.kind = MacMenuKind::Help;
    for (MacMenuItem& item : help.children) {
        if (item.command == "app.help") {
            item.key = command_key(U'?');
        }
    }

    MacMenuBar bar;
    bar.menus.push_back(std::move(appMenu));
    const auto file = std::ranges::find_if(rest, [](const MacMenuItem& menu) { return menu.title == "File"; });
    const auto editAt = file == rest.end() ? rest.begin() : file + 1;
    rest.insert(editAt, std::move(edit));
    for (MacMenuItem& menu : rest) {
        bar.menus.push_back(std::move(menu));
    }
    bar.menus.push_back(std::move(window));
    bar.menus.push_back(std::move(help));

    // A shortcut macOS reserves for a standard entry, or one an earlier entry has, is the earlier entry's alone
    std::vector<MacKeyEquivalent> used{command_key(U'q'), command_key(U'h'), command_key(U'h', false, true), command_key(U'm'), command_key(U','),
                                       command_key(U'x'), command_key(U'c'), command_key(U'v'), command_key(U'a')};
    std::vector<MacMenuItem*> all;
    command_items(bar.menus, all);
    for (MacMenuItem* item : all) {
        if (!item->key) {
            continue;
        }
        const bool standard = item->command == "app.quit" || item->command == "window.close" || (settings && item->title == "Settings\xE2\x80\xA6");
        if (standard) {
            continue;
        }
        if (std::ranges::find(used, *item->key) != used.end()) {
            bar.conflicts.push_back(item->command);
            item->key.reset();
            continue;
        }
        used.push_back(*item->key);
    }
    for (MacMenuItem& menu : bar.menus) {
        tidy(menu.children);
    }
    // A menu of the application whose entries all moved goes; Edit, Window and Help stay
    std::erase_if(bar.menus, [](const MacMenuItem& menu) { return menu.kind == MacMenuKind::Plain && menu.children.empty() && menu.command.empty() && menu.title != "Edit"; });
    return bar;
}

//=============================================================================================================

bool mne::viz::sdl::detail::same_menu_structure(const std::vector<MacMenuItem>& a, const std::vector<MacMenuItem>& b)
{
    return a.size() == b.size() && std::ranges::equal(a, b, [](const MacMenuItem& x, const MacMenuItem& y) { return same_structure(x, y); });
}

#if !defined(__APPLE__)

//=============================================================================================================
// MacMenuBarView without AppKit: nothing to show
//=============================================================================================================

struct MacMenuBarView::Native
{
};

//=============================================================================================================

MacMenuBarView::MacMenuBarView(Callbacks callbacks)
: m_callbacks(std::move(callbacks))
{
}

//=============================================================================================================

MacMenuBarView::~MacMenuBarView() = default;

//=============================================================================================================

bool MacMenuBarView::available()
{
    return false;
}

//=============================================================================================================

bool MacMenuBarView::show(const MacMenuBar& bar)
{
    const bool made = !same_menu_structure(m_shown, bar.menus);
    m_shown = bar.menus;
    return made;
}

#endif
