# HNCoop C++ mod for UE4SS.
#
# Output name must stay HNCoop.dll: UE4SS loads <Mods>/<ModName>/dlls/*.dll
# and resolves the exports start_mod / uninstall_mod from it.

add_library(HNCoop SHARED
    dllmain.cpp
    CoopCommon.cpp
    MultiplayerManager.cpp
    NeighborSync.cpp
    NetTransport.cpp
    ObjectSync.cpp
)

target_include_directories(HNCoop PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

# ---------------------------------------------------------------------------
# Headers and linkage
#
# In-tree (UE4SS's own CMake project already loaded): the `UE4SS` target
# carries every include directory (UE4SS/include, deps/first/Unreal/include,
# deps/first/Helpers, ...) as PUBLIC usage requirements, and links the import
# library that resolves the RC_UE4SS_API symbols. Nothing else to do.
#
# Standalone: synthesise the same include paths from UE4SS_ROOT and look for
# the import library in the usual UE4SS build output directories.
# ---------------------------------------------------------------------------
if(HNCOOP_IN_TREE)
    target_link_libraries(HNCoop PUBLIC UE4SS)
    message(STATUS "HNCoop: linked against the in-tree UE4SS target")
else()
    set(UE4SS_INCLUDE_DIRS
        "${UE4SS_ROOT}/UE4SS/include"
        "${UE4SS_ROOT}/UE4SS/generated_include"
        "${UE4SS_ROOT}/deps/first/Unreal/include"
        "${UE4SS_ROOT}/deps/first/Helpers/include"
        "${UE4SS_ROOT}/deps/first/File/include"
        "${UE4SS_ROOT}/deps/first/DynamicOutput/include"
        "${UE4SS_ROOT}/deps/first/String/include"
        "${UE4SS_ROOT}/deps/first/Input/include"
        "${UE4SS_ROOT}/deps/first/Constructs/include"
        "${UE4SS_ROOT}/deps/first/SinglePassSigScanner/include"
        "${UE4SS_ROOT}/deps/first/LuaMadeSimple/include"
        "${UE4SS_ROOT}/deps/first/MProgram/include"
        "${UE4SS_ROOT}/deps/first/ScopedTimer/include"
        "${UE4SS_ROOT}/deps/first/Profiler/include"
        "${UE4SS_ROOT}/deps/first/ArgsParser/include"
        "${UE4SS_ROOT}/deps/first/ParserBase/include"
        "${UE4SS_ROOT}/deps/first/IniParser/include"
        "${UE4SS_ROOT}/deps/first/JSON/include"
        "${UE4SS_ROOT}/deps/first/Function/include"
        "${UE4SS_ROOT}/deps/first/ASMHelper/include"
        "${UE4SS_ROOT}/deps/first/Unreal/include/Unreal"
        "${UE4SS_ROOT}/deps/third/fmt/include"
        "${UE4SS_ROOT}/deps/third/imgui"
        "${UE4SS_ROOT}/deps/third/imgui/misc/cpp"
    )

    foreach(dir IN LISTS UE4SS_INCLUDE_DIRS)
        if(EXISTS "${dir}")
            target_include_directories(HNCoop SYSTEM PRIVATE "${dir}")
        endif()
    endforeach()

    # The import library is produced by the UE4SS build. Try the common
    # locations so a standalone configure works against a built checkout.
    find_library(UE4SS_LIBRARY NAMES UE4SS
        HINTS
            "${UE4SS_ROOT}/build"
            "${UE4SS_ROOT}/build/x64"
            "${UE4SS_ROOT}/build/Release"
            "${UE4SS_ROOT}/build/Game__Shipping__Win64"
            "${UE4SS_ROOT}/build/Game__Debug__Win64"
            "${UE4SS_ROOT}/build/Debug"
    )

    if(UE4SS_LIBRARY)
        target_link_libraries(HNCoop PRIVATE "${UE4SS_LIBRARY}")
        message(STATUS "HNCoop: linking UE4SS import library ${UE4SS_LIBRARY}")
    else()
        # Headers-only builds still compile and link: every RC_UE4SS_API symbol
        # the mod calls is resolved from the running UE4SS process at load time
        # only if UE4SS exports them; otherwise MSVC will report unresolved
        # externals. Warn loudly so a broken CI job is obvious.
        message(WARNING "HNCoop: UE4SS import library not found under ${UE4SS_ROOT}; "
                        "the DLL may fail to link. Build UE4SS first, or build in-tree.")
    endif()
endif()

# Winsock 2 for the co-op UDP side-channel (NetTransport).
# ws2_32.lib is part of the standard Windows SDK; nothing extra to install.
if(WIN32)
    target_link_libraries(HNCoop PRIVATE ws2_32)
endif()

set_target_properties(HNCoop PROPERTIES
    PREFIX ""
    OUTPUT_NAME "HNCoop"
    # UE4SS builds with /MD (dynamic CRT). Mismatched CRT => crash on load.
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL"
)

if(MSVC)
    target_compile_options(HNCoop PRIVATE /W3 /permissive-)
endif()
