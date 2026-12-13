#if defined(AUICLICKER_HELPER_PATH)

#include <gtest/gtest.h>

#include <fcntl.h>
#include <linux/ioctl.h>
#include <linux/uinput.h>
#include <unistd.h>

#include <AUI/Platform/AProcess.h>

#include "WaitFor.h"
#include "platform/linux/DescriptorSocket.h"
#include "platform/linux/UInputAccess.h"
#include "platform/linux/UnixFd.h"

using namespace std::chrono_literals;

namespace {
bool isWritable(const char* path) { return ::access(path, W_OK) == 0; }

/**
 * @brief The helper is started as it is, not through pkexec: this user has the rights to the device, so there is
 * nothing to authenticate. What is checked is the part pkexec has nothing to do with: the descriptor of the device
 * travels through the socket.
 */
class UinputHelperTest : public testing::Test {
protected:
    void SetUp() override {
        if (!isWritable("/dev/uinput")) {
            GTEST_SKIP() << "/dev/uinput is not writable by this user: the helper could not open it";
        }
        mSocket = _new<DescriptorSocket>();
        mHelper = AProcess::create({
          .executable = APath(AUICLICKER_HELPER_PATH),
          .args = AProcess::ArgStringList { .list = { mSocket->path() } },
        });
        mHelper->run();
    }

    _<DescriptorSocket> mSocket;
    _<AChildProcess> mHelper;
};
}   // namespace

/**
 * @brief The application finds the helper by the path of its own executable, and the build puts the helper next to the
 * executable of the tests as well.
 * @details
 * The path was once built with the quotes of a string literal in the name of the helper: the helper was never found,
 * and the administrator rights could not be requested.
 */
TEST(UinputHelper, IsFoundNextToTheExecutable) {
    EXPECT_EQ(uinputHelperPath(), APath(AUICLICKER_HELPER_PATH));
    EXPECT_TRUE(uinputHelperPath().isRegularFileExists());
}

TEST_F(UinputHelperTest, PassesTheDeviceDescriptor) {
    auto descriptor = receiveDescriptor(mSocket);

    ASSERT_TRUE(waitFor([&] { return descriptor.hasResult(); })) << "the helper has not passed the descriptor";
    ASSERT_TRUE(descriptor.hasValue());
    const int device = (*descriptor)->handle();

    // it is the device itself, opened for writing by the helper
    EXPECT_EQ(::fcntl(device, F_GETFL) & O_ACCMODE, O_WRONLY);
    unsigned int version = 0;
    EXPECT_EQ(::ioctl(device, UI_GET_VERSION, &version), 0) << "the descriptor does not belong to " << strerror(errno);
    EXPECT_EQ(mHelper->waitForExitCode(), 0) << "the helper has to be done with its work";
}

TEST_F(UinputHelperTest, RefusesToRunWithoutASocket) {
    auto helper = AProcess::create({ .executable = APath(AUICLICKER_HELPER_PATH) });

    helper->run();

    EXPECT_NE(helper->waitForExitCode(), 0);
}

#endif
