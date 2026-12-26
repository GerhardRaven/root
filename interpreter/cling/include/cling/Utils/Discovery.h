// This file is dual-licensed under the University of Illinois Open Source
// License or the GNU Lesser General Public License. See LICENSE.TXT.
#ifndef CLING_UTILS_DISCOVERY_H
#define CLING_UTILS_DISCOVERY_H

#ifndef _MSC_VER
#include <cerrno>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef __linux__
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace cling::utils {
namespace detail {

#ifdef __linux__
// Last resort on systems without a close-from action or mounted procfs.
inline int closeOpenDescriptors(posix_spawn_file_actions_t &Actions, long Limit) {
  for (int FD = STDERR_FILENO + 1; FD < Limit; ++FD) {
    int Flags;
    do {
      Flags = ::fcntl(FD, F_GETFD);
    } while (Flags == -1 && errno == EINTR);
    if (Flags == -1) {
      if (errno == EBADF)
        continue;
      return errno;
    }
    if (Flags & FD_CLOEXEC)
      continue;
    if (int Error = ::posix_spawn_file_actions_addclose(&Actions, FD))
      return Error;
  }
  return 0;
}

// Unlike popen, posix_spawn does not close streams from earlier popen calls.
// On older libcs, list the descriptors already open when preparing the probe.
inline int closeDiscoveryDescriptors(posix_spawn_file_actions_t &Actions) {
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
  return ::posix_spawn_file_actions_addclosefrom_np(&Actions, STDERR_FILENO + 1);
#else
  DIR *Dir = ::opendir("/proc/self/fd");
  if (!Dir) {
    long Limit = ::sysconf(_SC_OPEN_MAX);
    return Limit < 0 ? (errno ? errno : EINVAL) : closeOpenDescriptors(Actions, Limit);
  }
  int Error = 0;
  while (!Error) {
    errno = 0;
    auto *Entry = ::readdir(Dir);
    if (!Entry) {
      Error = errno;
      break;
    }
    int FD = std::atoi(Entry->d_name);
    if (FD > STDERR_FILENO && FD != ::dirfd(Dir))
      Error = ::posix_spawn_file_actions_addclose(&Actions, FD);
  }
  ::closedir(Dir);
  return Error;
#endif
}
#endif

/// Read-only pipe for internal discovery commands, not user commands.
class DiscoveryPipe {
  FILE *Stream = nullptr;

#ifdef __linux__
  pid_t Child = -1;

  void openWithoutPreload(const char *Command) {
    // The loader runs before /bin/sh can interpret any assignments in Command.
    // As with getenv, callers must keep the environment stable throughout
    // discovery. Borrow its entries until spawn returns; never edit the parent.
    std::vector<char *> Env;
    for (char **Entry = environ; *Entry; ++Entry)
      if (std::strncmp(*Entry, "LD_PRELOAD=", sizeof("LD_PRELOAD=") - 1) != 0)
        Env.push_back(*Entry);
    Env.push_back(nullptr);

    int FDs[2];
    if (::pipe2(FDs, O_CLOEXEC) != 0)
      return;
    Stream = ::fdopen(FDs[0], "r");
    if (!Stream) {
      int Error = errno;
      ::close(FDs[0]);
      ::close(FDs[1]);
      errno = Error;
      return;
    }

    // Duplicate the write end before closing non-standard descriptors.
    posix_spawn_file_actions_t Actions;
    int Error = ::posix_spawn_file_actions_init(&Actions);
    if (!Error) {
      Error = ::posix_spawn_file_actions_adddup2(&Actions, FDs[1], STDOUT_FILENO);
      if (!Error)
        Error = closeDiscoveryDescriptors(Actions);
      if (!Error) {
        char Shell[] = "sh", Option[] = "-c";
        char *Args[] = {Shell, Option, const_cast<char *>(Command), nullptr};
        pid_t Pid;
        Error = ::posix_spawn(&Pid, "/bin/sh", &Actions, nullptr, Args, Env.data());
        if (!Error)
          Child = Pid;
      }
      ::posix_spawn_file_actions_destroy(&Actions);
    }
    ::close(FDs[1]);
    if (Error) {
      std::fclose(Stream);
      Stream = nullptr;
      errno = Error;
    }
  }
#endif

public:
  explicit DiscoveryPipe(const char *Command) {
#ifdef __linux__
    if (std::getenv("LD_PRELOAD")) {
      openWithoutPreload(Command);
      return;
    }
#endif
    Stream = ::popen(Command, "r");
  }

  DiscoveryPipe(const DiscoveryPipe &) = delete;
  DiscoveryPipe &operator=(const DiscoveryPipe &) = delete;

  FILE *get() const { return Stream; }

  int close() {
    if (!Stream)
      return -1;
    FILE *Pipe = Stream;
    Stream = nullptr;
#ifdef __linux__
    if (Child != -1) {
      std::fclose(Pipe);
      int Status;
      while (::waitpid(Child, &Status, 0) == -1)
        if (errno != EINTR)
          return -1;
      return Status;
    }
#endif
    return ::pclose(Pipe);
  }

  ~DiscoveryPipe() { close(); }
};

} // namespace detail

struct DiscoveryResult {
  std::string Output;
  std::optional<int> Status; // Raw wait status, absent if already reaped.
  std::string Error;

  // Success means we captured the output, not that the command exited zero.
  explicit operator bool() const { return Error.empty(); }

  static DiscoveryResult failure(const char *Operation, int Code) {
    return {{}, std::nullopt, std::string(Operation) + ": " +
                                 std::generic_category().message(Code)};
  }

  std::string diagnostic() const {
    if (!Error.empty())
      return Error + "\n";
    return Output + (Output.empty() || Output.back() == '\n' ? "" : "\n") +
           "Probe wait status: " + (Status ? std::to_string(*Status) : "unavailable") + "\n";
  }
};

namespace detail {
inline DiscoveryResult readDiscoveryOutput(FILE *Stream) {
  DiscoveryResult Result;
  char Buffer[4096];
  for (;;) {
    auto N = std::fread(Buffer, 1, sizeof Buffer, Stream);
    int Code = errno;
    // A short read can supply bytes and set the error indicator together.
    Result.Output.append(Buffer, N);
    if (std::ferror(Stream)) {
      if (Code != EINTR)
        return DiscoveryResult::failure("read discovery output", Code);
      std::clearerr(Stream);
    } else if (std::feof(Stream)) {
      return Result;
    }
  }
}
} // namespace detail

/// Run an internal probe, not a user command.
inline DiscoveryResult runDiscoveryCommand(const char *Command) {
  detail::DiscoveryPipe Pipe(Command);
  if (!Pipe.get())
    return DiscoveryResult::failure("start discovery command", errno);

  auto Result = detail::readDiscoveryOutput(Pipe.get());
  if (!Result)
    return Result;
  // Embedders may reap children themselves or ignore SIGCHLD. In that case
  // we still have the complete output, but cannot infer a successful exit.
  int Status = Pipe.close();
  if (Status != -1)
    Result.Status = Status;
  else if (errno != ECHILD)
    return DiscoveryResult::failure("wait for discovery command", errno);
  return Result;
}

namespace detail {
inline std::string_view takeLine(std::string_view &Log) {
  auto End = Log.find('\n');
  auto Line = Log.substr(0, End);
  Log.remove_prefix(End == Log.npos ? Log.size() : End + 1);
  if (!Line.empty() && Line.back() == '\r')
    Line.remove_suffix(1);
  return Line;
}
} // namespace detail

/// Select the loader's system record, not LD_LIBRARY_PATH or a runpath.
/// Only trim the padding around the path, not spaces in directory names.
inline std::optional<std::string> parseSystemLibrarySearchPath(std::string_view Log) {
  constexpr std::string_view Prefix = "search path=";
  constexpr std::string_view Marker = "(system search path)";
  while (!Log.empty()) {
    auto Line = detail::takeLine(Log);
    constexpr std::string_view Space = " \t\r";
    Line = Line.substr(0, Line.find_last_not_of(Space) + 1);
    if (Line.size() <= Marker.size() ||
        Line.substr(Line.size() - Marker.size()) != Marker)
      continue;
    Line.remove_suffix(Marker.size());
    if (Space.find(Line.back()) == Space.npos)
      continue;
    auto Start = Line.find(Prefix);
    if (Start == Line.npos)
      continue;
    auto Path = Line.substr(Start + Prefix.size());
    auto First = Path.find_first_not_of(Space);
    if (First != Path.npos)
      return std::string(Path.substr(First, Path.find_last_not_of(Space) - First + 1));
  }
  return std::nullopt;
}

// The loader emits the complete record before the utility runs. Unlike a
// compiler's include list, it remains valid even when the utility fails.
inline std::optional<std::string> loaderSearchPath(const DiscoveryResult &Result) {
  return Result ? parseSystemLibrarySearchPath(Result.Output) : std::nullopt;
}

inline std::optional<std::string> getSystemLibrarySearchPath(const char *Override) {
  if (Override)
    return std::string(Override);
  return loaderSearchPath(runDiscoveryCommand("LD_DEBUG=libs LD_PRELOAD=DOESNOTEXIST ls /dev/null 2>&1 >/dev/null"));
}

} // namespace cling::utils
#endif // POSIX
#endif
