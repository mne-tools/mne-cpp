//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     form_view.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    FormView lays out, draws and edits any SettingsForm without a toolkit.
 *
 * FormView is a SurfaceClient, so every backend that hosts a surface (Qt, SDL, ...) shows any Panel through it
 * without a view written for the panel. It draws with a Canvas in the look of a Theme and edits the form with the
 * pointer, the wheel and the keyboard.
 */

#ifndef VIZ_FORM_VIEW_H
#define VIZ_FORM_VIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../figures/display_list.h"
#include "../figures/text_metrics.h"
#include "../figures/theme.h"
#include "../forms/settings_form.h"
#include "../host/render_surface.h"
#include <mne/viz/workbench/popup_menu.h>
#include "../viz_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class Canvas;
class ItemList;
class ItemTree;
class Panel;

//=============================================================================================================
/**
 * @brief Shows and edits a SettingsForm in a Surface, drawn toolkit-free in the look of a Theme.
 *
 * The title of the form comes first, then each group as a card with one row per visible field: the label on the
 * left, the editor on the right. Bool fields are switches, numbers steppers with - and + buttons (the wheel steps
 * too), choices cycle with < and > buttons, text, path and directory fields are line edits, actions buttons, colours
 * swatches and info fields toned text. The item lists of a panel fill their custom fields as list boxes: a click
 * selects, Ctrl or Cmd extends the selection of multi-selection lists, the wheel scrolls them, the arrow keys move
 * the selection and Delete removes the selected items of removable lists. The item trees of a panel are list boxes
 * of their visible nodes, indented by depth, with a marker in front of nodes with children: a click on the marker or
 * a double click expands or collapses the node, a click selects it, Up and Down move the selection, Right expands or
 * goes to the first child, Left collapses or goes to the parent and Delete asks the tree to remove the node. Disabled
 * fields are greyed and ignore input. The view follows the form: it
 * lays out again when fields are added, removed or relabelled and repaints when values change. Content taller than
 * the surface scrolls with the wheel.
 *
 * The form must outlive the view.
 *
 * @snippet ex_viz_sdl/main.cpp form_view_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT FormView : public RenderSurfaceClient
{
public:
    //=========================================================================================================
    /**
     * @brief The clickable parts of an editor.
     *
     * @since 3.0.0
     */
    enum class Part
    {
        Editor,    /**< The whole editor. */
        Decrement, /**< The - button of numbers, the < button of choices. */
        Increment, /**< The + button of numbers, the > button of choices. */
        Track,     /**< The track of a slider (since 3.0.0). */
        Field,     /**< The numeric field next to a slider (since 3.0.0). */
        Browse     /**< The browse button of a Path or Directory field: the host's file dialog (since 3.0.0). */
    };

    //=========================================================================================================
    /**
     * Shows a form.
     *
     * @param[in] form      The form; it outlives the view.
     * @param[in] theme     The look.
     *
     * @since 3.0.0
     */
    explicit FormView(SettingsForm& form, Theme theme = Theme::light());

    //=========================================================================================================
    /**
     * Shows the form of a panel.
     *
     * @param[in] panel     The panel; it outlives the view.
     * @param[in] theme     The look.
     *
     * @since 3.0.0
     */
    explicit FormView(Panel& panel, Theme theme = Theme::light());

    //=========================================================================================================
    /**
     * Destroys the view and stops listening to the form.
     *
     * @since 3.0.0
     */
    ~FormView() override;

    FormView(const FormView&) = delete;
    FormView& operator=(const FormView&) = delete;

    //=========================================================================================================
    /**
     * @return The form shown.
     *
     * @since 3.0.0
     */
    SettingsForm& form() const
    {
        return m_form;
    }

    //=========================================================================================================
    /**
     * @return The look.
     *
     * @since 3.0.0
     */
    const Theme& theme() const
    {
        return m_theme;
    }

    //=========================================================================================================
    /**
     * Changes the look.
     *
     * @param[in] theme     The new look.
     *
     * @since 3.0.0
     */
    void set_theme(Theme theme);

    //=========================================================================================================
    /**
     * Measures text with other metrics, e.g. those of the backend's fonts.
     *
     * @param[in] metrics   The metrics, outliving the view, or nullptr for ApproximateTextMetrics.
     *
     * @since 3.0.0
     */
    void set_text_metrics(const TextMetrics* metrics) override;

    //=========================================================================================================
    /**
     * Sets the size of the view; resize() does so for hosted views.
     *
     * @param[in] width     Width in logical units.
     * @param[in] height    Height in logical units.
     *
     * @since 3.0.0
     */
    void set_view_size(double width, double height);

    //=========================================================================================================
    /**
     * @return Height of the laid-out content in logical units.
     *
     * @since 3.0.0
     */
    double content_height() const;

    //=========================================================================================================
    /**
     * @return How far the content is scrolled up, in logical units.
     *
     * @since 3.0.0
     */
    double scroll_offset() const
    {
        return m_scroll;
    }

    //=========================================================================================================
    /**
     * Scrolls the content, clamped so it stays in view.
     *
     * @param[in] offset    How far the content is scrolled up, in logical units.
     *
     * @since 3.0.0
     */
    void set_scroll_offset(double offset);

    //=========================================================================================================
    /**
     * @param[in] key   Key of a field.
     * @param[in] part  Part of its editor.
     *
     * @return Where the part is shown in view coordinates (scrolling applied), or nothing if the field is not shown
     *         or its editor has no such part.
     *
     * @since 3.0.0
     */
    std::optional<Rect> editor_rect(const std::string& key, Part part = Part::Editor) const;

    //=========================================================================================================
    /**
     * @param[in] key     Key of an item list or item tree of the panel.
     * @param[in] index   Row of an item; for trees the row among the visible nodes.
     *
     * @return Where the item is shown in view coordinates (scrolling applied), or nothing if the list or the item
     *         is not shown.
     *
     * @since 3.0.0
     */
    std::optional<Rect> item_rect(const std::string& key, int index) const;

    //=========================================================================================================
    /**
     * @param[in] key    Key of an item tree of the panel.
     * @param[in] node   Id of a node.
     *
     * @return Where the expand/collapse marker of the node is shown in view coordinates (scrolling applied), or
     *         nothing if the node is not shown or has no children.
     *
     * @since 3.0.0
     */
    std::optional<Rect> expander_rect(const std::string& key, int node) const;

    //=========================================================================================================
    /**
     * @return Key of the text field being edited, or an empty string.
     *
     * @since 3.0.0
     */
    const std::string& focused_key() const
    {
        return m_focus;
    }

    //=========================================================================================================
    /**
     * @return The text of the field being edited, including uncommitted changes.
     *
     * @since 3.0.0
     */
    const std::string& edit_text() const
    {
        return m_editText;
    }

    //=========================================================================================================
    /**
     * @return Key of the field with the keyboard focus (moved by Tab and Shift+Tab, drawn with a focus halo), empty
     *         for none.
     *
     * @since 3.0.0
     */
    const std::string& focused_control() const
    {
        return m_keyFocus;
    }

    /** @return Key of the select box whose list is open, empty for none. @since 3.0.0 */
    const std::string& open_select() const;

    /** @return The list of an open select box, in view coordinates, inside the part of the view that is seen. @since 3.0.0 */
    const PopupMenu& select_list() const;

    //=========================================================================================================
    /**
     * Opens the list of a select box, as a click on it does.
     *
     * @param[in] key   The key of a Choice field shown as a select box.
     *
     * @return Whether the list opened.
     *
     * @since 3.0.0
     */
    bool show_select_list(const std::string& key);

    //=========================================================================================================
    /**
     * Draws the view as it is now.
     *
     * @return The figure of the view's logical size.
     *
     * @since 3.0.0
     */
    DisplayList draw() const;

    void resize(const RenderSurfaceSize& size) override;
    bool handle_pointer(const PointerEvent& event) override;
    bool handle_wheel(const WheelEvent& event) override;
    bool handle_key(const KeyEvent& event) override;
    bool handle_text_editing(const TextEditingEvent& event) override;
    void set_visible_rect(const Rect& visible) override;
    GPUFrame frame(const GPUFrameTarget& target) override;
    const GPUResources& resources() const override;
    SettingsForm* settings_form() override;
    double preferred_height(double width) override;

private:
    struct Row
    {
        enum class Type
        {
            Title, /**< The title of the form. */
            Group, /**< The title of a group. */
            Card,  /**< The background of a group's rows. */
            Field  /**< One field. */
        };
        Type type = Type::Field;
        std::string key;                 /**< Field key, or the text of titles. */
        Rect rect;                       /**< Row in content coordinates. */
        Rect editor;                     /**< Editor in content coordinates. */
        Rect decrement;                  /**< - or < button, empty if none. */
        Rect increment;                  /**< + or > button, empty if none. */
        Rect track;                      /**< Slider track, empty if none. */
        Rect field;                      /**< Numeric field of a slider, empty if none. */
        Rect browse;                     /**< Browse button of a Path or Directory field, empty if none. */
        bool last = false;               /**< Whether the row is the last of its card. */
        bool select = false;             /**< Whether a choice shows a select box, also a segmented one whose options do not fit. */
        std::vector<std::string> reason; /**< Lines of why a disabled field takes no input, shown under it. */
        std::vector<std::string> lines;  /**< The text of an Info field without a label, wrapped when it is longer than the row. */
    };

    void layout() const;
    ItemList* list_of(const std::string& key) const;
    ItemTree* tree_of(const std::string& key) const;
    bool is_list(const std::string& key) const;
    int list_count(const std::string& key) const;
    const Row* row_of_list(const std::string& key) const;
    void reveal_list_row(const std::string& key, int index);
    bool click_tree(const std::string& key, ItemTree& tree, const PointerEvent& event);
    double list_row_height() const;
    void scroll_list(const std::string& key, double offset) const;
    void draw_list(Canvas& canvas, const Row& row, const ItemList& list) const;
    void draw_tree(Canvas& canvas, const Row& row, const ItemTree& tree) const;
    void invalidate();
    const Row* row(const std::string& key) const;
    const Row* hit(double x, double y, Part* part) const;
    void click(const Row& row, Part part, double x = 0.0);
    void set_from_track(const Row& row, double x);
    void move_key_focus(bool backward);
    bool activate_key_focus(const KeyEvent& event);
    void open_select_list(const Row& row);
    Rect select_bounds() const;
    void step(const SettingField& field, int steps);
    void focus(const std::string& key);
    void commit();
    void cancel();
    void type_text(const std::string& text);
    void browse(const SettingField& field);
    void update_text_input();
    [[nodiscard]] Rect caret_rect() const;
    void draw_row(Canvas& canvas, const Row& row) const;
    void draw_editor(Canvas& canvas, const Row& row, const SettingField& field) const;
    double clamped_scroll(double offset) const;
    std::string value_text(const SettingField& field) const;
    std::string elided(const std::string& text, const Font& font, double width) const;
    void update() const;

    SettingsForm& m_form;
    Panel* m_panel = nullptr;
    Theme m_theme;
    ApproximateTextMetrics m_approximateMetrics;
    const TextMetrics* m_metrics = &m_approximateMetrics;
    int m_listener = 0;
    int m_structureListener = 0;
    double m_width = 0.0;
    double m_height = 0.0;
    double m_scroll = 0.0;
    mutable bool m_dirty = true;
    mutable std::vector<Row> m_rows;
    mutable double m_contentHeight = 0.0;
    std::string m_pressedKey;
    Part m_pressedPart = Part::Editor;
    std::string m_focus;
    std::string m_listFocus;
    std::vector<std::pair<ItemList*, int>> m_listListeners;
    std::vector<std::pair<ItemTree*, int>> m_treeListeners;
    mutable std::map<std::string, double> m_listScroll;
    std::string m_editText;
    std::string m_editOriginal;
    std::string m_composition;                                    /**< The input method's text being composed, not typed yet. */
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true); /**< Tells file dialog answers whether the view still exists. */
    std::string m_keyFocus;
    std::string m_sliderKey;
    std::string m_selectKey;
    PopupMenu m_select;
    Rect m_selectBounds; /**< The part of the view the open list was fitted into. */
    Rect m_visible;      /**< The part of the view its owner shows; empty for all of it. */
    GPUResources m_resources;
    GpuHandle m_pipeline = 0;
    GpuHandle m_quad = 0;
    GpuHandle m_texture = 0;
};

} // namespace mne::viz

#endif // VIZ_FORM_VIEW_H
