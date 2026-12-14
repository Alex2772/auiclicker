#include <gtest/gtest.h>

#include <AUI/IO/AStringStream.h>
#include <AUI/Json/AJson.h>

#include <algorithm>
#include <ranges>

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

TEST(ClickSettings, IntervalSliderCoversTheWholeRange) {
    EXPECT_FLOAT_EQ(intervalOnSlider(INTERVAL_MS_RANGE.min), 0.0f);
    EXPECT_FLOAT_EQ(intervalOnSlider(INTERVAL_MS_RANGE.max), 1.0f);
    EXPECT_EQ(intervalAtSlider(0.0f), INTERVAL_MS_RANGE.min);
    EXPECT_EQ(intervalAtSlider(1.0f), INTERVAL_MS_RANGE.max);
}

TEST(ClickSettings, IntervalSliderKeepsTheIntervalItHasGiven) {
    // the slider takes the position of the interval it has just set: it would twitch otherwise
    for (const int interval : { 10, 11, 50, 99, 100, 110, 990, 1'000, 1'100, 9'900, 10'000, 11'000, 59'000, 60'000 }) {
        EXPECT_EQ(intervalAtSlider(intervalOnSlider(interval)), interval) << "interval " << interval;
    }
}

TEST(ClickSettings, IntervalSliderMovesOneWayAndGivesReadableNumbers) {
    auto previous = 0;
    for (const auto step : std::views::iota(0, 1'001)) {
        const auto interval = intervalAtSlider(static_cast<float>(step) / 1000.0f);
        EXPECT_GE(interval, previous) << "position " << step;
        EXPECT_GE(interval, INTERVAL_MS_RANGE.min) << "position " << step;
        EXPECT_LE(interval, INTERVAL_MS_RANGE.max) << "position " << step;

        // a hundredth of the interval at most, and never less than a millisecond
        auto granularity = 1;
        while (granularity * 100 <= interval) {
            granularity *= 10;
        }
        EXPECT_EQ(interval % granularity, 0) << "interval " << interval;
        previous = interval;
    }
}

TEST(ClickSettings, IntervalIsWrittenAsAPersonReadsIt) {
    EXPECT_EQ(intervalTitle(100), AString("100 ms, 10 clicks per second"));
    EXPECT_EQ(intervalTitle(20), AString("20 ms, 50 clicks per second"));
    EXPECT_EQ(intervalTitle(300), AString("300 ms, 3.3 clicks per second"));
    EXPECT_EQ(intervalTitle(1'000), AString("1 s, 1 click per second"));
    EXPECT_EQ(intervalTitle(2'500), AString("2.5 s, 0.4 clicks per second"));
    // slower than a click in ten seconds: the rate would be a zero with a digit
    EXPECT_EQ(intervalTitle(11'000), AString("11 s"));
    EXPECT_EQ(intervalTitle(60'000), AString("1 min"));
}
