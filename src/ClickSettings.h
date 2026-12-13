#pragma once

#include <AUI/Common/AProperty.h>
#include <AUI/Json/Conversion.h>
#include <AUI/Reflect/AEnumerate.h>
#include <AUI/Traits/strings.h>
#include <algorithm>
#include <cmath>

/**
 * @brief Mouse button pressed by the clicker.
 */
enum class MouseButton { LEFT, RIGHT, MIDDLE };
AUI_ENUM_VALUES(MouseButton, MouseButton::LEFT, MouseButton::RIGHT, MouseButton::MIDDLE)

/**
 * @brief Number of clicks per one go.
 */
enum class ClickType { SINGLE, DOUBLE, TRIPLE };
AUI_ENUM_VALUES(ClickType, ClickType::SINGLE, ClickType::DOUBLE, ClickType::TRIPLE)

/**
 * @brief What the global shortcut does to the clicker.
 */
enum class HotkeyMode { TOGGLE, HOLD };
AUI_ENUM_VALUES(HotkeyMode, HotkeyMode::TOGGLE, HotkeyMode::HOLD)

/**
 * @brief User-adjustable behaviour of the clicker; persists between runs.
 */
struct ClickSettings {
    /**
     * @brief Time between the beginnings of two consecutive clicks, ms.
     */
    AProperty<int> intervalMs = 100;

    /**
     * @brief Random deviation of the interval, ms; 0 disables it.
     */
    AProperty<int> jitterMs = 0;

    /**
     * @brief How long the button stays pressed, ms.
     */
    AProperty<int> holdMs = 20;

    AProperty<MouseButton> button = MouseButton::LEFT;
    AProperty<ClickType> type = ClickType::SINGLE;

    /**
     * @brief Whether to click until stopped; if false, repeatCount clicks are made.
     */
    AProperty<bool> repeatForever = true;
    AProperty<int> repeatCount = 100;
    AProperty<HotkeyMode> hotkeyMode = HotkeyMode::TOGGLE;
};

/**
 * @brief A setting of ClickSettings: a file that has no such field leaves the default in place.
 */
#define AUICLICKER_SETTING(name) (name, AUI_PP_STRINGIZE(name), AJsonFieldFlags::OPTIONAL)

// clang-format off
AJSON_FIELDS(ClickSettings,
    AUICLICKER_SETTING(intervalMs)
    AUICLICKER_SETTING(jitterMs)
    AUICLICKER_SETTING(holdMs)
    AUICLICKER_SETTING(button)
    AUICLICKER_SETTING(type)
    AUICLICKER_SETTING(repeatForever)
    AUICLICKER_SETTING(repeatCount)
    AUICLICKER_SETTING(hotkeyMode)
)
// clang-format on

#undef AUICLICKER_SETTING

/**
 * @brief Allowed values of a ClickSettings field, in units of that field.
 */
struct SettingRange {
    int min;
    int max;
};

/**
 * @brief From a hundred clicks a second to a minute between two clicks: what a person would choose. The slider of the
 * window covers the whole range.
 */
inline constexpr SettingRange INTERVAL_MS_RANGE { .min = 10, .max = 60'000 };
inline constexpr SettingRange JITTER_MS_RANGE { .min = 0, .max = 60'000 };
inline constexpr SettingRange HOLD_MS_RANGE { .min = 1, .max = 60'000 };
inline constexpr SettingRange REPEAT_COUNT_RANGE { .min = 1, .max = 1'000'000 };

/**
 * @brief Position of an interval on its slider: 0 at the minimum of INTERVAL_MS_RANGE, 1 at its maximum. Equal parts of
 * the track multiply the interval by the same factor, so the whole range is as easy to drag through.
 */
inline float intervalOnSlider(int intervalMs) {
    const auto low = std::log(static_cast<double>(INTERVAL_MS_RANGE.min));
    const auto high = std::log(static_cast<double>(INTERVAL_MS_RANGE.max));
    return static_cast<float>((std::log(static_cast<double>(intervalMs)) - low) / (high - low));
}

/**
 * @brief The interval at a position of its slider: the nearest number that reads well, that is whole milliseconds up
 * to 100, tens up to a second, hundreds up to ten seconds, and so on.
 */
inline int intervalAtSlider(float position) {
    const auto low = std::log(static_cast<double>(INTERVAL_MS_RANGE.min));
    const auto high = std::log(static_cast<double>(INTERVAL_MS_RANGE.max));
    const auto interval = std::exp(std::lerp(low, high, static_cast<double>(position)));
    // a hundredth of the interval, and never less than a millisecond
    const auto step = std::max(1.0, std::pow(10.0, std::floor(std::log10(interval)) - 1.0));
    // both are whole, so the product is exact: rounding the product itself could lose a unit
    const auto rounded = std::lround(interval / step) * std::lround(step);
    return std::clamp(static_cast<int>(rounded), INTERVAL_MS_RANGE.min, INTERVAL_MS_RANGE.max);
}

/**
 * @brief The interval as the window writes it, followed by the rate it gives: "100 ms, 10 clicks per second".
 * @details
 * From a second on, the interval is written in seconds. A rate slower than a click in ten seconds is not written: it
 * would be a zero with a digit.
 */
inline AString intervalTitle(int intervalMs) {
    const auto seconds = static_cast<float>(intervalMs) / 1000.0f;
    const auto interval = [&]() -> AString {
        if (intervalMs < 1000) {
            return "{} ms"_format(intervalMs);
        }
        if (intervalMs >= 60'000) {
            return "{} min"_format(intervalMs / 60'000);
        }
        if (intervalMs % 1000 == 0) {
            return "{} s"_format(intervalMs / 1000);
        }
        if (intervalMs % 100 == 0) {
            return "{:.1f} s"_format(seconds);
        }
        return "{:.2f} s"_format(seconds);
    }();

    const auto rate = 1000.0 / intervalMs;
    if (rate < 0.1) {
        return interval;
    }
    // whole numbers are written without a zero after the point
    const auto rateText =
        rate >= 10.0 || std::abs(rate - std::round(rate)) < 0.05 ? "{:.0f}"_format(rate) : "{:.1f}"_format(rate);
    return "{}, {} {} per second"_format(interval, rateText, rateText == "1" ? "click" : "clicks");
}

/**
 * @brief Brings the values back into their ranges, as they are: for the values just read from disk.
 * @details
 * Made right where the values are, unlike the correction a change made afterwards gets (see
 * AAutoclicker::keepSettingsInRange).
 */
inline void clampToRanges(ClickSettings& settings) {
    const auto clampProperty = []<typename T>(AProperty<T>& property, const SettingRange& range) {
        property = static_cast<T>(std::clamp(static_cast<int>(*property), range.min, range.max));
    };
    clampProperty(settings.intervalMs, INTERVAL_MS_RANGE);
    clampProperty(settings.jitterMs, JITTER_MS_RANGE);
    clampProperty(settings.holdMs, HOLD_MS_RANGE);
    clampProperty(settings.repeatCount, REPEAT_COUNT_RANGE);
}

/**
 * @brief Enum whose values are listed with AUI_ENUM_VALUES.
 */
template <typename T>
concept Enumerated = std::is_enum_v<T> && aui::is_complete<AEnumerateAllValues<T>>;

/**
 * @brief Name of the value to show to the user: ClickType::DOUBLE -> "Double".
 */
template <Enumerated T>
AString enumTitle(T value) {
    const auto name = AEnumerate<T>::toName(value);
    return name.substr(0, 1) + name.substr(1).lowercase();
}

/**
 * @return position of the value in the order of AUI_ENUM_VALUES.
 */
template <Enumerated T>
size_t enumIndex(T value) {
    return aui::container::index_of(aui::enumerate::ALL_VALUES<T>, value).valueOr(0);
}
