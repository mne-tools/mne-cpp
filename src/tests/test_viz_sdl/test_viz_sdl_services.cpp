//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_sdl_services.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Exercise private SDL tray and menu implementations without exporting them from the SDK.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/sdl/services/sdl_mac_menus.h>
#include <mne/viz/backends/sdl/services/sdl_tray.h>
#include <mne/viz/backends/sdl/services/sdl_tray_p.h>
#include <mne/viz/workbench/popup_menu.h>
#include <SDL3/SDL.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace mne::viz;
using namespace mne::viz::sdl;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

void test_tray_image()
{
    CHECK(detail::tray_surface(Image{}) == nullptr);
    Image image = Image::transparent(3, 2);
    image.set_pixel(2, 1, Color{42, 123, 244, 80});
    SDL_Surface* surface = detail::tray_surface(image);
    CHECK(surface != nullptr);
    if (surface) {
        // The native menu keeps the copy when the application changes or releases its icon.
        image.set_pixel(2, 1, Color::black());
        Uint8 red = 0, green = 0, blue = 0, alpha = 0;
        CHECK(SDL_ReadSurfacePixel(surface, 2, 1, &red, &green, &blue, &alpha));
        CHECK(red == 42 && green == 123 && blue == 244 && alpha == 80);
        CHECK(SDL_ReadSurfacePixel(surface, 2, 0, &red, &green, &blue, &alpha) && alpha == 0);
        SDL_DestroySurface(surface);
    }
    image.rgba.pop_back();
    CHECK(detail::tray_surface(image) == nullptr);
}

//=============================================================================================================

void test_headless_tray()
{
    using namespace std::chrono_literals;
    CHECK(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "no-such-video", SDL_HINT_OVERRIDE));
    CHECK(!make_tray_icon({}));
    CHECK(!SDL_WasInit(SDL_INIT_VIDEO));

    CHECK(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    CHECK(!make_tray_icon({}));
    CHECK(!SDL_WasInit(SDL_INIT_VIDEO));
    // A failed tray must not shut down video already in use by another client.
    CHECK(SDL_InitSubSystem(SDL_INIT_VIDEO));
    CHECK(!make_tray_icon({}) && SDL_WasInit(SDL_INIT_VIDEO));
    detail::TrayEvents events;
    CHECK(!events.wait(0ms));
    std::string id = "launch";
    events.choose(id);
    id = "settings";
    events.choose(id);
    CHECK(SDL_HasEvents(SDL_EVENT_USER, SDL_EVENT_LAST));
    CHECK(events.wait(0ms) == "launch");
    CHECK(events.wait(0ms) == "settings");
    CHECK(!events.wait(0ms));

    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
#if !defined(__APPLE__)
    // Without a window the macOS implementation sleeps in AppKit, which needs a desktop.
    CHECK(SDL_PushEvent(&quit));
    CHECK(events.wait(1s) == "quit");
#endif
    SDL_Window* window = SDL_CreateWindow("Tray", 16, 16, SDL_WINDOW_HIDDEN);
    CHECK(window != nullptr);
    if (window) {
        CHECK(SDL_PushEvent(&quit));
        CHECK(!events.wait(0ms) && SDL_HasEvent(SDL_EVENT_QUIT));
        CHECK(events.wait(1s) == "quit");
        SDL_DestroyWindow(window);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    CHECK(!SDL_WasInit(SDL_INIT_VIDEO));
}

//=============================================================================================================

} // namespace

MenuItemDescription menu_entry(std::string id, std::string label, std::string shortcut = {})
{
    MenuItemDescription item;
    item.id = std::move(id);
    item.label = std::move(label);
    item.shortcut = std::move(shortcut);
    return item;
}

MenuItemDescription menu_of(std::string label, std::vector<MenuItemDescription> children)
{
    MenuItemDescription menu;
    menu.label = std::move(label);
    menu.children = std::move(children);
    return menu;
}

MenuItemDescription menu_separator()
{
    MenuItemDescription item;
    item.separator = true;
    return item;
}

std::vector<std::string> titles_of(const std::vector<detail::MacMenuItem>& items)
{
    std::vector<std::string> titles;
    for (const detail::MacMenuItem& item : items) {
        titles.push_back(item.separator ? std::string("-") : item.title);
    }
    return titles;
}

#ifdef MNE_TEST_APPKIT_MENUS
bool check_native_menus(const detail::MacMenuBar& bar);
#endif

void test_mac_menu_bar()
{
    using detail::MacKeyEquivalent;
    using detail::MacMenuItem;
    using detail::MacMenuKind;
    using detail::MacMenuRole;
    using detail::mac_key_equivalent;

    // Shortcuts in portable form: Ctrl is Command, Meta Control, Alt Option
    const std::optional<MacKeyEquivalent> redo = mac_key_equivalent("Ctrl+Shift+Z");
    CHECK(redo && redo->key == U'z' && redo->command && redo->shift && !redo->option && !redo->control);
    const std::optional<MacKeyEquivalent> inspector = mac_key_equivalent("Ctrl+Alt+I");
    CHECK(inspector && inspector->key == U'i' && inspector->command && inspector->option);
    const std::optional<MacKeyEquivalent> plus = mac_key_equivalent("Ctrl++");
    CHECK(plus && plus->key == U'+' && plus->command && !plus->shift);
    const std::optional<MacKeyEquivalent> dot = mac_key_equivalent("Ctrl+.");
    CHECK(dot && dot->key == U'.' && dot->command);
    const std::optional<MacKeyEquivalent> control = mac_key_equivalent("Meta+K");
    CHECK(control && control->key == U'k' && control->control && !control->command);
    const std::optional<MacKeyEquivalent> right = mac_key_equivalent("Ctrl+Right");
    CHECK(right && right->key == 0xF703 && right->command);
    const std::optional<MacKeyEquivalent> f5 = mac_key_equivalent("F5");
    CHECK(f5 && f5->key == 0xF708 && !f5->command);
    const std::optional<MacKeyEquivalent> shiftF5 = mac_key_equivalent("Shift+F5");
    CHECK(shiftF5 && shiftF5->key == 0xF708 && shiftF5->shift);
    const std::optional<MacKeyEquivalent> run = mac_key_equivalent("Ctrl+Return");
    CHECK(run && run->key == U'\r' && run->command);
    // A plain key stays with the window, where text fields take it; unknown names have no equivalent
    CHECK(!mac_key_equivalent("M"));
    CHECK(!mac_key_equivalent("Space"));
    CHECK(!mac_key_equivalent("Shift+A"));
    CHECK(!mac_key_equivalent(""));
    CHECK(!mac_key_equivalent("Hyper+K"));
    CHECK(!mac_key_equivalent("Ctrl+Wheel"));

    // The menus of an application as its command model makes them
    MenuItemDescription tiles = menu_of("Tiles", {menu_entry("arrange.tile.raw", "Raw data"), menu_entry("arrange.tile.psd", "Spectrum")});
    tiles.children[0].checkable = true;
    tiles.children[0].checked = true;
    const std::vector<MenuItemDescription> menus{
        menu_of("File", {menu_entry("app.open", "Open Session", "Ctrl+O"), menu_entry("app.save", "Save Session", "Ctrl+S"), menu_separator(), menu_entry("app.quit", "Quit", "Ctrl+Q")}),
        menu_of("Edit", {menu_entry("edit.undo", "Undo", "Ctrl+Z"), menu_entry("edit.redo", "Redo", "Ctrl+Shift+Z"), menu_entry("browse.find", "Find", "Ctrl+F")}),
        menu_of("View", {menu_entry("view.palette", "Command Palette", "Ctrl+K"), menu_entry("view.hidden", "Hidden", "Ctrl+H"), tiles}),
        menu_of("Tools", {menu_entry("app.settings", "Settings", "Ctrl+P")}),
        menu_of("Window", {menu_entry("ui.layout.tabs", "Consolidate All to Tabs")}),
        menu_of("Help", {menu_entry("app.about", "About MNE Browse"), menu_entry("app.help", "MNE Browse Help", "F1"), menu_entry("app.update.check", "Check for Updates"), menu_entry("view.again", "Again", "Ctrl+O")}),
    };
    const detail::MacMenuBar bar = detail::mac_menu_bar(menus, "MNE Browse");
    // The application menu first, Edit after File, Window and Help last; Tools, emptied, goes
    CHECK((titles_of(bar.menus) == std::vector<std::string>{"MNE Browse", "File", "Edit", "View", "Window", "Help"}));
    const MacMenuItem& app = bar.menus[0];
    CHECK(app.kind == MacMenuKind::Application);
    CHECK((titles_of(app.children) ==
           std::vector<std::string>{"About MNE Browse", "Check for Updates\xE2\x80\xA6", "-", "Settings\xE2\x80\xA6", "-", "Services", "-", "Hide MNE Browse", "Hide Others",
                                    "Show All", "-", "Quit MNE Browse"}));
    CHECK(app.children[0].command == "app.about" && app.children[1].command == "app.update.check");
    CHECK(app.children[3].command == "app.settings" && app.children[3].key == mac_key_equivalent("Ctrl+,"));
    CHECK(app.children[5].role == MacMenuRole::Services);
    CHECK(app.children[7].role == MacMenuRole::Hide && app.children[7].key == mac_key_equivalent("Ctrl+H"));
    CHECK(app.children[8].role == MacMenuRole::HideOthers && app.children[8].key == mac_key_equivalent("Ctrl+Alt+H"));
    CHECK(app.children[11].command == "app.quit" && app.children[11].key == mac_key_equivalent("Ctrl+Q"));
    // File keeps its own entries, without Quit and its separator
    CHECK((titles_of(bar.menus[1].children) == std::vector<std::string>{"Open Session", "Save Session"}));
    // Edit: Undo and Redo of the application, the text fields' entries, the application's others
    const MacMenuItem& edit = bar.menus[2];
    CHECK((titles_of(edit.children) == std::vector<std::string>{"Undo", "Redo", "-", "Cut", "Copy", "Paste", "Select All", "-", "Find"}));
    CHECK(edit.children[0].command == "edit.undo" && edit.children[1].key == mac_key_equivalent("Ctrl+Shift+Z"));
    CHECK(edit.children[3].role == MacMenuRole::Cut && edit.children[4].role == MacMenuRole::Copy && edit.children[5].role == MacMenuRole::Paste &&
          edit.children[6].role == MacMenuRole::SelectAll);
    // Submenus and check marks stay
    const MacMenuItem& view = bar.menus[3];
    CHECK(view.children.size() == 3 && view.children[2].children.size() == 2 && view.children[2].children[0].checkable && view.children[2].children[0].checked);
    // Window: Minimize, Zoom, the application's entries, Bring All to Front
    const MacMenuItem& window = bar.menus[4];
    CHECK(window.kind == MacMenuKind::Window);
    CHECK((titles_of(window.children) == std::vector<std::string>{"Minimize", "Zoom", "-", "Consolidate All to Tabs", "-", "Bring All to Front"}));
    CHECK(window.children[0].key == mac_key_equivalent("Ctrl+M"));
    // Help without About, with its search field (kind)
    const MacMenuItem& help = bar.menus[5];
    CHECK(help.kind == MacMenuKind::Help);
    CHECK((titles_of(help.children) == std::vector<std::string>{"MNE Browse Help", "Again"}));
    CHECK(help.children[0].key == mac_key_equivalent("Ctrl+?"));
    // ⌘H is Hide's, ⌘O the first entry's: the others show no key equivalent and are reported
    CHECK((bar.conflicts == std::vector<std::string>{"view.hidden", "view.again"}));
    CHECK(!view.children[1].key && !help.children[1].key && bar.menus[1].children[0].key == mac_key_equivalent("Ctrl+O"));

    // A changed check mark updates the shown items; a changed entry makes them anew
    std::vector<MenuItemDescription> checked = menus;
    checked[2].children[2].children[0].checked = false;
    checked[0].children[1].enabled = false;
    CHECK(detail::same_menu_structure(bar.menus, detail::mac_menu_bar(checked, "MNE Browse").menus));
    std::vector<MenuItemDescription> renamed = menus;
    renamed[2].children[0].label = "Palette";
    CHECK(!detail::same_menu_structure(bar.menus, detail::mac_menu_bar(renamed, "MNE Browse").menus));

    // An application without Edit, Window, Help or a quit command gets them, and quits as closing its window does
    const detail::MacMenuBar bare = detail::mac_menu_bar({menu_of("File", {menu_entry("file.open", "Open", "Ctrl+O")})}, "Tool");
    CHECK((titles_of(bare.menus) == std::vector<std::string>{"Tool", "File", "Edit", "Window", "Help"}));
    CHECK((titles_of(bare.menus[0].children) == std::vector<std::string>{"Services", "-", "Hide Tool", "Hide Others", "Show All", "-", "Quit Tool"}));
    CHECK(bare.menus[0].children.back().command == "window.close");
    CHECK((titles_of(bare.menus[2].children) == std::vector<std::string>{"Cut", "Copy", "Paste", "Select All"}));
    CHECK(bare.conflicts.empty());
#ifdef MNE_TEST_APPKIT_MENUS
    CHECK(check_native_menus(bar));
#endif
}

//=============================================================================================================

int main()
{
    test_tray_image();
    test_headless_tray();
    test_mac_menu_bar();
    return g_failures ? 1 : 0;
}
