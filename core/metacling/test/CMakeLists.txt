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

  get_property(_cling_headers GLOBAL PROPERTY ROOT_CLING_CXX_HEADERS_LOCATION)
  get_property(_compiler GLOBAL PROPERTY ROOT_CLING_RELATIVE_COMPILER)
  if(NOT _cling_headers)
    set(_implicit ${CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES})
    list(FILTER _implicit INCLUDE REGEX "[+][+]")
    list(JOIN _implicit ":" _cling_headers)
  endif()
  add_test(NAME core-metacling-preload-checks
           COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/test_preload_checks.py)
  set(_preload_command ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/check_preload.py
                       $<TARGET_FILE:root.exe> $<TARGET_FILE:Hist> --compiler=${_compiler})
  ROOT_ADD_TEST(core-metacling-preload COMMAND ${_preload_command} TIMEOUT 30 RUN_SERIAL)
  ROOT_ADD_TEST(core-metacling-preload-compiler
    COMMAND ${_preload_command} --check-override ${_cling_headers} TIMEOUT 30 RUN_SERIAL)
  set_tests_properties(core-metacling-preload core-metacling-preload-compiler
                       PROPERTIES SKIP_REGULAR_EXPRESSION "SKIP:")
endif()

if(pyroot)
  ROOT_ADD_PYUNITTEST(MetaClingTests MetaClingTests.py)
endif()
