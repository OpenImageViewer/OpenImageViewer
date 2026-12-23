#root CMake file
cmake_minimum_required(VERSION 3.24...4.2)

project(OpenImageViewer)

if (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # CMake 4.3 recognizes cxx_std_26 for MSVC but does not yet provide a
    # CXX26 flag mapping. MSVC exposes the preview through /std:c++latest.
    set(CMAKE_CXX26_STANDARD_COMPILE_OPTION "/std:c++latest")
    set(CMAKE_CXX26_EXTENSION_COMPILE_OPTION "/std:c++latest")
    set(CMAKE_CXX_STANDARD_LATEST 26)
endif()

if (CMAKE_CROSSCOMPILING)
    message("Cross compiling: Host: ${CMAKE_HOST_SYSTEM_NAME}, Target: ${CMAKE_SYSTEM_NAME}")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/cmake/CMakeSupport/cmake/GitMetadata.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/CMakeSupport/cmake/DependencyResolver.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/common.cmake")
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -D_DEBUG")

option(OIV_BUILD_CLIENT "Build client application" TRUE)
option(OIV_BUILD_WLX "Build the Windows x64 WLX frontend instead of the executable" OFF)
if(OIV_BUILD_WLX)
    if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "The WLX frontend currently requires Windows x64")
    endif()
    if(NOT OIV_BUILD_CLIENT)
        message(FATAL_ERROR "OIV_BUILD_WLX requires OIV_BUILD_CLIENT")
    endif()
endif()

option(OIV_BUILD_TESTS "Build tests application" TRUE)
option(OIV_OFFICIAL_BUILD "Create official binary of OIV" FALSE)
option(OIV_OFFICIAL_RELEASE "Build official release of OIV" FALSE)
option(OIV_WARNING_LEVEL_EXTREME "Warning level extreme" FALSE)
option(OIV_DISABLE_WARNINGS_EXTERNAL_LIBS "Disable warnings for external libraries" TRUE)
option(OIV_VERBOSE "Verbose" FALSE)

# Define Release by default.
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE "Release")
  message(STATUS "Build type not specified: Use Release by default.")
endif(NOT CMAKE_BUILD_TYPE)

message("Build type: " ${CMAKE_BUILD_TYPE})

if (OIV_VERBOSE)
    if (CMAKE_CXX_COMPILER_ID MATCHES "MSVC")
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(-v)
    endif()
endif()


if (${CMAKE_BUILD_TYPE} STREQUAL "Debug")
    set(OIV_BUILD_TYPE 0)
else()
    set(OIV_BUILD_TYPE 1)
endif()


if (OIV_OFFICIAL_BUILD)
    set(OIV_OFFICIAL_BUILD 1)
else()
    set(OIV_OFFICIAL_BUILD 0)
endif()

add_compile_definitions(OIV_OFFICIAL_BUILD=${OIV_OFFICIAL_BUILD})

if (OIV_OFFICIAL_RELEASE)
    set(OIV_OFFICIAL_RELEASE 1)
else()
    set(OIV_OFFICIAL_RELEASE 0)
endif()

add_compile_definitions(OIV_OFFICIAL_RELEASE=${OIV_OFFICIAL_RELEASE})

# Git metadata is resolved at configure time; refresh explicit overrides when HEAD changes.
# If WSL cannot read a Windows worktree's Git paths, supply host values through these variables.
set(OIV_VERSION_REVISION "" CACHE STRING "Git-derived OIViewer version revision")
set(OIV_GIT_SHORT_HASH "" CACHE STRING "Git-derived OIViewer abbreviated commit hash")
if (OIV_VERSION_REVISION STREQUAL "")
    cmakesupport_get_git_revision_count(OIV_VERSION_REVISION WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    if (OIV_VERSION_REVISION STREQUAL "")
        message(FATAL_ERROR
            "Git history is unavailable. Configure with -DOIV_VERSION_REVISION=<revision>.")
    endif()
endif()
if (NOT OIV_VERSION_REVISION MATCHES "^[0-9]+$")
    message(FATAL_ERROR "OIV_VERSION_REVISION must be a non-negative integer, got '${OIV_VERSION_REVISION}'.")
endif()
add_compile_definitions(OIV_VERSION_REVISION=${OIV_VERSION_REVISION})
message(STATUS "OIViewer version revision: ${OIV_VERSION_REVISION}")

if (OIV_RELEASE_SUFFIX)
  add_compile_definitions(OIV_RELEASE_SUFFIX=${OIV_RELEASE_SUFFIX})
endif()

#Optimizations
if (NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    if (CMAKE_CXX_COMPILER_ID MATCHES "MSVC")
        #MSVC optimizations
        #compiler optimizations
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/O2>)    #maximum optimization
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Ob2>)   #inline function expansion
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Oi>)    #enable instrinsic functions
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Ot>)    #favor fast code
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Oy>)    #Omit frame pointers
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/GT>)    #enalbe fiber safe optimiations
    
        #linker optimizations
        add_link_options(/OPT:REF)  #remove unreferenced code/data
        add_link_options(/OPT:ICF)  #enable COMDAT folding
    
        #   Publish specific optimization flags
        #if (OIV_OFFICIAL_BUILD)
           add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/GL>)    #whole program optimization
           add_link_options(/LTCG)     #link time optimization code generation
        #endif()

        #Always generate debug info
        add_link_options(/DEBUG)    #(Generate Debug Info)
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Zo>)    #Enhance Optimized Debugging
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Zi>)    #seperate debug information
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        if (CMAKE_CXX_COMPILER_FRONTEND_VARIANT MATCHES "MSVC")
            add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-flto>)
            add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fwhole-program-vtables>)
        else()
            include(CheckIPOSupported)
            check_ipo_supported(RESULT OIV_IPO_SUPPORTED OUTPUT OIV_IPO_ERROR)
            if (OIV_IPO_SUPPORTED)
                set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
                # Whole-program vtables split C++ ThinLTO units, so C units must use the same format.
                add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-fsplit-lto-unit>)
                add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fwhole-program-vtables>)
            else()
                message(WARNING "Interprocedural optimization is unavailable: ${OIV_IPO_ERROR}")
            endif()
        endif()
        # fstrict-vtable-pointers and fstrict-enums don't seems to be supported in clang-cl 16
        if (${CMAKE_CXX_COMPILER_VERSION} GREATER_EQUAL "16" AND NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT MATCHES "MSVC")
            add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fstrict-vtable-pointers>)    
            add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fstrict-enums>)
        endif()
    endif()
endif()





#Warnings
if (OIV_WARNING_LEVEL_EXTREME)
    if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    #enabled warnings flags
        add_compile_options(-Wextra -Wpedantic -Wall -Wpessimizing-move)
        #specifically disable the following warning flags
        add_compile_options(-Wno-c++98-compat -Wno-c++11-compat -Wno-c++14-compat -Wno-c++98-compat-pedantic -Wno-reserved-id-macro -Wno-newline-eof -Wno-global-constructors -Wno-exit-time-destructors -Wno-float-equal -Wno-covered-switch-default -Wno-unreachable-code-break)
      # using Clang
    elseif (CMAKE_CXX_COMPILER_ID MATCHES "GNU")
      # using GCC
    elseif (CMAKE_CXX_COMPILER_ID MATCHES "Intel")
      # using Intel C++
    elseif (CMAKE_CXX_COMPILER_ID MATCHES "MSVC")
        add_compile_options(/permissive-)
        #add_compile_options(/W1)
    # using Visual Studio C++
    if(CMAKE_CXX_FLAGS MATCHES "/W[0-4]")
        string(REGEX REPLACE "/W[0-4]" "/Wall /wd4668 /wd5039 /wd4514 /wd4820 /wd4625 /wd4626 /wd4710 /wd5045 /wd4061" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
      else()
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /W4")
      endif()
    endif()
endif()


set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
#set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Keep build-tree binaries relocatable when publish.ps1 packages them directly.
    set(CMAKE_BUILD_RPATH_USE_ORIGIN TRUE)
endif()
setCommonCompileParameters()
add_compile_definitions(UNICODE _UNICODE)

# Provide one Catch2 instance for library and application tests before LLUtils registers its suite.
if(OIV_BUILD_TESTS)
    enable_testing()
    if(NOT TARGET Catch2::Catch2WithMain)
        add_subdirectory(External/catch2 "${CMAKE_BINARY_DIR}/Tests/external/catch2")
    endif()
endif()
set(LLUTILS_BUILD_TESTS OFF)
add_subdirectory(./External/LLUtils)
# Dependencies also carry older nested LLUtils copies. Use one implementation in
# every translation unit, including consumers with explicit nested include paths.
include_directories(BEFORE "${CMAKE_CURRENT_SOURCE_DIR}/External/LLUtils/Include")

option(LWS_BUILD_TESTS "Build LWS tests" OFF)
option(LWS_BUILD_UI "Build LWSUI controls" ${OIV_BUILD_CLIENT})
if(OIV_BUILD_CLIENT AND NOT LWS_BUILD_UI)
    message(FATAL_ERROR "OIViewer requires LWS_BUILD_UI=ON for its settings editor")
endif()
add_subdirectory(./External/LWS)
if(OIV_BUILD_CLIENT)
    if(CMAKE_VERSION VERSION_LESS 3.30)
        message(FATAL_ERROR "OIViewer requires CMake 3.30 or newer for LWSSettings")
    endif()
    if(NOT TARGET nlohmann_json::nlohmann_json)
        add_subdirectory(External/json)
    endif()
    add_subdirectory(External/LWSSettings)
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(LWSUI PRIVATE /fp:precise)
        target_compile_options(LWSSettings PRIVATE /fp:precise)
        foreach(_lws_test IN ITEMS LWSTests LWSSettingsTests)
            if(TARGET ${_lws_test})
                target_compile_options(${_lws_test} PRIVATE /fp:precise)
            endif()
        endforeach()
    endif()
endif()

    add_subdirectory(OIVShared)

    option(IMCODEC_BUILD_EXAMPLES "Build Codec FREEIMAGE" FALSE)
    option(IMCODEC_BUILD_TESTS "Build ImageCodec tests" OFF)
    set(_default_oiv_file_image_test OFF)
    if(OIV_BUILD_TESTS)
        set(_default_oiv_file_image_test ON)
    endif()
    option(IMCODEC_TEST_OIV_FILE_IMAGE "Include OIV shared file-image integration tests" ${_default_oiv_file_image_test})
    set(_default_oiv_wlx_preview_test OFF)
    if(OIV_BUILD_TESTS AND OIV_BUILD_CLIENT AND WIN32)
        set(_default_oiv_wlx_preview_test ON)
    endif()
    option(IMCODEC_TEST_WLX_PREVIEW "Include OIViewer WLX DNG preview integration tests" ${_default_oiv_wlx_preview_test})
    if(OIV_BUILD_WLX)
        set(IMCODEC_DELAY_LOAD OFF CACHE BOOL "Delay load codec runtime DLLs on Windows" FORCE)
    endif()
    set(PNG_TESTS OFF CACHE BOOL "" FORCE)
    set(tinyxml2_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    add_subdirectory(./External/ImageCodec)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        if(TARGET zlib)
            set_target_properties(zlib PROPERTIES OUTPUT_NAME oiv_z)
        endif()
    endif()

if (OIV_BUILD_CLIENT OR OIV_BUILD_TESTS)
    if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
        include(FetchContent)
        FetchContent_Declare(winreg
            GIT_REPOSITORY https://github.com/GiovanniDicanio/WinReg.git
            GIT_TAG v12.0.0)
        FetchContent_MakeAvailable(winreg)
        add_library(oiv_winreg INTERFACE)
        add_library(WinReg::WinReg ALIAS oiv_winreg)
        target_include_directories(oiv_winreg SYSTEM INTERFACE "${winreg_SOURCE_DIR}/Include")
    endif()
    set(CLI11_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(CLI11_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(CLI11_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(CLI11_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory(External/CLI11)
    add_subdirectory(Renderers)
    add_subdirectory(OIVAppCore)
endif()

if (OIV_BUILD_CLIENT)
    add_subdirectory(OIViewer)
endif()

if(OIV_BUILD_TESTS)
    add_subdirectory(Tests)
    if(NOT OIV_BUILD_CLIENT)
        add_subdirectory(OIViewer/Tests "${CMAKE_BINARY_DIR}/Tests/OIViewer")
    endif()
endif()
