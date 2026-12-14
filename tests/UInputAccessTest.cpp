#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <fstream>
#include <utility>

#include <AUI/IO/AFileOutputStream.h>
#include <AUI/Platform/AProcess.h>
#include <AUI/Util/ARandom.h>

#include "WaitFor.h"
#include "platform/InputInjector.h"

namespace {
constexpr auto UINPUT_PATH = "/dev/uinput";
constexpr auto PKEXEC = "pkexec";
constexpr auto CHOWN = "chown";
constexpr auto FLATPAK_SPAWN = "flatpak-spawn";

/**
 * @brief What pkexec exits with, and what the window says of it.
 * @details
 * pkexec exits with 126 when the user has dismissed its dialog, and with 127 when it could not ask at all; chown, with
 * 1 when it has failed.
 */
constexpr std::array ANSWERS_OF_PKEXEC {
    std::pair { 126, "Administrator rights were not granted" },
    std::pair {
      127,
      "The administrator rights could not be requested: there is nobody to ask for the password, or this user is "
      "not allowed to" },
    std::pair { 1, "/dev/uinput could not be given to this user: chown has exited with code 1" }
};

/**
 * @brief PATH of the process while the object lives: a directory of its own goes first in it, or takes its place.
 * @details
 * The application looks the executables it runs up in PATH.
 */
class Path {
public:
    Path() {
        if (const auto path = std::getenv("PATH")) {
            mPrevious = AString(path);
        }
        mDirectory = APath::processTemporaryDir() / "auiclicker-{}"_format(ARandom().nextUuid().toString());
        mDirectory.makeDirs();
    }

    ~Path() {
        if (mPrevious) {
            ::setenv("PATH", mPrevious->toStdString().c_str(), 1);
        } else {
            ::unsetenv("PATH");
        }
        mDirectory.removeFileRecursive();
    }

    Path(const Path&) = delete;
    Path& operator=(const Path&) = delete;

    /**
     * @brief Makes an executable script in the directory and puts the directory first in PATH.
     */
    void putFirst(AStringView name, AStringView text) {
        const auto script = mDirectory / name;
        {
            AFileOutputStream file(script);
            const auto contents = text.toStdString();
            file.write(contents.data(), contents.length());
        }
        ::chmod(script.toStdString().c_str(), 0755);
        setPath(mPrevious ? *mPrevious : AString { "" });
    }

    /**
     * @brief Makes PATH consist of the directory alone: whatever was in PATH is not found while the object lives.
     */
    void useOnly() { setPath(""); }

    const APath& directory() const noexcept { return mDirectory; }

private:
    void setPath(AStringView rest) { ::setenv("PATH", "{}:{}"_format(mDirectory, rest).toStdString().c_str(), 1); }

    APath mDirectory;
    AOptional<AString> mPrevious;
};

/**
 * @brief An executable that has run nothing: writes its arguments down and exits with the code given.
 */
class StandIn {
public:
    StandIn(AStringView name, int exitCode) : mArguments(mPath.directory() / "{}.arguments"_format(name)) {
        mPath.putFirst(name, "#!/bin/sh\necho \"$@\" > \"$0.arguments\"\nexit {}\n"_format(exitCode));
    }

    /**
     * @return What the executable was asked, word by word.
     */
    AVector<AString> arguments() const {
        std::ifstream file(mArguments.toStdString());
        std::string line;
        std::getline(file, line);
        return AString(line).split(' ');
    }

private:
    Path mPath;
    APath mArguments;
};

/**
 * @brief FLATPAK_ID in the environment while the object lives: what Flatpak sets for an application it runs.
 */
class Flatpak {
public:
    Flatpak() { ::setenv("FLATPAK_ID", "io.github.alex2772.auiclicker", 1); }
    ~Flatpak() { ::unsetenv("FLATPAK_ID"); }

    Flatpak(const Flatpak&) = delete;
    Flatpak& operator=(const Flatpak&) = delete;
};

/**
 * @brief What the application reports about the device once the executable that was to give it has exited with
 * `exitCode`.
 * @return empty if the device is reported ready, or nothing is reported in time.
 */
AOptional<injector::Unavailable> reportedAfter(AStringView executable, int exitCode) {
    StandIn standIn(executable, exitCode);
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
 * @brief The rights to /dev/uinput are asked for when the user has none.
 */
class UinputAccessTest : public testing::Test {
protected:
    void SetUp() override {
        if (::access(UINPUT_PATH, F_OK) != 0) {
            GTEST_SKIP() << UINPUT_PATH << " does not exist here";
        }
        if (::access(UINPUT_PATH, W_OK) == 0) {
            GTEST_SKIP() << UINPUT_PATH << " is writable by this user: there are no rights to ask for";
        }
    }
};
}   // namespace

/**
 * @brief The application asks pkexec to make the device belong to this user, and to do nothing else.
 */
TEST_F(UinputAccessTest, AsksPkexecToGiveTheDeviceToThisUser) {
    StandIn pkexec(PKEXEC, 0);

    auto opened = openInputInjector(InjectorAccess::ELEVATE_IF_NEEDED);
    ASSERT_TRUE(waitFor([&] { return opened.hasResult(); })) << "nothing is reported";

    // chown by its path, this user by its number, the device
    const auto arguments = pkexec.arguments();
    ASSERT_EQ(arguments.size(), 3);
    EXPECT_TRUE(arguments[0].endsWith("chown")) << arguments[0];
    EXPECT_EQ(arguments[1], AString::number(getuid()));
    EXPECT_EQ(arguments[2], AString(UINPUT_PATH));
}

/**
 * @brief The window says what pkexec has answered, in the words of the answer itself.
 * @details
 * The refusal travels to the application through a future, which wraps the exception. The window once showed the
 * message of the wrapper, with "exception reported:" in front of the sentence.
 */
TEST_F(UinputAccessTest, SaysWhatPkexecHasAnswered) {
    for (const auto& [exitCode, reason] : ANSWERS_OF_PKEXEC) {
        const auto reported = reportedAfter(PKEXEC, exitCode);
        ASSERT_TRUE(reported.hasValue())
            << "pkexec exit code " << exitCode << ": the device is not reported unavailable";
        EXPECT_EQ(reported->reason, AString(reason)) << "pkexec exit code " << exitCode;
        EXPECT_TRUE(reported->canElevate) << "pkexec is found, so the user can try again";
    }
}

/**
 * @brief When the device is closed to the user all the same, the window says so instead of going on without it.
 */
TEST_F(UinputAccessTest, SaysWhenTheDeviceStaysClosed) {
    const auto reported = reportedAfter(PKEXEC, 0);
    ASSERT_TRUE(reported.hasValue()) << "the device is not reported unavailable";
    EXPECT_EQ(
        reported->reason,
        AString("/dev/uinput is still closed to this user after the administrator rights were "
                "granted"));
}

/**
 * @brief With no pkexec there is nothing to grant the rights with: the window explains, and offers nothing.
 */
TEST_F(UinputAccessTest, OffersNothingWithoutPkexec) {
    Path path;
    path.useOnly();
    auto opened = openInputInjector(InjectorAccess::ELEVATE_IF_NEEDED);

    // the device is closed, and that is seen before the first suspension of the coroutine
    ASSERT_TRUE(opened.hasResult());
    const auto unavailable = std::get_if<injector::Unavailable>(&*opened);
    ASSERT_NE(unavailable, nullptr);
    EXPECT_EQ(
        unavailable->reason,
        AString("Opening /dev/uinput requires administrator rights, but pkexec or chown is "
                "not found"));
    EXPECT_FALSE(unavailable->canElevate);
}

/**
 * @brief Inside a Flatpak there is no pkexec to run: the application asks flatpak-spawn to run it on the host, and to
 * do nothing else.
 */
TEST_F(UinputAccessTest, UnderFlatpakAsksTheHostToRunPkexec) {
    Flatpak flatpak;
    StandIn spawn(FLATPAK_SPAWN, 0);

    auto opened = openInputInjector(InjectorAccess::ELEVATE_IF_NEEDED);
    ASSERT_TRUE(waitFor([&] { return opened.hasResult(); })) << "nothing is reported";

    // on the host; gone with the application, the prompt of the password included; pkexec by its name to run chown,
    // this user by its number, the device
    const auto arguments = spawn.arguments();
    const AVector<AString> expected { "--host", "--watch-bus", PKEXEC, CHOWN, AString::number(getuid()), UINPUT_PATH };
    ASSERT_EQ(arguments.size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(arguments[i], expected[i]) << "word " << i;
    }
}

/**
 * @brief Inside a Flatpak the window says what pkexec has answered in the same words: flatpak-spawn exits with the
 * code of the command it has had run on the host.
 */
TEST_F(UinputAccessTest, UnderFlatpakSaysWhatPkexecHasAnswered) {
    Flatpak flatpak;
    for (const auto& [exitCode, reason] : ANSWERS_OF_PKEXEC) {
        const auto reported = reportedAfter(FLATPAK_SPAWN, exitCode);
        ASSERT_TRUE(reported.hasValue()) << "exit code " << exitCode << ": the device is not reported unavailable";
        EXPECT_EQ(reported->reason, AString(reason)) << "exit code " << exitCode;
        EXPECT_TRUE(reported->canElevate) << "flatpak-spawn is found, so the user can try again";
    }
}

/**
 * @brief Inside a Flatpak with no flatpak-spawn there is no way to the host: the window explains, and offers nothing.
 */
TEST_F(UinputAccessTest, UnderFlatpakOffersNothingWithoutFlatpakSpawn) {
    Flatpak flatpak;
    Path path;
    path.useOnly();
    auto opened = openInputInjector(InjectorAccess::ELEVATE_IF_NEEDED);

    // the device is closed, and that is seen before the first suspension of the coroutine
    ASSERT_TRUE(opened.hasResult());
    const auto unavailable = std::get_if<injector::Unavailable>(&*opened);
    ASSERT_NE(unavailable, nullptr);
    EXPECT_EQ(unavailable->reason, AString("Opening /dev/uinput requires administrator rights, but flatpak-spawn is "
                                           "not found"));
    EXPECT_FALSE(unavailable->canElevate);
}
