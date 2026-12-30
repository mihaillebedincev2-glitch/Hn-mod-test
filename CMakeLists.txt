cmake_minimum_required(VERSION 3.22)

# Capture the name of the project that is already on the command line BEFORE
# our own project() call overwrites CMAKE_PROJECT_NAME. When this directory is
# added as a cppmod from UE4SS's root CMakeLists the value is "UE4SSMonorepo",
# which is how we detect an in-tree build. (See the note near the bottom.)
set(HNCOOP_OUTER_PROJECT_NAME "${CMAKE_PROJECT_NAME}")

project(HNCoop LANGUAGES CXX)

# ---------------------------------------------------------------------------
# HNCoop - cooperative multiplayer plugin for Hello Neighbor 1 on top of UE4SS.
#
# Building
# --------
# Two modes are supported, and the same sources work for both:
#
#   1. IN-TREE (what CI does)
#      The mod directory is copied into a UE4SS checkout at
#      <UE4SS>/cppmods/HNCoop and added to <UE4SS>/cppmods/CMakeLists.txt.
#      UE4SS's own CMake then defines the `UE4SS` shared-library target and the
#      UEPseudo `Unreal` target, so `target_link_libraries(HNCoop PUBLIC UE4SS)`
#      resolves the import library and every include path is already on the
#      target. This is the same way UE4SS's own cppmods (KismetDebuggerMod,
#      EventViewerMod) are built.
#
#   2. STANDALONE
#      Point UE4SS_ROOT at a UE4SS checkout that has already been built once
#      (so UE4SS.lib exists) and configure this directory directly. The paths
#      below are then used to find the headers and the import library.
#
# The resulting DLL is HNCoop.dll. It goes to
#   <Game>/Binaries/Win64/Mods/HNCoop/dlls/main.dll
# and is enabled by adding "HNCoop : 1" to
#   <Game>/Binaries/Win64/Mods/mods.txt
#
# UE4SS C++ mods share the C runtime with UE4SS itself, so both must use the
# same configuration (Release, /MD, same MSVC toolset).
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_definitions(
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
)

# UE4SS checkout root. When this directory is copied into <UE4SS>/cppmods/HNCoop
# the default below resolves to the UE4SS root automatically.
set(UE4SS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH
    "Path to a UE4SS checkout (contains UE4SS/include and deps/first/Unreal)")

# ---------------------------------------------------------------------------
# Heads-up: is the UE4SS CMake project already on the command line?
#
# In the in-tree case UE4SS's root CMakeLists has already defined the `UE4SS`
# and `Unreal` targets, so we only need to link them and must NOT re-add
# include directories. In the standalone case we have to synthesise the include
# paths ourselves and locate the import library by hand.
#
# Careful: UE4SS's root CMakeLists does add_subdirectory("cppmods") BEFORE it
# adds the UE4SS project itself, so at the point this file runs the `UE4SS`
# target does NOT exist yet -- `if(TARGET UE4SS)` would be false even though we
# are in-tree. CMake still resolves `target_link_libraries(HNCoop PUBLIC UE4SS)`
# correctly at generate time (that is exactly what KismetDebuggerMod and
# EventViewerMod do), so the reliable signal is the project name captured before
# our own project() call, plus UE4SS's configuration variables.
# ---------------------------------------------------------------------------
if(TARGET UE4SS
   OR HNCOOP_OUTER_PROJECT_NAME STREQUAL "UE4SSMonorepo"
   OR DEFINED UE4SS_PROJECTS)
    set(HNCOOP_IN_TREE TRUE)
    message(STATUS "HNCoop: building in-tree inside the UE4SS project")
else()
    set(HNCOOP_IN_TREE FALSE)
    message(STATUS "HNCoop: standalone build against UE4SS_ROOT=${UE4SS_ROOT}")
endif()

add_subdirectory(src)
