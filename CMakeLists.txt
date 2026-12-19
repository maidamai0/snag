cmake_minimum_required(VERSION 3.14)
project(dlmanager C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# CUI is vendored at third_party/CUI, pinned to a release tag.
set(CUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/CUI)

add_executable(dlmanager
    src/main.c
    src/jobs.c
    src/store.c
    src/ytdlp.c
    src/ui/chrome.c
    src/ui/addbar.c
    src/ui/queue.c
    src/ui/detail.c
    src/ui/settings.c
    src/ui/mac_theme.c
)
target_include_directories(dlmanager PRIVATE src)
target_link_libraries(dlmanager PRIVATE cui::cui)
cui_app_target(dlmanager)

# Headless manager test. Needs network and the real yt-dlp + aria2c.
add_executable(test_jobs tests/test_jobs.c src/jobs.c src/store.c src/ytdlp.c)
target_include_directories(test_jobs PRIVATE src)
target_link_libraries(test_jobs PRIVATE cui::cui)
