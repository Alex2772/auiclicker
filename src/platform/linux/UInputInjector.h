#pragma once

#include <AUI/Common/AByteBuffer.h>
#include <array>
#include <cstdint>
#include <span>

#include "../InputInjector.h"
#include "UnixFd.h"

namespace uinput {
/**
 * @brief One event of the Linux input protocol (EV_* type, code and value).
 */
struct Event {
    std::uint16_t type;
    std::uint16_t code;
    std::int32_t value;

    bool operator==(const Event&) const noexcept = default;
};

/**
 * @brief Converts events to the form written to /dev/uinput.
 * @details
 * Every event becomes a `struct input_event` of the running kernel, timestamps included: they are zero, the kernel
 * stamps the events itself.
 */
AByteBuffer serialize(std::span<const Event> events);

/**
 * @brief The button goes down (`pressed`) or up, followed by the sync that completes the event.
 * @param button BTN_* code.
 */
std::array<Event, 2> buttonEvents(std::uint16_t button, bool pressed);
}   // namespace uinput

/**
 * @brief Input injector backed by a virtual mouse of the Linux kernel (uinput).
 * @details
 * Works on every compositor: the kernel merges the device into the seat, so the clicks go wherever the pointer is.
 * This is what ydotool does.
 */
class AUInputInjector : public AInputInjector {
public:
    /**
     * @brief Creates the virtual mouse on an opened /dev/uinput.
     */
    static _<AUInputInjector> create(UnixFd uinput);

    /**
     * @param device descriptor of a /dev/uinput with the virtual mouse created; any writable descriptor in tests.
     */
    explicit AUInputInjector(UnixFd device);

    /**
     * @brief Releases the buttons that are still pressed and destroys the virtual mouse.
     */
    ~AUInputInjector() override;

    void press(MouseButton button) override;
    void release(MouseButton button) override;

private:
    UnixFd mDevice;

    /**
     * @brief Presses of a button that are not balanced with a release yet.
     */
    AMap<MouseButton, int> mHolds;

    void write(std::span<const uinput::Event> events);
};
