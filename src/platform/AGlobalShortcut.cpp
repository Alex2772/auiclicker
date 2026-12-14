#include "AGlobalShortcut.h"

namespace {
/**
 * @brief Answers every request with the same reason.
 */
class AAbsentGlobalShortcut : public AGlobalShortcut {
public:
    explicit AAbsentGlobalShortcut(AString reason) : mReason(std::move(reason)) {}

    AFuture<> checkAvailability() override { return failure<void>(); }
    AFuture<AString> bind(Request) override { return failure<AString>(); }
    void unbind() override {}

private:
    AString mReason;

    template <typename T>
    AFuture<T> failure() const {
        return AFuture<T>::fromException(std::make_exception_ptr(AGlobalShortcut::Unavailable(mReason)));
    }
};
}   // namespace

_<AGlobalShortcut> makeAbsentGlobalShortcut(AString reason) { return _new<AAbsentGlobalShortcut>(std::move(reason)); }
