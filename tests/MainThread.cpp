#include <gtest/gtest.h>

#include <AUI/Thread/AThread.h>

namespace {
/**
 * @brief An application introduces its main thread to AUI by AUI_ENTRY; the tests have no entry point of their own, so
 * the main thread is introduced here, before any other thread asks for it and passes for it.
 */
class MainThread : public testing::Environment {
public:
    void SetUp() override { static_cast<void>(AThread::main()); }
};

// NOLINTNEXTLINE(bugprone-throwing-static-initialization): it has to be registered before any test runs
[[maybe_unused]] const auto mainThread = testing::AddGlobalTestEnvironment(new MainThread);
}   // namespace
