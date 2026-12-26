// Copyright (C) CERN for the benefit of the ROOT project.
// For the licensing terms see $ROOTSYS/LICENSE.

#include "CompilerDiscovery.h"
#include "cling/Utils/Platform.h"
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

TEST(ClingDiscovery, EmptyPreloadUsesOrdinaryPipe)
{
   ScopedEnv preload("LD_PRELOAD", "");
   auto result = runDiscoveryCommand("printf '%s' \"${LD_PRELOAD-unset}\"");
   ASSERT_TRUE(result);
   EXPECT_EQ(result.Status, 0);
   EXPECT_TRUE(result.Output.empty());
}

TEST(ClingDiscovery, FiltersOnlyPreloadAndReapsShell)
{
   ScopedEnv preload("LD_PRELOAD", ":");
   ScopedEnv marker("LD_PRELOAD_MARKER", "retained");
   ASSERT_STREQ(std::getenv("LD_PRELOAD"), ":");
   auto result = runDiscoveryCommand("echo $$; printf '%s:%s' \"${LD_PRELOAD-unset}\" \"$LD_PRELOAD_MARKER\"");
   ASSERT_TRUE(result);
   EXPECT_EQ(result.Status, 0);
   auto pid = std::stoi(result.Output);
   ASSERT_GT(pid, 0);
   EXPECT_EQ(result.Output, std::to_string(pid) + "\nunset:retained");
   EXPECT_STREQ(std::getenv("LD_PRELOAD"), ":");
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
   for (const char *value : {static_cast<const char *>(nullptr), "", ":"}) {
      ScopedEnv preload("LD_PRELOAD", value);
      auto result = runDiscoveryCommand(command.c_str());
      ASSERT_TRUE(result) << result.Error;
      EXPECT_EQ(result.Status, 0);
   }
   EXPECT_GE(std::fputs("still open\n", writer.get()), 0);
   EXPECT_EQ(std::fflush(writer.get()), 0);
}

// Leave space for CTest's inherited descriptors and opendir below the limit.
// A libc that refuses a close above the soft limit must report that failure.
static void checkDescriptorScan(rlim_t soft, rlim_t hard)
{
   int fd = open("/dev/null", O_WRONLY);
   if (fd < 0 || dup2(fd, 64) < 0)
      std::_Exit(1);
   if (fd != 64)
      close(fd);
   rlimit limits{soft, hard};
   if (setrlimit(RLIMIT_NOFILE, &limits))
      std::_Exit(2);
   posix_spawn_file_actions_t actions;
   if (posix_spawn_file_actions_init(&actions))
      std::_Exit(3);
   int error = cling::utils::detail::closeListedDescriptors(actions);
   if (soft <= 64 && error == EBADF && fcntl(64, F_GETFD) == 0)
      std::_Exit(0);
   if (error)
      std::_Exit(4);
   char shell[] = "sh", option[] = "-c", check[] = "test ! -e /proc/self/fd/64";
   char *args[] = {shell, option, check, nullptr};
   pid_t child;
   error = posix_spawn(&child, "/bin/sh", &actions, nullptr, args, environ);
   posix_spawn_file_actions_destroy(&actions);
   int status;
   if (error || waitpid(child, &status, 0) != child || status || fcntl(64, F_GETFD) < 0)
      std::_Exit(5);
   std::_Exit(0);
}

TEST(ClingDiscovery, MissingDescriptorListPreventsSpawn)
{
   posix_spawn_file_actions_t actions;
   ASSERT_EQ(posix_spawn_file_actions_init(&actions), 0);
   EXPECT_EQ(cling::utils::detail::closeListedDescriptors(actions, ""), ENOENT);
   posix_spawn_file_actions_destroy(&actions);
}

TEST(ClingDiscovery, DescriptorListingIncludesDescriptorsAboveBothLimits)
{
   if (access("/proc/self/fd", R_OK))
      GTEST_SKIP() << "Descriptor listing requires procfs";
   rlimit limits{};
   ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &limits), 0);
   if (limits.rlim_cur <= 64 || limits.rlim_max < 96)
      GTEST_SKIP() << "Need descriptor 64 and a hard limit of at least 96";
   ASSERT_EXIT(checkDescriptorScan(96, 96), ::testing::ExitedWithCode(0), "");
   ASSERT_EXIT(checkDescriptorScan(48, 96), ::testing::ExitedWithCode(0), "");
   ASSERT_EXIT(checkDescriptorScan(48, 48), ::testing::ExitedWithCode(0), "");
}

TEST(ClingDiscovery, OutputAndExitStatus)
{
   for (const char *value : {static_cast<const char *>(nullptr), "", ":"}) {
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
            ScopedEnv preload("LD_PRELOAD", filtered ? ":" : nullptr);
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

TEST(ClingDiscovery, LibraryPathFailureIsNotAnEmptyOverride)
{
   llvm::SmallVector<std::string, 4> paths;
   ScopedEnv empty("CLING_LDSYSPATH", "");
   EXPECT_TRUE(cling::utils::platform::GetSystemLibraryPaths(paths));
   EXPECT_TRUE(paths.empty());
   ScopedEnv unset("CLING_LDSYSPATH", nullptr);
   ScopedEnv noTools("PATH", "/dev/null");
   EXPECT_FALSE(cling::utils::platform::GetSystemLibraryPaths(paths));
   EXPECT_TRUE(paths.empty());
}

TEST(ClingDiscovery, ReportsLaunchFailure)
{
   ASSERT_EXIT(
      {
         rlimit limit{};
         if (setrlimit(RLIMIT_NOFILE, &limit))
            std::_Exit(1);
         ScopedEnv preload("LD_PRELOAD", ":");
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
      std::string output;
      EXPECT_EQ(cling::utils::detail::readPipeOutput(stream.get(), output), code == EINTR ? 0 : EIO);
      EXPECT_EQ(output, code == EINTR ? "ab" : "a");
   }
}
#endif

TEST(ClingDiscovery, CompilerSearchList)
{
   const auto paths = cling::utils::compilerIncludePaths(
      " /before/c++\n#include \"...\" search starts here:\n#include <...> search starts here:\n"
      " /opt/with space/include/c++/14  \n /usr/include\n /usr/lib/c++/v1\nEnd of search list.\n /after/c++\n");
   ASSERT_EQ(paths.size(), 2u);
   EXPECT_EQ(paths[0], "/opt/with space/include/c++/14");
   EXPECT_EQ(paths[1], "/usr/lib/c++/v1");
}

TEST(ClingDiscovery, RestartedSearchListDropsPartialPaths)
{
   const auto paths = cling::utils::compilerIncludePaths(
      "#include <...> search starts here:\r\n /old/c++\r\n"
      "#include <...> search starts here:\r\n /new/c++\r\nEnd of search list.\r\n");
   ASSERT_EQ(paths.size(), 1u);
   EXPECT_EQ(paths.front(), "/new/c++");
}

class CompilerDiscovery : public ::testing::Test {
protected:
   char directory[64] = "/tmp/cling-c++-XXXXXX";
   std::string missing, compiler, transcript;
   cling::utils::CompilerSearch search;
   int probes = 0;

   void SetUp() override
   {
      ASSERT_NE(mkdtemp(directory), nullptr);
      missing = std::string(directory) + "/missing";
      transcript = "echo \"#include <...> search starts here:\"; echo \" " + missing +
                   "\"; echo \" " + directory + "\"; ";
      compiler = "sh -c '" + transcript + "echo \"End of search list.\"'";
      search.Absolute = compiler.c_str();
   }

   void TearDown() override { EXPECT_EQ(rmdir(directory), 0); }

   cling::utils::CompilerIncludes run(bool verbose = true)
   {
      probes = 0;
      return cling::utils::discoverCompilerIncludes(search, [&](const std::string &message) {
         if (message.find("Looking for C++ headers") == 0)
            ++probes;
      }, verbose);
   }
};

TEST_F(CompilerDiscovery, FallbackAndDiagnostics)
{
   char counter[] = "/tmp/cling-compiler-XXXXXX";
   int fd = mkstemp(counter);
   ASSERT_GE(fd, 0);
   std::unique_ptr<FILE, int (*)(FILE *)> calls(fdopen(fd, "r"), std::fclose);
   ASSERT_TRUE(calls);
   ScopedEnv marker("CLING_TEST_CALLS", counter);
   ScopedEnv preload("LD_PRELOAD", ":");
   const auto truncated = "sh -c 'printf r >> \"$CLING_TEST_CALLS\"; " + transcript + "'";
   const auto failed = "sh -c 'printf a >> \"$CLING_TEST_CALLS\"; " + transcript +
                       "echo \"End of search list.\"; echo missing-headers >&2; exit 7'";
   search.Relative = truncated.c_str();
   search.ConfiguredPaths = missing.c_str();
   search.Absolute = failed.c_str();
   auto result = run();
   std::remove(counter);
   EXPECT_TRUE(result.Paths.empty());
   EXPECT_NE(result.Error.find("missing-headers\n"), std::string::npos);
   const std::string markerText = "Probe wait status: ";
   auto offset = result.Error.find(markerText);
   ASSERT_NE(offset, std::string::npos);
   int status = std::stoi(result.Error.substr(offset + markerText.size()));
   ASSERT_TRUE(WIFEXITED(status));
   EXPECT_EQ(WEXITSTATUS(status), 7);
   EXPECT_EQ(std::fgetc(calls.get()), 'r');
   EXPECT_EQ(std::fgetc(calls.get()), 'a');
   EXPECT_EQ(std::fgetc(calls.get()), EOF);
}

TEST_F(CompilerDiscovery, ConfiguredPathsAreAllOrNothing)
{
   const std::string valid = std::string(directory) + ":/tmp";
   for (const auto &list : {std::string{}, missing, valid + ":" + missing, missing + ":" + valid}) {
      search.ConfiguredPaths = list.c_str();
      auto result = run();
      EXPECT_EQ(result.Paths, std::vector<std::string>{directory});
      EXPECT_TRUE(result.Error.empty());
      EXPECT_EQ(probes, 1);
   }
   search.ConfiguredPaths = valid.c_str();
   EXPECT_EQ(run().Paths, (std::vector<std::string>{directory, "/tmp"}));
   EXPECT_EQ(probes, 0);
}

TEST_F(CompilerDiscovery, CompilerExecutableWithSpacesAndApostrophe)
{
   const auto executable = std::string(directory) + "/user's compiler";
   ASSERT_EQ(symlink("/bin/sh", executable.c_str()), 0);
   auto command = cling::utils::quoteCompilerPath(executable) + compiler.substr(2);
   search.Local = command.c_str();
   search.Absolute = nullptr;
   auto result = run();
   EXPECT_EQ(result.Paths, std::vector<std::string>{directory}) << result.Error;
   EXPECT_EQ(unlink(executable.c_str()), 0);
}

TEST_F(CompilerDiscovery, OverrideSuppressesLocalAndAbsoluteCommands)
{
   const auto marker = std::string(directory) + "/invoked";
   const auto probe = "touch " + marker + "; " + compiler;
   search.Override = "/override";
   search.Absolute = probe.c_str();
   for (auto local : {probe.c_str(), static_cast<const char *>(nullptr)}) {
      search.Local = local;
      EXPECT_EQ(run().Paths, std::vector<std::string>{"/override"});
      EXPECT_NE(access(marker.c_str(), F_OK), 0);
   }
   search.Override = nullptr;
   EXPECT_EQ(run(false).Paths, std::vector<std::string>{directory});
   EXPECT_EQ(probes, 0);
   EXPECT_EQ(std::remove(marker.c_str()), 0);
}

TEST_F(CompilerDiscovery, OverrideDoesNotReplaceConfiguredPathsWithoutACompiler)
{
   search.Absolute = nullptr;
   search.Override = "/override";
   search.ConfiguredPaths = directory;
   EXPECT_EQ(run().Paths, std::vector<std::string>{directory});
   search.ConfiguredPaths = missing.c_str();
   EXPECT_TRUE(run().Paths.empty());
   EXPECT_EQ(probes, 0);
}

TEST_F(CompilerDiscovery, ConfiguredPathsPrecedeAbsoluteCompilerOverride)
{
   search.Override = "/override";
   search.ConfiguredPaths = directory;
   EXPECT_EQ(run().Paths, std::vector<std::string>{directory});
   const auto invalid = missing + ":" + directory + ":" + missing + "-last";
   search.ConfiguredPaths = invalid.c_str();
   EXPECT_EQ(run(true).Paths, std::vector<std::string>{"/override"});
   EXPECT_EQ(probes, 0);
}

TEST_F(CompilerDiscovery, CompilerFiltersMissingDirectoriesAndOverridesAreTrusted)
{
   search.Relative = compiler.c_str();
   search.ConfiguredPaths = "/tmp";
   EXPECT_EQ(run().Paths, std::vector<std::string>{directory});
   EXPECT_EQ(probes, 1);
   search.Override = "";
   EXPECT_EQ(run().Paths, std::vector<std::string>{""});
   EXPECT_EQ(probes, 0);
   auto cached = " " + missing + " : /tmp ";
   search.Override = cached.c_str();
   EXPECT_EQ(run().Paths, (std::vector<std::string>{missing, "/tmp"}));
   EXPECT_EQ(probes, 0);
}

TEST_F(CompilerDiscovery, CompleteListWithoutWaitStatus)
{
   ASSERT_EXIT(
      {
         if (std::signal(SIGCHLD, SIG_IGN) == SIG_ERR)
            std::_Exit(1);
         ScopedEnv preload("LD_PRELOAD", ":");
         auto result = run();
         std::_Exit(result.Error.empty() && result.Paths == std::vector<std::string>{directory} ? 0 : 2);
      },
      ::testing::ExitedWithCode(0), "");
}

TEST(ClingDiscovery, FailedProbeDiagnosticsUseCapturedResult)
{
   auto result = runDiscoveryCommand("printf 'no include paths'; exit 7");
   ASSERT_TRUE(result && result.Status);
   EXPECT_EQ(result.diagnostic(), "no include paths\nProbe wait status: " + std::to_string(*result.Status) + "\n");
   result.Status.reset();
   EXPECT_EQ(result.diagnostic(), "no include paths\nProbe wait status: unavailable\n");
}

TEST(ClingDiscovery, RejectsIncompleteRecords)
{
   for (auto log : {"", "search path=/lib", "search path=  (system search path)",
                    "search path=/local (LD_LIBRARY_PATH)\n(system search path)"})
      EXPECT_FALSE(parseSystemLibrarySearchPath(log)) << log;
}
} // namespace
