#include <gtest/gtest.h>

#include <AUI/Common/AProperty.h>

#include "Choice.h"
#include "ClickSettings.h"

/**
 * @brief A click chooses its button and unchooses the one chosen before it; a change made elsewhere is shown too.
 * @details
 * The buttons were once bound to a copy of the property: a clicked button stayed checked, together with the one
 * checked before it.
 */
TEST(Choice, OneButtonIsChecked) {
    AProperty<MouseButton> button = MouseButton::LEFT;
    const auto left = choice(&button, MouseButton::LEFT, "Left");
    const auto right = choice(&button, MouseButton::RIGHT, "Right");

    ASSERT_TRUE(*left->circle()->checked);
    ASSERT_FALSE(*right->circle()->checked);

    right->clicked().invokeSignal(right.get());
    EXPECT_FALSE(*left->circle()->checked);
    EXPECT_TRUE(*right->circle()->checked);
    EXPECT_EQ(*button, MouseButton::RIGHT);

    left->clicked().invokeSignal(left.get());
    EXPECT_TRUE(*left->circle()->checked);
    EXPECT_FALSE(*right->circle()->checked);
    EXPECT_EQ(*button, MouseButton::LEFT);

    button = MouseButton::RIGHT;
    EXPECT_FALSE(*left->circle()->checked);
    EXPECT_TRUE(*right->circle()->checked);
}
