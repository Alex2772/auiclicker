#pragma once

#include <AUI/Common/AProperty.h>
#include <AUI/Json/Conversion.h>
#include <AUI/Reflect/AEnumerate.h>
#include <algorithm>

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

inline constexpr SettingRange INTERVAL_MS_RANGE { .min = 1, .max = 3'600'000 };
inline constexpr SettingRange JITTER_MS_RANGE { .min = 0, .max = 60'000 };
inline constexpr SettingRange HOLD_MS_RANGE { .min = 1, .max = 60'000 };
inline constexpr SettingRange REPEAT_COUNT_RANGE { .min = 1, .max = 1'000'000 };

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
