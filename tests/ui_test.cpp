#include <rgui/rgui.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <limits>
#include <memory>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {
int failures = 0;
void expect(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        ++failures;
        std::cerr << "Failed expectation at line " << location.line() << '\n';
    }
}
class CustomNode final : public rgui::Node {
public:
    void draw() override { ImGui::TextUnformatted("custom node"); }
};

class LayoutScaleNode final : public rgui::Node {
public:
    [[nodiscard]] float effectiveScale() const noexcept { return layoutScale(); }
    void draw() override {}
};

class ScaleMutationNode final : public rgui::Node {
public:
    ScaleMutationNode(rgui::UiTree& tree, bool& rejected) : tree_(tree), rejected_(rejected) {}
    void draw() override {
        try {
            tree_.setLayoutScale(1.0F);
        } catch (const std::logic_error&) {
            rejected_ = true;
        }
    }
private:
    rgui::UiTree& tree_;
    bool& rejected_;
};

class RecordingNode final : public rgui::Node {
public:
    explicit RecordingNode(rgui::Size size) : size_(size) {}
    [[nodiscard]] rgui::Size measure() const override { return size_; }
    void draw() override { position_ = ImGui::GetCursorScreenPos(); }
    [[nodiscard]] ImVec2 position() const noexcept { return position_; }
private:
    rgui::Size size_;
    ImVec2 position_{};
};

class ProposalRecordingNode final : public rgui::Node {
public:
    [[nodiscard]] rgui::Size measure() const override { return {10.0F, 8.0F}; }
    [[nodiscard]] rgui::Size measure(const rgui::SizeProposal& proposal) const override {
        proposal_ = proposal;
        rgui::Size result = measure();
        if (proposal.width) result.width = *proposal.width;
        if (proposal.height) result.height = *proposal.height;
        return result;
    }
    void draw() override {}
    void draw(rgui::Size resolved_size) override { drawn_size_ = resolved_size; }
    [[nodiscard]] const rgui::SizeProposal& proposal() const noexcept { return proposal_; }
    [[nodiscard]] rgui::Size drawn_size() const noexcept { return drawn_size_; }
private:
    mutable rgui::SizeProposal proposal_;
    rgui::Size drawn_size_{};
};

class ScrollRecordingNode final : public rgui::Node {
public:
    void draw() override {
        window_size_ = ImGui::GetWindowSize();
        child_flags_ = ImGui::GetCurrentWindow()->ChildFlags;
        for (int index = 0; index < 20; ++index) ImGui::TextUnformatted("scrollable content");
        scroll_max_y_ = ImGui::GetScrollMaxY();
    }
    [[nodiscard]] ImVec2 window_size() const noexcept { return window_size_; }
    [[nodiscard]] ImGuiChildFlags child_flags() const noexcept { return child_flags_; }
    [[nodiscard]] float scroll_max_y() const noexcept { return scroll_max_y_; }
private:
    ImVec2 window_size_{};
    ImGuiChildFlags child_flags_ = ImGuiChildFlags_None;
    float scroll_max_y_ = 0.0F;
};

class TableWidthRecordingNode final : public rgui::Node {
public:
    explicit TableWidthRecordingNode(rgui::Size size = {}) : size_(size) {}
    [[nodiscard]] rgui::Size measure() const override { return size_; }
    void draw() override { width_ = ImGui::GetContentRegionAvail().x; }
    [[nodiscard]] float width() const noexcept { return width_; }
private:
    rgui::Size size_;
    float width_ = 0.0F;
};

class TablePositionRecordingNode final : public rgui::Node {
public:
    explicit TablePositionRecordingNode(rgui::Size size) : size_(size) {}
    [[nodiscard]] rgui::Size measure() const override { return size_; }
    void draw() override {
        position_ = ImGui::GetCursorScreenPos();
        remaining_width_ = ImGui::GetContentRegionAvail().x;
        ImGui::Dummy({size_.width, size_.height});
    }
    [[nodiscard]] ImVec2 position() const noexcept { return position_; }
    [[nodiscard]] float remainingWidth() const noexcept { return remaining_width_; }
private:
    rgui::Size size_;
    ImVec2 position_{};
    float remaining_width_ = 0.0F;
};

class ReplaceDuringDrawNode final : public rgui::Node {
public:
    ReplaceDuringDrawNode(rgui::Container& parent, rgui::NodePtr replacement, bool& rejected)
        : parent_(parent), replacement_(std::move(replacement)), rejected_(rejected) {}
    void draw() override {
        try {
            (void)parent_.replace(*this, replacement_);
        } catch (const std::logic_error&) {
            rejected_ = true;
        }
    }
private:
    rgui::Container& parent_;
    rgui::NodePtr replacement_;
    bool& rejected_;
};

class SetTableCellDuringDrawNode final : public rgui::Node {
public:
    SetTableCellDuringDrawNode(rgui::Table& table, bool& rejected)
        : table_(table), rejected_(rejected) {}
    void draw() override {
        try {
            table_.setCell(0, 0, shared_from_this());
        } catch (const std::logic_error&) {
            rejected_ = true;
        }
    }
private:
    rgui::Table& table_;
    bool& rejected_;
};

// Drawn inside a tree, tells whether every table begun above it still has its place in the
// array Dear ImGui keeps the tables being drawn in. That array moves when it grows, and a
// table above a child window or a window is then left with its place in the old array.
class TablePlacesNode final : public rgui::Node {
public:
    TablePlacesNode(int& tables, bool& kept) : tables_(tables), kept_(kept) {}
    void draw() override {
        ImGuiContext& g = *ImGui::GetCurrentContext();
        tables_ = g.TablesTempDataStacked;
        for (int i = 0; i < g.TablesTempDataStacked; ++i) {
            ImGuiTableTempData* const place = &g.TablesTempData[i];
            const ImGuiTable* const table = g.Tables.GetByIndex(place->TableIndex);
            if (table->TempData != place || table->DrawSplitter != &place->DrawSplitter) kept_ = false;
        }
    }
private:
    int& tables_;
    bool& kept_;
};

// Draws, in a new context, the containers `kinds` names inside each other (t a table, a a
// scroll area, w a window), then a TablePlacesNode, and tells whether that node was reached
// below `tables` tables that all kept their place, in an array with room for the deepest
// tree. The root is a window that holds them, or with `table_root` the first of them.
bool nested_tables_keep_their_place(std::string_view kinds, int tables, bool table_root = false) {
    rgui::NodePtr root;
    std::shared_ptr<rgui::Container> container;
    std::shared_ptr<rgui::Table> table;
    if (table_root) {
        table = std::make_shared<rgui::Table>(1);
        root = table;
        kinds.remove_prefix(1);
    } else {
        container = std::make_shared<rgui::Window>("nested tables");
        root = container;
    }
    const auto attach = [&](const rgui::NodePtr& node) {
        if (table) table->setCell(0, 0, node); else container->append(node);
    };
    for (const char kind : kinds) {
        if (kind == 't') {
            auto next = std::make_shared<rgui::Table>(1);
            attach(next);
            table = next; container = nullptr;
        } else {
            std::shared_ptr<rgui::Container> next;
            if (kind == 'w') next = std::make_shared<rgui::Window>("nested tables, inner");
            else next = std::make_shared<rgui::ScrollArea>(rgui::Size{200.0F, 100.0F});
            attach(next);
            container = next; table = nullptr;
        }
    }
    int reached = -1;
    bool kept = true;
    attach(std::make_shared<TablePlacesNode>(reached, kept));

    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr; // These contexts leave no settings file behind.
    ImGui::GetIO().DisplaySize = {640.0F, 480.0F};
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    rgui::UiTree tree;
    tree.setRoot(root);
    // The first frame of a window skips no item, so the whole depth is drawn in it.
    ImGui::NewFrame();
    tree.draw();
    ImGui::EndFrame();
    // The 64th table of a tree holds no node that could look, so the room is asked here.
    const int room = ImGui::GetCurrentContext()->TablesTempData.Capacity;
    if (room < static_cast<int>(rgui::max_tree_depth)) {
        std::cerr << "nested tables \"" << kinds << "\": room for " << room << " tables only" << std::endl;
        kept = false;
    }
    // Said before the context goes: with a table that lost its place, freeing it can stop here.
    if (reached != tables) std::cerr << "nested tables \"" << kinds << "\": drawn below " << reached << " tables, not " << tables << '\n';
    else if (!kept) std::cerr << "nested tables \"" << kinds << "\": a table lost its place in Dear ImGui's array" << std::endl;
    tree.setRoot(nullptr);
    ImGui::DestroyContext();
    return reached == tables && kept;
}

// Tables inside each other across a scroll area or a window, beyond the eight that Dear
// ImGui's array first holds, and down to the deepest tree.
bool nested_tables_checks() {
    const std::string eight(8, 't');
    bool ok = true;
    // One boundary above the ninth table: the least that moved the array under a table.
    ok = nested_tables_keep_their_place(eight + "at", 9) && ok;
    ok = nested_tables_keep_their_place(eight + "wt", 9) && ok;
    // Tables and scroll areas in turn, to the depth limit: a window, 31 of each, the node.
    std::string turns;
    for (int i = 0; i < 31; ++i) turns += "ta";
    ok = nested_tables_keep_their_place(turns, 31) && ok;
    // Many tables and one boundary: a window, 62 levels, the node.
    ok = nested_tables_keep_their_place(eight + "a" + std::string(53, 't'), 61) && ok;
    // No boundary. Without the room these tables lose their place too when the array moves,
    // and get it back as each table below them ends; with it they never lose it.
    ok = nested_tables_keep_their_place(std::string(62, 't'), 62) && ok;
    // A table as the root: the most tables above a node, 63, and the same with a boundary.
    ok = nested_tables_keep_their_place(std::string(63, 't'), 63, true) && ok;
    ok = nested_tables_keep_their_place(eight + "a" + std::string(54, 't'), 62, true) && ok;
    return ok;
}
} // namespace

// With the argument "nested-tables" only those checks run.
int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "nested-tables") return nested_tables_checks() ? 0 : 1;
    expect(nested_tables_checks());
    static_assert(!std::is_copy_constructible_v<rgui::UiTree>);
    static_assert(!std::is_copy_assignable_v<rgui::UiTree>);
    static_assert(!std::is_base_of_v<rgui::Container, rgui::Table>);
    auto root = std::make_shared<rgui::Window>("test window");
    auto first = std::make_shared<rgui::Button>("first");
    auto second = std::make_shared<rgui::Text>("second");
    expect(first->fontScale() == 1.0F && second->fontScale() == 1.0F);
    first->setFontScale(2.0F);
    second->setFontScale(2.0F);
    expect(first->fontScale() == 2.0F && second->fontScale() == 2.0F);
    expect(!second->color());
    second->setColor(rgui::Color(1.0F, 0.2F, 0.2F, 1.0F));
    expect(second->color() == rgui::Color(1.0F, 0.2F, 0.2F, 1.0F));
    second->setColor(std::nullopt);
    expect(!second->color());
    for (const float invalid : {0.0F, -1.0F, std::numeric_limits<float>::infinity(),
                                std::numeric_limits<float>::quiet_NaN()}) {
        bool text_rejected = false;
        bool button_rejected = false;
        try { second->setFontScale(invalid); } catch (const std::invalid_argument&) { text_rejected = true; }
        try { first->setFontScale(invalid); } catch (const std::invalid_argument&) { button_rejected = true; }
        expect(text_rejected && button_rejected && second->fontScale() == 2.0F && first->fontScale() == 2.0F);
    }
    first->setFontScale(1.0F);
    second->setFontScale(1.0F);
    root->append(first);
    root->append(second);
    rgui::UiTree tree;
    tree.setRoot(root);
    expect(first->parent() == root.get());

    auto replaceable = std::make_shared<rgui::Button>("replaceable");
    auto replacement = std::make_shared<rgui::Table>(1);
    bool replaced_callback_called = false;
    replaceable->setOnClick([&replaced_callback_called](rgui::Node&) { replaced_callback_called = true; });
    root->append(replaceable);
    replaceable->activate();
    const rgui::NodePtr replaced = root->replace(*replaceable, replacement);
    expect(replaced == replaceable && replaceable->parent() == nullptr && replacement->parent() == root.get() &&
           root->children().size() == 3 && root->children()[2] == replacement && tree.flushEvents() == 0 &&
           !replaced_callback_called);
    bool rejected_null_replacement = false;
    bool rejected_parented_replacement = false;
    bool rejected_cycle_replacement = false;
    try { (void)root->replace(*replacement, nullptr); } catch (const std::invalid_argument&) { rejected_null_replacement = true; }
    try { (void)root->replace(*replacement, first); } catch (const std::logic_error&) { rejected_parented_replacement = true; }
    try { (void)root->replace(*replacement, root); } catch (const std::logic_error&) { rejected_cycle_replacement = true; }
    expect(rejected_null_replacement && rejected_parented_replacement && rejected_cycle_replacement &&
           root->children()[2] == replacement);

    // A table has 1 to max_table_columns columns, checked before they are allocated.
    {
        bool rejected_none = false;
        bool rejected_wide = false;
        bool rejected_huge = false;
        try { (void)rgui::Table(0); } catch (const std::invalid_argument&) { rejected_none = true; }
        try { (void)rgui::Table(rgui::max_table_columns + 1); } catch (const std::invalid_argument&) { rejected_wide = true; }
        try { (void)rgui::Table(static_cast<std::size_t>(-1)); } catch (const std::invalid_argument&) { rejected_huge = true; }
        expect(rejected_none && rejected_wide && rejected_huge && rgui::Table(rgui::max_table_columns).columns() == rgui::max_table_columns);
        // A header has at most max_table_header_bytes bytes; a refused one changes nothing.
        rgui::Table headed(2);
        bool rejected_header = false;
        headed.setHeader(0, std::string(rgui::max_table_header_bytes, 'h'));
        headed.setHeader(1, "kept");
        try { headed.setHeader(1, std::string(rgui::max_table_header_bytes + 1, 'h')); } catch (const std::invalid_argument&) { rejected_header = true; }
        expect(rejected_header && headed.header(0).size() == rgui::max_table_header_bytes && headed.header(1) == "kept");
    }

    // A tree is at most max_tree_depth levels deep, whichever end it grows from.
    {
        std::vector<std::shared_ptr<rgui::Stack>> chain;
        for (std::size_t level = 0; level < rgui::max_tree_depth; ++level) {
            chain.push_back(std::make_shared<rgui::Stack>());
            if (level) chain[level - 1]->append(chain[level]);
        }
        auto leaf = std::make_shared<rgui::Text>("leaf");
        auto above = std::make_shared<rgui::Stack>();
        auto deep_table = std::make_shared<rgui::Table>(1);
        auto holder = std::make_shared<rgui::Stack>();
        auto held = std::make_shared<rgui::Text>("held");
        holder->append(held);
        bool rejected_below = false;
        bool rejected_above = false;
        bool rejected_cell = false;
        bool rejected_deep_replacement = false;
        try { chain.back()->append(leaf); } catch (const std::length_error&) { rejected_below = true; }
        try { above->append(chain.front()); } catch (const std::length_error&) { rejected_above = true; }
        try { deep_table->setCell(0, 0, chain.front()); } catch (const std::length_error&) { rejected_cell = true; }
        try { (void)holder->replace(*held, chain.front()); } catch (const std::length_error&) { rejected_deep_replacement = true; }
        expect(rejected_below && rejected_above && rejected_cell && rejected_deep_replacement &&
               leaf->parent() == nullptr && chain.front()->parent() == nullptr && above->children().empty() &&
               deep_table->rows() == 0 && holder->children()[0] == held);
        // One level less leaves room for one more, at either end.
        const rgui::NodePtr removed = chain[rgui::max_tree_depth - 2]->remove(*chain.back());
        chain[rgui::max_tree_depth - 2]->append(leaf);
        expect(removed == chain.back() && leaf->parent() == chain[rgui::max_tree_depth - 2].get());
        (void)chain[rgui::max_tree_depth - 2]->remove(*leaf);
        above->append(chain.front());
        expect(chain.front()->parent() == above.get());
    }

    auto anchored_old = std::make_shared<rgui::Text>("anchored old");
    auto anchored_new = std::make_shared<rgui::Button>("anchored new");
    rgui::AnchoredPanel replacement_panel({100.0F, 50.0F});
    const rgui::Anchor primary{{0.25F, 0.0F}, {0.25F, 0.0F}, 4.0F, 8.0F};
    const rgui::Anchor secondary{{0.75F, 1.0F}, {0.75F, 1.0F}, -4.0F, -8.0F};
    replacement_panel.append(anchored_old, primary, secondary);
    (void)replacement_panel.replace(*anchored_old, anchored_new);
    const rgui::Anchor replaced_primary = replacement_panel.anchor(*anchored_new);
    const std::optional<rgui::Anchor>& replaced_secondary = replacement_panel.secondAnchor(*anchored_new);
    expect(replaced_primary.self == primary.self && replaced_primary.target == primary.target &&
           replaced_primary.offsetX == primary.offsetX && replaced_primary.offsetY == primary.offsetY &&
           replaced_secondary && replaced_secondary->self == secondary.self &&
           replaced_secondary->target == secondary.target && replaced_secondary->offsetX == secondary.offsetX &&
           replaced_secondary->offsetY == secondary.offsetY);

    rgui::Window overlay("overlay");
    expect(overlay.backgroundAlpha() == 1.0F && overlay.decorated() && overlay.movable() && overlay.resizable());
    overlay.setBackgroundAlpha(0.4F);
    overlay.setDecorated(false);
    overlay.setMovable(false);
    overlay.setResizable(false);
    bool rejected_window_alpha = false;
    try { overlay.setBackgroundAlpha(1.1F); } catch (const std::invalid_argument&) { rejected_window_alpha = true; }
    expect(rejected_window_alpha && overlay.backgroundAlpha() == 0.4F && !overlay.decorated() &&
           !overlay.movable() && !overlay.resizable());
    rgui::WindowLayout mixed_auto_layout{{0.0F, 100.0F}, rgui::PanelExtent::automatic,
                                         rgui::PanelExtent::fixed, {{0.5F, 0.5F}, {0.5F, 0.5F}}};
    bool rejected_mixed_auto_layout = false;
    try { overlay.setScreenLayout(mixed_auto_layout); }
    catch (const std::invalid_argument&) { rejected_mixed_auto_layout = true; }
    rgui::WindowLayout secondary_auto_layout{{0.0F, 0.0F}, rgui::PanelExtent::automatic,
                                             rgui::PanelExtent::automatic, {{0.0F, 0.0F}, {0.0F, 0.0F}}};
    secondary_auto_layout.secondary = rgui::Anchor{{1.0F, 1.0F}, {1.0F, 1.0F}};
    bool rejected_secondary_auto_layout = false;
    try { overlay.setScreenLayout(secondary_auto_layout); }
    catch (const std::invalid_argument&) { rejected_secondary_auto_layout = true; }
    bool rejected_auto_anchored_panel = false;
    try {
        rgui::AnchoredPanel invalid_auto_panel({100.0F, 50.0F}, rgui::PanelExtent::automatic,
                                               rgui::PanelExtent::fixed);
    } catch (const std::invalid_argument&) { rejected_auto_anchored_panel = true; }
    expect(rejected_mixed_auto_layout && rejected_secondary_auto_layout && rejected_auto_anchored_panel &&
           !overlay.screenLayout());

    bool activated = false;
    first->setOnClick([&activated](rgui::Node&) { activated = true; });
    first->activate();
    expect(!activated);
    expect(tree.flushEvents() == 1);
    expect(activated);
    activated = false;
    first->setEnabled(false);
    first->activate();
    expect(tree.flushEvents() == 0);

    bool snapshot_callback = false;
    first->setEnabled(true);
    first->setOnClick([&snapshot_callback](rgui::Node&) { snapshot_callback = true; });
    first->activate();
    first->setOnClick([](rgui::Node&) {});
    first->setLabel("changed while queued");
    expect(tree.flushEvents() == 1);
    expect(snapshot_callback);

    auto clickable_text = std::make_shared<rgui::Text>("clickable");
    root->append(clickable_text);
    rgui::Node* clicked_text_target = nullptr;
    clickable_text->setOnClick([&clicked_text_target](rgui::Node& node) {
        clicked_text_target = &node;
    });
    clickable_text->activate();
    expect(clicked_text_target == nullptr);
    expect(tree.flushEvents() == 1);
    expect(clicked_text_target == clickable_text.get());
    clicked_text_target = nullptr;
    clickable_text->setEnabled(false);
    clickable_text->activate();
    expect(tree.flushEvents() == 0);
    clickable_text->setEnabled(true);

    auto selectable = std::make_shared<rgui::Selectable>("Map A");
    root->append(selectable);
    expect(selectable->label() == "Map A" && !selectable->selected());
    selectable->setSelected(true);
    expect(selectable->selected());
    selectable->setSelected(false);
    bool selectable_callback_called = false;
    rgui::Node* selectable_callback_target = nullptr;
    selectable->setOnClick([&](rgui::Node& node) {
        selectable_callback_called = true;
        selectable_callback_target = &node;
    });
    selectable->activate();
    expect(!selectable_callback_called && tree.flushEvents() == 1 && selectable_callback_called &&
           selectable_callback_target == selectable.get() && !selectable->selected());
    selectable->setEnabled(false);
    selectable_callback_called = false;
    selectable->activate();
    expect(tree.flushEvents() == 0 && !selectable_callback_called);
    selectable->setEnabled(true);

    bool text_snapshot_callback = false;
    clickable_text->setOnClick([&text_snapshot_callback](rgui::Node&) {
        text_snapshot_callback = true;
    });
    clickable_text->activate();
    clickable_text->setOnClick([](rgui::Node&) {});
    expect(tree.flushEvents() == 1);
    expect(text_snapshot_callback);

    bool detached_text_called = false;
    clickable_text->setOnClick([&detached_text_called](rgui::Node&) {
        detached_text_called = true;
    });
    clickable_text->activate();
    const rgui::NodePtr removed_text = root->remove(*clickable_text);
    expect(tree.flushEvents() == 0);
    expect(!detached_text_called);

    auto self_removing = std::make_shared<rgui::Button>("remove me");
    root->append(self_removing);
    self_removing->setOnClick([&root](rgui::Node& button) { (void)root->remove(button); });
    self_removing->activate();
    expect(tree.flushEvents() == 1);
    expect(self_removing->parent() == nullptr);

    auto discarded = std::make_shared<rgui::Button>("discarded");
    bool discarded_called = false;
    discarded->setOnClick([&discarded_called](rgui::Node&) { discarded_called = true; });
    root->append(discarded);
    discarded->activate();
    const rgui::NodePtr removed_discarded = root->remove(*discarded);
    expect(tree.flushEvents() == 0);
    expect(!discarded_called);

    int deferred_dispatches = 0;
    first->setOnClick([&deferred_dispatches](rgui::Node& node) {
        ++deferred_dispatches;
        if (deferred_dispatches == 1) static_cast<rgui::Button&>(node).activate();
    });
    first->activate();
    expect(tree.flushEvents() == 1);
    expect(tree.pendingEventCount() == 1);
    expect(tree.flushEvents() == 1);
    expect(deferred_dispatches == 2);

    auto transferable_root = std::make_shared<rgui::Window>("transferable");
    {
        rgui::UiTree temporary_tree;
        temporary_tree.setRoot(transferable_root);
    }
    rgui::UiTree replacement_tree;
    replacement_tree.setRoot(transferable_root);
    expect(replacement_tree.root() == transferable_root);

    auto moved_root = std::make_shared<rgui::Window>("moved");
    auto moved_button = std::make_shared<rgui::Button>("moved button");
    bool moved_callback = false;
    moved_button->setOnClick([&moved_callback](rgui::Node&) { moved_callback = true; });
    moved_root->append(moved_button);
    rgui::UiTree original_tree;
    original_tree.setRoot(moved_root);
    moved_button->activate();
    rgui::UiTree moved_tree = std::move(original_tree);
    expect(moved_tree.flushEvents() == 1 && moved_callback);

    const rgui::NodePtr detached = root->remove(*second);
    expect(detached.get() == second.get());
    expect(second->parent() == nullptr);
    bool rejected_multiple_parent = false;
    try { root->append(first); } catch (const std::logic_error&) { rejected_multiple_parent = true; }
    expect(rejected_multiple_parent);

    auto panel = std::make_shared<rgui::AnchoredPanel>(rgui::Size{100.0F, 50.0F});
    auto panel_origin = std::make_shared<RecordingNode>(rgui::Size{1.0F, 1.0F});
    auto centred = std::make_shared<RecordingNode>(rgui::Size{20.0F, 10.0F});
    auto stretched = std::make_shared<ProposalRecordingNode>();
    panel->append(panel_origin);
    panel->append(centred, {{0.5F, 0.0F}, {0.5F, 0.0F}});
    panel->append(stretched,
                  {{0.0F, 0.0F}, {0.0F, 0.0F}, 10.0F, 15.0F},
                  {{1.0F, 0.0F}, {1.0F, 0.0F}, -10.0F, 15.0F});
    root->append(panel);
    expect(panel->measure().width == 100.0F && panel->measure().height == 50.0F);
    expect(panel->anchor(*centred).self == rgui::AnchorPoint{0.5F, 0.0F});
    bool rejected_invalid_anchor = false;
    try {
        panel->setAnchor(*centred, {{-0.1F, 0.0F}, {0.0F, 0.0F}});
    } catch (const std::invalid_argument&) {
        rejected_invalid_anchor = true;
    }
    expect(rejected_invalid_anchor);

    auto table = std::make_shared<rgui::Table>(2);
    table->setHeader(0, "Name");
    table->setHeader(1, "Value");
    table->setCell(0, 0, std::make_shared<rgui::Text>("Health"));
    table->setCell(0, 1, std::make_shared<rgui::Text>("100"));
    root->append(table);
    expect(table->columns() == 2 && table->rows() == 1 && table->header(0) == "Name" &&
           table->cell(0, 0) != nullptr && table->cell(0, 1) != nullptr);
    const rgui::Color red{1.0F, 0.0F, 0.0F, 1.0F};
    expect(red.red() == 1.0F && red.green() == 0.0F && red.blue() == 0.0F && red.alpha() == 1.0F);
    bool rejected_color = true;
    for (const float invalid : {-0.1F, 1.1F, std::numeric_limits<float>::infinity(),
                                std::numeric_limits<float>::quiet_NaN()}) {
        bool component_rejected = false;
        try { static_cast<void>(rgui::Color(invalid, 0.0F, 0.0F, 1.0F)); }
        catch (const std::invalid_argument&) { component_rejected = true; }
        rejected_color = rejected_color && component_rejected;
    }
    expect(rejected_color);
    table->setRowColor(3, red);
    expect(table->rows() == 4 && table->rowColor(3) && *table->rowColor(3) == red && !table->rowColor(2));
    table->clearRowColor(3);
    expect(!table->rowColor(3));
    expect(table->innerHorizontalBorders() && table->outerHorizontalBorders() &&
           table->innerVerticalBorders() && table->outerVerticalBorders());
    table->setInnerHorizontalBorders(false);
    expect(!table->innerHorizontalBorders() && table->outerHorizontalBorders() &&
           table->innerVerticalBorders() && table->outerVerticalBorders());
    table->setOuterHorizontalBorders(false);
    expect(!table->innerHorizontalBorders() && !table->outerHorizontalBorders() &&
           table->innerVerticalBorders() && table->outerVerticalBorders());
    table->setHorizontalBorders(true);
    expect(table->innerHorizontalBorders() && table->outerHorizontalBorders() &&
           table->innerVerticalBorders() && table->outerVerticalBorders());
    table->setInnerVerticalBorders(false);
    expect(table->innerHorizontalBorders() && table->outerHorizontalBorders() &&
           !table->innerVerticalBorders() && table->outerVerticalBorders());
    table->setOuterVerticalBorders(false);
    expect(table->innerHorizontalBorders() && table->outerHorizontalBorders() &&
           !table->innerVerticalBorders() && !table->outerVerticalBorders());
    table->setVerticalBorders(false);
    expect(table->innerHorizontalBorders() && table->outerHorizontalBorders() &&
           !table->innerVerticalBorders() && !table->outerVerticalBorders());
    table->setVerticalBorders(true);
    table->setColumnFit(0);
    table->setColumnWeight(1, 2.0F);
    bool rejected_table_column = false;
    bool rejected_table_width = false;
    bool rejected_table_weight = false;
    try { table->setColumnFit(2); } catch (const std::out_of_range&) { rejected_table_column = true; }
    try { table->setColumnWidth(0, 0.0F); } catch (const std::invalid_argument&) { rejected_table_width = true; }
    try { table->setColumnWeight(1, -1.0F); } catch (const std::invalid_argument&) { rejected_table_weight = true; }
    expect(rejected_table_column && rejected_table_width && rejected_table_weight);
    bool rejected_empty_table = false;
    try { static_cast<void>(rgui::Table(0)); } catch (const std::invalid_argument&) { rejected_empty_table = true; }
    expect(rejected_empty_table);

    auto model_table = std::make_shared<rgui::Table>(2);
    expect(model_table->rows() == 0);
    auto retained_cell = std::make_shared<rgui::Button>("retained cell");
    model_table->setCell(2, 1, retained_cell);
    expect(model_table->rows() == 3 && model_table->cell(2, 1) == retained_cell &&
           model_table->cell(0, 0) == nullptr && retained_cell->parent() == model_table.get());
    model_table->setCell(2, 1, retained_cell);
    auto replacement_cell = std::make_shared<rgui::Text>("replacement cell");
    model_table->setCell(2, 1, replacement_cell);
    expect(retained_cell->parent() == nullptr && replacement_cell->parent() == model_table.get());
    model_table->clearCell(2, 1);
    expect(model_table->cell(2, 1) == nullptr && replacement_cell->parent() == nullptr);
    model_table->setCell(1, 0, replacement_cell);
    model_table->resizeRows(1);
    expect(model_table->rows() == 1 && replacement_cell->parent() == nullptr);
    model_table->resizeRows(3);
    expect(model_table->rows() == 3 && model_table->cell(2, 1) == nullptr);
    bool rejected_cell_row = false;
    bool rejected_cell_column = false;
    bool rejected_clear_row = false;
    bool rejected_null_cell = false;
    bool rejected_parented_cell = false;
    bool rejected_table_cycle = false;
    try { static_cast<void>(model_table->cell(3, 0)); } catch (const std::out_of_range&) { rejected_cell_row = true; }
    try { static_cast<void>(model_table->cell(0, 2)); } catch (const std::out_of_range&) { rejected_cell_column = true; }
    try { model_table->clearCell(3, 0); } catch (const std::out_of_range&) { rejected_clear_row = true; }
    try { model_table->setCell(0, 0, nullptr); } catch (const std::invalid_argument&) { rejected_null_cell = true; }
    try { model_table->setCell(0, 0, first); } catch (const std::logic_error&) { rejected_parented_cell = true; }
    auto cyclic_table = std::make_shared<rgui::Table>(1);
    try { cyclic_table->setCell(0, 0, cyclic_table); } catch (const std::logic_error&) { rejected_table_cycle = true; }
    expect(rejected_cell_row && rejected_cell_column && rejected_clear_row && rejected_null_cell &&
           rejected_parented_cell && rejected_table_cycle);
    auto table_button = std::make_shared<rgui::Button>("table callback");
    bool detached_table_callback_called = false;
    table_button->setOnClick([&detached_table_callback_called](rgui::Node&) {
        detached_table_callback_called = true;
    });
    model_table->setCell(0, 0, table_button);
    root->append(model_table);
    table_button->activate();
    model_table->clearCell(0, 0);
    expect(tree.flushEvents() == 0 && !detached_table_callback_called);
    auto destructor_cell = std::make_shared<rgui::Text>("destructor cell");
    {
        auto temporary_table = std::make_shared<rgui::Table>(1);
        temporary_table->setCell(0, 0, destructor_cell);
    }
    expect(destructor_cell->parent() == nullptr);

    auto justified_table = std::make_shared<rgui::Table>(3);
    for (std::size_t column = 0; column < justified_table->columns(); ++column) {
        justified_table->setColumnWidth(column, 100.0F);
    }
    justified_table->setColumnJustify(0, rgui::Justification::start, rgui::Justification::start);
    justified_table->setColumnJustify(1, rgui::Justification::center, rgui::Justification::center);
    justified_table->setColumnJustify(2, rgui::Justification::end, rgui::Justification::end);
    bool rejected_justification_column = false;
    try {
        justified_table->setColumnJustify(3, rgui::Justification::start, rgui::Justification::start);
    } catch (const std::out_of_range&) {
        rejected_justification_column = true;
    }
    expect(rejected_justification_column);
    auto justified_start = std::make_shared<TablePositionRecordingNode>(rgui::Size{20.0F, 30.0F});
    auto justified_center = std::make_shared<TablePositionRecordingNode>(rgui::Size{20.0F, 20.0F});
    auto justified_end = std::make_shared<TablePositionRecordingNode>(rgui::Size{20.0F, 10.0F});
    justified_table->setCell(0, 0, justified_start);
    justified_table->setCell(0, 1, justified_center);
    justified_table->setCell(0, 2, justified_end);

    auto score_table = std::make_shared<rgui::Table>(3);
    score_table->setHeader(0, "Player");
    score_table->setHeader(1, "Score");
    score_table->setHeader(2, "Details");
    score_table->setColumnFit(0);
    score_table->setColumnWidth(1, 96.0F);
    score_table->setColumnWeight(2, 2.0F);
    auto player_width = std::make_shared<TableWidthRecordingNode>();
    auto score_width = std::make_shared<TableWidthRecordingNode>();
    auto details_width = std::make_shared<TableWidthRecordingNode>();
    score_table->setCell(0, 0, player_width);
    score_table->setCell(0, 1, score_width);
    score_table->setCell(0, 2, details_width);

    auto default_table = std::make_shared<rgui::Table>(2);
    auto default_first_width = std::make_shared<TableWidthRecordingNode>();
    auto default_second_width = std::make_shared<TableWidthRecordingNode>();
    default_table->setCell(0, 0, default_first_width);
    default_table->setCell(0, 1, default_second_width);

    auto replace_fit_parent = std::make_shared<rgui::Stack>();
    auto replace_fit_old = std::make_shared<rgui::Text>("old table");
    auto replace_fit_new = std::make_shared<rgui::Table>(2);
    auto replace_fit_width = std::make_shared<TableWidthRecordingNode>(rgui::Size{175.0F, 10.0F});
    replace_fit_new->setHeader(0, "Name");
    replace_fit_new->setColumnFit(0);
    replace_fit_new->setColumnWeight(1, 1.0F);
    replace_fit_new->setCell(0, 0, replace_fit_width);
    replace_fit_new->setCell(0, 1, std::make_shared<rgui::Text>("value"));
    replace_fit_parent->append(replace_fit_old);
    (void)replace_fit_parent->replace(*replace_fit_old, replace_fit_new);

    auto logical_rows = std::make_shared<rgui::Table>(2);
    auto hidden_slot = std::make_shared<TablePositionRecordingNode>(rgui::Size{20.0F, 10.0F});
    auto first_visible_slot = std::make_shared<TablePositionRecordingNode>(rgui::Size{20.0F, 10.0F});
    auto next_row_first_slot = std::make_shared<TablePositionRecordingNode>(rgui::Size{20.0F, 10.0F});
    hidden_slot->setVisible(false);
    logical_rows->setCell(0, 0, hidden_slot);
    logical_rows->setCell(0, 1, first_visible_slot);
    logical_rows->setCell(1, 0, next_row_first_slot);
    logical_rows->setRowColor(1, rgui::Color{0.0F, 1.0F, 0.0F, 1.0F});

    auto scrollArea = std::make_shared<rgui::ScrollArea>(rgui::Size{160.0F, 40.0F});
    auto scroll_contents = std::make_shared<ScrollRecordingNode>();
    scrollArea->append(scroll_contents);
    root->append(scrollArea);
    expect(scrollArea->size().width == 160.0F && scrollArea->size().height == 40.0F);
    bool replacement_during_draw_rejected = false;
    root->append(std::make_shared<ReplaceDuringDrawNode>(*root, std::make_shared<rgui::Text>("replacement"),
                                                         replacement_during_draw_rejected));
    bool table_mutation_during_draw_rejected = false;
    auto mutation_table = std::make_shared<rgui::Table>(1);
    mutation_table->setCell(0, 0,
        std::make_shared<SetTableCellDuringDrawNode>(*mutation_table, table_mutation_during_draw_rejected));
    root->append(mutation_table);

    ImGui::CreateContext();
    ImGui::GetIO().DisplaySize = {640.0F, 480.0F};
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    ImGui::NewFrame();

    auto stable_id_root = std::make_shared<rgui::Window>("stable id test root");
    auto stable_id_button = std::make_shared<rgui::Button>("before");
    auto stable_id_text = std::make_shared<rgui::Text>("text before");
    auto stable_id_selectable = std::make_shared<rgui::Selectable>("selectable before");
    stable_id_root->append(stable_id_button);
    stable_id_root->append(stable_id_text);
    stable_id_root->append(stable_id_selectable);
    rgui::UiTree stable_id_tree;
    stable_id_tree.setRoot(stable_id_root);
    bool stable_id_button_clicked = false;
    stable_id_button->setOnClick([&stable_id_button_clicked](rgui::Node&) {
        stable_id_button_clicked = true;
    });
    bool stable_id_selectable_clicked = false;
    stable_id_selectable->setOnClick([&stable_id_selectable_clicked](rgui::Node&) {
        stable_id_selectable_clicked = true;
    });

    ImGui::SetNextWindowPos({0.0F, 0.0F}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({300.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("stable widget identity");
    stable_id_button->draw();
    const ImGuiID button_id_before = ImGui::GetItemID();
    const ImVec2 button_min = ImGui::GetItemRectMin();
    const ImVec2 button_max = ImGui::GetItemRectMax();
    stable_id_text->draw();
    const ImGuiID text_id_before = ImGui::GetItemID();
    stable_id_selectable->draw();
    const ImGuiID selectable_id_before = ImGui::GetItemID();
    const ImVec2 selectable_min = ImGui::GetItemRectMin();
    const ImVec2 selectable_max = ImGui::GetItemRectMax();
    ImGui::End();
    ImGui::EndFrame();

    stable_id_button->setLabel("after");
    stable_id_text->setValue("text after");
    stable_id_selectable->setLabel("selectable after");
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0F, 0.0F}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({300.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("stable widget identity");
    stable_id_button->draw();
    const ImGuiID button_id_after = ImGui::GetItemID();
    stable_id_text->draw();
    const ImGuiID text_id_after = ImGui::GetItemID();
    stable_id_selectable->draw();
    const ImGuiID selectable_id_after = ImGui::GetItemID();
    ImGui::End();
    ImGui::EndFrame();
    expect(button_id_before == button_id_after && text_id_before == text_id_after &&
           selectable_id_before == selectable_id_after && button_id_before != 0 && text_id_before != 0 &&
           selectable_id_before != 0);

    ImGui::GetIO().MousePos = {(button_min.x + button_max.x) * 0.5F,
                               (button_min.y + button_max.y) * 0.5F};
    ImGui::GetIO().MouseDown[ImGuiMouseButton_Left] = true;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0F, 0.0F}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({300.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("stable widget identity");
    stable_id_button->draw();
    ImGui::End();
    ImGui::EndFrame();

    ImGui::GetIO().MouseDown[ImGuiMouseButton_Left] = false;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0F, 0.0F}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({300.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("stable widget identity");
    stable_id_button->draw();
    ImGui::End();
    ImGui::EndFrame();
    expect(stable_id_tree.flushEvents() == 1 && stable_id_button_clicked);

    ImGui::GetIO().MousePos = {(selectable_min.x + selectable_max.x) * 0.5F,
                               (selectable_min.y + selectable_max.y) * 0.5F};
    ImGui::GetIO().MouseDown[ImGuiMouseButton_Left] = true;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0F, 0.0F}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({300.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("stable widget identity");
    stable_id_button->draw();
    stable_id_text->draw();
    stable_id_selectable->draw();
    ImGui::End();
    ImGui::EndFrame();

    ImGui::GetIO().MouseDown[ImGuiMouseButton_Left] = false;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0F, 0.0F}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({300.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("stable widget identity");
    stable_id_button->draw();
    stable_id_text->draw();
    stable_id_selectable->draw();
    ImGui::End();
    ImGui::EndFrame();
    expect(stable_id_tree.flushEvents() == 1 && stable_id_selectable_clicked &&
           !stable_id_selectable->selected());

    stable_id_selectable->setEnabled(false);
    ImGui::GetIO().MouseDown[ImGuiMouseButton_Left] = true;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0F, 0.0F}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({300.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("stable widget identity");
    stable_id_button->draw();
    stable_id_text->draw();
    stable_id_selectable->draw();
    ImGui::End();
    ImGui::EndFrame();

    ImGui::GetIO().MouseDown[ImGuiMouseButton_Left] = false;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0F, 0.0F}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({300.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("stable widget identity");
    stable_id_button->draw();
    stable_id_text->draw();
    stable_id_selectable->draw();
    ImGui::End();
    ImGui::EndFrame();
    expect(stable_id_tree.flushEvents() == 0 && stable_id_selectable_clicked);
    stable_id_selectable->setEnabled(true);

    ImGui::GetIO().MousePos = {-1000.0F, -1000.0F};
    ImGui::NewFrame();

    rgui::Text scaled_text("font scaling");
    const rgui::Size normal_text_size = scaled_text.measure();
    const float font_size_before = ImGui::GetFontSize();
    scaled_text.setFontScale(2.0F);
    const rgui::Size scaled_text_size = scaled_text.measure();
    expect(std::fabs(scaled_text_size.width - normal_text_size.width * 2.0F) < 1.0F &&
           std::fabs(scaled_text_size.height - normal_text_size.height * 2.0F) < 1.0F &&
           ImGui::GetFontSize() == font_size_before);
    scaled_text.draw();
    expect(ImGui::GetFontSize() == font_size_before);

    rgui::Button scaled_button("font scaling");
    const rgui::Size normal_button_size = scaled_button.measure();
    const ImVec2 frame_padding = ImGui::GetStyle().FramePadding;
    scaled_button.setFontScale(2.0F);
    const rgui::Size scaled_button_size = scaled_button.measure();
    expect(std::fabs(scaled_button_size.width -
                     ((normal_button_size.width - frame_padding.x * 2.0F) * 2.0F + frame_padding.x * 2.0F)) < 1.0F &&
           std::fabs(scaled_button_size.height -
                     ((normal_button_size.height - frame_padding.y * 2.0F) * 2.0F + frame_padding.y * 2.0F)) < 1.0F &&
           ImGui::GetFontSize() == font_size_before);
    scaled_button.draw();
    expect(ImGui::GetFontSize() == font_size_before);
    CustomNode custom;
    custom.draw();
    tree.draw();
    expect(replacement_during_draw_rejected && table_mutation_during_draw_rejected);
    ImGui::SetNextWindowSize({500.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("replacement fit table test");
    replace_fit_parent->draw();
    ImGui::End();
    expect(replace_fit_width->width() >= 174.0F);
    overlay.setScreenLayout({{200.0F, 100.0F}, rgui::PanelExtent::fixed, rgui::PanelExtent::fixed,
                             {{0.5F, 0.5F}, {0.5F, 0.5F}}});
    overlay.draw();
    const std::string overlay_name = "overlay###rgui-" + std::to_string(overlay.id());
    ImGuiWindow* overlay_window = ImGui::FindWindowByName(overlay_name.c_str());
    expect(overlay.screenLayout() && overlay_window && std::fabs(overlay_window->Pos.x - 220.0F) < 1.0F &&
           std::fabs(overlay_window->Pos.y - 190.0F) < 1.0F && std::fabs(overlay_window->Size.x - 200.0F) < 1.0F &&
           std::fabs(overlay_window->Size.y - 100.0F) < 1.0F &&
           (overlay_window->Flags & (ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize)) ==
               (ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize));
    expect(centred->position().x - panel_origin->position().x == 40.0F);
    expect(centred->position().y == panel_origin->position().y);
    expect(stretched->proposal().width && *stretched->proposal().width == 80.0F);
    expect(!stretched->proposal().height);
    expect(stretched->drawn_size().width == 80.0F && stretched->drawn_size().height == 8.0F);
    expect(first->measure(rgui::SizeProposal{120.0F, std::nullopt}).width == 120.0F);
    ImGui::Begin("fill panel test");
    auto fill_panel = std::make_shared<rgui::AnchoredPanel>(
        rgui::Size{0.0F, 0.0F}, rgui::PanelExtent::fill, rgui::PanelExtent::fill);
    const rgui::Size available{ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y};
    const rgui::Size filled = fill_panel->measure();
    expect(filled.width == available.width && filled.height == available.height);
    fill_panel->draw();
    ImGui::End();
    ImGui::Begin("scroll area test");
    scrollArea->draw();
    ImGui::End();
    expect(scrollArea->bordered() &&
           (scroll_contents->child_flags() & ImGuiChildFlags_Borders) != 0);
    ImGui::SetNextWindowSize({500.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("score table test");
    score_table->draw();
    ImGui::End();
    expect(score_width->width() >= 95.0F && score_width->width() <= 97.0F);
    expect(details_width->width() > score_width->width());
    expect(player_width->width() > 0.0F);
    ImGui::SetNextWindowSize({500.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("default table sizing test");
    default_table->draw();
    ImGui::End();
    expect(default_first_width->width() >= default_second_width->width() - 1.0F &&
           default_first_width->width() <= default_second_width->width() + 1.0F);
    ImGui::SetNextWindowSize({400.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("logical table rows test");
    logical_rows->draw();
    ImGui::End();
    expect(first_visible_slot->position().x > next_row_first_slot->position().x + 1.0F &&
           next_row_first_slot->position().y > first_visible_slot->position().y + 1.0F);
    ImGui::SetNextWindowSize({400.0F, 200.0F}, ImGuiCond_Always);
    ImGui::Begin("justified table test");
    justified_table->draw();
    ImGui::End();
    const float center_offset = justified_start->remainingWidth() - justified_center->remainingWidth();
    const float end_offset = justified_start->remainingWidth() - justified_end->remainingWidth();
    const float column_pitch = justified_center->position().x - justified_start->position().x - center_offset;
    expect(std::fabs(center_offset - 40.0F) < 1.0F);
    expect(std::fabs(end_offset - 80.0F) < 1.0F);
    expect(std::fabs((justified_end->position().x - justified_start->position().x - end_offset) -
                     column_pitch * 2.0F) < 1.0F);
    expect(std::fabs((justified_center->position().y - justified_start->position().y) - 5.0F) < 1.0F);
    expect(std::fabs((justified_end->position().y - justified_start->position().y) - 20.0F) < 1.0F);
    ImGui::EndFrame();
    ImGui::NewFrame();
    rgui::WindowLayout stretched_layout{{0.0F, 0.0F}, rgui::PanelExtent::fixed, rgui::PanelExtent::fixed,
                                        {{0.0F, 0.0F}, {0.0F, 0.0F}}};
    stretched_layout.secondary = rgui::Anchor{{1.0F, 1.0F}, {1.0F, 1.0F}};
    overlay.setScreenLayout(stretched_layout);
    overlay.draw();
    expect(std::fabs(overlay_window->Size.x - 640.0F) < 1.0F && std::fabs(overlay_window->Size.y - 480.0F) < 1.0F);
    scrollArea->setBordered(false);
    ImGui::Begin("scroll area test");
    scrollArea->draw();
    ImGui::End();
    expect(!scrollArea->bordered() &&
           (scroll_contents->child_flags() & ImGuiChildFlags_Borders) == 0 &&
           scroll_contents->scroll_max_y() > 0.0F);
    scrollArea->setBordered(true);
    ImGui::EndFrame();

    // A scrollable roster accepts both anchor-derived dimensions, in physical
    // pixels, rather than expanding to the rest of the parent window.
    auto anchored_scroll = std::make_shared<rgui::ScrollArea>(rgui::Size{0.0F, 0.0F});
    auto anchored_contents = std::make_shared<ScrollRecordingNode>();
    anchored_scroll->append(anchored_contents);
    rgui::AnchoredPanel roster_panel({400.0F, 240.0F});
    roster_panel.append(anchored_scroll, {{0.0F, 0.0F}, {0.0F, 0.0F}},
                        {{1.0F, 1.0F}, {0.5F, 0.5F}});
    for (int frame = 0; frame < 2; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({500.0F, 360.0F});
        ImGui::Begin("anchored roster test");
        roster_panel.draw();
        ImGui::End();
        expect(std::fabs(anchored_contents->window_size().x - 200.0F) < 1.0F &&
               std::fabs(anchored_contents->window_size().y - 120.0F) < 1.0F);
        ImGui::EndFrame();
    }
    expect(anchored_contents->scroll_max_y() > 0.0F);
    ImGui::NewFrame();
    overlay.setScreenLayout({{0.0F, 0.0F}, rgui::PanelExtent::fill, rgui::PanelExtent::fill,
                             {{0.0F, 0.0F}, {0.0F, 0.0F}}});
    overlay.draw();
    expect(std::fabs(overlay_window->Size.x - 640.0F) < 1.0F && std::fabs(overlay_window->Size.y - 480.0F) < 1.0F);
    overlay.clearScreenLayout();
    expect(!overlay.screenLayout());
    ImGui::EndFrame();

    auto auto_size_window = std::make_shared<rgui::Window>("auto size window");
    auto_size_window->setMovable(false);
    auto_size_window->setResizable(false);
    auto auto_size_text = std::make_shared<rgui::Text>("short content");
    auto_size_window->append(auto_size_text);
    auto_size_window->setScreenLayout({{0.0F, 0.0F}, rgui::PanelExtent::automatic,
                                       rgui::PanelExtent::automatic,
                                       {{0.5F, 0.5F}, {0.5F, 0.5F}, 10.0F, -5.0F}});
    const std::string auto_size_window_name = "auto size window###rgui-" +
                                              std::to_string(auto_size_window->id());
    ImGui::NewFrame();
    auto_size_window->draw();
    ImGuiWindow* auto_size_imgui_window = ImGui::FindWindowByName(auto_size_window_name.c_str());
    const ImGuiViewport* auto_size_viewport = ImGui::GetMainViewport();
    expect(auto_size_imgui_window &&
           (auto_size_imgui_window->Flags & ImGuiWindowFlags_AlwaysAutoResize) != 0);
    ImGui::EndFrame();
    ImGui::NewFrame();
    auto_size_window->draw();
    auto_size_imgui_window = ImGui::FindWindowByName(auto_size_window_name.c_str());
    expect(auto_size_imgui_window &&
           std::fabs(auto_size_imgui_window->Pos.x + auto_size_imgui_window->Size.x * 0.5F -
                     (auto_size_viewport->Pos.x + auto_size_viewport->Size.x * 0.5F + 10.0F)) < 1.0F &&
           std::fabs(auto_size_imgui_window->Pos.y + auto_size_imgui_window->Size.y * 0.5F -
                     (auto_size_viewport->Pos.y + auto_size_viewport->Size.y * 0.5F - 5.0F)) < 1.0F);
    const ImVec2 short_auto_size = auto_size_imgui_window ? auto_size_imgui_window->Size : ImVec2{};
    ImGui::EndFrame();
    auto_size_text->setValue("content that is long enough to resize this window automatically");
    ImGui::NewFrame();
    auto_size_window->draw();
    auto_size_imgui_window = ImGui::FindWindowByName(auto_size_window_name.c_str());
    expect(auto_size_imgui_window);
    ImGui::EndFrame();
    ImGui::NewFrame();
    auto_size_window->draw();
    auto_size_imgui_window = ImGui::FindWindowByName(auto_size_window_name.c_str());
    expect(auto_size_imgui_window && auto_size_imgui_window->Size.x > short_auto_size.x + 40.0F &&
           std::fabs(auto_size_imgui_window->Pos.x + auto_size_imgui_window->Size.x * 0.5F -
                     (auto_size_viewport->Pos.x + auto_size_viewport->Size.x * 0.5F + 10.0F)) < 1.0F &&
           std::fabs(auto_size_imgui_window->Pos.y + auto_size_imgui_window->Size.y * 0.5F -
                     (auto_size_viewport->Pos.y + auto_size_viewport->Size.y * 0.5F - 5.0F)) < 1.0F);
    ImGui::EndFrame();

    // A movable auto-sized window keeps its dragged position across draws.
    auto_size_window->setMovable(true);
    ImGui::SetWindowPos(auto_size_imgui_window, {30.0F, 40.0F});
    ImGui::NewFrame();
    auto_size_window->draw();
    expect(std::fabs(auto_size_imgui_window->Pos.x - 30.0F) < 1.0F &&
           std::fabs(auto_size_imgui_window->Pos.y - 40.0F) < 1.0F &&
           (auto_size_imgui_window->Flags & ImGuiWindowFlags_NoMove) == 0 &&
           (auto_size_imgui_window->Flags & ImGuiWindowFlags_AlwaysAutoResize) != 0);
    ImGui::EndFrame();

    rgui::UiTree layout_tree;
    expect(layout_tree.layoutScale() == 1.0F);
    for (const float invalid : {0.0F, -1.0F, std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(),
                                std::numeric_limits<float>::quiet_NaN()}) {
        bool rejected = false;
        try { layout_tree.setLayoutScale(invalid); } catch (const std::invalid_argument&) { rejected = true; }
        expect(rejected && layout_tree.layoutScale() == 1.0F);
    }

    auto scale_root = std::make_shared<rgui::Window>("layout scale test");
    scale_root->setDecorated(false);
    scale_root->setMovable(false);
    scale_root->setResizable(false);
    scale_root->setScreenLayout({{200.0F, 100.0F}, rgui::PanelExtent::fixed, rgui::PanelExtent::fixed,
                                 {{0.5F, 0.5F}, {0.5F, 0.5F}, 10.0F, 20.0F}});
    auto scale_stack = std::make_shared<rgui::Stack>();
    auto scale_panel = std::make_shared<rgui::AnchoredPanel>(rgui::Size{100.0F, 50.0F});
    auto scale_proposal = std::make_shared<ProposalRecordingNode>();
    scale_panel->append(scale_proposal,
                        {{0.0F, 0.0F}, {0.0F, 0.0F}, 10.0F, 5.0F},
                        {{1.0F, 1.0F}, {1.0F, 1.0F}, -10.0F, -5.0F});
    scale_stack->append(scale_panel);
    auto scale_scroll = std::make_shared<rgui::ScrollArea>(rgui::Size{80.0F, 30.0F});
    auto scale_scroll_contents = std::make_shared<ScrollRecordingNode>();
    scale_scroll->append(scale_scroll_contents);
    scale_stack->append(scale_scroll);
    auto scale_table = std::make_shared<rgui::Table>(3);
    scale_table->setColumnWidth(0, 40.0F);
    scale_table->setColumnFit(1);
    scale_table->setColumnWeight(2, 2.0F);
    auto scale_fixed_width = std::make_shared<TableWidthRecordingNode>();
    auto scale_fit_width = std::make_shared<TableWidthRecordingNode>(rgui::Size{50.0F, 10.0F});
    auto scale_stretch_width = std::make_shared<TableWidthRecordingNode>();
    scale_table->setCell(0, 0, scale_fixed_width);
    scale_table->setCell(0, 1, scale_fit_width);
    scale_table->setCell(0, 2, scale_stretch_width);
    scale_stack->append(scale_table);
    auto scale_fill_panel = std::make_shared<rgui::AnchoredPanel>(
        rgui::Size{0.0F, 0.0F}, rgui::PanelExtent::fill, rgui::PanelExtent::fill);
    scale_stack->append(scale_fill_panel);
    bool scale_change_rejected = false;
    scale_stack->append(std::make_shared<ScaleMutationNode>(layout_tree, scale_change_rejected));
    auto scale_text = std::make_shared<rgui::Text>("natural text");
    auto scale_button = std::make_shared<rgui::Button>("natural button");
    rgui::Text natural_text_baseline("natural text");
    rgui::Button natural_button_baseline("natural button");
    rgui::Size natural_text_size;
    rgui::Size natural_button_size;
    scale_stack->append(scale_text);
    scale_stack->append(scale_button);
    scale_root->append(scale_stack);
    layout_tree.setRoot(scale_root);
    auto detached_scale_node = std::make_shared<LayoutScaleNode>();
    expect(detached_scale_node->effectiveScale() == 1.0F);
    auto attached_scale_node = std::make_shared<LayoutScaleNode>();
    scale_stack->append(attached_scale_node);

    layout_tree.setLayoutScale(2.0F);
    expect(layout_tree.layoutScale() == 2.0F && attached_scale_node->effectiveScale() == 2.0F &&
           scale_panel->size().width == 100.0F && scale_panel->size().height == 50.0F &&
           scale_scroll->size().width == 80.0F && scale_scroll->size().height == 30.0F &&
           scale_root->screenLayout()->size.width == 200.0F &&
           scale_root->screenLayout()->size.height == 100.0F);
    ImGui::NewFrame();
    natural_text_size = natural_text_baseline.measure();
    natural_button_size = natural_button_baseline.measure();
    layout_tree.draw();
    const std::string scale_window_name = "layout scale test###rgui-" + std::to_string(scale_root->id());
    ImGuiWindow* scale_window = ImGui::FindWindowByName(scale_window_name.c_str());
    expect(scale_window && std::fabs(scale_window->Pos.x - 140.0F) < 1.0F &&
           std::fabs(scale_window->Pos.y - 180.0F) < 1.0F &&
           std::fabs(scale_window->Size.x - 400.0F) < 1.0F &&
           std::fabs(scale_window->Size.y - 200.0F) < 1.0F);
    expect(scale_proposal->proposal().width && *scale_proposal->proposal().width == 160.0F &&
           scale_proposal->proposal().height && *scale_proposal->proposal().height == 80.0F &&
           scale_proposal->drawn_size().width == 160.0F && scale_proposal->drawn_size().height == 80.0F);
    expect(std::fabs(scale_scroll_contents->window_size().x - 160.0F) < 1.0F &&
           std::fabs(scale_scroll_contents->window_size().y - 60.0F) < 1.0F);
    const float fixed_table_width_scaled = scale_fixed_width->width();
    const float fit_table_width_scaled = scale_fit_width->width();
    expect(fixed_table_width_scaled >= 78.0F && fixed_table_width_scaled <= 82.0F &&
           fit_table_width_scaled >= 49.0F && fit_table_width_scaled <= 51.0F &&
           std::fabs(scale_text->measure().width - natural_text_size.width) < 0.01F &&
           std::fabs(scale_text->measure().height - natural_text_size.height) < 0.01F &&
           std::fabs(scale_button->measure().width - natural_button_size.width) < 0.01F &&
           std::fabs(scale_button->measure().height - natural_button_size.height) < 0.01F);
    ImGui::Begin("layout fill scale test");
    const ImVec2 fill_available = ImGui::GetContentRegionAvail();
    const rgui::Size filled_scale_panel = scale_fill_panel->measure();
    expect(std::fabs(filled_scale_panel.width - fill_available.x) < 0.01F &&
           std::fabs(filled_scale_panel.height - fill_available.y) < 0.01F);
    ImGui::End();
    ImGui::EndFrame();

    layout_tree.setLayoutScale(1.0F);
    expect(layout_tree.layoutScale() == 1.0F);
    ImGui::NewFrame();
    layout_tree.draw();
    scale_window = ImGui::FindWindowByName(scale_window_name.c_str());
    expect(scale_window && std::fabs(scale_window->Pos.x - 230.0F) < 1.0F &&
           std::fabs(scale_window->Pos.y - 210.0F) < 1.0F &&
           std::fabs(scale_window->Size.x - 200.0F) < 1.0F &&
           std::fabs(scale_window->Size.y - 100.0F) < 1.0F);
    expect(scale_proposal->proposal().width && *scale_proposal->proposal().width == 80.0F &&
           scale_proposal->proposal().height && *scale_proposal->proposal().height == 40.0F &&
           scale_proposal->drawn_size().width == 80.0F && scale_proposal->drawn_size().height == 40.0F);
    expect(std::fabs(scale_scroll_contents->window_size().x - 80.0F) < 1.0F &&
           std::fabs(scale_scroll_contents->window_size().y - 30.0F) < 1.0F &&
           std::fabs(scale_fixed_width->width() * 2.0F - fixed_table_width_scaled) < 2.0F &&
           std::fabs(scale_fit_width->width() - fit_table_width_scaled) < 1.0F);
    expect(scale_change_rejected);
    ImGui::EndFrame();

    rgui::WindowLayout secondary_window_layout{{1.0F, 1.0F}, rgui::PanelExtent::fixed,
                                               rgui::PanelExtent::fixed,
                                               {{0.0F, 0.0F}, {0.0F, 0.0F}, 10.0F, 20.0F}};
    secondary_window_layout.secondary = rgui::Anchor{{1.0F, 1.0F}, {1.0F, 1.0F}, -10.0F, -20.0F};
    scale_root->setScreenLayout(secondary_window_layout);
    layout_tree.setLayoutScale(2.0F);
    ImGui::NewFrame();
    layout_tree.draw();
    scale_window = ImGui::FindWindowByName(scale_window_name.c_str());
    expect(scale_window && std::fabs(scale_window->Pos.x - 20.0F) < 1.0F &&
           std::fabs(scale_window->Pos.y - 40.0F) < 1.0F &&
           std::fabs(scale_window->Size.x - 600.0F) < 1.0F &&
           std::fabs(scale_window->Size.y - 400.0F) < 1.0F);
    ImGui::EndFrame();

    layout_tree.setLayoutScale(1.0F);
    ImGui::NewFrame();
    layout_tree.draw();
    scale_window = ImGui::FindWindowByName(scale_window_name.c_str());
    expect(scale_window && std::fabs(scale_window->Pos.x - 10.0F) < 1.0F &&
           std::fabs(scale_window->Pos.y - 20.0F) < 1.0F &&
           std::fabs(scale_window->Size.x - 620.0F) < 1.0F &&
           std::fabs(scale_window->Size.y - 440.0F) < 1.0F);
    ImGui::EndFrame();

    layout_tree.setLayoutScale(2.0F);
    rgui::UiTree moved_layout_tree = std::move(layout_tree);
    expect(moved_layout_tree.layoutScale() == 2.0F);
    rgui::UiTree assigned_layout_tree;
    assigned_layout_tree.setLayoutScale(4.0F);
    assigned_layout_tree = std::move(moved_layout_tree);
    expect(assigned_layout_tree.layoutScale() == 2.0F);

    // Integer editing queues the interaction-time value, never a callback from
    // programmatic assignment; detaching before dispatch cancels stale edits.
    auto contribution = std::make_shared<rgui::SliderInt>(20, 0, 100);
    rgui::UiTree slider_tree;
    slider_tree.setRoot(contribution);
    int edited = -1;
    contribution->setOnChange([&edited](int value) { edited = value; });
    contribution->setValue(200);
    expect(contribution->value() == 100 && slider_tree.pendingEventCount() == 0);
    contribution->setValue(-1);
    expect(contribution->value() == 0 && slider_tree.pendingEventCount() == 0);
    for (const auto range : {std::pair{5, 4}, std::pair{0, std::numeric_limits<int>::max()}}) {
        bool rejected = false;
        try { rgui::SliderInt invalid(0, range.first, range.second); }
        catch (const std::invalid_argument&) { rejected = true; }
        expect(rejected);
    }
    ImVec2 slider_min{}, slider_max{};
    auto slider_frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({400, 180});
        ImGui::Begin("integer slider test");
        slider_tree.draw();
        slider_min = ImGui::GetItemRectMin();
        slider_max = ImGui::GetItemRectMax();
        ImGui::End();
        ImGui::EndFrame();
    };
    slider_frame();
    slider_frame();
    ImGui::GetIO().AddMousePosEvent(slider_min.x + (slider_max.x - slider_min.x) * 0.75F,
                                  (slider_min.y + slider_max.y) * 0.5F);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    slider_frame();
    expect(edited == -1 && contribution->value() > 60 && contribution->value() < 90 &&
           slider_tree.pendingEventCount() == 1);
    const int interaction_value = contribution->value();
    contribution->setValue(1);
    expect(slider_tree.flushEvents() == 1 && edited == interaction_value);
    ImGui::GetIO().AddMousePosEvent(slider_min.x + (slider_max.x - slider_min.x) * 0.5F,
                                  (slider_min.y + slider_max.y) * 0.5F);
    slider_frame();
    expect(slider_tree.pendingEventCount() == 1);
    slider_tree.setRoot(nullptr);
    expect(slider_tree.flushEvents() == 0 && edited == interaction_value);
    ImGui::GetIO().AddMouseButtonEvent(0, false);

    // Logarithmic credits retain actual values and include the zero endpoint.
    auto credits = std::make_shared<rgui::SliderInt>(100, 0, 1000, true);
    slider_tree.setRoot(credits);
    slider_frame();
    slider_frame();
    for (float fraction : {0.0F, 0.5F, 1.0F}) {
        ImGui::GetIO().AddMousePosEvent(slider_min.x + 1.0F + (slider_max.x - slider_min.x - 2.0F) * fraction,
                                      (slider_min.y + slider_max.y) * 0.5F);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        slider_frame();
        if (fraction == 0.0F) expect(credits->value() == 0);
        else if (fraction == 1.0F) expect(credits->value() == 1000);
        else expect(credits->value() > 0 && credits->value() < 100);
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        slider_frame();
    }

    // Numeric entry clamps user edits and dispatches the captured value at a safe point.
    auto score = std::make_shared<rgui::InputInt>(100, 1, 1000, 100);
    auto map = std::make_shared<rgui::ComboBox>(std::vector<std::string>{"Open", "Wrecks"}, 0);
    rgui::UiTree editor_tree;
    int edited_score = -1, edited_map = -1;
    score->setOnChange([&](int value) { edited_score = value; });
    map->setOnChange([&](int value) { edited_map = value; });
    editor_tree.setRoot(score);
    ImVec2 editor_min{}, editor_max{};
    auto editor_frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({400, 180});
        ImGui::Begin("setup editor test");
        editor_tree.draw();
        editor_min = ImGui::GetItemRectMin();
        editor_max = ImGui::GetItemRectMax();
        ImGui::End();
        ImGui::EndFrame();
    };
    editor_frame(); editor_frame();
    // The rightmost button increments by the configured amount; the next decrements.
    ImGui::GetIO().AddMousePosEvent(editor_max.x - 5, (editor_min.y + editor_max.y) / 2);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    editor_frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    editor_frame();
    expect(score->value() == 200);
    expect(editor_tree.flushEvents() == 1 && edited_score == 200);
    ImGui::GetIO().AddMousePosEvent(editor_max.x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x - 5,
                                  (editor_min.y + editor_max.y) / 2);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    editor_frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    editor_frame();
    expect(score->value() == 100);
    expect(editor_tree.flushEvents() == 1 && edited_score == 100);
    edited_score = -1;
    ImGui::GetIO().AddMousePosEvent(editor_min.x + 20, (editor_min.y + editor_max.y) / 2);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    editor_frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    editor_frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    editor_frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    editor_frame();
    ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_A, true);
    editor_frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_A, false);
    ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
    ImGui::GetIO().AddInputCharactersUTF8("9999");
    editor_frame();
    editor_frame();
    expect(score->value() == 1000 && edited_score == -1);
    score->setValue(10);
    expect(editor_tree.flushEvents() >= 1 && edited_score == 1000);
    editor_tree.setRoot(map);
    editor_frame(); editor_frame();
    ImGui::GetIO().AddMousePosEvent(editor_max.x - 10, (editor_min.y + editor_max.y) / 2);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    editor_frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    editor_frame();
    editor_frame();
    ImGuiWindow* popup = GImGui->OpenPopupStack.empty() ? nullptr : GImGui->OpenPopupStack.back().Window;
    expect(popup != nullptr);
    if (popup) {
        ImGui::GetIO().AddMousePosEvent(popup->WorkRect.Min.x + 20,
            popup->WorkRect.Min.y + ImGui::GetTextLineHeightWithSpacing() * 1.5F);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        editor_frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        editor_frame();
        expect(map->selected() == 1 && edited_map == -1);
        map->setSelected(0);
        expect(editor_tree.flushEvents() == 1 && edited_map == 1);
    }
    editor_tree.setRoot(std::make_shared<rgui::Separator>());
    editor_frame();
    {
        auto progress = std::make_shared<rgui::ProgressBar>(0.5F, "half");
        expect(progress->fraction() == 0.5F && progress->overlay() == "half");
        progress->setFraction(std::numeric_limits<float>::quiet_NaN());
        expect(progress->fraction() == 0.0F);
        progress->setFraction(3.0F);
        expect(progress->fraction() == 1.0F);
        editor_tree.setRoot(progress);
        editor_frame();
    }

    ImGui::DestroyContext();
    return failures == 0 ? 0 : 1;
}
