# Copyright (C) 1995-2019, Rene Brun and Fons Rademakers.
# All rights reserved.
#
# For the licensing terms see $ROOTSYS/LICENSE.
# For the list of contributors see $ROOTSYS/README/CREDITS.

############################################################################
# CMakeLists.txt file for building ROOT core/unix package
############################################################################

if(NOT UNIX)
  return()
endif()

set_property(TARGET Core APPEND PROPERTY DICT_HEADERS TUnixSystem.h)
target_sources(Core
PRIVATE
  src/TUnixSystem.cxx
PRIVATE
  FILE_SET private_header_files
  TYPE HEADERS
  BASE_DIRS inc/
  FILES
    inc/TUnixSystem.h
    inc/LinkDef.h
)
target_include_directories(Core PRIVATE inc)
set_property(SOURCE src/TUnixSystem.cxx TARGET_DIRECTORY Core APPEND PROPERTY INCLUDE_DIRECTORIES
  ${PROJECT_SOURCE_DIR}/interpreter/cling/include)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set_property(SOURCE src/TUnixSystem.cxx TARGET_DIRECTORY Core APPEND PROPERTY COMPILE_DEFINITIONS _GNU_SOURCE)
endif()
if (CMAKE_SYSTEM_NAME MATCHES FreeBSD)
  target_link_libraries(Core PRIVATE execinfo util)
endif()

ROOT_INSTALL_HEADERS()
