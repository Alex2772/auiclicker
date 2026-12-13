#include <gtest/gtest.h>

#include <linux/input.h>
#include <poll.h>
#include <unistd.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <tuple>

#include "platform/InputInjector.h"
#include "platform/linux/UnixFd.h"
#include "platform/linux/UInputInjector.h"

namespace {
constexpr auto UINPUT_PATH = "/dev/uinput";

/**
 * @brief An input event as the test sees it: no padding, no timestamp.
 */
using EventTriple = std::tuple<std::uint16_t, std::uint16_t, std::int32_t>;

constexpr EventTriple triple(std::uint16_t type, std::uint16_t code, std::int32_t value) {
    return { type, code, value };
}

AVector<EventTriple> triples(const AVector<input_event>& events) {
    AVector<EventTriple> result;
    for (const auto& event : events) {
        result << triple(event.type, event.code, event.value);
    }
    return result;
}

EventTriple key(std::uint16_t code, std::int32_t value) { return triple(EV_KEY, code, value); }

inline constexpr EventTriple SYNC = triple(EV_SYN, SYN_REPORT, 0);

/**
 * @brief A pair of descriptors standing in for /dev/uinput: what is written to one end is read from the other.
 */
struct Pipe {
    UnixFd writeEnd;
    UnixFd readEnd;

    Pipe() {
        int descriptors[2];
        EXPECT_EQ(::pipe(descriptors), 0);
        writeEnd = UnixFd { descriptors[1] };
        readEnd = UnixFd { descriptors[0] };
    }
};

/**
 * @brief The injector writing to a pipe instead of the device.
 */
struct InjectorOnPipe {
    Pipe pipe;
    _<AUInputInjector> injector = _new<AUInputInjector>(UnixFd { ::dup(pipe.writeEnd.handle()) });

    /**
     * @brief Everything written to the pipe so far.
     */
    AVector<EventTriple> writtenSoFar() {
        pollfd descriptor { .fd = pipe.readEnd.handle(), .events = POLLIN };
        if (::poll(&descriptor, 1, 0) == 0) {
            return {};
        }
        std::array<input_event, 64> buffer {};
        const auto bytesRead = ::read(pipe.readEnd.handle(), buffer.data(), sizeof(buffer));
        EXPECT_GT(bytesRead, 0);
        EXPECT_EQ(bytesRead % sizeof(input_event), 0) << "an event has been cut in half";
        return triples({ buffer.begin(), buffer.begin() + bytesRead / sizeof(input_event) });
    }

    /**
     * @brief Everything written up to the end of the injector: a button left pressed is released before that.
     */
    AVector<EventTriple> takeEvents() {
        injector = nullptr;
        return writtenSoFar();
    }
};
}   // namespace

TEST(UInput, SerializePacksKernelEvents) {
    const std::array events {
        uinput::Event { .type = EV_KEY, .code = BTN_LEFT, .value = 1 },
        uinput::Event { .type = EV_SYN, .code = SYN_REPORT, .value = 0 }
    };

    const auto bytes = uinput::serialize(events);

    ASSERT_EQ(bytes.getSize(), 2 * sizeof(input_event));
    const auto* native = reinterpret_cast<const input_event*>(bytes.data());
    EXPECT_EQ(triple(native[0].type, native[0].code, native[0].value), key(BTN_LEFT, 1));
    EXPECT_EQ(triple(native[1].type, native[1].code, native[1].value), SYNC);
}

TEST(UInput, EmptyEventsSerializeToNothing) { EXPECT_EQ(uinput::serialize({}).getSize(), 0); }

TEST(UInput, ButtonEventsEndWithSync) {
    const auto pressed = uinput::buttonEvents(BTN_MIDDLE, true);
    const auto released = uinput::buttonEvents(BTN_MIDDLE, false);

    EXPECT_EQ(
        pressed,
        (std::array {
          uinput::Event { .type = EV_KEY, .code = BTN_MIDDLE, .value = 1 },
          uinput::Event { .type = EV_SYN, .code = SYN_REPORT, .value = 0 } }));
    EXPECT_EQ(
        released,
        (std::array {
          uinput::Event { .type = EV_KEY, .code = BTN_MIDDLE, .value = 0 },
          uinput::Event { .type = EV_SYN, .code = SYN_REPORT, .value = 0 } }));
}

TEST(UInput, PressWritesPressAndSync) {
    InjectorOnPipe device;

    device.injector->press(MouseButton::LEFT);
    device.injector->release(MouseButton::LEFT);

    const AVector<EventTriple> expected { key(BTN_LEFT, 1), SYNC, key(BTN_LEFT, 0), SYNC };
    EXPECT_EQ(device.takeEvents(), expected);
}

TEST(UInput, EveryButtonHasItsOwnCode) {
    InjectorOnPipe device;

    device.injector->press(MouseButton::RIGHT);
    device.injector->press(MouseButton::MIDDLE);
    device.injector->release(MouseButton::RIGHT);
    device.injector->release(MouseButton::MIDDLE);

    const AVector<EventTriple> expected {
        key(BTN_RIGHT, 1), SYNC, key(BTN_MIDDLE, 1), SYNC, key(BTN_RIGHT, 0), SYNC, key(BTN_MIDDLE, 0), SYNC,
    };
    EXPECT_EQ(device.takeEvents(), expected);
}

TEST(UInput, NestedPressesKeepTheButtonDown) {
    InjectorOnPipe device;
    _<AUInputInjector> firstClick = device.injector;

    firstClick->press(MouseButton::LEFT);
    const AVector<EventTriple> press { key(BTN_LEFT, 1), SYNC };
    EXPECT_EQ(device.writtenSoFar(), press);

    device.injector->press(MouseButton::LEFT);   // another click has started before the previous one is released
    EXPECT_TRUE(device.writtenSoFar().empty()) << "the button is down already";
    firstClick->release(MouseButton::LEFT);
    EXPECT_TRUE(device.writtenSoFar().empty()) << "the second click still holds the button";

    device.injector->release(MouseButton::LEFT);
    const AVector<EventTriple> expected { key(BTN_LEFT, 0), SYNC };
    EXPECT_EQ(device.writtenSoFar(), expected) << "the button goes up once the last click has released it";
}

TEST(UInput, ReleaseWithoutPressWritesNothing) {
    InjectorOnPipe device;

    device.injector->release(MouseButton::LEFT);

    EXPECT_TRUE(device.takeEvents().empty());
}

TEST(UInput, InjectorReleasesPressedButtonOnDestruction) {
    InjectorOnPipe device;

    device.injector->press(MouseButton::RIGHT);
    device.injector = nullptr;

    const AVector<EventTriple> expected { key(BTN_RIGHT, 1), SYNC, key(BTN_RIGHT, 0), SYNC };
    EXPECT_EQ(device.takeEvents(), expected) << "the device must not be left with a pressed button";
}

/**
 * Creates a real virtual mouse, so it is run on request only: AUICLICKER_TEST_UINPUT=1. Nothing is clicked: a click
 * would land wherever the pointer of the running desktop is.
 */
TEST(UInput, CreatesRealDevice) {
    if (std::getenv("AUICLICKER_TEST_UINPUT") == nullptr) {
        GTEST_SKIP() << "set AUICLICKER_TEST_UINPUT=1 to create a virtual mouse";
    }
    if (::access(UINPUT_PATH, W_OK) != 0) {
        GTEST_SKIP() << UINPUT_PATH << " is not writable by this user";
    }

    auto opened = openInputInjector(InjectorAccess::DIRECT_ONLY);
    // the device is opened before the first suspension of the coroutine, so the result is there right away
    ASSERT_TRUE(opened.hasResult());
    const auto device = std::get_if<_<AInputInjector>>(&*opened);
    ASSERT_NE(device, nullptr) << std::get<injector::Unavailable>(*opened).reason;
}
