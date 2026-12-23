//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mac_menus.mm
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Exercise the SDL AppKit menu bridge without opening a window or running the application event loop.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/sdl/services/sdl_mac_menus.h>

#import <AppKit/AppKit.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>

using namespace mne::viz::sdl::detail;

bool check_native_menus(const MacMenuBar& bar)
{
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        std::string command;
        char32_t editKey = 0;
        NSMenu* installed = nil;
        {
            MacMenuBarView view({[&](const std::string& id) { command = id; }, [&](char32_t key) { editKey = key; }});
            if (!view.available() || !view.show(bar) || NSApp.windowsMenu == nil || NSApp.helpMenu == nil || NSApp.servicesMenu == nil) {
                return false;
            }
            NSMenu* main = NSApp.mainMenu;
            NSMenu* file = [main itemWithTitle:@"File"].submenu;
            NSMenuItem* open = [file itemWithTitle:@"Open Session"];
            NSMenuItem* copy = [[main itemWithTitle:@"Edit"].submenu itemWithTitle:@"Copy"];
            NSMenu* tiles = [[main itemWithTitle:@"View"].submenu itemWithTitle:@"Tiles"].submenu;
            NSMenuItem* raw = [tiles itemWithTitle:@"Raw data"];
            if (open.target == nil || copy.target == nil || ![open.keyEquivalent isEqualToString:@"o"] ||
                open.keyEquivalentModifierMask != NSEventModifierFlagCommand || raw.state != NSControlStateValueOn) {
                return false;
            }
            // Only dispatch the test's own callbacks, never system actions or a responder-chain command.
            if (![NSApp sendAction:open.action to:open.target from:open] || command != "app.open" ||
                ![NSApp sendAction:copy.action to:copy.target from:copy] || editKey != U'C') {
                return false;
            }
            MacMenuBar updated = bar;
            updated.menus[1].children[0].enabled = false;
            updated.menus[3].children[2].children[0].checked = false;
            if (view.show(updated) || NSApp.mainMenu != main || open.enabled || raw.state != NSControlStateValueOff) {
                return false;
            }
            updated.menus[1].children[0].title = "Open recording";
            if (!view.show(updated) || NSApp.mainMenu == main) {
                return false;
            }
            installed = NSApp.mainMenu;
            if ([[installed itemWithTitle:@"File"].submenu itemWithTitle:@"Open recording"] == nil) {
                return false;
            }
        }
        // AppKit can supply a default menu after the view detaches its own.
        return NSApp.mainMenu != installed && NSApp.helpMenu != [installed itemWithTitle:@"Help"].submenu &&
               NSApp.windowsMenu != [installed itemWithTitle:@"Window"].submenu;
    }
}
