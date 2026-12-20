//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_mac_menus_appkit.mm
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MacMenuBarView: the menu bar of macOS of mac_menu_bar() shown with AppKit (NSMenu), for SDLHost.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sdl_mac_menus.h"

#import <AppKit/AppKit.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz::sdl::detail;

//=============================================================================================================
// The target of the menu items
//=============================================================================================================

/** Runs the commands of the menu items through the callbacks of a MacMenuBarView. */
@interface MNEMenuTarget : NSObject
{
@public
    MacMenuBarView::Callbacks* callbacks;
}
- (void)runCommand:(NSMenuItem*)item;
- (void)editKey:(NSMenuItem*)item;
@end

@implementation MNEMenuTarget
- (void)runCommand:(NSMenuItem*)item
{
    NSString* command = item.representedObject;
    if (callbacks != nullptr && callbacks->command && command != nil) {
        callbacks->command(std::string(command.UTF8String));
    }
}

- (void)editKey:(NSMenuItem*)item
{
    if (callbacks != nullptr && callbacks->edit_key) {
        callbacks->edit_key(static_cast<char32_t>(item.tag));
    }
}
@end

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

NSString* string_of(const std::string& text)
{
    NSString* string = [NSString stringWithUTF8String:text.c_str()];
    return string != nil ? string : @"";
}

void set_key(NSMenuItem* item, const std::optional<MacKeyEquivalent>& key)
{
    if (!key) {
        item.keyEquivalent = @"";
        return;
    }
    const unichar character = static_cast<unichar>(key->key);
    item.keyEquivalent = [NSString stringWithCharacters:&character length:1];
    NSEventModifierFlags mask = 0;
    if (key->command) {
        mask |= NSEventModifierFlagCommand;
    }
    if (key->shift) {
        mask |= NSEventModifierFlagShift;
    }
    if (key->option) {
        mask |= NSEventModifierFlagOption;
    }
    if (key->control) {
        mask |= NSEventModifierFlagControl;
    }
    item.keyEquivalentModifierMask = mask;
}

void set_state(NSMenuItem* item, const MacMenuItem& description)
{
    item.enabled = description.enabled;
    if (description.checkable) {
        item.state = description.checked ? NSControlStateValueOn : NSControlStateValueOff;
    }
}

void fill(NSMenu* menu, const std::vector<MacMenuItem>& items, MNEMenuTarget* target);

NSMenuItem* make_item(const MacMenuItem& description, MNEMenuTarget* target)
{
    if (description.separator) {
        return [NSMenuItem separatorItem];
    }
    NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:string_of(description.title) action:nil keyEquivalent:@""];
    set_key(item, description.key);
    if (!description.children.empty()) {
        NSMenu* submenu = [[NSMenu alloc] initWithTitle:string_of(description.title)];
        submenu.autoenablesItems = NO;
        fill(submenu, description.children, target);
        item.submenu = submenu;
        item.enabled = description.enabled;
        return item;
    }
    switch (description.role) {
        case MacMenuRole::None:
            item.target = target;
            item.action = @selector(runCommand:);
            item.representedObject = string_of(description.command);
            break;
        case MacMenuRole::Services: {
            NSMenu* services = [[NSMenu alloc] initWithTitle:string_of(description.title)];
            item.submenu = services;
            NSApp.servicesMenu = services;
            break;
        }
        case MacMenuRole::Hide:
            item.target = NSApp;
            item.action = @selector(hide:);
            break;
        case MacMenuRole::HideOthers:
            item.target = NSApp;
            item.action = @selector(hideOtherApplications:);
            break;
        case MacMenuRole::ShowAll:
            item.target = NSApp;
            item.action = @selector(unhideAllApplications:);
            break;
        case MacMenuRole::Cut:
        case MacMenuRole::Copy:
        case MacMenuRole::Paste:
        case MacMenuRole::SelectAll:
            // The text fields are drawn by mne_viz: they take ⌘ and the key, as when typed
            item.target = target;
            item.action = @selector(editKey:);
            item.tag = description.role == MacMenuRole::Cut ? 'X' : description.role == MacMenuRole::Copy ? 'C' : description.role == MacMenuRole::Paste ? 'V' : 'A';
            break;
        case MacMenuRole::Minimize:
            item.action = @selector(performMiniaturize:);
            break;
        case MacMenuRole::Zoom:
            item.action = @selector(performZoom:);
            break;
        case MacMenuRole::BringAllToFront:
            item.target = NSApp;
            item.action = @selector(arrangeInFront:);
            break;
    }
    set_state(item, description);
    return item;
}

void fill(NSMenu* menu, const std::vector<MacMenuItem>& items, MNEMenuTarget* target)
{
    for (const MacMenuItem& description : items) {
        [menu addItem:make_item(description, target)];
    }
}

/** Updates the enabled and checked state of @p menu's items, which were made from items of the same structure. */
void update(NSMenu* menu, const std::vector<MacMenuItem>& items)
{
    const NSInteger count = std::min<NSInteger>(menu.numberOfItems, static_cast<NSInteger>(items.size()));
    for (NSInteger i = 0; i < count; ++i) {
        NSMenuItem* item = [menu itemAtIndex:i];
        const MacMenuItem& description = items[static_cast<std::size_t>(i)];
        if (description.separator) {
            continue;
        }
        if (description.role == MacMenuRole::None || !description.children.empty()) {
            set_state(item, description);
        }
        if (item.submenu != nil && !description.children.empty()) {
            update(item.submenu, description.children);
        }
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct MacMenuBarView::Native
{
    MNEMenuTarget* target = nil;
    NSMenu* menu = nil;
};

//=============================================================================================================

MacMenuBarView::MacMenuBarView(Callbacks callbacks)
: m_callbacks(std::move(callbacks))
, m_native(std::make_unique<Native>())
{
    m_native->target = [[MNEMenuTarget alloc] init];
    m_native->target->callbacks = &m_callbacks;
}

//=============================================================================================================

MacMenuBarView::~MacMenuBarView()
{
    // The items keep no target that is gone
    m_native->target->callbacks = nullptr;
    if (NSApp != nil && m_native->menu != nil && NSApp.mainMenu == m_native->menu) {
        NSApp.windowsMenu = nil;
        NSApp.helpMenu = nil;
        NSApp.servicesMenu = nil;
        NSApp.mainMenu = nil;
    }
}

//=============================================================================================================

bool MacMenuBarView::available()
{
    return NSApp != nil;
}

//=============================================================================================================

bool MacMenuBarView::show(const MacMenuBar& bar)
{
    if (NSApp == nil) {
        return false;
    }
    if (m_native->menu != nil && NSApp.mainMenu == m_native->menu && same_menu_structure(m_shown, bar.menus)) {
        NSInteger index = 0;
        for (const MacMenuItem& top : bar.menus) {
            NSMenuItem* holder = [m_native->menu itemAtIndex:index++];
            holder.enabled = top.enabled;
            update(holder.submenu, top.children);
        }
        m_shown = bar.menus;
        return false;
    }
    NSMenu* menu = [[NSMenu alloc] initWithTitle:@""];
    for (const MacMenuItem& top : bar.menus) {
        NSMenuItem* holder = [[NSMenuItem alloc] initWithTitle:string_of(top.title) action:nil keyEquivalent:@""];
        NSMenu* submenu = [[NSMenu alloc] initWithTitle:string_of(top.title)];
        submenu.autoenablesItems = NO;
        fill(submenu, top.children, m_native->target);
        holder.submenu = submenu;
        [menu addItem:holder];
        if (top.kind == MacMenuKind::Window) {
            NSApp.windowsMenu = submenu;
        } else if (top.kind == MacMenuKind::Help) {
            NSApp.helpMenu = submenu;
        }
    }
    NSApp.mainMenu = menu;
    m_native->menu = menu;
    m_shown = bar.menus;
    return true;
}
