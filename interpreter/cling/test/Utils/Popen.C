//------------------------------------------------------------------------------
// CLING - the C++ LLVM-based InterpreterG :)
//
// This file is dual-licensed: you can choose to license it under the University
// of Illinois Open Source License or the GNU Lesser General Public License. See
// LICENSE.TXT for details.
//------------------------------------------------------------------------------

// REQUIRES: shell
// UNSUPPORTED: system-windows
// RUN: cat %s | %cling -Xclang -verify 2>&1 | FileCheck %s

#include "cling/Utils/Platform.h"
llvm::SmallVector<char, 0> output;
(int)cling::utils::platform::Popen("printf out; printf err >&2", output)
// CHECK: (int) 1
(int)(std::string(output.begin(), output.end()) == "out")
// CHECK: (int) 1
(int)cling::utils::platform::Popen("(printf err >&2)", output, true)
// CHECK: (int) 1
(int)(std::string(output.begin(), output.end()) == "err")
// CHECK: (int) 1

// expected-no-diagnostics
.q
