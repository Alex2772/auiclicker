#include "MainWindow.h"

#include <AUI/ASS/ASS.h>
#include <AUI/Layout/AStackedLayout.h>
#include <AUI/AppInfo.h>
#include <AUI/Common/APropertyPrecomputed.h>
#include <AUI/Model/AListModel.h>
#include <AUI/Util/UIBuildingHelpers.h>
#include <AUI/View/ADropdownList.h>
#include <AUI/View/AHDividerView.h>
#include <AUI/View/ANumberPicker.h>
#include <AUI/View/ARadioButton.h>
#include <AUI/View/AText.h>
#include <AUI/View/Dynamic.h>

using namespace ass;
using namespace declarative;

namespace {
/**
 * @brief How a state is explained to the user: by a color and a sentence.
 */
struct StatusText {
    AColor color;
    AString text;
};

constexpr auto GOOD = 0x4CAF50_rgb;
constexpr auto PENDING = 0xF9A825_rgb;
constexpr auto BAD = 0xE53935_rgb;

StatusText injectorStatusText(const InjectorStatus& status) {
    return std::visit(
        aui::lambda_overloaded {
          [](const injector::Ready&) { return StatusText { .color = GOOD, .text = "The virtual mouse is ready" }; },
          [](const injector::RequestingAccess&) {
              return StatusText { .color = PENDING, .text = "Waiting for the administrator rights..." };
          },
          [](const injector::Unavailable& unavailable) {
              return StatusText { .color = BAD, .text = unavailable.reason };
          },
        },
        status);
}

StatusText hotkeyStatusText(const HotkeyStatus& status) {
    return std::visit(
        aui::lambda_overloaded {
          [](const hotkey::Bound& bound) {
              return StatusText { .color = GOOD, .text = "Hotkey: {}"_format(bound.trigger) };
          },
          [](const hotkey::Binding&) {
              return StatusText { .color = PENDING, .text = "Choose the keys in the dialog of the system..." };
          },
          [](const hotkey::Unbound& unbound) { return StatusText { .color = PENDING, .text = unbound.reason }; },
          [](const hotkey::Unavailable& unavailable) {
              const auto reason = "Global shortcuts are unavailable: {}"_format(unavailable.reason);
              return StatusText { .color = BAD, .text = std::move(reason) };
          },
        },
        status);
}

/**
 * @brief An empty container: the placeholder for an action that is not needed.
 */
_<AView> nothing() { return Horizontal {}(); }

/**
 * @brief An integer setting, two-way bound to its property.
 * @details
 * The property goes by reference: given a pointer to one (`_<AProperty<int>>`), `&&` is the logical operator of two
 * pointers, and nothing is bound.
 */
_<ANumberPicker> numberPicker(AProperty<int>& property, const SettingRange& range, AString suffix) {
    return _new<ANumberPicker>() AUI_LET {
        it->setMin(range.min);
        it->setMax(range.max);
        it->setSuffix(std::move(suffix));
        it && property;
    };
}

/**
 * @brief A radio button that makes the property take `value`.
 */
template <typename T>
_<AView> choice(AProperty<T>& property, T value, AString title) {
    return RadioButton {
        .checked = AUI_REACT(*property == value),
        .onClick = [property = &property, value] { *property = value; },
        .content = Label { std::move(title) },
    }();
}

/**
 * @brief A dropdown listing every value of an enumerated setting.
 */
template <Enumerated T>
_<ADropdownList> choiceDropdown(AProperty<T>& property) {
    AVector<AString> titles;
    for (const auto value : aui::enumerate::ALL_VALUES<T>) {
        titles << enumTitle(value);
    }
    const auto list = _new<ADropdownList>(_new<AListModel<AString>>(std::move(titles)));
    AObject::connect(AUI_REACT(int(enumIndex(*property))), list, [list](int index) { list->selectionId() = index; });
    AObject::connect(list->selectionId().changed, list, [property = &property](int index) {
        *property = aui::enumerate::ALL_VALUES<T>[index];
    });
    return list;
}

/**
 * @brief The colored mark of a status row.
 * @param color reactive color.
 */
template <typename ColorExpr>
_<AView> statusMark(aui::react::Expression<ColorExpr> color) {
    const auto mark = _new<AView>();
    // set as a whole: a custom style takes the place of the previous one, the one of AUI_OVERRIDE_STYLE included
    AObject::connect(std::move(color), mark, [mark](const AColor& color) {
        mark->setCustomStyle(ass::PropertyListRecursive {
          BackgroundSolid { color }, FixedSize { 10_dp }, BorderRadius { 5_dp } });
    });
    return mark;
}

/**
 * @brief The sentence of a status row: takes the room the row has, and never asks for more by what it says.
 * @details
 * A window is packed by the preferred widths of its contents, and the preferred width of a text is that of the whole
 * sentence on one line. A long sentence the window starts with would make the window wider. Reported is the minimum
 * instead, and the sentence wraps in the room the row has.
 */
class Sentence : public AViewContainer {
public:
    Sentence() { setLayout(std::make_unique<AStackedLayout>()); }

    glm::ivec2 onIntrinsicMeasure(AConstraints constraints) override {
        if (!constraints.isUnlimitedInline()) {
            return AViewContainer::onIntrinsicMeasure(constraints);
        }
        // as tall as the sentence is once wrapped at the minimum width
        return AViewContainer::onIntrinsicMeasure(AConstraints::fixedInline(constraints.minInline));
    }

    AMinMaxAxis onComputeIntrinsicMinMaxAxis(int height) override {
        auto minMax = AViewContainer::onComputeIntrinsicMinMaxAxis(height);
        minMax.max = minMax.min;
        return minMax;
    }
};

/**
 * @brief A status row: a colored mark, a sentence, and an optional action at the right.
 * @param color reactive color of the mark.
 * @param text reactive sentence; it takes the width that is left in the row, and wraps should it be too long for it.
 * @details
 * The row is sized without the sentence, so a long one makes the window taller, not wider.
 */
template <typename ColorExpr, typename TextExpr>
_<AView> statusRow(aui::react::Expression<ColorExpr> color, aui::react::Expression<TextExpr> text, _<AView> action) {
    // built again whenever the sentence changes: AText wraps the text it is made with
    const auto content = experimental::Dynamic {
        .content = aui::react::makeExpression([expression = std::move(text)] {
            return _<AView>(AText::fromString(AString { expression.expression() }));
        }),
    }() AUI_OVERRIDE_STYLE { Expanding() };   // fills the cell: the sentence begins at its corner

    // the window is packed with the sentence wrapped at this width, as it is in the row with a button at the right
    const auto sentence = _new<Sentence>() AUI_OVERRIDE_STYLE { Expanding(1, {}), MinSize { 240_dp, {} } };
    sentence->addView(std::move(content));

    return Horizontal {
        Centered { statusMark(std::move(color)) },
        sentence,
        Centered { std::move(action) },
    } AUI_OVERRIDE_STYLE { LayoutSpacing { 6_dp } };
}
}   // namespace

MainWindow::MainWindow(const _<AAutoclicker>& clicker)
  : AWindow(Init {
      .title = aui::app_info::name,   // the name aui_app has been given: the same one the desktop shows
      .width = 100_px,
      .height = 100_px,
      .decoration = Init::DecorationDefault { .buttons = { .minimize = false, .maximize = false } },
      .resizable = false,
    })
  , mClicker(clicker) {
    setContents(Vertical {
      injectorRow(),
      hotkeyRow(),
      _new<AHDividerView>(),
      settingsForm(),
      _new<AHDividerView>(),
      Horizontal {
        startButton(),
        stopButton(),
        Centered { Label { AUI_REACT("{} clicks"_format(*clicker->clicksMade)) } },
      } AUI_OVERRIDE_STYLE { LayoutSpacing { 8_dp } },
    } AUI_OVERRIDE_STYLE { Padding { 12_dp }, LayoutSpacing { 6_dp } });
    pack();
}

_<AView> MainWindow::injectorRow() {
    // Dynamic views build their contents again whenever a property the contents depend on changes
    // AUI_REACT keeps the type of the expression: a member of a temporary has to be copied out of it
    const auto clicker = mClicker;
    // AUI_REACT captures by `[=]`, which takes `this` implicitly when the expression uses a member: deprecated, and
    // clang warns about it, so the window is captured by a lambda of its own
    return statusRow(
        AUI_REACT(AColor { injectorStatusText(*clicker->injector).color }),
        AUI_REACT(AString { injectorStatusText(*clicker->injector).text }),
        experimental::Dynamic {
          .content = aui::react::makeExpression([this] { return injectorAction(); }),
        });
}

_<AView> MainWindow::hotkeyRow() {
    const auto clicker = mClicker;
    return statusRow(
        AUI_REACT(AColor { hotkeyStatusText(*clicker->hotkey).color }),
        AUI_REACT(AString { hotkeyStatusText(*clicker->hotkey).text }),
        experimental::Dynamic {
          .content = aui::react::makeExpression([this] { return hotkeyAction(); }),
        });
}

_<AView> MainWindow::injectorAction() {
    const auto unavailable = std::get_if<injector::Unavailable>(&*mClicker->injector);
    if (!unavailable || !unavailable->canElevate) {
        return nothing();
    }
    return Button {
        .content = Label { "Grant access" },
        .onClick = [clicker = mClicker] { clicker->requestInjector(InjectorAccess::ELEVATE_IF_NEEDED); },
    }();
}

_<AView> MainWindow::hotkeyAction() {
    const auto& status = *mClicker->hotkey;
    const auto bound = std::get_if<hotkey::Bound>(&status) != nullptr;
    if (!bound && std::get_if<hotkey::Unbound>(&status) == nullptr) {
        return nothing();   // nothing to change: the shortcut is being set up, or can't be
    }
    return Button {
        .content = Label { bound ? "Change" : "Set up" },
        .onClick = [this] { mClicker->bindHotkey(portalWindow()); },
    }();
}

_<AViewContainer> MainWindow::settingsForm() {
    const auto clicker = mClicker;
    const auto repeatCount = numberPicker(clicker->settings.repeatCount, REPEAT_COUNT_RANGE, "");
    AObject::connect(AUI_REACT(!*clicker->settings.repeatForever), repeatCount, [repeatCount](bool enabled) {
        repeatCount->setEnabled(enabled);
    });

    return _form({
      { "Interval"_as, numberPicker(clicker->settings.intervalMs, INTERVAL_MS_RANGE, "ms") },
      { "Click rate"_as, Centered { Label { AUI_REACT("{:.1f} per second"_format(*clicker->clicksPerSecond)) } } },
      { "Random deviation"_as, numberPicker(clicker->settings.jitterMs, JITTER_MS_RANGE, "ms") },
      { "Press duration"_as, numberPicker(clicker->settings.holdMs, HOLD_MS_RANGE, "ms") },
      { "Button"_as, choiceDropdown(clicker->settings.button) },
      { "Click"_as, choiceDropdown(clicker->settings.type) },
      { "Repeat"_as,
        Horizontal {
          choice(clicker->settings.repeatForever, true, "Forever"),
          choice(clicker->settings.repeatForever, false, "Times"),
          repeatCount,
        }() AUI_OVERRIDE_STYLE { LayoutSpacing { 4_dp } } },
      { "Hotkey"_as,
        Horizontal {
          choice(clicker->settings.hotkeyMode, HotkeyMode::TOGGLE, "Toggles clicking"),
          choice(clicker->settings.hotkeyMode, HotkeyMode::HOLD, "Clicks while held"),
        }() AUI_OVERRIDE_STYLE { LayoutSpacing { 12_dp } } },
    }) AUI_OVERRIDE_STYLE { LayoutSpacing { 4_dp } };
}

_<AButton> MainWindow::startButton() {
    const auto clicker = mClicker;
    return Button {
        .content = Label { "Start" },
        .onClick = [clicker] { clicker->start(); },
        .isDefault = true,
    }() AUI_LET {
        AObject::connect(AUI_REACT(*clicker->canClick && !*clicker->running), it, [it](bool enabled) {
            it->setEnabled(enabled);
        });
    };
}

_<AButton> MainWindow::stopButton() {
    const auto clicker = mClicker;
    return Button {
        .content = Label { "Stop" },
        .onClick = [clicker] { clicker->stop(); },
    }() AUI_LET {
        AObject::connect(AUI_REACT(*clicker->running), it, [it](bool enabled) { it->setEnabled(enabled); });
    };
}
