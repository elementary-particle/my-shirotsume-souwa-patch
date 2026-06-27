cmake_minimum_required(VERSION 3.20)

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

if(NOT DEFINED VCPKG_TARGET_TRIPLET)
    set(VCPKG_TARGET_TRIPLET "x86-windows-static" CACHE STRING "vcpkg target triplet" FORCE)
endif()

project(shirotsume_translation_patch LANGUAGES CXX)

add_library(shiro_detours INTERFACE)

add_library(shiro_patch SHARED
    src/dllmain.cpp
    src/encoding.cpp
    src/hooks.cpp
    src/launcher_api.cpp
)

add_executable(shiro_launcher
    src/launcher.cpp
)

target_compile_features(shiro_patch PRIVATE cxx_std_20)
target_compile_features(shiro_launcher PRIVATE cxx_std_20)

target_compile_definitions(shiro_patch PRIVATE
    SHIRO_PATCH_BUILD
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
)
target_compile_definitions(shiro_launcher PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "白詰草話.exe is a 32-bit process. Configure this project with an x86 generator/toolset.")
endif()

set(DETOURS_ROOT "" CACHE PATH "Path to a Microsoft Detours checkout or install directory")
if(DETOURS_ROOT)
    target_include_directories(shiro_detours INTERFACE
        "${DETOURS_ROOT}/include"
    )

    find_library(DETOURS_LIBRARY
        NAMES detours
        PATHS "${DETOURS_ROOT}/lib.X86" "${DETOURS_ROOT}/lib" "${DETOURS_ROOT}/lib/x86"
        NO_DEFAULT_PATH
        REQUIRED
    )
    target_link_libraries(shiro_detours INTERFACE "${DETOURS_LIBRARY}")
else()
    set(DETOURS_INCLUDE_DIR "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include/detours")
    set(DETOURS_LIBRARY_RELEASE "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib/detours.lib")
    set(DETOURS_LIBRARY_DEBUG "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/debug/lib/detours.lib")
    if(NOT EXISTS "${DETOURS_INCLUDE_DIR}/detours.h")
        message(FATAL_ERROR "Could not find Detours headers at ${DETOURS_INCLUDE_DIR}")
    endif()
    if(NOT EXISTS "${DETOURS_LIBRARY_RELEASE}")
        message(FATAL_ERROR "Could not find Release Detours library at ${DETOURS_LIBRARY_RELEASE}")
    endif()
    if(NOT EXISTS "${DETOURS_LIBRARY_DEBUG}")
        message(FATAL_ERROR "Could not find Debug Detours library at ${DETOURS_LIBRARY_DEBUG}")
    endif()
    target_include_directories(shiro_detours INTERFACE "${DETOURS_INCLUDE_DIR}")
    target_link_libraries(shiro_detours INTERFACE
        optimized "${DETOURS_LIBRARY_RELEASE}"
        debug "${DETOURS_LIBRARY_DEBUG}"
    )
endif()

target_link_libraries(shiro_patch PRIVATE
    shiro_detours
    advapi32
    comdlg32
    gdi32
    imm32
    shell32
    user32
    version
    vfw32
    winmm
)

target_link_libraries(shiro_launcher PRIVATE
    shiro_patch
)

add_dependencies(shiro_launcher shiro_patch)

if(MSVC)
    set_property(TARGET shiro_patch shiro_launcher PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif()
