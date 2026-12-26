# Copyright (C) 1995-2022, Rene Brun and Fons Rademakers.
# All rights reserved.
#
# For the licensing terms see $ROOTSYS/LICENSE.
# For the list of contributors see $ROOTSYS/README/CREDITS.

include_directories(
  ../res
  ../../clingutils/res
  ../../foundation/res
  ${CLING_INCLUDE_DIRS}
  )

if(root7)
  set(ROOT7SRC TClingDataMemberInfoTestsROOT7.cxx)
endif()

ROOT_ADD_GTEST(
  TClingTest

  TClingTests.cxx
  TClingCallFuncTests.cxx
  TClingDataMemberInfoTests.cxx
  ${ROOT7SRC}
  TClingMethodInfoTests.cxx

  LIBRARIES
  Core
  RIO
  GTest::gmock
)

ROOT_ADD_GTEST(TClingLoadUnloadFile TClingLoadUnloadFileTests.cxx LIBRARIES Core RIO)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND builtin_cling)
  add_test(NAME core-metacling-compiler-includes
           COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckCompilerIncludes.cmake)
  ROOT_ADD_GTEST(TClingDiscovery TClingDiscovery.cxx LIBRARIES Cling LLVMSupport TIMEOUT 30)
  target_include_directories(TClingDiscovery SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
  target_compile_definitions(TClingDiscovery PRIVATE _GNU_SOURCE)
  target_include_directories(TClingDiscovery PRIVATE
    ${PROJECT_SOURCE_DIR}/interpreter/cling/include
    ${PROJECT_SOURCE_DIR}/interpreter/cling/lib/Interpreter)
endif()

if(pyroot)
  ROOT_ADD_PYUNITTEST(MetaClingTests MetaClingTests.py)
endif()
