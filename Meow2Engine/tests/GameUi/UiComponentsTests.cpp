/// @file
/// @brief Tests for the UI components in scene files.

#include "GameUi/UiTestScene.h"

#include <Meow2/Assets/SceneFile.h>
#include <Meow2/Core/Jobs/JobSystem.h>
#include <Meow2/Core/Log/LogSystem.h>

#include <gtest/gtest.h>

#include <optional>
#include <string>

using namespace Meow2;
using namespace Meow2::GameUi;

// T9: every UI component, with values off their defaults, survives writing and reading a `.m2scene`.
TEST(UiComponents, RoundTrip)
{
    Log::LogSystem logSystem{{.appName = "Test", .directory = {}, .console = false}};
    Log::Logger log = logSystem.createLogger("Engine");
    Jobs::JobSystem jobs{{.threadCount = 1}, log};
    Testing::UiTestScene ui;
    const AssetId font = ui.ids.next<IdKind::Asset>();
    const AssetId texture = ui.ids.next<IdKind::Asset>();
    const entt::entity entity = ui.canvas({.scaleMode = UiScaleMode::ConstantPixelSize,
                                           .referenceWidth = 1280.0F,
                                           .referenceHeight = 720.0F,
                                           .match = 0.25F,
                                           .scale = 2.0F,
                                           .sortOrder = 3});
    auto& registry = ui.scene.registry();
    registry.emplace<UiRect>(entity, UiRect{.anchorMinX = 0.1F,
                                            .anchorMinY = 0.2F,
                                            .anchorMaxX = 0.9F,
                                            .anchorMaxY = 0.8F,
                                            .pivotX = 0.0F,
                                            .pivotY = 1.0F,
                                            .x = 5.0F,
                                            .y = -6.0F,
                                            .width = 7.0F,
                                            .height = 8.0F,
                                            .order = -2,
                                            .visible = false});
    registry.emplace<UiImage>(entity, UiImage{.texture = texture,
                                              .color = Math::Color{0.5F, 0.25F, 1.0F, 0.75F},
                                              .mode = UiImageMode::Sliced,
                                              .borderLeft = 1,
                                              .borderRight = 2,
                                              .borderTop = 3,
                                              .borderBottom = 4,
                                              .borderScale = 0.5F,
                                              .preserveAspect = true,
                                              .regionX = 8,
                                              .regionY = 16,
                                              .regionWidth = 32,
                                              .regionHeight = 24});
    registry.emplace<UiText>(entity, UiText{.font = font,
                                            .text = "Score: 10\nLives: \xE2\x99\xA5",
                                            .size = 24.0F,
                                            .color = Math::Color{1.0F, 0.0F, 0.0F, 1.0F},
                                            .alignX = UiAlignX::Right,
                                            .alignY = UiAlignY::Middle,
                                            .wrap = false,
                                            .overflow = UiOverflow::Clip,
                                            .lineSpacing = 1.5F,
                                            .outlineWidth = 2.0F,
                                            .outlineColor = Math::Color{0.0F, 0.0F, 1.0F, 1.0F},
                                            .shadowX = 3.0F,
                                            .shadowY = -3.0F,
                                            .shadowColor = Math::Color{0.0F, 0.0F, 0.0F, 0.25F}});
    registry.emplace<UiLayoutGroup>(entity, UiLayoutGroup{.kind = UiLayoutKind::Grid,
                                                          .paddingLeft = 1.0F,
                                                          .paddingRight = 2.0F,
                                                          .paddingTop = 3.0F,
                                                          .paddingBottom = 4.0F,
                                                          .spacing = 5.0F,
                                                          .cellWidth = 60.0F,
                                                          .cellHeight = 70.0F,
                                                          .columns = 4,
                                                          .childAlignment = UiAlignment::BottomRight,
                                                          .expandWidth = false,
                                                          .expandHeight = false});
    registry.emplace<UiLayoutElement>(entity, UiLayoutElement{.preferredWidth = 11.0F,
                                                              .preferredHeight = 12.0F,
                                                              .flexibleWidth = 1.0F,
                                                              .flexibleHeight = 2.0F,
                                                              .ignoreLayout = true});

    const Result<std::string> text = Assets::writeScene(ui.scene, ui.components);
    ASSERT_TRUE(text) << text.error().message;
    for (const char* table : {"[entity.UiCanvas]", "[entity.UiRect]", "[entity.UiImage]", "[entity.UiText]",
                              "[entity.UiLayoutGroup]", "[entity.UiLayoutElement]"})
    {
        EXPECT_NE(text->find(table), std::string::npos) << table << "\n" << *text;
    }
    EXPECT_NE(text->find("\"bottomRight\""), std::string::npos) << *text;

    Scene::Scene copy{ui.ids, *std::pmr::new_delete_resource()};
    Scene::TransformHierarchy transforms{copy, jobs};
    ui.components.registerAll(copy);
    const Result<Assets::SceneReadReport> read = Assets::readScene(*text, copy, transforms, ui.components);
    ASSERT_TRUE(read) << read.error().message;
    const std::optional<entt::entity> found = copy.find(ui.scene.idOf(entity));
    ASSERT_TRUE(found);
    const auto& other = copy.registry();
    const UiCanvas& canvas = other.get<UiCanvas>(*found);
    EXPECT_EQ(canvas.scaleMode, UiScaleMode::ConstantPixelSize);
    EXPECT_FLOAT_EQ(canvas.referenceWidth, 1280.0F);
    EXPECT_FLOAT_EQ(canvas.match, 0.25F);
    EXPECT_FLOAT_EQ(canvas.scale, 2.0F);
    EXPECT_EQ(canvas.sortOrder, 3);
    const UiRect& rect = other.get<UiRect>(*found);
    EXPECT_FLOAT_EQ(rect.anchorMaxY, 0.8F);
    EXPECT_FLOAT_EQ(rect.pivotY, 1.0F);
    EXPECT_FLOAT_EQ(rect.y, -6.0F);
    EXPECT_FLOAT_EQ(rect.height, 8.0F);
    EXPECT_EQ(rect.order, -2);
    EXPECT_FALSE(rect.visible);
    const UiImage& image = other.get<UiImage>(*found);
    EXPECT_EQ(image.texture, texture);
    EXPECT_FLOAT_EQ(image.color.g, 0.25F);
    EXPECT_EQ(image.mode, UiImageMode::Sliced);
    EXPECT_EQ(image.borderBottom, 4);
    EXPECT_FLOAT_EQ(image.borderScale, 0.5F);
    EXPECT_TRUE(image.preserveAspect);
    EXPECT_EQ(image.regionHeight, 24);
    const UiText& label = other.get<UiText>(*found);
    EXPECT_EQ(label.font, font);
    EXPECT_EQ(label.text, "Score: 10\nLives: \xE2\x99\xA5") << "a line break and UTF-8 kept";
    EXPECT_FLOAT_EQ(label.size, 24.0F);
    EXPECT_EQ(label.alignX, UiAlignX::Right);
    EXPECT_EQ(label.alignY, UiAlignY::Middle);
    EXPECT_FALSE(label.wrap);
    EXPECT_EQ(label.overflow, UiOverflow::Clip);
    EXPECT_FLOAT_EQ(label.lineSpacing, 1.5F);
    EXPECT_FLOAT_EQ(label.outlineWidth, 2.0F);
    EXPECT_FLOAT_EQ(label.outlineColor.b, 1.0F);
    EXPECT_FLOAT_EQ(label.shadowY, -3.0F);
    EXPECT_FLOAT_EQ(label.shadowColor.a, 0.25F);
    const UiLayoutGroup& group = other.get<UiLayoutGroup>(*found);
    EXPECT_EQ(group.kind, UiLayoutKind::Grid);
    EXPECT_FLOAT_EQ(group.paddingBottom, 4.0F);
    EXPECT_FLOAT_EQ(group.cellHeight, 70.0F);
    EXPECT_EQ(group.columns, 4);
    EXPECT_EQ(group.childAlignment, UiAlignment::BottomRight);
    EXPECT_FALSE(group.expandWidth);
    const UiLayoutElement& element = other.get<UiLayoutElement>(*found);
    EXPECT_FLOAT_EQ(element.preferredHeight, 12.0F);
    EXPECT_FLOAT_EQ(element.flexibleHeight, 2.0F);
    EXPECT_TRUE(element.ignoreLayout);
}
