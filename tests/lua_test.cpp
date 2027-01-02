#include <rgui/lua.hpp>
#include <rgui/rgui.hpp>

#include <sol/sol.hpp>

#include <memory>
#include <mutex>
#include <iostream>
#include <stdexcept>

// Without bindTree a script builds nodes and reaches no UiTree, so it cannot draw.
static bool treeLeftOut() {
    sol::state lua;
    lua.open_libraries(sol::lib::base);
    std::recursive_mutex mutex;
    rgui::bindLua(lua, mutex, rgui::callbackExecuteDefault, false);
    const sol::protected_function_result result = lua.safe_script(R"(
        local root = rgui.stack("vertical")
        root:append(rgui.text("Status"))
        return rgui.tree == nil and _G["rgui.UiTree"] == nil
    )", sol::script_pass_on_error);
    return result.valid() && result.get<bool>();
}

int main() {
    if (!treeLeftOut()) {
        std::cerr << "rgui.tree is bound although bindTree is false\n";
        return 1;
    }
    sol::state lua;
    lua.open_libraries(sol::lib::base);
    std::recursive_mutex mutex;
    rgui::bindLua(lua, mutex, rgui::callbackExecuteDefault);
    if (!lua["rgui"]["tree"].is<sol::function>()) {
        std::cerr << "rgui.tree is missing by default\n";
        return 1;
    }

    const sol::protected_function_result result = lua.safe_script(R"(
        panel = rgui.anchoredPanel(320, 100)
        full_panel = rgui.anchoredPanel("fill", "fill")
        label = rgui.text("Status")
        action = rgui.button("Continue")
        credits = rgui.sliderInt(100, 0, 1000, true)
        credits.value = 0
        assert(credits.value == 0)
        credits.value = 2000
        assert(credits.value == 1000)
        contribution = rgui.sliderInt(30, 0, 100)
        assert(contribution.value == 30)
        contribution.value = 110
        assert(contribution.value == 100)
        contribution.value = -1
        assert(contribution.value == 0)
        contribution:onChange(function(value) assert(type(value) == "number") end)
        contribution.enabled = false
        assert(not contribution.enabled)
        assert(not pcall(rgui.sliderInt, 0, 10, 1))
        score = rgui.inputInt(100, 1, 1000000, 100)
        score.value = 0
        assert(score.value == 1)
        score.value = 2000000
        assert(score.value == 1000000)
        score:onChange(function(value) assert(type(value) == "number") end)
        assert(not pcall(rgui.inputInt, 0, 5, 1))
        assert(not pcall(rgui.inputInt, 100, 1, 1000000, 0))
        map = rgui.comboBox({"Open", "Wrecks"}, 2)
        assert(map.selected == 2)
        map.selected = 1
        assert(map.selected == 1)
        assert(not pcall(function() map.selected = 0 end))
        assert(not pcall(function() map.selected = 3 end))
        assert(not pcall(rgui.comboBox, {}, 1))
        map:onChange(function(index) assert(index >= 1 and index <= 2) end)
        widgets = rgui.stack("vertical")
        widgets:append(score)
        widgets:append(map)
        widgets:append(rgui.separator())
        local progress = rgui.progressBar(0.25, "1 / 4")
        assert(progress.fraction == 0.25 and progress.overlay == "1 / 4")
        progress.fraction = 2
        assert(progress.fraction == 1)
        progress.fraction = -1
        assert(progress.fraction == 0)
        progress.overlay = ""
        assert(rgui.progressBar().fraction == 0)
        widgets:append(progress)
        label:setFontScale(2)
        action:setFontScale(2)
        lua_text_font_scale = label:fontScale()
        assert(label.color == nil)
        label.color = rgui.Color(0.2, 0.4, 1.0, 1.0)
        assert(label.color.blue == 1.0)
        label.color = nil
        assert(label.color == nil)
        lua_button_font_scale = action:fontScale()
        stats = rgui.table(2)
        log = rgui.scrollArea(240, 80)
        lua_scroll_bordered_default = log.bordered
        log.bordered = false
        stats:setHeader(1, "Stat")
        stats:setHeader(2, "Value")
        stats:setColumnFit(1)
        stats:setColumnWidth(2, 80)
        stats:setColumnJustify(2, "right_center")
        row_color = rgui.Color(1.0, 0.0, 0.0, 1.0)
        stats:setRowColor(2, row_color)
        stats:clearRowColor(2)
        stats:setInnerHorizontalBorders(false)
        stats:setOuterHorizontalBorders(false)
        stats:setHorizontalBorders(true)
        stats:setInnerVerticalBorders(false)
        stats:setOuterVerticalBorders(true)
        stats:setVerticalBorders(false)
        lua_border_state = stats:innerHorizontalBorders()
            and stats:outerHorizontalBorders()
            and not stats:innerVerticalBorders()
            and not stats:outerVerticalBorders()
        alignment_names = {
            "left", "top", "right",
            "left_top", "center_top", "right_top",
            "left_center", "center", "right_center",
            "left_bottom", "center_bottom", "right_bottom"
        }
        alignment_table = rgui.table(1)
        for _, name in ipairs(alignment_names) do
            alignment_table:setColumnJustify(1, name)
        end
        health_cell = rgui.text("Health")
        value_cell = rgui.text("100")
        stats:setCell(1, 1, health_cell)
        stats:setCell(1, 2, value_cell)
        lua_table_cell_matches = stats:cell(1, 1):id() == health_cell:id()
        grid = rgui.table(2)
        grid:resizeRows(2)
        lua_empty_cell_is_nil = grid:cell(1, 1) == nil
        grid_cell = rgui.text("grid")
        grid:setCell(3, 2, grid_cell)
        lua_grid_auto_grew = grid:rows() == 3 and grid:cell(3, 2):id() == grid_cell:id()
        grid:clearCell(3, 2)
        lua_grid_clear_is_nil = grid:cell(3, 2) == nil
        lua_table_has_no_append = stats.append == nil
        log:append(rgui.text("First log entry"))
        all_nodes = rgui.stack("vertical")
        all_nodes:append(rgui.window("Window"))
        all_nodes:append(rgui.stack("horizontal"))
        all_nodes:append(rgui.table(1))
        all_nodes:append(rgui.scrollArea(100, 50))
        all_nodes:append(rgui.anchoredPanel(100, 50))
        all_nodes:append(rgui.text("Text"))
        all_nodes:append(rgui.button("Button"))
        all_nodes:append(rgui.selectable("Selectable"))
        replace_parent = rgui.stack("vertical")
        replace_old = rgui.text("old")
        replace_new = rgui.table(1)
        replace_parent:append(replace_old)
        replace_returned = replace_parent:replace(replace_old, replace_new)
        lua_replaced_id = replace_returned:id()
        overlay = rgui.window("Overlay")
        overlay.backgroundAlpha = 0.4
        overlay.decorated = false
        overlay.movable = false
        overlay.resizable = false
        overlay:setScreenLayout("fill", 160, rgui.Anchor("top_left", "top_left"))
        overlay:clearScreenLayout()
        overlay:setScreenLayout(100, 50,
            rgui.Anchor("top_left", "top_left"), rgui.Anchor("bottom_right", "bottom_right"))
        auto_overlay = rgui.window("Auto sized overlay")
        auto_overlay:setScreenLayout("auto", "auto", rgui.Anchor("center", "center", 12, -8))
        panel:append(label, 0, 0, 0, 0, 12, 12)
        named_anchor = rgui.Anchor("top", "top", 0, 32)
        numeric_anchor = rgui.Anchor(0, 0, 0, 0)
        numeric_anchor.selfX = 0.5
        numeric_anchor.selfY = 0
        numeric_anchor.targetX = 0.5
        numeric_anchor.targetY = 0
        numeric_anchor.offsetX = 0
        numeric_anchor.offsetY = 32
        panel:append(action, named_anchor)
        panel:setAnchor(action, numeric_anchor)
        panel:setSecondAnchor(action, rgui.Anchor("top_right", "top_right", -12, 32))
        stretched = rgui.button("Stretched")
        panel:append(stretched,
            rgui.Anchor("top_left", "top_left", 12, 64),
            rgui.Anchor("top_right", "top_right", -12, 64))
        callback_root = rgui.stack("vertical")
        clickable_text = rgui.text("Clickable text")
        clickable_button = rgui.button("Clickable button")
        selection = rgui.selectable("Map One")
        selection.selected = true
        clickable_text:onClick(function(node) text_callback_value = node.value end)
        clickable_button:onClick(function(node) button_callback_label = node.label end)
        selection:onClick(function(node)
            selectable_callback_label = node.label
            node.selected = false
        end)
        callback_root:append(clickable_text)
        callback_root:append(clickable_button)
        callback_root:append(selection)
    )", sol::script_pass_on_error);
    if (!result.valid()) {
        const sol::error error = result;
        std::cerr << error.what() << '\n';
        return 1;
    }

    const sol::protected_function_result invalid_anchor_name = lua.safe_script(
        "rgui.Anchor('invalid', 'top_left')", sol::script_pass_on_error);
    const sol::protected_function_result invalid_anchor_fraction = lua.safe_script(
        "rgui.Anchor(-0.1, 0, 0, 0)", sol::script_pass_on_error);
    const sol::protected_function_result invalid_table_sizing = lua.safe_script(R"(
        stats:setColumnWeight(0, 1)
    )", sol::script_pass_on_error);
    const sol::protected_function_result invalid_table_width = lua.safe_script(R"(
        stats:setColumnWidth(1, 0)
    )", sol::script_pass_on_error);
    const sol::protected_function_result invalid_table_justification = lua.safe_script(R"(
        stats:setColumnJustify(0, "left_bottom")
    )", sol::script_pass_on_error);
    const sol::protected_function_result invalid_table_row = lua.safe_script(R"(
        stats:setRowColor(0, rgui.Color(1, 0, 0, 1))
    )", sol::script_pass_on_error);
    const sol::protected_function_result invalid_table_cell_row = lua.safe_script(
        "stats:cell(0, 1)", sol::script_pass_on_error);
    const sol::protected_function_result invalid_table_cell_column = lua.safe_script(
        "stats:cell(1, 0)", sol::script_pass_on_error);
    const sol::protected_function_result out_of_range_table_cell = lua.safe_script(
        "stats:cell(99, 1)", sol::script_pass_on_error);
    const sol::protected_function_result invalid_color = lua.safe_script(
        "rgui.Color(1.1, 0, 0, 1)", sol::script_pass_on_error);
    const sol::protected_function_result invalid_justification_name = lua.safe_script(R"(
        stats:setColumnJustify(1, "diagonal")
    )", sol::script_pass_on_error);
    const sol::protected_function_result invalid_window_alpha = lua.safe_script(R"(
        overlay.backgroundAlpha = -0.1
    )", sol::script_pass_on_error);
    const sol::protected_function_result invalid_window_extent = lua.safe_script(R"(
        overlay:setScreenLayout("wide", 50, rgui.Anchor("top_left", "top_left"))
    )", sol::script_pass_on_error);
    const sol::protected_function_result invalid_mixed_auto_window_extent = lua.safe_script(R"(
        overlay:setScreenLayout("auto", 50, rgui.Anchor("center", "center"))
    )", sol::script_pass_on_error);
    const sol::protected_function_result invalid_secondary_auto_window_extent = lua.safe_script(R"(
        overlay:setScreenLayout("auto", "auto",
            rgui.Anchor("center", "center"), rgui.Anchor("bottom_right", "bottom_right"))
    )", sol::script_pass_on_error);
    const sol::protected_function_result invalid_anchored_panel_auto_extent = lua.safe_script(R"(
        rgui.anchoredPanel("auto", 100)
    )", sol::script_pass_on_error);
    const sol::protected_function_result invalid_text_font_scale = lua.safe_script(
        "label:setFontScale(0)", sol::script_pass_on_error);
    const sol::protected_function_result invalid_button_font_scale = lua.safe_script(
        "action:setFontScale(-1)", sol::script_pass_on_error);
    if (invalid_anchor_name.valid() || invalid_anchor_fraction.valid() ||
        invalid_table_sizing.valid() || invalid_table_width.valid() ||
        invalid_table_justification.valid() || invalid_justification_name.valid() ||
        invalid_table_row.valid() || invalid_table_cell_row.valid() ||
        invalid_table_cell_column.valid() || out_of_range_table_cell.valid() || invalid_color.valid() ||
        invalid_window_alpha.valid() || invalid_window_extent.valid() ||
        invalid_mixed_auto_window_extent.valid() || invalid_secondary_auto_window_extent.valid() ||
        invalid_anchored_panel_auto_extent.valid() ||
        invalid_text_font_scale.valid() || invalid_button_font_scale.valid()) return 1;

    const sol::protected_function_result callback_result = lua.safe_script(R"(
        failing_button = rgui.button("Fails")
        failing_button:onClick(function() error("intentional callback failure") end)
    )", sol::script_pass_on_error);
    if (!callback_result.valid()) {
        const sol::error error = callback_result;
        std::cerr << error.what() << '\n';
        return 1;
    }

    const std::shared_ptr<rgui::AnchoredPanel> panel = lua["panel"];
    const std::shared_ptr<rgui::AnchoredPanel> full_panel = lua["full_panel"];
    const std::shared_ptr<rgui::Text> label = lua["label"];
    const std::shared_ptr<rgui::Button> action = lua["action"];
    const std::shared_ptr<rgui::Button> stretched = lua["stretched"];
    const rgui::Anchor numeric_anchor = lua["numeric_anchor"];
    const std::shared_ptr<rgui::Table> stats = lua["stats"];
    const rgui::Color row_color = lua["row_color"];
    const std::shared_ptr<rgui::ScrollArea> log = lua["log"];
    const std::shared_ptr<rgui::Stack> all_nodes = lua["all_nodes"];
    const std::shared_ptr<rgui::Stack> replace_parent = lua["replace_parent"];
    const std::shared_ptr<rgui::Text> replace_old = lua["replace_old"];
    const std::shared_ptr<rgui::Table> replace_new = lua["replace_new"];
    const rgui::Anchor anchor = panel->anchor(*action);
    const std::optional<rgui::Anchor>& secondAnchor = panel->secondAnchor(*action);
    const rgui::Anchor stretched_anchor = panel->anchor(*stretched);
    const std::optional<rgui::Anchor>& stretched_second_anchor = panel->secondAnchor(*stretched);
    const std::shared_ptr<rgui::Button> failing_button = lua["failing_button"];
    const std::shared_ptr<rgui::Stack> callback_root = lua["callback_root"];
    const std::shared_ptr<rgui::Selectable> selection = lua["selection"];
    const std::shared_ptr<rgui::Window> overlay = lua["overlay"];
    const std::shared_ptr<rgui::Window> auto_overlay = lua["auto_overlay"];
    const std::shared_ptr<rgui::Text> clickable_text = lua["clickable_text"];
    const std::shared_ptr<rgui::Button> clickable_button = lua["clickable_button"];
    rgui::UiTree click_tree;
    click_tree.setRoot(callback_root);
    clickable_text->activate();
    clickable_button->activate();
    selection->activate();
    const bool lua_click_callbacks_work = click_tree.flushEvents() == 3 &&
        lua["text_callback_value"].get<std::string>() == "Clickable text" &&
        lua["button_callback_label"].get<std::string>() == "Clickable button" &&
        lua["selectable_callback_label"].get<std::string>() == "Map One" && !selection->selected();
    rgui::UiTree callback_tree;
    callback_tree.setRoot(failing_button);
    failing_button->activate();
    bool callback_error_propagated = false;
    try {
        (void)callback_tree.flushEvents();
    } catch (const std::runtime_error&) {
        callback_error_propagated = true;
    }
    // A callback may keep the node it was given: the argument owns the node, so it is still
    // there once the tree and the script's own handle have let it go.
    bool callback_keeps_node = false;
    {
        lua.safe_script(R"(
            kept_root = rgui.stack("vertical")
            kept_button = rgui.button("Kept")
            kept_button:onClick(function(node) kept_node = node end)
            kept_root:append(kept_button)
        )");
        rgui::UiTree kept_tree;
        std::weak_ptr<rgui::Button> watched;
        {
            const std::shared_ptr<rgui::Stack> kept_root = lua["kept_root"];
            const std::shared_ptr<rgui::Button> kept_button = lua["kept_button"];
            watched = kept_button;
            kept_tree.setRoot(kept_root);
            kept_button->activate();
        }
        const bool delivered = kept_tree.flushEvents() == 1;
        const sol::protected_function_result kept_label = lua.safe_script(R"(
            kept_button = nil
            kept_root:clear()
            collectgarbage()
            collectgarbage()
            return kept_node.label
        )", sol::script_pass_on_error);
        const bool alive = !watched.expired();
        const bool readable = kept_label.valid() && kept_label.get<std::string>() == "Kept";
        lua.safe_script("kept_node = nil collectgarbage() collectgarbage()");
        callback_keeps_node = delivered && alive && readable && watched.expired();
    }
    return panel->size().width == 320.0F && panel->size().height == 100.0F &&
                   full_panel->widthExtent() == rgui::PanelExtent::fill &&
                   full_panel->heightExtent() == rgui::PanelExtent::fill &&
                   numeric_anchor.self == rgui::AnchorPoint{0.5F, 0.0F} &&
                   numeric_anchor.target == rgui::AnchorPoint{0.5F, 0.0F} &&
                   numeric_anchor.offsetX == 0.0F && numeric_anchor.offsetY == 32.0F &&
                   anchor.self == rgui::AnchorPoint{0.5F, 0.0F} &&
                   anchor.target == rgui::AnchorPoint{0.5F, 0.0F} &&
                   anchor.offsetX == 0.0F && anchor.offsetY == 32.0F
                   && secondAnchor && secondAnchor->self == rgui::AnchorPoint{1.0F, 0.0F} &&
                   secondAnchor->target == rgui::AnchorPoint{1.0F, 0.0F} &&
                   secondAnchor->offsetX == -12.0F && secondAnchor->offsetY == 32.0F
                   && stretched_anchor.self == rgui::AnchorPoint{0.0F, 0.0F} &&
                   stretched_anchor.target == rgui::AnchorPoint{0.0F, 0.0F} &&
                   stretched_anchor.offsetX == 12.0F && stretched_anchor.offsetY == 64.0F
                   && stretched_second_anchor && stretched_second_anchor->self == rgui::AnchorPoint{1.0F, 0.0F} &&
                   stretched_second_anchor->target == rgui::AnchorPoint{1.0F, 0.0F} &&
                   stretched_second_anchor->offsetX == -12.0F && stretched_second_anchor->offsetY == 64.0F
                   && stats->columns() == 2 && stats->header(0) == "Stat" && stats->header(1) == "Value"
                   && stats->rows() == 2 && stats->cell(0, 0) != nullptr && stats->cell(0, 1) != nullptr
                   && lua["lua_table_cell_matches"].get<bool>() && lua["lua_empty_cell_is_nil"].get<bool>()
                   && lua["lua_grid_auto_grew"].get<bool>() && lua["lua_grid_clear_is_nil"].get<bool>()
                   && lua["lua_table_has_no_append"].get<bool>() && lua["lua_border_state"].get<bool>()
                   && row_color == rgui::Color{1.0F, 0.0F, 0.0F, 1.0F} && !stats->rowColor(1)
                   && stats->innerHorizontalBorders() && stats->outerHorizontalBorders()
                   && !stats->innerVerticalBorders() && !stats->outerVerticalBorders()
                   && log->size().width == 240.0F && log->size().height == 80.0F && !log->bordered()
                   && lua["lua_scroll_bordered_default"].get<bool>()
                   && all_nodes->children().size() == 8
                   && replace_parent->children().size() == 1 && replace_parent->children().front() == replace_new &&
                   replace_old->parent() == nullptr && lua["lua_replaced_id"].get<rgui::NodeId>() == replace_old->id()
                   && overlay->backgroundAlpha() == 0.4F && !overlay->decorated() && !overlay->movable() &&
                   !overlay->resizable() && overlay->screenLayout() &&
                   overlay->screenLayout()->secondary && auto_overlay->screenLayout() &&
                   auto_overlay->screenLayout()->widthExtent == rgui::PanelExtent::automatic &&
                   auto_overlay->screenLayout()->heightExtent == rgui::PanelExtent::automatic &&
                   auto_overlay->screenLayout()->primary.self == rgui::AnchorPoint{0.5F, 0.5F} &&
                   auto_overlay->screenLayout()->primary.target == rgui::AnchorPoint{0.5F, 0.5F} &&
                   auto_overlay->screenLayout()->primary.offsetX == 12.0F &&
                   auto_overlay->screenLayout()->primary.offsetY == -8.0F
                   && label->fontScale() == 2.0F && action->fontScale() == 2.0F
                   && lua["lua_text_font_scale"].get<float>() == 2.0F
                   && lua["lua_button_font_scale"].get<float>() == 2.0F
                   && callback_error_propagated && lua_click_callbacks_work && callback_keeps_node
               ? 0
               : 1;
}
