file(GLOB testSources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Test*.cpp")

add_executable(tests_oiviewer ${testSources})
target_include_directories(tests_oiviewer PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${CMAKE_CURRENT_SOURCE_DIR}/../Source"
    "${OIVIEWER_PLATFORM_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../External/json/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../External/json/single_include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../External/LInput/Include"
)
target_compile_definitions(tests_oiviewer PRIVATE
    "OIV_TEST_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}/Tests\"")
target_link_libraries(tests_oiviewer PRIVATE Catch2::Catch2WithMain)
if(TARGET oivviewer)
    target_link_libraries(tests_oiviewer PRIVATE oivviewer)
    target_compile_definitions(tests_oiviewer PRIVATE
        OIV_TEST_HAS_SETTINGS_EDITOR
        "OIV_TEST_CONFIGURATION_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../Resources/Configuration\"")
else()
    target_sources(tests_oiviewer PRIVATE
        ../Source/CommandLine.cpp
        ../Source/UI/MessageManager.cpp
        ../Source/LabelManager.cpp
        ../Source/ImageList.cpp
        ../Source/MouseGestureController.cpp
        ../Source/MouseMultiClickHandler.cpp
    )
    target_link_libraries(tests_oiviewer PRIVATE
        CLI11::CLI11
        oivappcore
        oivshared
        RendererCore
        ImageCodec
        ImageUtil
        LWSLib
    )
    if(WIN32)
        target_sources(tests_oiviewer PRIVATE ../SrcPlatform/Win32/ContextMenuBackend.cpp)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(tests_oiviewer PRIVATE
            ../SrcPlatform/Linux/LinuxKeyBindings.cpp
        )
    endif()
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(tests_oiviewer PRIVATE OIV_TEST_PLATFORM_LINUX)
endif()
if(WIN32)
    target_sources(tests_oiviewer PRIVATE ../SrcPlatform/Win32/WlxPreview.cpp)
endif()
add_test(NAME oiviewer.unit COMMAND tests_oiviewer --reporter compact)

if(WIN32)
    add_executable(lws_first_show_probe Win32/FirstShowProbe.cpp)
    target_link_libraries(lws_first_show_probe PRIVATE LWSLib comctl32)

    add_executable(tests_file_associations
        Win32/FileAssociationTests.cpp
        ../SrcPlatform/Win32/FileAssociations.cpp
        ../SrcPlatform/Win32/FileAssociationDefaults.cpp
    )
    target_include_directories(tests_file_associations PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/.."
        "${CMAKE_CURRENT_SOURCE_DIR}/../Source"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../External/json/single_include"
    )
    target_link_libraries(tests_file_associations PRIVATE
        Catch2::Catch2WithMain
        oivappcore
        WinReg::WinReg
        advapi32
        shlwapi
        shell32
        ole32
        bcrypt
        crypt32
    )
    add_test(NAME oiviewer.file_associations COMMAND tests_file_associations --reporter compact)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if(NOT TARGET PkgConfig::GTK3)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
    endif()
    if(NOT TARGET PkgConfig::GIOUnix)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(GIOUnix REQUIRED IMPORTED_TARGET gio-unix-2.0)
    endif()
    add_executable(tests_status_notifier
        Linux/TestStatusNotifierItem.cpp
        Linux/TestTrayWindowLifecycle.cpp
    )
    target_include_directories(tests_status_notifier PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../SrcPlatform/Linux")
    target_compile_definitions(tests_status_notifier PRIVATE
        OIV_TEST_RESOURCE_DIR="$<TARGET_FILE_DIR:OIViewer>/Resources"
        "OIV_TEST_EXPECTED_ICON_PATH=\"${CMAKE_CURRENT_SOURCE_DIR}/../AppIcons/${OIV_APPLICATION_ICON_PNG}\""
    )
    target_link_libraries(tests_status_notifier PRIVATE Catch2::Catch2WithMain PkgConfig::GIOUnix oivviewer)
    add_test(NAME oiviewer.status_notifier COMMAND tests_status_notifier --reporter compact)

    add_executable(tests_linux_shell_commands
        Linux/ShellCommandHandlerTestMain.cpp
        Linux/TestShellCommandHandlerIntegration.cpp
    )
    target_include_directories(tests_linux_shell_commands PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/.."
        "${CMAKE_CURRENT_SOURCE_DIR}/../Source"
    )
    target_link_libraries(tests_linux_shell_commands PRIVATE Catch2::Catch2 oivviewer)
    add_test(NAME oiviewer.linux_shell_commands COMMAND tests_linux_shell_commands --reporter compact)

    pkg_check_modules(WaylandClient REQUIRED IMPORTED_TARGET wayland-client)
    add_executable(tests_file_associations
        Linux/FileAssociationTests.cpp
        ../SrcPlatform/Linux/FileAssociations.cpp
    )
    target_include_directories(tests_file_associations PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/.."
        "${CMAKE_CURRENT_SOURCE_DIR}/../Source"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../External/json/single_include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../OIVAppCore/Source/Include"
    )
    target_link_libraries(tests_file_associations PRIVATE
        Catch2::Catch2WithMain
        oivappcore
        PkgConfig::GIOUnix
    )
    add_test(NAME oiviewer.file_associations COMMAND tests_file_associations --reporter compact)

    add_library(tests_exception_dialog_probe SHARED Exception/LinuxDialogProbe.cpp)
    target_link_libraries(tests_exception_dialog_probe PRIVATE PkgConfig::GTK3 ${CMAKE_DL_LIBS})
    add_library(tests_association_dialog_probe SHARED Associations/LinuxDialogProbe.cpp)
    target_link_libraries(tests_association_dialog_probe PRIVATE PkgConfig::GTK3 PkgConfig::WaylandClient ${CMAKE_DL_LIBS})
endif()

if(WIN32)
    set(OIV_EXCEPTION_PLATFORM Win32)
else()
    set(OIV_EXCEPTION_PLATFORM Linux)
endif()
add_executable(tests_exception_process
    Exception/FailureProcess.cpp
    ../Source/ExceptionReporting.cpp
    ../SrcPlatform/${OIV_EXCEPTION_PLATFORM}/ExceptionHandler.cpp
)
target_include_directories(tests_exception_process PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../Source"
    "${CMAKE_CURRENT_SOURCE_DIR}/../SrcPlatform/${OIV_EXCEPTION_PLATFORM}"
)
target_link_libraries(tests_exception_process PRIVATE LLUtils::LLUtils)
if(WIN32)
    target_link_libraries(tests_exception_process PRIVATE user32 shell32 ole32)
else()
    target_link_libraries(tests_exception_process PRIVATE PkgConfig::GTK3)
    target_compile_definitions(tests_exception_process PRIVATE OIV_TEST_EXCEPTION_PROCESS)
    target_compile_options(tests_exception_process PRIVATE -g -O0 -fno-omit-frame-pointer)
    target_link_options(tests_exception_process PRIVATE -rdynamic)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(tests_linux_exception_reports Linux/TestExceptionReports.cpp)
    target_link_libraries(tests_linux_exception_reports PRIVATE Catch2::Catch2WithMain)
    add_test(NAME oiviewer.linux_exception_reports COMMAND tests_linux_exception_reports --reporter compact)
    set_tests_properties(oiviewer.linux_exception_reports PROPERTIES
        ENVIRONMENT "OIV_TEST_EXCEPTION_PROCESS=$<TARGET_FILE:tests_exception_process>"
        TIMEOUT 30
    )
endif()

add_executable(tests_exception_symbols Exception/TestExceptionSymbols.cpp)
target_link_libraries(tests_exception_symbols PRIVATE Catch2::Catch2WithMain LLUtils::LLUtils)
target_compile_definitions(tests_exception_symbols PRIVATE LLUTILS_ENABLE_DEBUG_SYMBOLS=1)
if(WIN32)
    target_link_libraries(tests_exception_symbols PRIVATE dbghelp)
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(tests_exception_symbols PRIVATE /Zi /Od)
        target_link_options(tests_exception_symbols PRIVATE /DEBUG)
    else()
        target_compile_options(tests_exception_symbols PRIVATE -g -O0)
        target_link_options(tests_exception_symbols PRIVATE -g)
    endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if(NOT TARGET PkgConfig::LLUTILS_LIBDW)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(LLUTILS_LIBDW REQUIRED IMPORTED_TARGET libdw)
    endif()
    target_link_libraries(tests_exception_symbols PRIVATE PkgConfig::LLUTILS_LIBDW)
    target_compile_definitions(tests_exception_symbols PRIVATE LLUTILS_ENABLE_LINUX_SOURCE_INFO=1)
    target_compile_options(tests_exception_symbols PRIVATE -g -O0 -fno-omit-frame-pointer)
endif()
add_test(NAME oiviewer.exception_symbols COMMAND tests_exception_symbols --reporter compact)

foreach(testTarget IN ITEMS tests_oiviewer tests_file_associations tests_exception_symbols)
    if(TARGET ${testTarget})
        if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            target_link_options(${testTarget} PRIVATE "/SUBSYSTEM:CONSOLE" "/ENTRY:wmainCRTStartup")
        elseif(MINGW)
            set_target_properties(${testTarget} PROPERTIES WIN32_EXECUTABLE FALSE)
            target_link_options(${testTarget} PRIVATE "-mconsole" "-municode")
        endif()
    endif()
endforeach()
