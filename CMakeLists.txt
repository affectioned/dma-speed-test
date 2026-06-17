cmake_minimum_required(VERSION 3.16)
project(abbey-dma-test LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# --- Paths --------------------------------------------------------------------
set(ROOT       "${CMAKE_CURRENT_SOURCE_DIR}")
set(IMGUI_DIR  "${ROOT}/third_party/imgui")
set(MEMPROCFS_INC  "${ROOT}/third_party/memprocfs/include")
set(MEMPROCFS_LIB_WIN   "${ROOT}/third_party/memprocfs/lib")
set(MEMPROCFS_LIB_LINUX "${ROOT}/third_party/memprocfs/lib-linux")

# --- GLFW ---------------------------------------------------------------------
# Prefer the system package on Linux; fall back to FetchContent (handy on Win).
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
add_executable(abbey-dma-test WIN32
    "${ROOT}/src/main.cpp"
    "${ROOT}/src/dma.cpp"
    "${ROOT}/src/gui.cpp")
# WIN32 above marks this as a /SUBSYSTEM:WINDOWS app on MSVC. Harmless on Linux.

target_include_directories(abbey-dma-test PRIVATE
    "${ROOT}/src"
    "${MEMPROCFS_INC}")

target_link_libraries(abbey-dma-test PRIVATE imgui)

if(WIN32)
    target_compile_definitions(abbey-dma-test PRIVATE
        NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
    # /SUBSYSTEM:WINDOWS hides the console; /ENTRY:mainCRTStartup keeps `int main()`.
    if(MSVC)
        target_link_options(abbey-dma-test PRIVATE
            "/SUBSYSTEM:WINDOWS" "/ENTRY:mainCRTStartup")
    endif()
    target_link_libraries(abbey-dma-test PRIVATE
        "${MEMPROCFS_LIB_WIN}/leechcore.lib")
else()
    target_compile_definitions(abbey-dma-test PRIVATE LINUX)
    target_compile_options(abbey-dma-test PRIVATE -Wno-write-strings)
    # leechcore.so sits next to the binary - tell the linker so via RPATH=$ORIGIN.
    set_target_properties(abbey-dma-test PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN")
    # MemProcFS ships the library as "leechcore.so" (not "libleechcore.so"), so
    # use gcc/ld's `-l:filename` form to embed the literal filename in NEEDED.
    target_link_directories(abbey-dma-test PRIVATE "${MEMPROCFS_LIB_LINUX}")
    target_link_libraries(abbey-dma-test PRIVATE
        "-l:leechcore.so"
        ${CMAKE_DL_LIBS} pthread)
endif()

# --- Post-build: stage runtime libs next to the exe ---------------------------
if(WIN32)
    set(_RUNTIME_DLLS
        "${ROOT}/leechcore.dll"
        "${ROOT}/FTD3XX.dll"
        "${ROOT}/FTD3XXWU.dll"
        "${ROOT}/vcruntime140.dll")
    foreach(_dll ${_RUNTIME_DLLS})
        if(EXISTS "${_dll}")
            add_custom_command(TARGET abbey-dma-test POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_dll}" "$<TARGET_FILE_DIR:abbey-dma-test>")
        endif()
    endforeach()
else()
    add_custom_command(TARGET abbey-dma-test POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MEMPROCFS_LIB_LINUX}/leechcore.so"
                "$<TARGET_FILE_DIR:abbey-dma-test>/leechcore.so"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MEMPROCFS_LIB_LINUX}/leechcore_ft601_driver_linux.so"
                "$<TARGET_FILE_DIR:abbey-dma-test>/leechcore_ft601_driver_linux.so")
endif()
