#include <gtest/gtest.h>

#include <AUI/IO/AStringStream.h>
#include <AUI/Json/AJson.h>

#include "ClickSettings.h"

TEST(ClickSettings, JsonRoundTrip) {
    ClickSettings original;
    original.intervalMs = 250;
    original.jitterMs = 30;
    original.holdMs = 40;
    original.button = MouseButton::RIGHT;
    original.type = ClickType::DOUBLE;
    original.repeatForever = false;
    original.repeatCount = 7;
    original.hotkeyMode = HotkeyMode::HOLD;

    auto restored = aui::from_json<ClickSettings>(aui::to_json(original));

    EXPECT_EQ(*restored.intervalMs, 250);
    EXPECT_EQ(*restored.jitterMs, 30);
    EXPECT_EQ(*restored.holdMs, 40);
    EXPECT_EQ(*restored.button, MouseButton::RIGHT);
    EXPECT_EQ(*restored.type, ClickType::DOUBLE);
    EXPECT_FALSE(*restored.repeatForever);
    EXPECT_EQ(*restored.repeatCount, 7);
    EXPECT_EQ(*restored.hotkeyMode, HotkeyMode::HOLD);
}

TEST(ClickSettings, MissingKeysKeepDefaults) {
    // settings of an older version, saved before the field existed
    const auto json = AJson::fromString(R"({"intervalMs":1000})");

    ClickSettings restored;
    aui::from_json(json, restored);

    EXPECT_EQ(*restored.intervalMs, 1000);
    EXPECT_EQ(*restored.holdMs, *ClickSettings {}.holdMs);
}
