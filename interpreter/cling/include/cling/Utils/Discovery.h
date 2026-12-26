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
#include "DiscoveryPipe.h"

namespace cling::utils {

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
template <class BufferType>
int readPipeOutput(FILE *Stream, BufferType &Output) {
  char Buffer[4096];
  for (;;) {
    auto N = std::fread(Buffer, 1, sizeof Buffer, Stream);
    int Code = errno;
    // A short read can supply bytes and set the error indicator together.
    Output.append(Buffer, Buffer + N);
    if (std::ferror(Stream)) {
      if (Code != EINTR)
        return Code ? Code : EIO;
      std::clearerr(Stream);
    } else if (std::feof(Stream)) {
      return 0;
    }
  }
}
} // namespace detail

/// Run an internal probe, not a user command.
inline DiscoveryResult runDiscoveryCommand(const char *Command) {
  detail::DiscoveryPipe Pipe(Command);
  if (!Pipe.get())
    return DiscoveryResult::failure("start discovery command", errno);

  DiscoveryResult Result;
  if (int Error = detail::readPipeOutput(Pipe.get(), Result.Output))
    return DiscoveryResult::failure("read discovery output", Error);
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
