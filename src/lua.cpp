#include <rgui/lua.hpp>

#include <rgui/ui.hpp>

#include <sol/sol.hpp>

#include <cmath>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

namespace rgui {
namespace {

Axis axis_from_string(const std::string& value) {
    if (value == "horizontal") return Axis::horizontal;
    if (value == "vertical") return Axis::vertical;
    throw std::invalid_argument("axis must be 'horizontal' or 'vertical'");
}

const char* axis_to_string(Axis value) noexcept {
    return value == Axis::horizontal ? "horizontal" : "vertical";
}

std::pair<Justification, Justification> table_justification_from_string(const std::string& value) {
    if (value == "left") return {Justification::start, Justification::center};
    if (value == "top") return {Justification::center, Justification::start};
    if (value == "right") return {Justification::end, Justification::center};
    if (value == "bottom") return {Justification::center, Justification::end};
    if (value == "left_top") return {Justification::start, Justification::start};
    if (value == "center_top") return {Justification::center, Justification::start};
    if (value == "right_top") return {Justification::end, Justification::start};
    if (value == "left_center") return {Justification::start, Justification::center};
    if (value == "center") return {Justification::center, Justification::center};
    if (value == "right_center") return {Justification::end, Justification::center};
    if (value == "left_bottom") return {Justification::start, Justification::end};
    if (value == "center_bottom") return {Justification::center, Justification::end};
    if (value == "right_bottom") return {Justification::end, Justification::end};
    throw std::invalid_argument(
        "table justification must be left, top, right, left_top, center_top, right_top, "
        "left_center, center, right_center, left_bottom, center_bottom, or right_bottom");
}

Anchor anchor_from_lua(float selfX, float selfY, float targetX, float targetY,
                       float offsetX, float offsetY) {
    return {{selfX, selfY}, {targetX, targetY}, offsetX, offsetY};
}

AnchorPoint anchor_point_from_lua(const std::string& value) {
    if (value == "top_left") return {0.0F, 0.0F};
    if (value == "top") return {0.5F, 0.0F};
    if (value == "top_right") return {1.0F, 0.0F};
    if (value == "left") return {0.0F, 0.5F};
    if (value == "center") return {0.5F, 0.5F};
    if (value == "right") return {1.0F, 0.5F};
    if (value == "bottom_left") return {0.0F, 1.0F};
    if (value == "bottom") return {0.5F, 1.0F};
    if (value == "bottom_right") return {1.0F, 1.0F};
    throw std::invalid_argument(
        "anchor point must be top_left, top, top_right, left, center, right, "
        "bottom_left, bottom, or bottom_right");
}

void validate_anchor_fraction(float value) {
    if (!std::isfinite(value) || value < 0.0F || value > 1.0F) {
        throw std::invalid_argument("anchor fractions must be finite values from 0 to 1");
    }
}

Anchor anchor_from_lua(const std::string& self, const std::string& target,
                       float offsetX = 0.0F, float offsetY = 0.0F) {
    return {anchor_point_from_lua(self), anchor_point_from_lua(target), offsetX, offsetY};
}

Anchor checked_anchor_from_lua(float selfX, float selfY, float targetX, float targetY,
                               float offsetX = 0.0F, float offsetY = 0.0F) {
    validate_anchor_fraction(selfX);
    validate_anchor_fraction(selfY);
    validate_anchor_fraction(targetX);
    validate_anchor_fraction(targetY);
    return anchor_from_lua(selfX, selfY, targetX, targetY, offsetX, offsetY);
}

std::pair<float, PanelExtent> panel_extent_from_lua(const sol::object& value, bool allow_automatic = false) {
    if (value.is<float>()) return {value.as<float>(), PanelExtent::fixed};
    if (value.is<std::string>() && value.as<std::string>() == "fill") return {0.0F, PanelExtent::fill};
    if (allow_automatic && value.is<std::string>() && value.as<std::string>() == "auto") {
        return {0.0F, PanelExtent::automatic};
    }
    throw std::invalid_argument("panel extent must be a number or the string 'fill'");
}

WindowLayout window_layout_from_lua(const sol::object& width, const sol::object& height,
                                    Anchor primary, std::optional<Anchor> secondary = std::nullopt) {
    const auto [width_value, width_extent] = panel_extent_from_lua(width, true);
    const auto [height_value, height_extent] = panel_extent_from_lua(height, true);
    return {{width_value, height_value}, width_extent, height_extent, primary, secondary};
}

// A callback is kept long after the call that registered it. A sol::function remembers the Lua
// thread it was made on without keeping it alive, and a script may register from a coroutine that
// is collected later: the kept function is anchored to the state's main thread instead.
struct LuaNodeCallback {
    sol::main_function function;
    std::function<void(sol::main_function&, std::vector<sol::object>&)> execute;
};

// The one-argument conversion finds the main thread. sol::main_function(state, callback) does
// not: it keeps the state it is given, a coroutine's included.
sol::main_function kept(const sol::function& callback) {
    return sol::main_function(callback);
}

// The node as its callback receives it: an owning pointer, as the factories return, so that a
// script may keep the argument for as long as it likes.
sol::object node_to_lua(sol::main_function& callback, Node& node) {
    std::shared_ptr<Node> owner = node.shared_from_this();
    if (auto text = std::dynamic_pointer_cast<Text>(owner)) {
        return sol::make_object(callback.lua_state(), std::move(text));
    }
    if (auto button = std::dynamic_pointer_cast<Button>(owner)) {
        return sol::make_object(callback.lua_state(), std::move(button));
    }
    if (auto selectable = std::dynamic_pointer_cast<Selectable>(owner)) {
        return sol::make_object(callback.lua_state(), std::move(selectable));
    }
    return sol::make_object(callback.lua_state(), std::move(owner));
}

} // namespace



void callbackExecuteDefault(sol::main_function& callback, std::vector<sol::object>& args){
    sol::protected_function_result result = callback(sol::as_args(args));
    if (!result.valid()) {
        sol::error error = result;
        throw std::runtime_error(error.what());
    }
}

void bindLua(sol::state_view state, std::recursive_mutex& mutex,
             std::function<void(sol::main_function&, std::vector<sol::object>&)> callbackExecute, bool bindTree) {
    sol::table api = state["rgui"].get_or_create<sol::table>();
    const auto locked = [&mutex](auto&& body) -> decltype(auto) {
        std::lock_guard guard(mutex);
        return std::forward<decltype(body)>(body)();
    };

    api.new_usertype<Anchor>("Anchor",
        sol::call_constructor, sol::factories(
            [](const std::string& self, const std::string& target) {
                return anchor_from_lua(self, target);
            },
            [](const std::string& self, const std::string& target, float offsetX, float offsetY) {
                return anchor_from_lua(self, target, offsetX, offsetY);
            },
            [](float selfX, float selfY, float targetX, float targetY) {
                return checked_anchor_from_lua(selfX, selfY, targetX, targetY);
            },
            [](float selfX, float selfY, float targetX, float targetY, float offsetX, float offsetY) {
                return checked_anchor_from_lua(selfX, selfY, targetX, targetY, offsetX, offsetY);
            }),
        "selfX", sol::property(
            [](const Anchor& anchor) { return anchor.self.x; },
            [](Anchor& anchor, float value) { validate_anchor_fraction(value); anchor.self.x = value; }),
        "selfY", sol::property(
            [](const Anchor& anchor) { return anchor.self.y; },
            [](Anchor& anchor, float value) { validate_anchor_fraction(value); anchor.self.y = value; }),
        "targetX", sol::property(
            [](const Anchor& anchor) { return anchor.target.x; },
            [](Anchor& anchor, float value) { validate_anchor_fraction(value); anchor.target.x = value; }),
        "targetY", sol::property(
            [](const Anchor& anchor) { return anchor.target.y; },
            [](Anchor& anchor, float value) { validate_anchor_fraction(value); anchor.target.y = value; }),
        "offsetX", &Anchor::offsetX,
        "offsetY", &Anchor::offsetY);
    api.new_usertype<Color>("Color",
        sol::call_constructor,
        sol::factories([](float red, float green, float blue, float alpha) {
            return Color{red, green, blue, alpha};
        }),
        "red", sol::property(&Color::red),
        "green", sol::property(&Color::green),
        "blue", sol::property(&Color::blue),
        "alpha", sol::property(&Color::alpha));

    state.new_usertype<Node>("rgui.Node", sol::no_constructor,
        "id", [locked](const Node& node) { return locked([&] { return node.id(); }); },
        "visible", sol::property(
            [locked](const Node& node) { return locked([&] { return node.visible(); }); },
            [locked](Node& node, bool value) { locked([&] { node.setVisible(value); }); }),
        "enabled", sol::property(
            [locked](const Node& node) { return locked([&] { return node.enabled(); }); },
            [locked](Node& node, bool value) { locked([&] { node.setEnabled(value); }); }));
    state.new_usertype<Container>("rgui.Container", sol::no_constructor,
        sol::base_classes, sol::bases<Node>(),
        "append", [locked](Container& parent, Node& child) {
            locked([&] { parent.append(child.shared_from_this()); });
        },
        "replace", [locked](Container& parent, Node& oldChild, Node& newChild) {
            return locked([&] { return parent.replace(oldChild, newChild.shared_from_this()); });
        },
        "clear", [locked](Container& container) { locked([&] { container.clear(); }); });
    state.new_usertype<Stack>("rgui.Stack", sol::no_constructor,
        sol::base_classes, sol::bases<Container, Node>(),
        "axis", sol::property(
            [locked](const Stack& stack) { return locked([&] { return axis_to_string(stack.axis()); }); },
            [locked](Stack& stack, const std::string& value) {
                locked([&] { stack.setAxis(axis_from_string(value)); });
            }));
    state.new_usertype<Window>("rgui.Window", sol::no_constructor,
        sol::base_classes, sol::bases<Container, Node>(),
        "title", sol::property(
            [locked](const Window& window) { return locked([&] { return std::string(window.title()); }); },
            [locked](Window& window, const std::string& value) { locked([&] { window.setTitle(value); }); }),
        "backgroundAlpha", sol::property(
            [locked](const Window& window) { return locked([&] { return window.backgroundAlpha(); }); },
            [locked](Window& window, float value) { locked([&] { window.setBackgroundAlpha(value); }); }),
        "decorated", sol::property(
            [locked](const Window& window) { return locked([&] { return window.decorated(); }); },
            [locked](Window& window, bool value) { locked([&] { window.setDecorated(value); }); }),
        "movable", sol::property(
            [locked](const Window& window) { return locked([&] { return window.movable(); }); },
            [locked](Window& window, bool value) { locked([&] { window.setMovable(value); }); }),
        "resizable", sol::property(
            [locked](const Window& window) { return locked([&] { return window.resizable(); }); },
            [locked](Window& window, bool value) { locked([&] { window.setResizable(value); }); }),
        "setScreenLayout", sol::overload(
            // The extents are Lua values: read before the GUI mutex is taken, as everywhere here.
            [locked](Window& window, const sol::object& width, const sol::object& height, Anchor primary) {
                const WindowLayout layout = window_layout_from_lua(width, height, primary);
                locked([&] { window.setScreenLayout(layout); });
            },
            [locked](Window& window, const sol::object& width, const sol::object& height,
                     Anchor primary, Anchor secondary) {
                const WindowLayout layout = window_layout_from_lua(width, height, primary, secondary);
                locked([&] { window.setScreenLayout(layout); });
            }),
        "clearScreenLayout", [locked](Window& window) { locked([&] { window.clearScreenLayout(); }); });
    state.new_usertype<Table>("rgui.Table", sol::no_constructor,
        sol::base_classes, sol::bases<Node>(),
        "columns", [locked](const Table& table) { return locked([&] { return table.columns(); }); },
        "rows", [locked](const Table& table) { return locked([&] { return table.rows(); }); },
        "resizeRows", [locked](Table& table, std::size_t rows) {
            locked([&] { table.resizeRows(rows); });
        },
        "cell", [locked](const Table& table, std::size_t row, std::size_t column) {
            // Returns the node, not a Lua value: sol2 builds that (nil for an
            // empty cell) after this function has released the mutex. A Lua
            // error raised while the mutex is held would leave it locked.
            return locked([&]() -> NodePtr {
                if (row == 0) throw std::invalid_argument("table row indices start at 1");
                if (column == 0) throw std::invalid_argument("table column indices start at 1");
                return table.cell(row - 1, column - 1);
            });
        },
        "setCell", [locked](Table& table, std::size_t row, std::size_t column, Node& child) {
            locked([&] {
                if (row == 0) throw std::invalid_argument("table row indices start at 1");
                if (column == 0) throw std::invalid_argument("table column indices start at 1");
                table.setCell(row - 1, column - 1, child.shared_from_this());
            });
        },
        "clearCell", [locked](Table& table, std::size_t row, std::size_t column) {
            locked([&] {
                if (row == 0) throw std::invalid_argument("table row indices start at 1");
                if (column == 0) throw std::invalid_argument("table column indices start at 1");
                table.clearCell(row - 1, column - 1);
            });
        },
        "setHeader", [locked](Table& table, std::size_t column, const std::string& value) {
            locked([&] {
                if (column == 0) throw std::invalid_argument("table column indices start at 1");
                table.setHeader(column - 1, value);
            });
        },
        "header", [locked](const Table& table, std::size_t column) {
            return locked([&] {
                if (column == 0) throw std::invalid_argument("table column indices start at 1");
                return std::string(table.header(column - 1));
            });
        },
        "setColumnFit", [locked](Table& table, std::size_t column) {
            locked([&] {
                if (column == 0) throw std::invalid_argument("table column indices start at 1");
                table.setColumnFit(column - 1);
            });
        },
        "setColumnWidth", [locked](Table& table, std::size_t column, float width) {
            locked([&] {
                if (column == 0) throw std::invalid_argument("table column indices start at 1");
                table.setColumnWidth(column - 1, width);
            });
        },
        "setColumnWeight", [locked](Table& table, std::size_t column, float weight) {
            locked([&] {
                if (column == 0) throw std::invalid_argument("table column indices start at 1");
                table.setColumnWeight(column - 1, weight);
            });
        },
        "setColumnJustify", [locked](Table& table, std::size_t column, const std::string& value) {
            locked([&] {
                if (column == 0) throw std::invalid_argument("table column indices start at 1");
                const auto [horizontal, vertical] = table_justification_from_string(value);
                table.setColumnJustify(column - 1, horizontal, vertical);
            });
        },
        "setRowColor", [locked](Table& table, std::size_t row, Color color) {
            locked([&] {
                if (row == 0) throw std::invalid_argument("table row indices start at 1");
                table.setRowColor(row - 1, color);
            });
        },
        "clearRowColor", [locked](Table& table, std::size_t row) {
            locked([&] {
                if (row == 0) throw std::invalid_argument("table row indices start at 1");
                table.clearRowColor(row - 1);
            });
        },
        "setInnerHorizontalBorders", [locked](Table& table, bool value) {
            locked([&] { table.setInnerHorizontalBorders(value); });
        },
        "innerHorizontalBorders", [locked](const Table& table) {
            return locked([&] { return table.innerHorizontalBorders(); });
        },
        "setOuterHorizontalBorders", [locked](Table& table, bool value) {
            locked([&] { table.setOuterHorizontalBorders(value); });
        },
        "outerHorizontalBorders", [locked](const Table& table) {
            return locked([&] { return table.outerHorizontalBorders(); });
        },
        "setInnerVerticalBorders", [locked](Table& table, bool value) {
            locked([&] { table.setInnerVerticalBorders(value); });
        },
        "innerVerticalBorders", [locked](const Table& table) {
            return locked([&] { return table.innerVerticalBorders(); });
        },
        "setOuterVerticalBorders", [locked](Table& table, bool value) {
            locked([&] { table.setOuterVerticalBorders(value); });
        },
        "outerVerticalBorders", [locked](const Table& table) {
            return locked([&] { return table.outerVerticalBorders(); });
        },
        "setHorizontalBorders", [locked](Table& table, bool value) {
            locked([&] { table.setHorizontalBorders(value); });
        },
        "setVerticalBorders", [locked](Table& table, bool value) {
            locked([&] { table.setVerticalBorders(value); });
        });
    state.new_usertype<ScrollArea>("rgui.ScrollArea", sol::no_constructor,
        sol::base_classes, sol::bases<Container, Node>(),
        "setSize", [locked](ScrollArea& area, float width, float height) {
            locked([&] { area.setSize(Size{width, height}); });
        },
        "bordered", sol::property(
            [locked](const ScrollArea& area) { return locked([&] { return area.bordered(); }); },
            [locked](ScrollArea& area, bool value) { locked([&] { area.setBordered(value); }); }));
    state.new_usertype<AnchoredPanel>("rgui.AnchoredPanel", sol::no_constructor,
        sol::base_classes, sol::bases<Container, Node>(),
        "append", sol::overload(
            [locked](AnchoredPanel& panel, Node& child) {
                locked([&] { panel.append(child.shared_from_this()); });
            },
            [locked](AnchoredPanel& panel, Node& child, Anchor anchor) {
                locked([&] { panel.append(child.shared_from_this(), anchor); });
            },
            [locked](AnchoredPanel& panel, Node& child, Anchor primary, Anchor secondary) {
                locked([&] { panel.append(child.shared_from_this(), primary, secondary); });
            },
            [locked](AnchoredPanel& panel, Node& child, float selfX, float selfY,
               float targetX, float targetY, float offsetX, float offsetY) {
                locked([&] {
                    panel.append(child.shared_from_this(),
                                 anchor_from_lua(selfX, selfY, targetX, targetY, offsetX, offsetY));
                });
            },
            [locked](AnchoredPanel& panel, Node& child, float primarySelfX, float primarySelfY,
               float primaryTargetX, float primaryTargetY, float primaryOffsetX, float primaryOffsetY,
               float secondarySelfX, float secondarySelfY, float secondaryTargetX, float secondaryTargetY,
               float secondaryOffsetX, float secondaryOffsetY) {
                locked([&] {
                    panel.append(child.shared_from_this(),
                                 anchor_from_lua(primarySelfX, primarySelfY, primaryTargetX, primaryTargetY,
                                                 primaryOffsetX, primaryOffsetY),
                                 anchor_from_lua(secondarySelfX, secondarySelfY, secondaryTargetX, secondaryTargetY,
                                                 secondaryOffsetX, secondaryOffsetY));
                });
            }),
        "setAnchor", sol::overload(
            [locked](AnchoredPanel& panel, Node& child, Anchor anchor) {
                locked([&] { panel.setAnchor(child, anchor); });
            },
            [locked](AnchoredPanel& panel, Node& child, float selfX, float selfY,
                     float targetX, float targetY, float offsetX, float offsetY) {
                locked([&] { panel.setAnchor(child, anchor_from_lua(selfX, selfY, targetX, targetY, offsetX, offsetY)); });
            }),
        "setSecondAnchor", sol::overload(
            [locked](AnchoredPanel& panel, Node& child, Anchor anchor) {
                locked([&] { panel.setSecondAnchor(child, anchor); });
            },
            [locked](AnchoredPanel& panel, Node& child, float selfX, float selfY,
                     float targetX, float targetY, float offsetX, float offsetY) {
                locked([&] { panel.setSecondAnchor(child, anchor_from_lua(selfX, selfY, targetX, targetY, offsetX, offsetY)); });
            }),
        "clearSecondAnchor", [locked](AnchoredPanel& panel, Node& child) {
            locked([&] { panel.setSecondAnchor(child, std::nullopt); });
        });
    state.new_usertype<Text>("rgui.Text", sol::no_constructor,
        sol::base_classes, sol::bases<Node>(),
        "value", sol::property(
            [locked](const Text& text) { return locked([&] { return std::string(text.value()); }); },
            [locked](Text& text, const std::string& value) { locked([&] { text.setValue(value); }); }),
        "setFontScale", [locked](Text& text, float scale) {
            locked([&] { text.setFontScale(scale); });
        },
        "fontScale", [locked](const Text& text) {
            return locked([&] { return text.fontScale(); });
        },
        "color", sol::property(
            [locked](const Text& text) {
                return locked([&]() -> sol::optional<Color> {
                    if (const std::optional<Color>& color = text.color()) return *color;
                    return sol::nullopt;
                });
            },
            [locked](Text& text, sol::optional<Color> color) {
                locked([&] { text.setColor(color ? std::optional<Color>(*color) : std::nullopt); });
            }),
        "onClick", [locked, callbackExecute](Text& text, sol::function callback) {
            auto luaCallback = std::make_shared<LuaNodeCallback>(
                LuaNodeCallback{kept(callback), callbackExecute});
            locked([&] {
                text.setOnClick([luaCallback](Node& node) {
                    std::vector<sol::object> args{node_to_lua(luaCallback->function, node)};
                    luaCallback->execute(luaCallback->function, args);
                });
            });
        },
        "activate", [locked](Text& text) { locked([&] { text.activate(); }); });
    state.new_usertype<SliderInt>("rgui.SliderInt", sol::no_constructor,
        sol::base_classes, sol::bases<Node>(),
        "value", sol::property(
            [locked](const SliderInt& slider) { return locked([&] { return slider.value(); }); },
            [locked](SliderInt& slider, int value) { locked([&] { slider.setValue(value); }); }),
        "onChange", [locked, callbackExecute](SliderInt& slider, sol::function callback) {
            auto luaCallback = std::make_shared<LuaNodeCallback>(
                LuaNodeCallback{kept(callback), callbackExecute});
            locked([&] {
                slider.setOnChange([luaCallback](int value) {
                    sol::state_view lua(luaCallback->function.lua_state());
                    std::vector<sol::object> args{sol::make_object(lua, value)};
                    luaCallback->execute(luaCallback->function, args);
                });
            });
        });
    state.new_usertype<InputInt>("rgui.InputInt", sol::no_constructor,
        sol::base_classes, sol::bases<Node>(),
        "value", sol::property(
            [locked](const InputInt& input) { return locked([&] { return input.value(); }); },
            [locked](InputInt& input, int value) { locked([&] { input.setValue(value); }); }),
        "onChange", [locked, callbackExecute](InputInt& input, sol::function callback) {
            auto luaCallback = std::make_shared<LuaNodeCallback>(LuaNodeCallback{kept(callback), callbackExecute});
            locked([&] {
                input.setOnChange([luaCallback](int value) {
                    sol::state_view lua(luaCallback->function.lua_state());
                    std::vector<sol::object> args{sol::make_object(lua, value)};
                    luaCallback->execute(luaCallback->function, args);
                });
            });
        });
    state.new_usertype<ComboBox>("rgui.ComboBox", sol::no_constructor,
        sol::base_classes, sol::bases<Node>(),
        "selected", sol::property(
            [locked](const ComboBox& combo) { return locked([&] { return combo.selected() + 1; }); },
            [locked](ComboBox& combo, int value) {
                if (value < 1) throw std::out_of_range("Combo box selection is one-based");
                locked([&] { combo.setSelected(value - 1); });
            }),
        "onChange", [locked, callbackExecute](ComboBox& combo, sol::function callback) {
            auto luaCallback = std::make_shared<LuaNodeCallback>(LuaNodeCallback{kept(callback), callbackExecute});
            locked([&] {
                combo.setOnChange([luaCallback](int index) {
                    sol::state_view lua(luaCallback->function.lua_state());
                    std::vector<sol::object> args{sol::make_object(lua, index + 1)};
                    luaCallback->execute(luaCallback->function, args);
                });
            });
        });
    state.new_usertype<Separator>("rgui.Separator", sol::no_constructor,
        sol::base_classes, sol::bases<Node>());
    state.new_usertype<ProgressBar>("rgui.ProgressBar", sol::no_constructor,
        sol::base_classes, sol::bases<Node>(),
        "fraction", sol::property(
            [locked](const ProgressBar& bar) { return locked([&] { return bar.fraction(); }); },
            [locked](ProgressBar& bar, float value) { locked([&] { bar.setFraction(value); }); }),
        "overlay", sol::property(
            [locked](const ProgressBar& bar) { return locked([&] { return bar.overlay(); }); },
            [locked](ProgressBar& bar, const std::string& value) { locked([&] { bar.setOverlay(value); }); }));
    state.new_usertype<Button>("rgui.Button", sol::no_constructor,
        sol::base_classes, sol::bases<Node>(),
        "label", sol::property(
            [locked](const Button& button) { return locked([&] { return std::string(button.label()); }); },
            [locked](Button& button, const std::string& value) { locked([&] { button.setLabel(value); }); }),
        "setFontScale", [locked](Button& button, float scale) {
            locked([&] { button.setFontScale(scale); });
        },
        "fontScale", [locked](const Button& button) {
            return locked([&] { return button.fontScale(); });
        },
        "onClick", [locked, callbackExecute](Button& button, sol::function callback) {
            auto luaCallback = std::make_shared<LuaNodeCallback>(
                LuaNodeCallback{kept(callback), callbackExecute});
            locked([&] {
                button.setOnClick([luaCallback](Node& node) {
                    std::vector<sol::object> args{node_to_lua(luaCallback->function, node)};
                    luaCallback->execute(luaCallback->function, args);
                });
            });
        },
        "activate", [locked](Button& button) { locked([&] { button.activate(); }); });
    state.new_usertype<Selectable>("rgui.Selectable", sol::no_constructor,
        sol::base_classes, sol::bases<Node>(),
        "label", sol::property(
            [locked](const Selectable& selectable) { return locked([&] { return std::string(selectable.label()); }); },
            [locked](Selectable& selectable, const std::string& value) { locked([&] { selectable.setLabel(value); }); }),
        "selected", sol::property(
            [locked](const Selectable& selectable) { return locked([&] { return selectable.selected(); }); },
            [locked](Selectable& selectable, bool value) { locked([&] { selectable.setSelected(value); }); }),
        "onClick", [locked, callbackExecute](Selectable& selectable, sol::function callback) {
            auto luaCallback = std::make_shared<LuaNodeCallback>(
                LuaNodeCallback{kept(callback), callbackExecute});
            locked([&] {
                selectable.setOnClick([luaCallback](Node& node) {
                    std::vector<sol::object> args{node_to_lua(luaCallback->function, node)};
                    luaCallback->execute(luaCallback->function, args);
                });
            });
        },
        "activate", [locked](Selectable& selectable) { locked([&] { selectable.activate(); }); });
    if (bindTree) {
        state.new_usertype<UiTree>("rgui.UiTree", sol::constructors<UiTree()>(),
            "setRoot", [locked](UiTree& tree, Node& root) {
                locked([&] { tree.setRoot(root.shared_from_this()); });
            },
            "draw", [locked](UiTree& tree) { locked([&] { tree.draw(); }); },
            "flushEvents", [locked](UiTree& tree) { return locked([&] { return tree.flushEvents(); }); });
        api.set_function("tree", [locked] { return locked([] { return UiTree{}; }); });
    }

    api.set_function("stack", [locked](const std::string& axis) {
        return locked([&] { return std::make_shared<Stack>(axis_from_string(axis)); });
    });
    api.set_function("anchoredPanel", [locked](const sol::object& width, const sol::object& height) {
        // The extents are Lua values: read before the GUI mutex is taken.
        const std::pair<float, PanelExtent> width_pair = panel_extent_from_lua(width);
        const std::pair<float, PanelExtent> height_pair = panel_extent_from_lua(height);
        return locked([&] {
            return std::make_shared<AnchoredPanel>(Size{width_pair.first, height_pair.first},
                                                   width_pair.second, height_pair.second);
        });
    });
    api.set_function("window", [locked](const std::string& title) {
        return locked([&] { return std::make_shared<Window>(title); });
    });
    api.set_function("table", [locked](std::size_t columns) {
        return locked([&] { return std::make_shared<Table>(columns); });
    });
    api.set_function("scrollArea", [locked](float width, float height) {
        return locked([&] { return std::make_shared<ScrollArea>(Size{width, height}); });
    });
    api.set_function("text", [locked](const std::string& value) {
        return locked([&] { return std::make_shared<Text>(value); });
    });
    api.set_function("sliderInt", [locked](int value, int minimum, int maximum, sol::optional<bool> logarithmic) {
        return locked([&] { return std::make_shared<SliderInt>(value, minimum, maximum, logarithmic.value_or(false)); });
    });
    api.set_function("inputInt", [locked](int value, int minimum, int maximum, sol::optional<int> step) {
        return locked([&] { return std::make_shared<InputInt>(value, minimum, maximum, step.value_or(1)); });
    });
    api.set_function("comboBox", [locked](sol::table options, int selected) {
        if (selected < 1) throw std::out_of_range("Combo box selection is one-based");
        // Read the script's table before taking the mutex: reading it can
        // raise a Lua error, which would leave the mutex locked.
        std::vector<std::string> labels;
        const std::size_t count = options.size();
        labels.reserve(count);
        for (std::size_t index = 1; index <= count; ++index) {
            auto label = options.get<sol::optional<std::string>>(index);
            if (!label) throw std::invalid_argument("Combo box options must be strings");
            labels.push_back(std::move(*label));
        }
        return locked([&] { return std::make_shared<ComboBox>(std::move(labels), selected - 1); });
    });
    api.set_function("separator", [locked] {
        return locked([] { return std::make_shared<Separator>(); });
    });
    api.set_function("progressBar", [locked](sol::optional<float> fraction, sol::optional<std::string> overlay) {
        return locked([&] { return std::make_shared<ProgressBar>(fraction.value_or(0.0F), overlay.value_or(std::string())); });
    });
    api.set_function("button", [locked](const std::string& label) {
        return locked([&] { return std::make_shared<Button>(label); });
    });
    api.set_function("selectable", [locked](const std::string& label) {
        return locked([&] { return std::make_shared<Selectable>(label); });
    });
}

} // namespace rgui
