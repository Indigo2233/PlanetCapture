cmake_minimum_required(VERSION 3.24)

project(
    PlanetCapture
    VERSION 6.7.47
    DESCRIPTION "High-throughput capture for solar, lunar, and planetary imaging"
    LANGUAGES CXX
)

# CMake 4.x can record MSVC's localized /showIncludes marker with the UTF-8
# bytes decoded twice on Chinese Windows.  Ninja then sees zero header
# dependencies, so an incremental build may combine translation units that
# disagree about a changed Qt widget's size.  Besides missing rebuilds, that
# can surface as an access violation during startup or shutdown.  Supply the
# actual marker explicitly so header edits reliably invalidate every consumer.
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
    set(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX "注意: 包含文件:  ")
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_CXX_CL_SHOWINCLUDES_PREFIX}")
endif()

option(PLANETCAPTURE_BUILD_UI "Build the Qt desktop application when Qt is available" ON)
option(PLANETCAPTURE_BUILD_TESTS "Build automated tests" ON)
set(PLANETCAPTURE_ASTAP_ROOT "" CACHE PATH "Optional ASTAP distribution containing astap_cli.exe, D80/, catalog/ (D05), NOTICE.txt and MPL-2.0.txt")
if(PLANETCAPTURE_ASTAP_ROOT)
    foreach(pair "D80/d80" "catalog/d05")
        file(GLOB tiles "${PLANETCAPTURE_ASTAP_ROOT}/${pair}_*.1476")
        list(LENGTH tiles tile_count)
        if(NOT tile_count EQUAL 1476)
            message(FATAL_ERROR "${pair}: expected 1476 ASTAP tiles, found ${tile_count}")
        endif()
    endforeach()
    install(FILES "${PLANETCAPTURE_ASTAP_ROOT}/astap_cli.exe"
                  "${PLANETCAPTURE_ASTAP_ROOT}/MPL-2.0.txt"
                  "${PLANETCAPTURE_ASTAP_ROOT}/NOTICE.txt" DESTINATION bin/astap)
    install(DIRECTORY "${PLANETCAPTURE_ASTAP_ROOT}/D80/" DESTINATION bin/astap/D80 FILES_MATCHING PATTERN "d80_*.1476")
    install(DIRECTORY "${PLANETCAPTURE_ASTAP_ROOT}/catalog/" DESTINATION bin/astap/D05 FILES_MATCHING PATTERN "d05_*.1476")
endif()
option(PLANETCAPTURE_UI_CONSOLE "Build the desktop UI with a console for diagnostics" OFF)
set(
    PLANETCAPTURE_ZWO_SDK_ROOT
    "${CMAKE_SOURCE_DIR}/.tools/ZWO/ASI-SDK-1.41/windows/ASI SDK"
    CACHE PATH
    "Path to the extracted ZWO ASI Camera SDK"
)
set(PLANETCAPTURE_QHY_SDK_ROOT "D:/Program Files/QHYCCD/AllInOne/sdk"
    CACHE PATH "Path to the QHYCCD SDK")
set(_planetcapture_touptek_default
    "D:/N.I.N.A. - Nighttime Imaging 'N' Astronomy/External/x64/ToupTek/toupcam.dll")
if(NOT EXISTS "${_planetcapture_touptek_default}")
    set(_planetcapture_touptek_default "C:/Program Files/ToupTek/ToupSky/x64/toupcam.dll")
endif()
set(PLANETCAPTURE_TOUPTEK_RUNTIME "${_planetcapture_touptek_default}"
    CACHE FILEPATH "Path to the 64-bit ToupTek ToupCam runtime")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

function(planetcapture_set_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4 /permissive- /EHsc /utf-8)
        target_compile_definitions(${target_name} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

add_subdirectory(core)
add_subdirectory(drivers/simulator)
add_subdirectory(drivers/zwo)
add_subdirectory(drivers/qhy)
add_subdirectory(drivers/touptek)
add_subdirectory(recording/ser)
add_subdirectory(automation)
add_subdirectory(processing)
add_subdirectory(app)

if(PLANETCAPTURE_BUILD_UI)
    find_package(Qt6 6.5 COMPONENTS Widgets Network Multimedia MultimediaWidgets Concurrent QUIET)
    if(Qt6_FOUND)
        add_subdirectory(ui)
        add_subdirectory(quickstart)
    else()
        message(STATUS "Qt 6.5+ was not found; the desktop UI target will be skipped")
    endif()
endif()

if(PLANETCAPTURE_BUILD_TESTS)
    include(CTest)
    add_subdirectory(tests)
endif()

set(CPACK_PACKAGE_NAME "PlanetCapture")
set(CPACK_PACKAGE_VENDOR "PlanetCapture")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_GENERATOR "ZIP")

# Portable ZIPs must also run on computers without Visual Studio or a separately
# installed VC++ runtime. Keep the redistributable DLLs beside the executable;
# this is also friendlier to observatory computers where elevation is avoided.
if(MSVC)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION bin)
    set(CMAKE_INSTALL_UCRT_LIBRARIES TRUE)
    include(InstallRequiredSystemLibraries)
endif()

install(FILES README.md LICENSE THIRD_PARTY_NOTICES.md DESTINATION .)
install(FILES START_HERE.txt DESTINATION .)
install(DIRECTORY docs/ DESTINATION docs FILES_MATCHING PATTERN "*.md")
install(FILES scripts/device_machine_smoke.ps1 DESTINATION scripts)
include(CPack)
