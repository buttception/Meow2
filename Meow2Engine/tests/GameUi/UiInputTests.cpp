/// @file
/// @brief Tests for the game UI's input field, scroll rect and drop-down, the wheel and explicit navigation links.

#include "GameUi/UiTestScene.h"

#include <Meow2/GameUi/UiComponents.h>
#include <Meow2/GameUi/UiDraw.h>
#include <Meow2/GameUi/UiLayout.h>
#include <Meow2/GameUi/UiWidgets.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <vector>

using namespace Meow2;
using namespace Meow2::GameUi;

namespace
{
/// @brief A rectangle that fills its parent.
constexpr UiRect c_fill{
    .anchorMinX = 0.0F, .anchorMinY = 0.0F, .anchorMaxX = 1.0F, .anchorMaxY = 1.0F, .width = 0.0F, .height = 0.0F};

/// @brief A rectangle hung from its parent's top edge, stretched across it: `y` below the top (units, up positive).
constexpr UiRect topRow(float y, float height)
{
    return UiRect{.anchorMinX = 0.0F,
                  .anchorMinY = 1.0F,
                  .anchorMaxX = 1.0F,
                  .anchorMaxY = 1.0F,
                  .pivotY = 1.0F,
                  .y = y,
                  .width = 0.0F,
                  .height = height};
}

/// @brief Whether two colours are the same.
bool sameColor(const Math::Color& a, const Math::Color& b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

/// @brief A 400 × 400 pixel screen with one canvas of one pixel per unit; rect (0, 0) is centred at (200, 200).
struct InputScene
{
    Testing::UiTestScene ui;
    entt::entity canvas = ui.canvas({.scaleMode = UiScaleMode::ConstantPixelSize, .scale = 1.0F});
    std::vector<UiElement> elements;
    UiInteraction interaction;
    std::vector<UiEvent> events;
    Assets::FontData font = Testing::testFont();
    UiFontLookup fonts = [this](AssetId)
    {
        return std::optional<UiFont>{UiFont{.data = &font, .heapIndex = 1}};
    };

    /// @brief Lays the UI out again, after the widgets' parts are placed.
    void layout()
    {
        applyUiWidgets(ui.scene);
        layoutUi(ui.scene, 400.0F, 400.0F, elements);
    }

    /// @brief One frame.
    void frame(const UiPointerInput& pointer, const UiNavigationInput& navigation = {})
    {
        layout();
        interaction.update(ui.scene, elements, pointer, navigation, events, 0.0F, &fonts);
    }

    /// @brief One frame of the pointer at (x, y).
    void pointer(float x, float y, bool down, bool pressed, bool released, bool shift = false)
    {
        frame({.inside = true, .x = x, .y = y, .down = down, .pressed = pressed, .released = released},
              {.shift = shift});
    }

    /// @brief A press and a release at one point, in two frames.
    void click(float x, float y)
    {
        pointer(x, y, true, true, false);
        pointer(x, y, false, false, true);
    }

    /// @brief One frame of keys only.
    void keys(const UiNavigationInput& navigation)
    {
        frame({}, navigation);
    }

    /// @brief The laid-out box of an element, or nothing when it isn't on screen.
    std::optional<UiBox> boxOf(entt::entity entity) const
    {
        const auto it = std::ranges::find_if(elements, [&](const UiElement& e) { return e.entity == entity; });
        return it != elements.end() ? std::optional<UiBox>{it->box} : std::nullopt;
    }

    /// @brief A 200 × 40 input field in the middle of the screen (box x 100..300, y 180..220), its text and
    ///        placeholder filling it, left-aligned, 10 units high (one test glyph is then 10 pixels wide).
    entt::entity inputField(const UiInputField& settings = {})
    {
        Scene::Scene::Registry& registry = ui.scene.registry();
        const entt::entity field = ui.element(canvas, {.width = 200.0F, .height = 40.0F}, "Input");
        registry.emplace<UiImage>(field);
        const entt::entity text = ui.element(field, c_fill, "Text");
        registry.emplace<UiText>(text, UiText{.size = 10.0F, .alignX = UiAlignX::Left, .alignY = UiAlignY::Middle});
        const entt::entity placeholder = ui.element(field, c_fill, "Placeholder");
        registry.emplace<UiText>(placeholder, UiText{.text = "Enter text", .size = 10.0F});
        UiInputField data = settings;
        data.textElement = text;
        data.placeholder = placeholder;
        registry.emplace<UiInputField>(field, data);
        return field;
    }

    /// @brief The text an element shows.
    const std::string& shown(entt::entity entity)
    {
        return ui.scene.registry().get<UiText>(entity).text;
    }

    /// @brief The kinds of the events so far.
    std::vector<UiEventKind> kinds() const
    {
        std::vector<UiEventKind> out;
        for (const UiEvent& event : events)
        {
            out.push_back(event.kind);
        }
        return out;
    }
};
} // namespace

// T10: clicking an input field starts editing; typed text goes in at the caret and shows in its text element (the
//      placeholder hides); Backspace, Delete, arrows, Home/End and Ctrl (words) edit as in any text box; Enter
//      submits a single-line field, Escape restores what it held when the edit began; a password shows '*'s.
TEST(UiInputField, TypeEditSubmit)
{
    InputScene s;
    const entt::entity field = s.inputField();
    Scene::Scene::Registry& registry = s.ui.scene.registry();
    const UiInputField& data = registry.get<UiInputField>(field);

    s.layout();
    EXPECT_TRUE(registry.get<UiRect>(data.placeholder).visible);
    s.click(200.0F, 200.0F);
    EXPECT_EQ(s.interaction.states().editing, field);
    EXPECT_EQ(s.interaction.states().focused, field);

    s.keys({.text = "hello world"});
    EXPECT_EQ(data.text, "hello world");
    EXPECT_EQ(s.interaction.states().caret, 11U);
    s.layout();
    EXPECT_EQ(s.shown(data.textElement), "hello world");
    EXPECT_FALSE(registry.get<UiText>(data.textElement).richText); // typed tags are characters
    EXPECT_FALSE(registry.get<UiRect>(data.placeholder).visible);
    ASSERT_EQ(s.events.size(), 1U);
    EXPECT_EQ(s.events[0].kind, UiEventKind::TextChanged);
    EXPECT_EQ(s.events[0].text, "hello world");

    s.keys({.backspace = true, .word = true}); // Ctrl+Backspace: the whole word
    EXPECT_EQ(data.text, "hello ");
    s.keys({.backspace = true});
    EXPECT_EQ(data.text, "hello");
    s.keys({.moveX = -1});
    s.keys({.moveX = -1});
    s.keys({.text = "X"});
    EXPECT_EQ(data.text, "helXlo");
    s.keys({.deleteKey = true});
    EXPECT_EQ(data.text, "helXo");
    s.keys({.home = true});
    s.keys({.text = "<b>"});
    EXPECT_EQ(data.text, "<b>helXo");
    s.keys({.end = true});
    s.keys({.text = "\xC3\xA9"}); // é: two bytes, one character
    EXPECT_EQ(data.text, "<b>helXo\xC3\xA9");
    s.keys({.backspace = true}); // removes the whole character
    EXPECT_EQ(data.text, "<b>helXo");
    s.keys({.moveX = -1, .word = true}); // Ctrl+Left: to the start of "helXo"
    EXPECT_EQ(s.interaction.states().caret, 3U);

    s.events.clear();
    s.keys({.submit = true, .text = "\n"}); // a single-line field takes no line breaks; Enter submits
    EXPECT_EQ(data.text, "<b>helXo");
    ASSERT_EQ(s.events.size(), 1U);
    EXPECT_EQ(s.events[0].kind, UiEventKind::Submit);
    EXPECT_EQ(s.events[0].text, "<b>helXo");

    s.keys({.cancel = true}); // Escape: back to the empty text the edit began with
    EXPECT_EQ(data.text, "");
    s.layout();
    EXPECT_TRUE(registry.get<UiRect>(data.placeholder).visible);

    // A multi-line field: Enter adds a line, up and down keep the column, leaving it submits.
    registry.get<UiInputField>(field).lineType = UiLineType::MultiLine;
    s.keys({.text = "abc"});
    s.keys({.submit = true});
    s.keys({.text = "de"});
    EXPECT_EQ(data.text, "abc\nde");
    s.keys({.moveY = 1}); // up: column 2 of "abc"
    EXPECT_EQ(s.interaction.states().caret, 2U);
    s.keys({.moveY = -1, .shift = true}); // down with Shift: selects to column 2 of "de"
    EXPECT_EQ(s.interaction.states().caret, 6U);
    EXPECT_EQ(s.interaction.states().selectionAnchor, 2U);
    s.events.clear();
    s.click(10.0F, 10.0F); // a click outside ends the edit, submitting the changed multi-line text
    EXPECT_EQ(s.interaction.states().editing, entt::entity{entt::null});
    ASSERT_EQ(s.events.size(), 1U);
    EXPECT_EQ(s.events[0].kind, UiEventKind::Submit);

    // A password shows a star per character; it can't be copied out.
    registry.get<UiInputField>(field).contentType = UiContentType::Password;
    registry.get<UiInputField>(field).text = "s\xC3\xA9"
                                             "cret";
    s.layout();
    EXPECT_EQ(s.shown(data.textElement), "******");
    EXPECT_TRUE(s.interaction.focus(s.ui.scene, field));
    s.events.clear();
    s.keys({.selectAll = true, .copy = true});
    EXPECT_TRUE(s.events.empty());
    EXPECT_EQ(inputFieldDisplayOffset(registry.get<UiInputField>(field), 3U), 2U); // after "sé"
    EXPECT_EQ(inputFieldTextOffset(registry.get<UiInputField>(field), 2U), 3U);

    // Read-only: focused and selected, never changed.
    registry.get<UiInputField>(field).contentType = UiContentType::Standard;
    registry.get<UiInputField>(field).readOnly = true;
    s.keys({.text = "x", .backspace = true});
    EXPECT_EQ(data.text, "s\xC3\xA9"
                         "cret");
}

// T11: content types filter what's typed (integers, decimals, alphanumerics, PINs), a character limit stops typing,
//      a character pattern (a regex one character must match) filters further, and `valid` follows the valid pattern
//      (a regex the whole text must match), for typed text and text set from outside.
TEST(UiInputField, ContentTypeAndPatterns)
{
    InputScene s;
    const entt::entity field = s.inputField({.contentType = UiContentType::Integer, .characterLimit = 4});
    Scene::Scene::Registry& registry = s.ui.scene.registry();
    UiInputField& data = registry.get<UiInputField>(field);
    ASSERT_TRUE(s.interaction.focus(s.ui.scene, field));

    s.keys({.text = "-1a2-3.45"}); // a minus only first; letters and dots dropped; four characters at most
    EXPECT_EQ(data.text, "-123");
    s.keys({.text = "9"});
    EXPECT_EQ(data.text, "-123");

    data.text.clear();
    data.characterLimit = 0;
    data.contentType = UiContentType::Decimal;
    s.keys({.text = "3.1.4"}); // one decimal point
    EXPECT_EQ(data.text, "3.14");

    data.text.clear();
    data.contentType = UiContentType::Alphanumeric;
    s.keys({.text = "R2-D2 \xC3\xA9"});
    EXPECT_EQ(data.text, "R2D2");

    data.text.clear();
    data.contentType = UiContentType::Pin;
    s.keys({.text = "-12ab34"});
    EXPECT_EQ(data.text, "1234");
    s.layout();
    EXPECT_EQ(s.shown(data.textElement), "****");

    data.text.clear();
    data.contentType = UiContentType::Standard;
    data.characterPattern = "[a-c]";
    s.keys({.text = "abcdeCBA"});
    EXPECT_EQ(data.text, "abc");

    data.text.clear();
    data.characterPattern.clear();
    data.validPattern = R"([\w.]+@[\w.]+\.\w+)";
    s.keys({.text = "me@example"});
    s.layout();
    EXPECT_FALSE(data.valid);
    s.keys({.text = ".com"});
    s.layout();
    EXPECT_TRUE(data.valid);
    data.text = "set by a script";
    s.layout();
    EXPECT_FALSE(data.valid);
    data.validPattern = "(unclosed";
    data.text = "(unclosed";
    s.layout();
    EXPECT_FALSE(data.valid); // a pattern that doesn't compile is never met
    data.validPattern.clear();
    s.layout();
    EXPECT_TRUE(data.valid); // no pattern: anything is valid
}

// T12: a click places the caret between the characters it's nearest to, Shift+click and dragging select, select
//      all, copy, cut and paste work through the clipboard text and Copy events, and the selection and the blinking
//      caret are drawn with the field's colours.
TEST(UiInputField, CaretSelectionClipboard)
{
    InputScene s;
    const entt::entity field = s.inputField({.text = "abc"});
    Scene::Scene::Registry& registry = s.ui.scene.registry();
    UiInputField& data = registry.get<UiInputField>(field);

    // The text starts at x 100; glyphs advance 10, so "a" spans 100..110 and its middle is 105.
    s.click(112.0F, 200.0F);
    EXPECT_EQ(s.interaction.states().editing, field);
    EXPECT_EQ(s.interaction.states().caret, 1U);
    EXPECT_EQ(s.interaction.states().selectionAnchor, 1U);
    s.click(104.0F, 200.0F);
    EXPECT_EQ(s.interaction.states().caret, 0U);
    s.click(290.0F, 200.0F); // past the end
    EXPECT_EQ(s.interaction.states().caret, 3U);

    // Drag from after "a" to after "b".
    s.pointer(112.0F, 200.0F, true, true, false);
    s.pointer(122.0F, 200.0F, true, false, false);
    s.pointer(122.0F, 200.0F, false, false, true);
    EXPECT_EQ(s.interaction.states().selectionAnchor, 1U);
    EXPECT_EQ(s.interaction.states().caret, 2U);
    s.pointer(130.0F, 200.0F, true, true, false, true); // Shift+click extends
    s.pointer(130.0F, 200.0F, false, false, true, true);
    EXPECT_EQ(s.interaction.states().selectionAnchor, 1U);
    EXPECT_EQ(s.interaction.states().caret, 3U);

    // Drawn: the selection behind the text, the caret after it, in the field's colours.
    s.layout();
    std::vector<UiQuad> quads;
    buildUiQuads(s.ui.scene, s.elements, [](AssetId) { return std::nullopt; }, s.fonts, quads, &s.interaction.states());
    const auto selection =
        std::ranges::find_if(quads, [&](const UiQuad& q) { return sameColor(q.color, data.selectionColor); });
    ASSERT_NE(selection, quads.end());
    EXPECT_FLOAT_EQ(selection->box.x, 110.0F);
    EXPECT_FLOAT_EQ(selection->box.width, 20.0F); // "bc"
    EXPECT_TRUE(std::ranges::any_of(quads, [&](const UiQuad& q) { return sameColor(q.color, data.caretColor); }));

    s.events.clear();
    s.keys({.copy = true});
    ASSERT_EQ(s.events.size(), 1U);
    EXPECT_EQ(s.events[0].kind, UiEventKind::Copy);
    EXPECT_EQ(s.events[0].text, "bc");
    s.events.clear();
    s.keys({.cut = true});
    EXPECT_EQ(data.text, "a");
    EXPECT_EQ(s.kinds(), (std::vector{UiEventKind::Copy, UiEventKind::TextChanged}));
    s.keys({.home = true});
    s.keys({.paste = true, .clipboard = "xy\nz"}); // a single line: the break is dropped
    EXPECT_EQ(data.text, "xyza");
    s.keys({.selectAll = true});
    s.keys({.text = "Q"}); // typing replaces the selection
    EXPECT_EQ(data.text, "Q");

    // The caret blinks with time; an edit shows it again at once.
    std::vector<UiEvent> ignored;
    s.layout();
    s.interaction.update(s.ui.scene, s.elements, {}, {}, ignored, 0.6F, &s.fonts);
    EXPECT_FALSE(s.interaction.states().caretVisible);
    s.interaction.update(s.ui.scene, s.elements, {}, {.text = "R"}, ignored, 0.0F, &s.fonts);
    EXPECT_TRUE(s.interaction.states().caretVisible);
}

namespace
{
/// @brief A 200 × 100 scroll rect in the middle (box x 100..300, y 150..250), masked, with 300 units of content and
///        two buttons in it: one at its top and one 250 units down, out of view.
struct ScrollScene : InputScene
{
    entt::entity scroll = entt::null;
    entt::entity content = entt::null;
    entt::entity top = entt::null;
    entt::entity bottom = entt::null;

    ScrollScene()
    {
        Scene::Scene::Registry& registry = ui.scene.registry();
        scroll = ui.element(canvas, {.width = 200.0F, .height = 100.0F}, "Scroll");
        registry.emplace<UiMask>(scroll);
        content = ui.element(scroll, topRow(0.0F, 300.0F), "Content");
        top = ui.element(content, topRow(-10.0F, 40.0F), "Top");
        bottom = ui.element(content, topRow(-250.0F, 40.0F), "Bottom");
        for (const entt::entity button : {top, bottom})
        {
            registry.emplace<UiButton>(button);
            registry.emplace<UiImage>(button);
        }
        registry.emplace<UiScrollRect>(scroll, UiScrollRect{.content = content});
    }
};
} // namespace

// T13: a scroll rect's mask clips its content to its box, the wheel scrolls it (clamped to the content), the
//      content follows `scrollY`, and what's scrolled out of view can't be clicked.
TEST(UiScrollRect, WheelAndClip)
{
    ScrollScene s;
    Scene::Scene::Registry& registry = s.ui.scene.registry();
    s.layout();
    ASSERT_TRUE(s.boxOf(s.content).has_value());
    EXPECT_FLOAT_EQ(s.boxOf(s.content)->y, 150.0F);
    const auto bottom = std::ranges::find_if(s.elements, [&](const UiElement& e) { return e.entity == s.bottom; });
    ASSERT_NE(bottom, s.elements.end());
    EXPECT_FLOAT_EQ(bottom->clip.y, 150.0F); // clipped to the scroll rect
    EXPECT_FLOAT_EQ(bottom->clip.height, 100.0F);
    EXPECT_EQ(elementAt(s.elements, 200.0F, 420.0F), entt::entity{entt::null}); // out of view: nothing there

    s.frame({.inside = true, .x = 200.0F, .y = 200.0F, .wheelY = -1.0F}); // one notch down
    EXPECT_FLOAT_EQ(registry.get<UiScrollRect>(s.scroll).scrollY, 40.0F);
    s.layout();
    EXPECT_FLOAT_EQ(s.boxOf(s.content)->y, 110.0F);
    s.frame({.inside = true, .x = 200.0F, .y = 200.0F, .wheelY = -10.0F});
    EXPECT_FLOAT_EQ(registry.get<UiScrollRect>(s.scroll).scrollY, 200.0F); // 300 of content in 100 of view
    s.frame({.inside = true, .x = 200.0F, .y = 200.0F, .wheelY = 10.0F});
    EXPECT_FLOAT_EQ(registry.get<UiScrollRect>(s.scroll).scrollY, 0.0F);
    s.frame({.inside = true, .x = 20.0F, .y = 20.0F, .wheelY = -1.0F}); // not over it: nothing
    EXPECT_FLOAT_EQ(registry.get<UiScrollRect>(s.scroll).scrollY, 0.0F);

    // A scroll position set from outside past the end is pulled back.
    registry.get<UiScrollRect>(s.scroll).scrollY = 900.0F;
    s.frame({});
    EXPECT_FLOAT_EQ(registry.get<UiScrollRect>(s.scroll).scrollY, 200.0F);

    // Masks off: children draw past it again.
    registry.get<UiMask>(s.scroll).enabled = false;
    s.layout();
    const auto unclipped = std::ranges::find_if(s.elements, [&](const UiElement& e) { return e.entity == s.bottom; });
    EXPECT_GT(unclipped->clip.height, 100.0F);
}

// T14: dragging the content scrolls it and cancels the click on the button under the press; a scrollbar slider
//      follows the scroll position and drives it when dragged; moving the focus to a button out of view scrolls it
//      into view.
TEST(UiScrollRect, DragBarAndFocus)
{
    ScrollScene s;
    Scene::Scene::Registry& registry = s.ui.scene.registry();
    const entt::entity bar = s.ui.element(s.canvas, {.x = 120.0F, .width = 20.0F, .height = 100.0F}, "Bar");
    registry.emplace<UiSlider>(bar, UiSlider{.direction = UiDirection::BottomToTop});
    registry.get<UiScrollRect>(s.scroll).verticalBar = bar;

    s.pointer(200.0F, 175.0F, true, true, false); // on the top button
    EXPECT_EQ(s.interaction.states().pressed, s.top);
    s.pointer(200.0F, 160.0F, true, false, false); // 15 up: past the threshold, a drag
    EXPECT_EQ(s.interaction.states().pressed, entt::entity{entt::null});
    EXPECT_FLOAT_EQ(registry.get<UiScrollRect>(s.scroll).scrollY, 15.0F);
    s.pointer(200.0F, 140.0F, true, false, false);
    s.pointer(200.0F, 140.0F, false, false, true);
    EXPECT_FLOAT_EQ(registry.get<UiScrollRect>(s.scroll).scrollY, 35.0F);
    EXPECT_TRUE(s.events.empty()); // no click
    s.frame({});
    EXPECT_NEAR(registry.get<UiSlider>(bar).value, 1.0F - (35.0F / 200.0F), 1e-5F); // the bar's top is the top

    // Dragging the bar to its bottom scrolls to the end.
    s.pointer(320.0F, 249.0F, true, true, false);
    s.pointer(320.0F, 260.0F, false, false, true);
    s.frame({});
    EXPECT_FLOAT_EQ(registry.get<UiScrollRect>(s.scroll).scrollY, 200.0F);

    // Back to the top, then navigation down from the top button brings the bottom one into view.
    registry.get<UiScrollRect>(s.scroll).scrollY = 0.0F;
    s.frame({});
    ASSERT_TRUE(s.interaction.focus(s.ui.scene, s.top));
    s.keys({.moveY = -1});
    EXPECT_EQ(s.interaction.states().focused, s.bottom);
    EXPECT_FLOAT_EQ(registry.get<UiScrollRect>(s.scroll).scrollY, 190.0F); // its bottom (440) at the view's (250)
}

// T15: clicking a drop-down opens its list with an item per option (copied from the template, label included),
//      clicking an item picks it (one ValueChanged), closes the list and removes the items; the keyboard opens it,
//      moves among the items, picks with Enter and closes with Escape; the caption shows the chosen option.
TEST(UiDropdown, OpenPickClose)
{
    InputScene s;
    Scene::Scene::Registry& registry = s.ui.scene.registry();
    const entt::entity dropdown = s.ui.element(s.canvas, {.width = 200.0F, .height = 40.0F}, "Dropdown");
    registry.emplace<UiImage>(dropdown);
    const entt::entity caption = s.ui.element(dropdown, c_fill, "Caption");
    registry.emplace<UiText>(caption, UiText{.size = 10.0F});
    UiRect listRect{.anchorMinX = 0.0F,
                    .anchorMinY = 0.0F,
                    .anchorMaxX = 1.0F,
                    .anchorMaxY = 0.0F,
                    .pivotY = 1.0F,
                    .width = 0.0F,
                    .height = 0.0F};
    listRect.visible = false;
    const entt::entity list = s.ui.element(dropdown, listRect, "List");
    registry.emplace<UiImage>(list);
    UiRect templateRect = topRow(0.0F, 30.0F);
    templateRect.visible = false;
    const entt::entity itemTemplate = s.ui.element(list, templateRect, "Item");
    registry.emplace<UiImage>(itemTemplate);
    registry.emplace<UiColorTint>(itemTemplate);
    const entt::entity itemLabel = s.ui.element(itemTemplate, c_fill, "ItemLabel");
    registry.emplace<UiText>(itemLabel, UiText{.text = "template", .size = 10.0F});
    registry.emplace<UiDropdown>(dropdown, UiDropdown{.options = {"Low", "<color=red>Medium</color>", "High"},
                                                      .caption = caption,
                                                      .list = list,
                                                      .itemTemplate = itemTemplate});

    s.layout();
    EXPECT_EQ(s.shown(caption), "Low");
    s.click(200.0F, 200.0F);
    EXPECT_EQ(s.interaction.states().openDropdown, dropdown);
    EXPECT_TRUE(registry.get<UiRect>(list).visible);
    EXPECT_FLOAT_EQ(registry.get<UiRect>(list).height, 90.0F);
    std::vector<entt::entity> items;
    std::vector<std::string> labels;
    for (const auto [entity, item] : registry.view<const UiDropdownItem>().each())
    {
        if (registry.all_of<UiButton>(entity))
        {
            items.push_back(entity);
        }
        else if (const UiText* text = registry.try_get<UiText>(entity))
        {
            labels.push_back(text->text);
        }
    }
    EXPECT_EQ(items.size(), 3U);
    std::ranges::sort(labels);
    EXPECT_EQ(labels, (std::vector<std::string>{"<color=red>Medium</color>", "High", "Low"}));
    s.layout();
    // Items stack under the drop-down: item 1 spans 250..280.
    EXPECT_NE(elementAt(s.elements, 200.0F, 265.0F), entt::entity{entt::null});

    s.click(200.0F, 265.0F);
    ASSERT_EQ(s.events.size(), 1U);
    EXPECT_EQ(s.events[0].kind, UiEventKind::ValueChanged);
    EXPECT_EQ(s.events[0].entity, dropdown);
    EXPECT_EQ(s.events[0].value, 1.0);
    EXPECT_EQ(registry.get<UiDropdown>(dropdown).value, 1);
    EXPECT_EQ(s.interaction.states().openDropdown, entt::entity{entt::null});
    EXPECT_TRUE(registry.view<UiDropdownItem>().empty());
    EXPECT_FALSE(registry.get<UiRect>(list).visible);
    EXPECT_EQ(s.interaction.states().focused, dropdown);
    s.layout();
    EXPECT_EQ(s.shown(caption), "<color=red>Medium</color>"); // shown as rich text
    EXPECT_EQ(widgetValue(s.ui.scene, dropdown), std::optional<double>{1.0});

    // Keyboard: Enter opens on the chosen item, down moves, Enter picks.
    s.events.clear();
    s.keys({.submit = true});
    EXPECT_EQ(s.interaction.states().openDropdown, dropdown);
    EXPECT_EQ(registry.get<UiDropdownItem>(s.interaction.states().focused).index, 1);
    s.keys({.moveY = -1});
    EXPECT_EQ(registry.get<UiDropdownItem>(s.interaction.states().focused).index, 2);
    s.keys({.moveY = -1}); // nothing below the last item: stays (the focus never leaves the list)
    EXPECT_EQ(registry.get<UiDropdownItem>(s.interaction.states().focused).index, 2);
    s.keys({.submit = true});
    EXPECT_EQ(registry.get<UiDropdown>(dropdown).value, 2);
    ASSERT_EQ(s.events.size(), 1U);

    // Escape closes without picking; a click elsewhere closes too.
    s.keys({.submit = true});
    s.keys({.cancel = true});
    EXPECT_EQ(s.interaction.states().openDropdown, entt::entity{entt::null});
    EXPECT_TRUE(registry.view<UiDropdownItem>().empty());
    EXPECT_EQ(s.interaction.states().focused, dropdown);
    s.click(200.0F, 200.0F);
    EXPECT_EQ(s.interaction.states().openDropdown, dropdown);
    s.click(20.0F, 20.0F);
    EXPECT_EQ(s.interaction.states().openDropdown, entt::entity{entt::null});
    EXPECT_TRUE(registry.view<UiDropdownItem>().empty());
    EXPECT_EQ(registry.get<UiDropdown>(dropdown).value, 2);

    // setWidgetValue clamps to the options; reset() leaves no items behind.
    EXPECT_TRUE(setWidgetValue(s.ui.scene, dropdown, 9.0));
    EXPECT_EQ(registry.get<UiDropdown>(dropdown).value, 2);
    s.click(200.0F, 200.0F);
    s.interaction.reset();
    s.frame({});
    EXPECT_TRUE(registry.view<UiDropdownItem>().empty());
    EXPECT_FALSE(registry.get<UiRect>(list).visible);
}

// #291 follow-up: an open drop-down's list draws after the rest of its canvas, so a later sibling (a label under the
//                 drop-down) doesn't cover it or take its clicks, and a mask above the drop-down doesn't clip it.
TEST(UiDropdown, ListDrawsOnTop)
{
    InputScene s;
    Scene::Scene::Registry& registry = s.ui.scene.registry();
    // A masked panel, 200 × 200, centred on the 400 × 400 screen: 100..300 across and down.
    const entt::entity panel = s.ui.element(s.canvas, {.width = 200.0F, .height = 200.0F}, "Panel");
    registry.emplace<UiMask>(panel);
    UiRect dropdownRect = topRow(0.0F, 40.0F); // 100..140 down
    const entt::entity dropdown = s.ui.element(panel, dropdownRect, "Dropdown");
    registry.emplace<UiImage>(dropdown);
    UiRect listRect{.anchorMinX = 0.0F,
                    .anchorMinY = 0.0F,
                    .anchorMaxX = 1.0F,
                    .anchorMaxY = 0.0F,
                    .pivotY = 1.0F,
                    .width = 0.0F,
                    .height = 0.0F};
    listRect.visible = false;
    const entt::entity list = s.ui.element(dropdown, listRect, "List");
    registry.emplace<UiImage>(list);
    UiRect templateRect = topRow(0.0F, 60.0F);
    templateRect.visible = false;
    const entt::entity itemTemplate = s.ui.element(list, templateRect, "Item");
    registry.emplace<UiImage>(itemTemplate);
    registry.emplace<UiDropdown>(dropdown,
                                 UiDropdown{.options = {"A", "B", "C"}, .list = list, .itemTemplate = itemTemplate});
    // A label after the drop-down, right where the list opens: 140..300 down.
    const entt::entity label = s.ui.element(panel, topRow(-40.0F, 160.0F), "Label");
    registry.emplace<UiImage>(label);

    s.layout();
    s.click(200.0F, 120.0F);
    ASSERT_EQ(s.interaction.states().openDropdown, dropdown);
    s.layout();
    const auto indexOf = [&s](entt::entity entity)
    {
        const auto found = std::ranges::find(s.elements, entity, &UiElement::entity);
        return found == s.elements.end() ? s.elements.size() : static_cast<std::size_t>(found - s.elements.begin());
    };
    ASSERT_LT(indexOf(list), s.elements.size());
    EXPECT_GT(indexOf(list), indexOf(label)) << "the list draws after the label";
    EXPECT_TRUE(s.elements[indexOf(list)].popup);
    // Three 60-unit items: the list spans 140..320 down, past the panel's mask at 300, and isn't clipped by it.
    EXPECT_FLOAT_EQ(s.elements[indexOf(list)].clip.height, 400.0F);
    // Over the label (170 down) the list's first item is hit, not the label; past the mask too (310 down).
    const entt::entity hit = elementAt(s.elements, 200.0F, 170.0F);
    ASSERT_TRUE(registry.valid(hit));
    EXPECT_TRUE(registry.all_of<UiDropdownItem>(hit));
    EXPECT_TRUE(registry.all_of<UiDropdownItem>(elementAt(s.elements, 200.0F, 310.0F)));

    s.click(200.0F, 310.0F); // the third item
    EXPECT_EQ(registry.get<UiDropdown>(dropdown).value, 2);
    s.layout();
    EXPECT_EQ(elementAt(s.elements, 200.0F, 170.0F), label) << "closed, the label is on top again";
}

// T16: the wheel steps a slider under the pointer (or a focused one), and an explicit navigation link wins over the
//      nearest widget that way, falling back to the nearest when its target can't take the focus.
TEST(UiInteraction, WheelAndNavLinks)
{
    InputScene s;
    Scene::Scene::Registry& registry = s.ui.scene.registry();
    const entt::entity slider = s.ui.element(s.canvas, {.y = 100.0F, .width = 200.0F, .height = 20.0F}, "Slider");
    registry.emplace<UiSlider>(slider,
                               UiSlider{.value = 5.0F, .minValue = 0.0F, .maxValue = 10.0F, .wholeNumbers = true});

    s.frame({.inside = true, .x = 200.0F, .y = 100.0F, .wheelY = 1.0F});
    EXPECT_FLOAT_EQ(registry.get<UiSlider>(slider).value, 6.0F);
    ASSERT_EQ(s.events.size(), 1U);
    EXPECT_EQ(s.events[0].kind, UiEventKind::ValueChanged);
    s.frame({.inside = true, .x = 200.0F, .y = 100.0F, .wheelY = -3.0F});
    EXPECT_FLOAT_EQ(registry.get<UiSlider>(slider).value, 3.0F);
    s.frame({.inside = true, .x = 20.0F, .y = 20.0F, .wheelY = 1.0F}); // not over it, not focused: nothing
    EXPECT_FLOAT_EQ(registry.get<UiSlider>(slider).value, 3.0F);
    ASSERT_TRUE(s.interaction.focus(s.ui.scene, slider));
    s.frame({.inside = true, .x = 20.0F, .y = 20.0F, .wheelY = 1.0F}); // focused: the wheel steps it
    EXPECT_FLOAT_EQ(registry.get<UiSlider>(slider).value, 4.0F);

    // Three buttons in a row; A links right to C, skipping B.
    const auto button = [&](float x, const char* name)
    {
        const entt::entity entity = s.ui.element(s.canvas, {.x = x, .width = 40.0F, .height = 40.0F}, name);
        registry.emplace<UiButton>(entity);
        registry.emplace<UiImage>(entity);
        return entity;
    };
    const entt::entity a = button(-100.0F, "A");
    const entt::entity b = button(0.0F, "B");
    const entt::entity c = button(100.0F, "C");
    registry.emplace<UiNavigation>(a, UiNavigation{.right = c});
    ASSERT_TRUE(s.interaction.focus(s.ui.scene, a));
    s.keys({.moveX = 1});
    EXPECT_EQ(s.interaction.states().focused, c);
    s.keys({.moveX = -1}); // C has no links: the nearest to the left
    EXPECT_EQ(s.interaction.states().focused, b);

    registry.get<UiButton>(c).interactable = false;
    ASSERT_TRUE(s.interaction.focus(s.ui.scene, a));
    s.keys({.moveX = 1}); // the link's target can't take the focus: the nearest instead
    EXPECT_EQ(s.interaction.states().focused, b);
}
