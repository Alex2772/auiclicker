#include "UInputInjector.h"

#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <linux/input.h>
#include <linux/uinput.h>
#include <utility>

#include <AUI/Common/AMap.h>
#include <AUI/Logging/ALogger.h>
#include <AUI/Platform/ErrorToException.h>

namespace {
constexpr std::string_view DEVICE_NAME = "auiclicker virtual mouse";
constexpr std::uint16_t VENDOR_ID = 0xA71C;
constexpr std::uint16_t PRODUCT_ID = 0x0001;

/**
 * @brief BTN_* code of every MouseButton, in the order of the enum.
 */
constexpr std::array BUTTON_CODES { BTN_LEFT, BTN_RIGHT, BTN_MIDDLE };
static_assert(std::size(BUTTON_CODES) == std::size(aui::enumerate::ALL_VALUES<MouseButton>));

/**
 * @brief `ioctl` that turns an error into an exception.
 */
void control(int fd, unsigned long request, int argument) {
    if (::ioctl(fd, request, argument) == -1) {
        aui::impl::unix_based::lastErrorToException("Failed to configure the virtual mouse");
    }
}

void control(int fd, unsigned long request, const void* argument) {
    if (::ioctl(fd, request, argument) == -1) {
        aui::impl::unix_based::lastErrorToException("Failed to configure the virtual mouse");
    }
}

/**
 * @brief Makes a mouse out of the opened /dev/uinput.
 * @details
 * The buttons alone are not enough: without axes libinput does not consider the device a pointer, so a relative
 * wheel-capable mouse is declared, like ydotool does.
 */
void createVirtualMouse(int fd) {
    for (const auto eventType : { EV_KEY, EV_REL }) {
        control(fd, UI_SET_EVBIT, eventType);
    }
    for (const auto button : BUTTON_CODES) {
        control(fd, UI_SET_KEYBIT, button);
    }
    for (const auto axis : { REL_X, REL_Y, REL_WHEEL, REL_HWHEEL }) {
        control(fd, UI_SET_RELBIT, axis);
    }

    uinput_setup setup {};
    setup.id = { .bustype = BUS_VIRTUAL, .vendor = VENDOR_ID, .product = PRODUCT_ID, .version = 1 };
    std::copy_n(DEVICE_NAME.begin(), std::min(DEVICE_NAME.size(), std::size(setup.name) - 1), setup.name);
    control(fd, UI_DEV_SETUP, &setup);
    control(fd, UI_DEV_CREATE, 0);
}
}   // namespace

AByteBuffer uinput::serialize(std::span<const Event> events) {
    AByteBuffer result;
    for (const auto& event : events) {
        const input_event native { .time = {}, .type = event.type, .code = event.code, .value = event.value };
        result.write(reinterpret_cast<const char*>(&native), sizeof(native));
    }
    return result;
}

std::array<uinput::Event, 2> uinput::buttonEvents(std::uint16_t button, bool pressed) {
    return {
        Event { .type = EV_KEY, .code = button, .value = pressed ? 1 : 0 },
        Event { .type = EV_SYN, .code = SYN_REPORT, .value = 0 },
    };
}

_<AUInputInjector> AUInputInjector::create(UnixFd uinput) {
    createVirtualMouse(uinput.handle());
    return _new<AUInputInjector>(std::move(uinput));
}

AUInputInjector::AUInputInjector(UnixFd device) : mDevice(std::move(device)) {}

AUInputInjector::~AUInputInjector() {
    try {
        while (!mHolds.empty()) {
            // by name: the destructor is no place for a virtual call
            AUInputInjector::release(mHolds.begin()->first);
        }
    } catch (const AException& e) {
        // the device is most likely gone already; closing the descriptor destroys it together with the pressed state
        ALogger::err("uinput") << "Failed to release the pressed buttons: " << e;
    }
}

void AUInputInjector::press(MouseButton button) {
    if (mHolds[button]++ > 0) {
        return;   // already pressed by another hold
    }
    write(uinput::buttonEvents(BUTTON_CODES[enumIndex(button)], true));
}

void AUInputInjector::release(MouseButton button) {
    const auto holds = mHolds.find(button);
    if (holds == mHolds.end()) {
        return;   // nothing to balance
    }
    if (--holds->second > 0) {
        return;   // still pressed by another hold
    }
    mHolds.erase(holds);
    write(uinput::buttonEvents(BUTTON_CODES[enumIndex(button)], false));
}

void AUInputInjector::write(std::span<const uinput::Event> events) {
    const auto bytes = uinput::serialize(events);
    // one write keeps the batch together: the device sees the press and its sync at once
    const auto written = ::write(mDevice.handle(), bytes.data(), bytes.size());
    if (std::cmp_not_equal(written, bytes.size())) {
        aui::impl::unix_based::lastErrorToException("Failed to write to the virtual mouse");
    }
}
