// This file is dual-licensed under the University of Illinois Open Source
// License or the GNU Lesser General Public License. See LICENSE.TXT.
#ifndef CLING_UTILS_DISCOVERY_PIPE_H
#define CLING_UTILS_DISCOVERY_PIPE_H

#ifndef _MSC_VER
#include <cerrno>
#include <cstdio>
#ifdef __linux__
#include <vector>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace cling::utils::detail {

#ifdef __linux__
inline int addDescriptorClose(posix_spawn_file_actions_t &Actions, int FD) {
  int Flags;
  do {
    Flags = ::fcntl(FD, F_GETFD);
  } while (Flags == -1 && errno == EINTR);
  if (Flags == -1) {
    if (errno == EBADF)
      return 0;
    return errno;
  }
  if (Flags & FD_CLOEXEC)
    return 0;
  // Some libcs reject a close action above the current soft limit.
  // In that case abort discovery rather than inheriting the descriptor.
  return ::posix_spawn_file_actions_addclose(&Actions, FD);
}

// Enumeration is a snapshot, unlike the child-side close-from action.
// On this fallback, other threads must use close-on-exec at creation or
// serialize changes to inheritable descriptors until spawn returns.
// A scan to RLIMIT_NOFILE misses still-open descriptors if even the hard
// limit was lowered. Without a descriptor listing, do not launch the probe.
inline int closeListedDescriptors(posix_spawn_file_actions_t &Actions, const char *Directory = "/proc/self/fd") {
  DIR *Dir = ::opendir(Directory);
  if (!Dir)
    return errno;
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
      Error = addDescriptorClose(Actions, FD);
  }
  ::closedir(Dir);
  return Error;
}

inline int closeDiscoveryDescriptors(posix_spawn_file_actions_t &Actions) {
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
  return ::posix_spawn_file_actions_addclosefrom_np(&Actions, STDERR_FILENO + 1);
#else
  return closeListedDescriptors(Actions);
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
    if (const char *Preload = std::getenv("LD_PRELOAD"); Preload && *Preload) {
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

} // namespace cling::utils::detail

#endif // POSIX
#endif
