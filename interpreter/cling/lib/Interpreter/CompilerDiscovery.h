// This file is dual-licensed under the University of Illinois Open Source
// License or the GNU Lesser General Public License. See LICENSE.TXT.
#ifndef CLING_COMPILER_DISCOVERY_H
#define CLING_COMPILER_DISCOVERY_H

#include "cling/Utils/Discovery.h"
#include "cling/Utils/Paths.h"
#include "llvm/Support/FileSystem.h"
#include <vector>

namespace cling::utils {

// GCC and Clang print the search list on stderr. Keep the unfiltered
// transcript for diagnostics, including failures before the first marker.
inline std::vector<std::string_view> compilerIncludePaths(std::string_view Log) {
  std::vector<std::string_view> Paths;
  bool InList = false;
  while (!Log.empty()) {
    auto Line = detail::takeLine(Log);
    if (Line == "#include <...> search starts here:") {
      Paths.clear();
      InList = true;
    } else if (InList && Line.substr(0, 2) == " /" && Line.find("++") != Line.npos)
      Paths.push_back(Line.substr(1, Line.find_last_not_of(" \t\r")));
    else if (InList && Line == "End of search list.")
      return Paths;
  }
  return {}; // Never suppress a fallback with a truncated search list.
}

// Only quote literal executable paths. Configured commands may include flags.
inline std::string quoteCompilerPath(std::string_view Path) {
  std::string Quoted = "'";
  for (char C : Path) {
    if (C == '\'')
      Quoted += "'\\''";
    else
      Quoted += C;
  }
  return Quoted + "'";
}

inline std::vector<std::string> compilerOverridePaths(llvm::StringRef Override) {
  llvm::SmallVector<llvm::StringRef, 6> Entries;
  Override.split(Entries, ':', -1, /*KeepEmpty=*/true);
  std::vector<std::string> Paths;
  for (auto Entry : Entries)
    Paths.push_back(Entry.trim().str());
  return Paths;
}

struct CompilerSearch {
  const char *Local = nullptr;
  const char *Relative = nullptr;
  const char *ConfiguredPaths = nullptr;
  const char *Absolute = nullptr;
  const char *Override = nullptr;
};

struct CompilerIncludes {
  std::vector<std::string> Paths;
  std::string Error;
};

// Configured paths must all exist; a compiler may also print unusable paths.
// Explicit overrides are trusted, including an intentionally empty entry.
template <class LogMessage>
CompilerIncludes discoverCompilerIncludes(const CompilerSearch &Search, LogMessage Log, bool Verbose = false) {
  CompilerIncludes Includes;
  auto &Paths = Includes.Paths;
  auto AddDirectory = [&](std::string Path) {
    if (!llvm::sys::fs::is_directory(Path)) {
      if (Verbose)
        Log("Ignoring nonexistent directory: " + Path);
      return;
    }
    Paths.push_back(std::move(Path));
  };
  auto Probe = [&](const char *Compiler) {
    if (!Compiler || !Paths.empty())
      return;
    const auto Command = std::string("LC_ALL=C ") + Compiler + " -xc++ -E -v /dev/null 2>&1";
    if (Verbose)
      Log("Looking for C++ headers with:\n  " + Command);
    const auto Result = runDiscoveryCommand(Command.c_str());
    if (Result && Result.Status.value_or(0) == 0)
      for (auto Path : compilerIncludePaths(Result.Output))
        AddDirectory(std::string(Path));
    if (Paths.empty())
      Includes.Error = "Invoking:\n  " + Command + "\n" + Result.diagnostic();
  };
  // An override stands in for the first available compiler, not for the
  // configured directories. Those precede only the absolute fallback.
  if (Search.Override && (Search.Local || Search.Relative))
    return {compilerOverridePaths(Search.Override), {}};
  Probe(Search.Local);
  Probe(Search.Relative);
  if (Paths.empty() && Search.ConfiguredPaths) {
    llvm::SmallVector<llvm::StringRef, 6> Configured;
    if (SplitPaths(Search.ConfiguredPaths, Configured, kFailNonExistant, platform::kEnvDelim, Verbose))
      for (auto Path : Configured)
        Paths.push_back(Path.str());
  }
  if (Paths.empty() && Search.Absolute && Search.Override)
    return {compilerOverridePaths(Search.Override), {}};
  Probe(Search.Absolute);
  if (!Paths.empty())
    Includes.Error.clear();
  return Includes;
}

} // namespace cling::utils
#endif
