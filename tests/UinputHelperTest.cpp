#if defined(AUICLICKER_HELPER_PATH)

#include <gtest/gtest.h>

#include <fcntl.h>
#include <linux/ioctl.h>
#include <linux/uinput.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <utility>

#include <AUI/IO/AFileOutputStream.h>
#include <AUI/Platform/AProcess.h>
#include <AUI/Util/ARandom.h>

#include "WaitFor.h"
#include "platform/InputInjector.h"
#include "platform/linux/DescriptorSocket.h"
#include "platform/linux/UInputAccess.h"
#include "platform/linux/UnixFd.h"

using namespace std::chrono_literals;

namespace {
bool isWritable(const char* path) { return ::access(path, W_OK) == 0; }

/**
 * @brief A pkexec that has run nothing and exits with the code given: the code pkexec answers with when the user has
 * dismissed its dialog, or the code a helper has failed with.
 * @details
 * The application looks pkexec up in PATH. The stand-in is put first for as long as it lives.
 */
class PkexecStandIn {
public:
    explicit PkexecStandIn(int exitCode)
      : mDirectory(APath::processTemporaryDir() / "auiclicker-pkexec-{}"_format(ARandom().nextUuid().toString())) {
        mDirectory.makeDirs();
        const auto script = mDirectory / "pkexec";
        {
            AFileOutputStream file(script);
            const auto text = "#!/bin/sh\nexit {}\n"_format(exitCode).toStdString();
            file.write(text.data(), text.length());
        }
        ::chmod(script.toStdString().c_str(), 0755);

        if (const auto path = std::getenv("PATH")) {
            mPath = AString(path);
        }
        // the rest of PATH stays after the stand-in
        const auto path = "{}:{}"_format(mDirectory, mPath ? *mPath : AString { "" }).toStdString();
        ::setenv("PATH", path.c_str(), 1);
    }

    ~PkexecStandIn() {
        if (mPath) {
            ::setenv("PATH", mPath->toStdString().c_str(), 1);
        } else {
            ::unsetenv("PATH");
        }
        mDirectory.removeFileRecursive();
    }

    PkexecStandIn(const PkexecStandIn&) = delete;
    PkexecStandIn& operator=(const PkexecStandIn&) = delete;

private:
    APath mDirectory;
    AOptional<AString> mPath;
};

/**
 * @brief What the application reports about the device once pkexec has exited with `exitCode`.
 * @return empty if the device is reported ready, or nothing is reported in time.
 */
AOptional<injector::Unavailable> reportedAfterPkexec(int exitCode) {
    PkexecStandIn pkexec(exitCode);
    auto opened = openInputInjector(InjectorAccess::ELEVATE_IF_NEEDED);
    if (!waitFor([&] { return opened.hasResult(); })) {
        return std::nullopt;
    }
    const auto unavailable = std::get_if<injector::Unavailable>(&*opened);
    if (unavailable == nullptr) {
        return std::nullopt;
    }
    return *unavailable;
}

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

/**
 * @brief The window says what pkexec has answered, in the words of the answer itself.
 * @details
 * The refusal travels to the application through a future, which wraps it. The window once showed the message of the
 * wrapper, with "exception reported:" in front of the sentence.
 */
TEST(UinputHelper, SaysWhatPkexecHasAnswered) {
    if (isWritable("/dev/uinput")) {
        GTEST_SKIP() << "/dev/uinput is writable by this user: there are no rights to ask pkexec for";
    }

    // pkexec exits with 126 when the user has dismissed its dialog; the helper, with 1 when the device is closed to it
    constexpr std::array ANSWERS {
        std::pair { 126, "Administrator rights were not granted" },
        std::pair { 1, "The privileged helper has failed with exit code 1" }
    };
    for (const auto& [exitCode, reason] : ANSWERS) {
        const auto reported = reportedAfterPkexec(exitCode);
        ASSERT_TRUE(reported.hasValue())
            << "pkexec exit code " << exitCode << ": the device is not reported unavailable";
        EXPECT_EQ(reported->reason, AString(reason)) << "pkexec exit code " << exitCode;
        EXPECT_TRUE(reported->canElevate) << "pkexec and the helper are found, so the user can try again";
    }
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
