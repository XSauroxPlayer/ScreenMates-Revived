cmake_minimum_required(VERSION 3.24)
project(screenmates_revived C)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "The mates are 32-bit: configure with -A Win32")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The Flash ActiveX interface (flash.idl): MIDL makes the C header and the type library that flash.rc puts in
# winmm.dll. MIDL preprocesses with the C compiler and needs the SDK's IDL folders.
set(KITS "$ENV{ProgramFiles\(x86\)}/Windows Kits/10")
set(SDK_VER "${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
find_program(MIDL midl HINTS "${KITS}/bin/${SDK_VER}/x86" REQUIRED NO_DEFAULT_PATH)
set(SDK_INCLUDE "${KITS}/Include/${SDK_VER}")
get_filename_component(CL_DIR "${CMAKE_C_COMPILER}" DIRECTORY)    # MIDL runs cl.exe, found on PATH
set(GEN "${CMAKE_CURRENT_BINARY_DIR}/gen")
file(MAKE_DIRECTORY "${GEN}")
add_custom_command(
  OUTPUT "${GEN}/flash_h.h" "${GEN}/flash_i.c" "${GEN}/flash.tlb"
  COMMAND ${CMAKE_COMMAND} -E env "PATH=${CL_DIR};$ENV{PATH}"
          "${MIDL}" /nologo /win32 /I "${SDK_INCLUDE}/um" /I "${SDK_INCLUDE}/shared"
          /h "${GEN}/flash_h.h" /iid "${GEN}/flash_i.c" /tlb "${GEN}/flash.tlb" "${CMAKE_CURRENT_SOURCE_DIR}/src/flash.idl"
  DEPENDS src/flash.idl
  COMMENT "MIDL flash.idl")
set_source_files_properties(src/flash.rc PROPERTIES OBJECT_DEPENDS "${GEN}/flash.tlb")

# Our winmm.dll: goes next to each mate, which loads it from its own folder.
add_library(winmm SHARED src/main.c src/guard.c src/registry.c src/system.c src/screen.c src/audio.c src/flash.c
            src/log.c src/winmm_fwd.c src/winmm.def src/flash.rc "${GEN}/flash_i.c" "${GEN}/flash_h.h")
target_include_directories(winmm PRIVATE "${GEN}")
target_compile_definitions(winmm PRIVATE WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(winmm PRIVATE /W3 /utf-8)
target_link_libraries(winmm PRIVATE user32 gdi32 advapi32 dwmapi ole32 oleaut32 uuid msimg32)

# Test tool: runs a program on a hidden desktop of its own (tools/run_test.ps1).
add_executable(deskrun ../tools/deskrun.c)
target_compile_definitions(deskrun PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(deskrun PRIVATE user32 gdi32 advapi32 shlwapi)

# Containment probe: tries what a mate must never do; run through deskrun (see tools/probe.c).
add_executable(probe ../tools/probe.c)
target_compile_definitions(probe PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(probe PRIVATE user32 advapi32 shell32)

# The collection's launcher (ScreenMates.exe): the list of mates (mates.txt), Start, Stop all, Settings.
add_executable(ScreenMates WIN32 ../launcher/launcher.c ../launcher/launcher.rc)
target_compile_definitions(ScreenMates PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(ScreenMates PRIVATE /W3 /utf-8)
target_link_options(ScreenMates PRIVATE /MANIFEST:NO)
target_link_libraries(ScreenMates PRIVATE user32 gdi32 comctl32 shell32)
