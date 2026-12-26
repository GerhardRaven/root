// Copyright (C) CERN for the benefit of the ROOT project.
// For the licensing terms see $ROOTSYS/LICENSE.

#include "cling/Utils/Discovery.h"
#include <gtest/gtest.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>

namespace {
class ScopedEnv {
   const char *fName;
   bool fPresent;
   std::string fValue;

public:
   ScopedEnv(const char *name, const char *value) : fName(name), fPresent(std::getenv(name) != nullptr)
   {
      if (fPresent)
         fValue = std::getenv(name);
      if (value)
         setenv(name, value, 1);
      else
         unsetenv(name);
   }
   ~ScopedEnv()
   {
      if (fPresent)
         setenv(fName, fValue.c_str(), 1);
      else
         unsetenv(fName);
   }
};

using cling::utils::parseSystemLibrarySearchPath;
using cling::utils::runDiscoveryCommand;

TEST(ClingDiscovery, FiltersOnlyPreloadAndReapsShell)
{
   ScopedEnv preload("LD_PRELOAD", "");
   ScopedEnv marker("LD_PRELOAD_MARKER", "retained");
   ASSERT_STREQ(std::getenv("LD_PRELOAD"), "");
   auto result = runDiscoveryCommand("echo $$; printf '%s:%s' \"${LD_PRELOAD-unset}\" \"$LD_PRELOAD_MARKER\"");
   ASSERT_TRUE(result);
   EXPECT_EQ(result.Status, 0);
   auto pid = std::stoi(result.Output);
   ASSERT_GT(pid, 0);
   EXPECT_EQ(result.Output, std::to_string(pid) + "\nunset:retained");
   EXPECT_STREQ(std::getenv("LD_PRELOAD"), "");
   const auto waited = waitpid(pid, nullptr, WNOHANG);
   const int error = errno;
   EXPECT_EQ(waited, -1);
   EXPECT_EQ(error, ECHILD);
}

TEST(ClingDiscovery, DoesNotKeepEarlierPipeOpen)
{
   if (access("/proc/self/fd", X_OK))
      GTEST_SKIP() << "Inspecting the discovery shell's descriptors requires procfs";
   std::unique_ptr<FILE, int (*)(FILE *)> writer(popen("cat >/dev/null", "w"), pclose);
   ASSERT_TRUE(writer);
   const auto fd = fileno(writer.get());
   ASSERT_GT(fd, STDERR_FILENO);
   const auto command = "test ! -e /proc/self/fd/" + std::to_string(fd);
   for (const char *value : {static_cast<const char *>(nullptr), ""}) {
      ScopedEnv preload("LD_PRELOAD", value);
      auto result = runDiscoveryCommand(command.c_str());
      ASSERT_TRUE(result) << result.Error;
      EXPECT_EQ(result.Status, 0);
   }
   EXPECT_GE(std::fputs("still open\n", writer.get()), 0);
   EXPECT_EQ(std::fflush(writer.get()), 0);
}

TEST(ClingDiscovery, DescriptorScanHelperClosesInheritedDescriptor)
{
   // Exercise the scan directly, independently of libc and procfs availability.
   ASSERT_EXIT(
      {
         int fd = open("/dev/null", O_WRONLY);
         if (fd < 0 || dup2(fd, 3) < 0)
            std::_Exit(1);
         posix_spawn_file_actions_t actions;
         if (posix_spawn_file_actions_init(&actions) ||
             cling::utils::detail::closeOpenDescriptors(actions, 8))
            std::_Exit(2);
         char shell[] = "sh";
         char option[] = "-c";
         char check[] = "if ( : >&3 ) 2>/dev/null; then exit 1; fi";
         char *args[4];
         args[0] = shell;
         args[1] = option;
         args[2] = check;
         args[3] = nullptr;
         pid_t child;
         int error = posix_spawn(&child, "/bin/sh", &actions, nullptr, args, environ);
         posix_spawn_file_actions_destroy(&actions);
         int status;
         if (error || waitpid(child, &status, 0) != child || status || fcntl(3, F_GETFD) < 0)
            std::_Exit(3);
         std::_Exit(0);
      },
      ::testing::ExitedWithCode(0), "");
}

TEST(ClingDiscovery, OutputAndExitStatus)
{
   for (const char *value : {static_cast<const char *>(nullptr), ""}) {
      ScopedEnv preload("LD_PRELOAD", value);
      auto empty = runDiscoveryCommand(":");
      ASSERT_TRUE(empty);
      EXPECT_EQ(empty.Status, 0);
      EXPECT_TRUE(empty.Output.empty());
      auto failed = runDiscoveryCommand("printf 'include\\n' 2>&1 | sed 's/^/path:/'; exit 7");
      ASSERT_TRUE(failed);
      ASSERT_TRUE(failed.Status);
      ASSERT_TRUE(WIFEXITED(*failed.Status));
      EXPECT_EQ(WEXITSTATUS(*failed.Status), 7);
      EXPECT_EQ(failed.Output, "path:include\n");
   }
}

TEST(ClingDiscovery, KeepsOutputWhenChildIsAutomaticallyReaped)
{
   // Change the signal disposition only in the isolated test process.
   ASSERT_EXIT(
      {
         if (std::signal(SIGCHLD, SIG_IGN) == SIG_ERR)
            std::_Exit(1);
         for (bool filtered : {false, true}) {
            ScopedEnv preload("LD_PRELOAD", filtered ? "" : nullptr);
            auto result = runDiscoveryCommand("printf complete");
            if (!result || result.Status || result.Output != "complete")
               std::_Exit(2);
         }
         std::_Exit(0);
      },
      ::testing::ExitedWithCode(0), "");
}

TEST(ClingDiscovery, SelectsFirstSystemRecord)
{
   auto failed = runDiscoveryCommand("echo 'search path=/valid (system search path)'; exit 7");
   ASSERT_TRUE(failed.Status && *failed.Status != 0);
   EXPECT_EQ(cling::utils::loaderSearchPath(failed), "/valid");
   failed.Error = "incomplete capture";
   EXPECT_FALSE(cling::utils::loaderSearchPath(failed));
   const std::string system = "  123: search path=/z:/dir with spaces:/a\t(system search path)\n";
   EXPECT_EQ(parseSystemLibrarySearchPath(system), "/z:/dir with spaces:/a");
   EXPECT_EQ(parseSystemLibrarySearchPath("search path=/opt/(system search path)/lib (LD_LIBRARY_PATH)\n"
                                         "search path=/wrong(system search path)\n"
                                         "search path=/right (system search path) \t\r\n"),
             "/right");
   EXPECT_EQ(parseSystemLibrarySearchPath("search path=/local (LD_LIBRARY_PATH)\n"
                                         "search path=/extra (RUNPATH from file app)\n" +
                                         system + "search path=/other (system search path)"),
             "/z:/dir with spaces:/a");
}

TEST(ClingDiscovery, ReportsLaunchFailure)
{
   ASSERT_EXIT(
      {
         rlimit limit{};
         if (setrlimit(RLIMIT_NOFILE, &limit))
            std::_Exit(1);
         ScopedEnv preload("LD_PRELOAD", "");
         auto result = runDiscoveryCommand(":");
         auto message = std::generic_category().message(EMFILE);
         std::_Exit(!result && result.Error == "start discovery command: " + message ? 0 : 2);
      },
      ::testing::ExitedWithCode(0), "");
}

#ifdef __GLIBC__
TEST(ClingDiscovery, RetriesOnlyInterruptedReads)
{
   // Inject a short read followed by an error, without timing a signal.
   struct Input {
      int code;
      int step = 0;
   };
   cookie_io_functions_t callbacks{};
   callbacks.read = [](void *cookie, char *out, size_t) -> ssize_t {
      auto &input = *static_cast<Input *>(cookie);
      switch (input.step++) {
      case 0: *out = 'a'; return 1;
      case 1: errno = input.code; return -1;
      case 2: *out = 'b'; return 1;
      default: return 0;
      }
   };
   for (int code : {EINTR, EIO}) {
      Input input{code};
      std::unique_ptr<FILE, int (*)(FILE *)> stream(fopencookie(&input, "r", callbacks), std::fclose);
      ASSERT_TRUE(stream);
      auto result = cling::utils::detail::readDiscoveryOutput(stream.get());
      if (code == EINTR) {
         ASSERT_TRUE(result);
         EXPECT_EQ(result.Output, "ab");
      } else {
         EXPECT_FALSE(result);
         EXPECT_EQ(result.Error, "read discovery output: " + std::generic_category().message(EIO));
      }
   }
}
#endif

TEST(ClingDiscovery, RejectsIncompleteRecords)
{
   for (auto log : {"", "search path=/lib", "search path=  (system search path)",
                    "search path=/local (LD_LIBRARY_PATH)\n(system search path)"})
      EXPECT_FALSE(parseSystemLibrarySearchPath(log)) << log;
}
} // namespace
