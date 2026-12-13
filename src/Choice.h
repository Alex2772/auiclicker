#pragma once

#include <AUI/Common/APropertyPrecomputed.h>
#include <AUI/Util/UIBuildingHelpers.h>
#include <AUI/View/ARadioButton.h>

/**
 * @brief A radio button that makes the property take `value`; checked while the property holds it.
 * @details
 * The property comes by a pointer. AUI_REACT captures by value: taken by reference, the property is captured as a copy
 * of itself, and the button is bound to a value that never changes. A clicked button then stayed checked, together
 * with the one checked before it.
 */
template <typename T>
_<ARadioButton> choice(AProperty<T>* property, T value, AString title) {
    return _cast<ARadioButton>(declarative::RadioButton {
      .checked = AUI_REACT(property->value() == value),
      .onClick = [property, value] { *property = value; },
      .content = declarative::Label { std::move(title) },
    }());
}
