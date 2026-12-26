// Copyright (C) CERN for the benefit of the ROOT project.
// For the licensing terms see $ROOTSYS/LICENSE.
#pragma once

#include "TSystem.h"
#include <optional>
#include <string>

namespace {
class ScopedDynamicPath {
   const std::string fPath = gSystem->GetDynamicPath();
   std::optional<std::string> fOverride;

public:
   ScopedDynamicPath()
   {
      if (const char *value = gSystem->Getenv("ROOT_LDSYSPATH"))
         fOverride = value;
      // Keep the environment stable throughout concurrent reads and resets.
      gSystem->Setenv("ROOT_LDSYSPATH", "/reset-test-path");
   }
   ScopedDynamicPath(const ScopedDynamicPath &) = delete;
   ScopedDynamicPath &operator=(const ScopedDynamicPath &) = delete;
   ~ScopedDynamicPath()
   {
      if (fOverride)
         gSystem->Setenv("ROOT_LDSYSPATH", fOverride->c_str());
      else
         gSystem->Unsetenv("ROOT_LDSYSPATH");
      gSystem->SetDynamicPath(fPath.c_str());
   }
};
} // namespace
