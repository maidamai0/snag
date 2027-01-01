cmake_minimum_required(VERSION 3.28)

# Must be set before project(). Without them the app is built only for the
# chip and macOS version of the build machine. Other systems ignore both.
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS CPU types")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Oldest supported macOS")

project(dlmanager VERSION 0.1.15 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(APP_ID "io.github.maidamai0.Snag")

# CUI: always track the latest master; it is under active development.
include(FetchContent)
FetchContent_Declare(cui
    GIT_REPOSITORY https://github.com/yappologistic/CUI.git
    GIT_TAG master
    GIT_SHALLOW TRUE
    EXCLUDE_FROM_ALL)
set(CUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(cui)

find_package(Threads REQUIRED)

if(APPLE)
    set(THEME_SOURCES src/platform/macos/mac_theme.cpp)
    set(CORE_PLATFORM_SOURCES
        src/platform/macos/platform.cpp
        src/platform/macos/webview.cpp
        src/platform/macos/direct.cpp
        src/platform/unix/process.cpp)
elseif(WIN32)
    set(THEME_SOURCES src/platform/generic/mac_theme.cpp)
    set(CORE_PLATFORM_SOURCES
        src/platform/windows/platform.cpp
        src/platform/windows/process.cpp
        src/platform/generic/webview.cpp)
else()
    set(THEME_SOURCES src/platform/generic/mac_theme.cpp)
    set(CORE_PLATFORM_SOURCES
        src/platform/linux/platform.cpp
        src/platform/unix/process.cpp
        src/platform/generic/webview.cpp)
endif()

add_library(dlcore STATIC
    src/deps.cpp
    src/jobs.cpp
    src/output.cpp
    src/resolve.cpp
    src/store.cpp
    src/ytdlp.cpp
    ${CORE_PLATFORM_SOURCES}
)
target_include_directories(dlcore PUBLIC src)
target_link_libraries(dlcore PUBLIC Threads::Threads)
if(APPLE)
    set_source_files_properties(src/platform/macos/webview.cpp src/platform/macos/direct.cpp PROPERTIES COMPILE_FLAGS "-x objective-c++ -fobjc-arc")
    target_link_libraries(dlcore PUBLIC "-framework WebKit" "-framework Foundation")
endif()

add_executable(dlmanager
    src/main.cpp
    src/ui/sidebar.cpp
    src/ui/addbar.cpp
    src/ui/job_presentation.cpp
    src/ui/queue.cpp
    src/ui/detail.cpp
    src/ui/settings.cpp
    src/ui/setup.cpp
    src/ui/tokens.cpp
    src/ui/widgets.cpp
    ${THEME_SOURCES}
)
target_include_directories(dlmanager PRIVATE src)
target_link_libraries(dlmanager PRIVATE dlcore cui::cui)
cui_app_target(dlmanager)

if(APPLE)
    set_source_files_properties(src/platform/macos/mac_theme.cpp PROPERTIES COMPILE_FLAGS "-x objective-c++ -fobjc-arc")
    set_source_files_properties(assets/macos/AppIcon.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_source_files_properties(assets/macos/Assets.car PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(dlmanager PRIVATE assets/macos/AppIcon.icns assets/macos/Assets.car)
    set_target_properties(dlmanager PROPERTIES
        MACOSX_BUNDLE TRUE
        OUTPUT_NAME "Snag"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/assets/macos/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "Snag"
        MACOSX_BUNDLE_GUI_IDENTIFIER "${APP_ID}"
        MACOSX_BUNDLE_ICON_FILE "AppIcon.icns"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_COPYRIGHT "tonghaoyuan"
    )
    # ad-hoc signature so Finder and Gatekeeper accept the locally built bundle
    add_custom_command(TARGET dlmanager POST_BUILD
        COMMAND codesign --force --deep --sign - "$<TARGET_BUNDLE_DIR:dlmanager>"
        VERBATIM)
elseif(WIN32)
    target_sources(dlmanager PRIVATE assets/windows/app.rc)
    target_link_libraries(dlmanager PRIVATE shell32)
    if(MSVC)
        target_link_options(dlmanager PRIVATE
            "/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/assets/windows/app.manifest")
    endif()
    set_target_properties(dlmanager PROPERTIES OUTPUT_NAME "snag")
else()
    set_target_properties(dlmanager PROPERTIES OUTPUT_NAME "snag")
endif()

# Install rules. macOS installs the .app bundle, Windows the .exe plus icon
# resource, Linux the binary plus desktop entry and icon.
if(APPLE)
    install(TARGETS dlmanager BUNDLE DESTINATION .)
elseif(WIN32)
    install(TARGETS dlmanager RUNTIME DESTINATION .)
else()
    install(TARGETS dlmanager RUNTIME DESTINATION bin)
    install(FILES assets/linux/${APP_ID}.desktop DESTINATION share/applications)
    install(FILES assets/linux/${APP_ID}.png DESTINATION share/icons/hicolor/256x256/apps)
endif()

# CPack: DMG + ZIP on macOS, ZIP on Windows, TGZ + DEB on Linux.
set(CPACK_PACKAGE_NAME "Snag")
set(CPACK_PACKAGE_VENDOR "tonghaoyuan")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Snag: desktop download manager using yt-dlp and aria2c")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "Snag")
if(APPLE)
    set(CPACK_GENERATOR "DragNDrop;ZIP")
    set(CPACK_DMG_VOLUME_NAME "Snag")
    set(CPACK_PACKAGE_FILE_NAME "Snag-${PROJECT_VERSION}-macOS")
elseif(WIN32)
    set(CPACK_GENERATOR "ZIP")
    set(CPACK_PACKAGE_FILE_NAME "Snag-${PROJECT_VERSION}-win64")
else()
    set(CPACK_GENERATOR "TGZ;DEB")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "tonghaoyuan <yuantonghao@gmail.com>")
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "libx11-6, libgl1")
    set(CPACK_PACKAGE_FILE_NAME "Snag-${PROJECT_VERSION}-linux")
endif()
include(CPack)

# Headless manager test. Needs network and the real yt-dlp + aria2c.
# POSIX only for now; it drives shell commands and process signals.
if(NOT WIN32)
    add_executable(test_jobs tests/test_jobs.cpp)
    target_link_libraries(test_jobs PRIVATE dlcore)
    add_executable(test_formats tests/test_formats.cpp)
    target_link_libraries(test_formats PRIVATE dlcore)
    add_executable(test_resolve tests/test_resolve.cpp)
    target_link_libraries(test_resolve PRIVATE dlcore)
endif()
