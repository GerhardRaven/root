#------------------------------------------------------------------------------
# CLING - the C++ LLVM-based InterpreterG :)
#
# This file is dual-licensed: you can choose to license it under the University
# of Illinois Open Source License or the GNU Lesser General Public License. See
# LICENSE.TXT for details.
#------------------------------------------------------------------------------

set(LIBS
  clingUtils
  clangCodeGen
  clangDriver
  clangOptions
  clangFrontend
  clangInterpreter
  clangParse
  clangSema
  clangAnalysis
  clangEdit
  clangRewrite
  clangRewriteFrontend
  clangSerialization
  clangAST
  clangBasic
  clangLex
)

if(experimental_adaptivecpp)
  list(APPEND LIBS AdaptiveCpp acpp-rt)

  set(ACPP_EXPORTS acpp-rt acpp-common)

  foreach(target IN LISTS ACPP_EXPORTS)
    install(TARGETS ${target} EXPORT ClingTargets)
  endforeach()

  set_property(GLOBAL APPEND PROPERTY CLING_EXPORTS ${ACPP_EXPORTS})
endif()

set(LLVM_LINK_COMPONENTS
  analysis
  core
  coroutines
  coverage
  executionengine
  ipo
  jitlink
  lto
  mc
  object
  option
  orcjit
  orcdebugging
  runtimedyld
  scalaropts
  support
  target
  transformutils
  binaryformat
  ${LLVM_TARGETS_TO_BUILD}
)

# clingInterpreter depends on Options.inc to be tablegen-ed
# (target ClangDriverOptions) from in-tree builds.
set(CLING_DEPENDS ClingDriverOptions)
if(TARGET ClangDriverOptions)
  set(CLING_DEPENDS "${CLING_DEPENDS};ClangDriverOptions")
endif()
# clangSema will make sure all of the dependencies of clingInterpreter are met.
if(TARGET clangSema)
  set(CLING_DEPENDS "${CLING_DEPENDS};clangSema")
endif()


add_cling_library(clingInterpreter OBJECT
  AutoSynthesizer.cpp
  AutoloadCallback.cpp
  ASTTransformer.cpp
  BackendPasses.cpp
  CheckEmptyTransactionTransformer.cpp
  CIFactory.cpp
  ClangInternalState.cpp
  ClingPragmas.cpp
  DeclCollector.cpp
  DeclExtractor.cpp
  DefinitionShadower.cpp
  DeclUnloader.cpp
  DeviceKernelInliner.cpp
  DynamicLibraryManager.cpp
  DynamicLibraryManagerSymbol.cpp
  DynamicLookup.cpp
  DynamicExprInfo.cpp
  Exception.cpp
  ForwardDeclPrinter.cpp
  IncrementalCUDADeviceCompiler.cpp
  IncrementalExecutor.cpp
  IncrementalJIT.cpp
  IncrementalParser.cpp
  Interpreter.cpp
  InterpreterCallbacks.cpp
  InvocationOptions.cpp
  LookupHelper.cpp
  NullDerefProtectionTransformer.cpp
  PerfJITEventListener.cpp
  RequiredSymbols.cpp
  Transaction.cpp
  TransactionUnloader.cpp
  ValueExtractionSynthesizer.cpp
  Value.cpp
  ValuePrinter.cpp
  ValuePrinterSynthesizer.cpp

  DEPENDS
  ${CLING_DEPENDS}

  LINK_LIBS
  ${LIBS}
  ${CMAKE_DL_LIBS}
  )


if (UNIX)
  set_source_files_properties(Exception.cpp COMPILE_FLAGS "-fexceptions -frtti")
  set_source_files_properties(Interpreter.cpp COMPILE_FLAGS "-fexceptions")

  option(CLING_CXX_PATH "Compiler cling will invoke for c++ headers." "")
  option(CLING_CXX_HEADERS "Path cling will use for c++ headers." "")

  function(stripNewLine strVal varName)
    string(STRIP "${strVal}" strVal)
    string(REGEX REPLACE "\\n$" "" strVal "${strVal}")
    SET(${varName} ${strVal} PARENT_SCOPE)
  endfunction()

  include("${CMAKE_CURRENT_SOURCE_DIR}/CompilerIncludes.cmake")
  if(NOT CLING_CXX_PATH)
    # Remove absolute path from CMAKE_CXX_COMPILER
    get_filename_component(_name ${CMAKE_CXX_COMPILER} NAME)
    get_filename_component(_path ${CMAKE_CXX_COMPILER} PATH)
    # This should probably be more general...but how?
    if(_name STREQUAL "ccache" OR _name STREQUAL "distcc")
      separate_arguments(_arg_list UNIX_COMMAND "${CMAKE_CXX_COMPILER_ARG1}")
      if (_arg_list)
        list(GET _arg_list 0 _name)
        string(STRIP "${_name}" _name)
        if (APPLE)
          execute_process(COMMAND xcrun -f ${_name}
                          OUTPUT_VARIABLE CLING_CXX_FOUND
                          OUTPUT_STRIP_TRAILING_WHITESPACE)
          stripNewLine("${CLING_CXX_FOUND}" CLING_CXX_FOUND)
        else()
          find_program(_cling_cxx_path "${_name}")
          execute_process(COMMAND ${_cling_cxx_path} -xc++ -E -v /dev/null
                          OUTPUT_QUIET ERROR_VARIABLE _cling_cxx_path)

          if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            execute_process(
              COMMAND echo ${_cling_cxx_path}
              COMMAND grep "COLLECT_GCC="
              OUTPUT_VARIABLE _cling_cxx_path)
              string(REPLACE "COLLECT_GCC=" "" _cling_cxx_path "${_cling_cxx_path}")

          elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            execute_process(
              COMMAND echo ${_cling_cxx_path}
              COMMAND grep "/${_name}.*\" -cc1"
              OUTPUT_VARIABLE _cling_clng_path)

            if(NOT _cling_clng_path)
              execute_process(
                COMMAND echo ${_cling_cxx_path}
                COMMAND grep "/clang.*\" -cc1"
                OUTPUT_VARIABLE _cling_clng_path)
            endif()

            separate_arguments(_arg_list UNIX_COMMAND "${_cling_clng_path}")
            if (_arg_list)
              list(GET _arg_list 0 _cling_cxx_path)
            endif()
          endif()

          stripNewLine("${_cling_cxx_path}" _cling_cxx_path)
          set(CLING_CXX_FOUND "${_cling_cxx_path}")
        endif()

        if (NOT EXISTS "${CLING_CXX_FOUND}")
          find_program(CLING_CXX_FOUND "${_name}")
        endif()
      else()
        set(CLING_CXX_FOUND "")
        set(_name "")
      endif()

      if (EXISTS ${CLING_CXX_FOUND})
        set(CLING_CXX_PATH ${CLING_CXX_FOUND})
        get_filename_component(_name ${CLING_CXX_PATH} NAME)
        get_filename_component(_path ${CLING_CXX_PATH} PATH)
      else()
        set(CLING_CXX_PATH "${CMAKE_CXX_COMPILER}")
        separate_arguments(_cling_launcher_args UNIX_COMMAND "${CMAKE_CXX_COMPILER_ARG1}")
        if(_name)
          set(CLING_CXX_RLTV "${_name}")
        endif()
        set(_path "__THISREALLYBETTERNOTBEINPATH_THANKS__")
      endif()
    else()
      get_filename_component(_realpath ${CMAKE_CXX_COMPILER} REALPATH)
      if(${_realpath} MATCHES "ccache" OR ${_realpath} MATCHES "distcc")
        # In some setups we can have a soft link pointing to ccache binary.
        # Eg. /usr/local/gcc -> /usr/bin/ccache where /usr/local comes first
        # in the PATH env variable than /usr/bin. Resolving the realpath
        # got us to the ccache and not the intended compiler binary, i.e.
        # CLING_CXX_RLTV will be wrong. As a fallback / best-effort basis,
        # try to rescue the compiler binary name by looking at the
        # link name rather than at the the link destination.
        get_filename_component(_realpath ${CMAKE_CXX_COMPILER} PATH)
        get_filename_component(_name ${CMAKE_CXX_COMPILER} NAME)
        get_filename_component(_path ${CMAKE_CXX_COMPILER} PATH)
      else()
        get_filename_component(_name ${_realpath} NAME)
        get_filename_component(_path ${_realpath} PATH)
      endif()
    endif()

    # Test if path compiler is on PATH.
    string(REPLACE ":" ";" _pathlist $ENV{PATH})
    foreach (_pathcomp ${_pathlist})
      get_filename_component(_pathcomp ${_pathcomp} REALPATH)
      if (_path STREQUAL _pathcomp)
        # This adds a lot of unneccessary flags, but may be useful if there's
        # a flag that should be passed to cling.
        set(CLING_CXX_RLTV ${_name})
        break()
      endif()
    endforeach()

    # FIXME: Perhaps CLING_CXX_RLTV should have a better name?
    if(NOT CLING_CXX_RLTV AND NOT CLING_CXX_PATH)
      # We got nothing, just use whatever CMake is using.
      set(CLING_CXX_PATH ${CMAKE_CXX_COMPILER})
    endif()

    if(APPLE AND CMAKE_OSX_SYSROOT AND NOT CMAKE_CXX_FLAGS MATCHES "--gcc-toolchain=")
      list(APPEND CLING_CXX_PATH_ARGS -isysroot "${CMAKE_OSX_SYSROOT}")
    endif()
  endif()

  set(_cling_absolute "")
  set(_cling_relative "")
  if(CLING_CXX_PATH)
    cling_compiler_command("${CLING_CXX_PATH}" _cling_probe _cling_absolute
                           ${_cling_launcher_args} ${CLING_CXX_PATH_ARGS})
  else()
    separate_arguments(_compiler_args UNIX_COMMAND "${CMAKE_CXX_COMPILER_ARG1}")
    cling_compiler_command("${CMAKE_CXX_COMPILER}" _cling_probe _unused ${_compiler_args} ${CLING_CXX_PATH_ARGS})
  endif()
  if(CLING_CXX_RLTV)
    cling_compiler_command("${CLING_CXX_RLTV}" _unused _cling_relative ${CLING_CXX_PATH_ARGS})
  endif()
  if(NOT CLING_CXX_HEADERS)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env LC_ALL=C ${_cling_probe} -xc++ -E -v /dev/null
                    OUTPUT_QUIET ERROR_VARIABLE _cling_transcript RESULT_VARIABLE _cling_status)
    cling_compiler_includes(CLING_CXX_HEADERS "${_cling_status}" "${_cling_transcript}")
  endif()

  cling_configured_includes(CLING_CXX_HEADERS "${CLING_CXX_HEADERS}")
  if(NOT CLING_CXX_HEADERS)
    message(WARNING "Cannot determine location of C++ headers for runtime.")
  endif()

  MESSAGE(STATUS "Cling will look for C++ headers in '${CLING_CXX_HEADERS}' at runtime.")

  # In modules builds we 'mount' our own stl modulemap for libstdc++. In order to do this,
  # we need to know where is ROOT/cling STL.
  set_property(GLOBAL PROPERTY ROOT_CLING_CXX_HEADERS_LOCATION "${CLING_CXX_HEADERS}")
  if(CLING_CXX_RLTV)
    separate_arguments(_relative_compiler UNIX_COMMAND "${CLING_CXX_RLTV}")
    list(GET _relative_compiler 0 _compiler_name)
    set_property(GLOBAL PROPERTY ROOT_CLING_RELATIVE_COMPILER "${_compiler_name}")
  endif()

  # FIXME: We should use file(GENERATE) cmake command.
  file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/cling-compiledata.h.in
    "
    #define CLING_CXX_INCL \"${CLING_CXX_HEADERS}\"
    #define CLING_INCLUDE_PATHS \"${CLING_INCLUDE_PATHS}\"
  ")
  cling_write_compiler_commands("${CMAKE_CURRENT_BINARY_DIR}/cling-compiledata.h.in"
                                "${_cling_absolute}" "${_cling_relative}")
else()
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/cling-compiledata.h.in
      "
      #define CLING_INCLUDE_PATHS \"${CLING_INCLUDE_PATHS}\"
      #define CLING_UCRT_VERSION  \"$ENV{UCRTVersion}\"
    ")
endif()

# Make sure this goes last so so we can pick up any changes that occurred
# Also means cling-compiledata.h.in should be edited never cling-compiledata.h

add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/cling-compiledata.h
                   COMMAND ${CMAKE_COMMAND} -E copy_if_different
                   ${CMAKE_CURRENT_BINARY_DIR}/cling-compiledata.h.in
                   ${CMAKE_CURRENT_BINARY_DIR}/cling-compiledata.h
                   MAIN_DEPENDENCY ${CMAKE_CURRENT_BINARY_DIR}/cling-compiledata.h.in
                   COMMENT "Updating cling-compiledata.h")

set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/CIFactory.cpp
             APPEND PROPERTY OBJECT_DEPENDS
             ${CMAKE_CURRENT_BINARY_DIR}/cling-compiledata.h)

# If both LLVM and Clang are external, we need to define LLVM_PATH in order for
# cling to use the correct (external) LLVM/Clang directories.
if ((NOT builtin_llvm) AND (NOT builtin_clang))
  target_compile_definitions(clingInterpreter PUBLIC "LLVM_PATH=\"${LLVM_BINARY_DIR}\"")
endif()
