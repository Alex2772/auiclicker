#include "DebugHooks.h"

#if AUICLICKER_REMOTE_DEBUG
#include <AUI/Json/AJson.h>
#include <AUI/Remote/ARemoteDebug.h>
#include <AUI/Thread/AFuture.h>

#include <variant>

namespace {
/**
 * @brief A device that remembers the clicks instead of sending them to the system.
 */
class ARecordingInjector : public AInputInjector, public AObject {
public:
    static _<ARecordingInjector> make() { return _new<ARecordingInjector>(); }

    void press(MouseButton button) override { mEvents << Event { .pressed = true, .button = button }; }

    void release(MouseButton button) override { mEvents << Event { .pressed = false, .button = button }; }

    AJson events() const {
        AJson result = AJson::Array {};
        for (const auto& event : mEvents) {
            result.push_back(AJson {
              { "atMs", std::chrono::duration_cast<std::chrono::milliseconds>(event.at - mStartedAt).count() },
              { "button", enumTitle(event.button) },
              { "pressed", event.pressed } });
        }
        return result;
    }

    void clear() { mEvents.clear(); }

private:
    struct Event {
        std::chrono::steady_clock::time_point at = std::chrono::steady_clock::now();
        bool pressed;
        MouseButton button;
    };

    std::chrono::steady_clock::time_point mStartedAt = std::chrono::steady_clock::now();
    AVector<Event> mEvents;
};

AString injectorDescription(const InjectorStatus& status) {
    return std::visit(
        aui::lambda_overloaded {
          [](const injector::Ready&) { return "ready"_as; },
          [](const injector::RequestingAccess&) { return "requesting access"_as; },
          [](const injector::Unavailable& unavailable) { return "unavailable: {}"_format(unavailable.reason); },
        },
        status);
}

AString hotkeyDescription(const HotkeyStatus& status) {
    return std::visit(
        aui::lambda_overloaded {
          [](const hotkey::Bound& bound) { return "bound: {}"_format(bound.trigger); },
          [](const hotkey::Binding&) { return "binding"_as; },
          [](const hotkey::Unbound& unbound) { return "unbound: {}"_format(unbound.reason); },
          [](const hotkey::Unavailable& unavailable) { return "unavailable: {}"_format(unavailable.reason); },
        },
        status);
}

/**
 * @brief The state of the input device, as a test asks for it by name.
 * @throws AException there is no such state.
 */
InjectorStatus injectorStatus(const AString& state) {
    if (state == "ready") {
        return injector::Ready {};
    }
    if (state == "waiting") {
        return injector::RequestingAccess {};
    }
    if (state == "denied") {
        return injector::Unavailable {
            .reason = "Opening /dev/uinput requires administrator rights", .canElevate = true
        };
    }
    if (state == "failed") {
        return injector::Unavailable { .reason = "The input device is missing", .canElevate = false };
    }
    throw AException("There is no such state: {}"_format(state));
}
}   // namespace

namespace debug {
void install(_<AAutoclicker> clicker) {
    auto injector = ARecordingInjector::make();
    clicker->adoptInjector(injector);
    // "Grant access" would open the real device: where the user is allowed to, it opens without any prompt
    clicker->keepCurrentInjector();

    // reports the state of the clicker, including the clicks the recording device has got
    ARemoteDebug::start()->registerFunction("debug.state", "arguments: {}", [clicker, injector](const AJson&) {
        return AFuture<AJson>::fromValue(AJson {
          { "running", *clicker->running },
          { "clicksMade", static_cast<std::int64_t>(*clicker->clicksMade) },
          { "injector", injectorDescription(*clicker->injector) },
          { "hotkey", hotkeyDescription(*clicker->hotkey) },
          { "settings",
            AJson {
              { "intervalMs", *clicker->settings.intervalMs },
              { "jitterMs", *clicker->settings.jitterMs },
              { "holdMs", *clicker->settings.holdMs },
              { "button", enumTitle(*clicker->settings.button) },
              { "type", enumTitle(*clicker->settings.type) },
              { "repeatForever", *clicker->settings.repeatForever },
              { "repeatCount", *clicker->settings.repeatCount },
              { "hotkeyMode", enumTitle(*clicker->settings.hotkeyMode) } } },
          { "events", injector->events() },
        });
    });

    // forgets the recorded clicks
    ARemoteDebug::start()->registerFunction("debug.clearEvents", "arguments: {}", [injector](const AJson&) {
        injector->clear();
        return AFuture<AJson>::fromValue(AJson { { "ok", true } });
    });

    // shows the row of the input device as it looks while the rights are waited for, or when there is no way to
    // get them; the recording device stays
    ARemoteDebug::start()->registerFunction(
        "debug.injector", R"(arguments: { "state": ready | waiting | denied | failed })", [clicker](const AJson& args) {
            clicker->injector = injectorStatus(args["state"].asString());
            return AFuture<AJson>::fromValue(AJson { { "ok", true } });
        });
}
}   // namespace debug
#endif
