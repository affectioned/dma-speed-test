cmake_minimum_required(VERSION 3.18)  # file(ARCHIVE_EXTRACT)
project(dma-speed-test LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(ROOT      "${CMAKE_CURRENT_SOURCE_DIR}")
set(IMGUI_DIR "${ROOT}/third_party/imgui")

# --- Version + repo slug (embedded into the binary) ---------------------------
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" describe --tags --always --dirty
        WORKING_DIRECTORY "${ROOT}"
        OUTPUT_VARIABLE DMA_VERSION
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
endif()
if(NOT DMA_VERSION)
    set(DMA_VERSION "dev")
endif()
message(STATUS "Embedded version: ${DMA_VERSION}")

set(DMA_SPEED_TEST_REPO "affectioned/dma-speed-test"
    CACHE STRING "GitHub repo slug used by the in-app updater (OWNER/REPO)")

# --- MemProcFS: download release binaries at configure time -------------------
# Override either of these to bump the pinned MemProcFS release.
set(MEMPROCFS_VERSION       "5.17"      CACHE STRING "MemProcFS major.minor (release tag)")
set(MEMPROCFS_LINUX_BUILD   "5.17.8"    CACHE STRING "MemProcFS Linux full version")
set(MEMPROCFS_LINUX_DATE    "20260611"  CACHE STRING "MemProcFS Linux build date")

set(_mp_base "https://github.com/ufrisk/MemProcFS/releases/download/v${MEMPROCFS_VERSION}")
set(MEMPROCFS_DIR "${CMAKE_BINARY_DIR}/_memprocfs")

if(NOT EXISTS "${MEMPROCFS_DIR}/.fetched")
    if(WIN32)
        set(_mp_url "${_mp_base}/MemProcFS_files_and_binaries-win_x64-latest.zip")
        set(_mp_archive "${CMAKE_BINARY_DIR}/_memprocfs.zip")
    else()
        set(_mp_url "${_mp_base}/MemProcFS_files_and_binaries_v${MEMPROCFS_LINUX_BUILD}-linux_x64-${MEMPROCFS_LINUX_DATE}.tar.gz")
        set(_mp_archive "${CMAKE_BINARY_DIR}/_memprocfs.tar.gz")
    endif()
    message(STATUS "Downloading MemProcFS v${MEMPROCFS_VERSION}: ${_mp_url}")
    file(MAKE_DIRECTORY "${MEMPROCFS_DIR}")
    file(DOWNLOAD "${_mp_url}" "${_mp_archive}" SHOW_PROGRESS TLS_VERIFY ON
         STATUS _mp_status)
    list(GET _mp_status 0 _mp_status_code)
    if(NOT _mp_status_code EQUAL 0)
        message(FATAL_ERROR "MemProcFS download failed: ${_mp_status}")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${_mp_archive}" DESTINATION "${MEMPROCFS_DIR}")
    file(REMOVE "${_mp_archive}")
    file(TOUCH "${MEMPROCFS_DIR}/.fetched")
endif()

# --- GLFW ---------------------------------------------------------------------
find_package(glfw3 3.3 QUIET)
if(NOT glfw3_FOUND)
    message(STATUS "glfw3 not found via find_package; fetching from source.")
    include(FetchContent)
    set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG        3.4)
    FetchContent_MakeAvailable(glfw)
endif()

find_package(OpenGL REQUIRED)

# --- ImGui --------------------------------------------------------------------
add_library(imgui STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_glfw.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp")
target_include_directories(imgui PUBLIC
    "${IMGUI_DIR}"
    "${IMGUI_DIR}/backends")
target_link_libraries(imgui PUBLIC glfw OpenGL::GL)

# --- Application --------------------------------------------------------------
add_executable(dma-speed-test WIN32
    "${ROOT}/src/main.cpp"
    "${ROOT}/src/dma.cpp"
    "${ROOT}/src/gui.cpp"
    "${ROOT}/src/updater.cpp")

target_include_directories(dma-speed-test PRIVATE
    "${ROOT}/src"
    "${MEMPROCFS_DIR}")

target_compile_definitions(dma-speed-test PRIVATE
    DMA_SPEED_TEST_VERSION="${DMA_VERSION}"
    DMA_SPEED_TEST_REPO="${DMA_SPEED_TEST_REPO}")

target_link_libraries(dma-speed-test PRIVATE imgui)

if(WIN32)
    target_compile_definitions(dma-speed-test PRIVATE
        NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
    if(MSVC)
        target_link_options(dma-speed-test PRIVATE
            "/SUBSYSTEM:WINDOWS" "/ENTRY:mainCRTStartup")
    endif()
    target_link_libraries(dma-speed-test PRIVATE "${MEMPROCFS_DIR}/leechcore.lib")
else()
    target_compile_definitions(dma-speed-test PRIVATE LINUX)
    target_compile_options(dma-speed-test PRIVATE -Wno-write-strings)
    set_target_properties(dma-speed-test PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN")
    target_link_directories(dma-speed-test PRIVATE "${MEMPROCFS_DIR}")
    target_link_libraries(dma-speed-test PRIVATE
        "-l:leechcore.so" ${CMAKE_DL_LIBS} pthread)
endif()

# --- Post-build: stage runtime libs next to the exe ---------------------------
if(WIN32)
    set(_runtime_dlls leechcore.dll FTD3XX.dll FTD3XXWU.dll vcruntime140.dll)
    foreach(_dll ${_runtime_dlls})
        if(EXISTS "${MEMPROCFS_DIR}/${_dll}")
            add_custom_command(TARGET dma-speed-test POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${MEMPROCFS_DIR}/${_dll}"
                        "$<TARGET_FILE_DIR:dma-speed-test>")
        endif()
    endforeach()
else()
    set(_runtime_sos leechcore.so leechcore_ft601_driver_linux.so)
    foreach(_so ${_runtime_sos})
        if(EXISTS "${MEMPROCFS_DIR}/${_so}")
            add_custom_command(TARGET dma-speed-test POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${MEMPROCFS_DIR}/${_so}"
                        "$<TARGET_FILE_DIR:dma-speed-test>/${_so}")
        endif()
    endforeach()
endif()

# --- Install target (used by CI to package release artifacts) -----------------
include(GNUInstallDirs)
install(TARGETS dma-speed-test RUNTIME DESTINATION .)
if(WIN32)
    foreach(_dll ${_runtime_dlls})
        if(EXISTS "${MEMPROCFS_DIR}/${_dll}")
            install(FILES "${MEMPROCFS_DIR}/${_dll}" DESTINATION .)
        endif()
    endforeach()
else()
    foreach(_so ${_runtime_sos})
        if(EXISTS "${MEMPROCFS_DIR}/${_so}")
            install(FILES "${MEMPROCFS_DIR}/${_so}" DESTINATION .)
        endif()
    endforeach()
endif()
install(FILES "${ROOT}/README.md" "${ROOT}/LICENSE" DESTINATION .)
