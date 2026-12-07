set(PLANETCAPTURE_OPENCV_ROOT "${CMAKE_SOURCE_DIR}/.tools/OpenCV/opencv/build"
    CACHE PATH "Official OpenCV Windows SDK for lunar surface recognition")
find_package(OpenCV 4.5 REQUIRED CONFIG GLOBAL
    PATHS "${PLANETCAPTURE_OPENCV_ROOT}" NO_DEFAULT_PATH)
add_library(planetcapture_lunar_surface STATIC lunar_surface_matching.cpp)
target_include_directories(planetcapture_lunar_surface PRIVATE ${OpenCV_INCLUDE_DIRS})
target_link_libraries(planetcapture_lunar_surface PUBLIC Qt6::Gui ${OpenCV_LIBS})
planetcapture_set_warnings(planetcapture_lunar_surface)
add_library(planetcapture_planetary_analysis STATIC planetary_image_analysis.cpp)
target_include_directories(planetcapture_planetary_analysis PRIVATE ${OpenCV_INCLUDE_DIRS})
target_link_libraries(planetcapture_planetary_analysis PUBLIC planetcapture_core ${OpenCV_LIBS})
planetcapture_set_warnings(planetcapture_planetary_analysis)
set_property(GLOBAL PROPERTY PLANETCAPTURE_OPENCV_TARGETS "${OpenCV_LIBS}")
function(planetcapture_deploy_opencv target)
    get_property(opencv_targets GLOBAL PROPERTY PLANETCAPTURE_OPENCV_TARGETS)
    foreach(opencv_target IN LISTS opencv_targets)
        if(TARGET ${opencv_target})
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:${opencv_target}>" "$<TARGET_FILE_DIR:${target}>"
                VERBATIM)
        endif()
    endforeach()
endfunction()

# Bundle the existing patched OpenSSL runtime: no separate user installation.
# Qt 6.8.3's native Schannel TLS server has CVE-2025-6338; do not use it here.
set(PLANETCAPTURE_PREVIEW_TLS_ROOT "C:/Program Files/Git/mingw64"
    CACHE PATH "OpenSSL 3 runtime root for authenticated preview HTTPS")
function(planetcapture_deploy_preview_tls target)
    set(tls_bin "${PLANETCAPTURE_PREVIEW_TLS_ROOT}/bin")
    foreach(runtime libssl-3-x64.dll libcrypto-3-x64.dll)
        if(NOT EXISTS "${tls_bin}/${runtime}")
            message(FATAL_ERROR "Preview HTTPS runtime missing: ${tls_bin}/${runtime}")
        endif()
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${tls_bin}/${runtime}"
                "$<TARGET_FILE_DIR:${target}>" VERBATIM)
    endforeach()
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/tls"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${Qt6_DIR}/../../../plugins/tls/qopensslbackend.dll"
            "$<TARGET_FILE_DIR:${target}>/tls" VERBATIM)
endfunction()

qt_add_executable(planetcapture
    plate_solve_input.cpp
    plate_solve_replay.cpp
    ascom_device_client.cpp
    ascom_device_client.hpp
    ascom_device_session.cpp
    ascom_device_session.hpp
    ascom_operation_panel.cpp
    ascom_operation_panel.hpp
    camera_control_panel.cpp
    roi_overview.cpp
    camera_control_automation.cpp
    camera_control_panel.hpp
    camera_settings_persistence.hpp
    main.cpp
    main_window.cpp
    main_window_guide_drift.cpp
    script_steps_panel.cpp
    script_drag_views.cpp
    main_window_devices_overview.cpp
    main_window_remote.cpp
    telescope_profile_panel.cpp
    telescope_profile_panel.hpp
    main_window.hpp
    main_window_equipment_test.cpp
    guided_dock_widget.cpp
    guided_dock_widget.hpp
    preview_widget.cpp
    tone_curve_panel.cpp
    tone_curve_panel.hpp
    preview_widget.hpp
    preview_export.hpp
    histogram_widget.cpp
    histogram_widget.hpp
    intensity_profile_widget.cpp
    intensity_profile_widget.hpp
    lunar_reference_registration.cpp
    lunar_reference_client.cpp
    lunar_reference_client.hpp
    lunar_reference_registration.hpp
    lunar_feature_catalog.cpp
    lunar_feature_catalog.hpp
    quality_graph_widget.cpp
    quality_graph_widget.hpp
    spectrum_widget.cpp
    spectrum_widget.hpp
    solar_observing_panel.cpp
    solar_observing_panel.hpp
    solar_color_panel.cpp
    solar_color_panel.hpp
    filter_channel_panel.cpp
    filter_channel_panel.hpp
    preview_stream_panel.cpp
    preview_stream_panel.hpp
    preview_access_security.cpp
    preview_access_security.hpp
    preview_acme_client.cpp
    preview_acme_client.hpp
    preview_acme_crypto.cpp
    preview_acme_crypto.hpp
    multi_camera_workspace.cpp
    multi_camera_workspace.hpp
    multi_handle_slider.cpp
    multi_handle_slider.hpp
    mosaic_capture_panel.cpp
    mosaic_capture_panel.hpp
    mosaic_registration.cpp
    mosaic_registration.hpp
    phd2_protocol.cpp
    phd2_protocol.hpp
    guiding_graph_widget.cpp
    guiding_graph_widget.hpp
    focus_curve_widget.cpp
    focus_curve_widget.hpp
    horizons_parser.cpp
    horizons_parser.hpp
    remote_control_server.cpp
    remote_control_server.hpp
    mount_target_catalog.cpp
    mount_target_catalog.hpp
    usb_camera_panel.cpp
    usb_camera_panel.hpp
    network_camera_panel.cpp
    network_camera_panel.hpp
    plate_solve_panel.cpp
    plate_solve_panel.hpp
    target_planner_panel.cpp
    target_planner_panel.hpp
)

qt_add_resources(planetcapture "lunar_feature_catalog_data"
    PREFIX "/data"
    BASE "${CMAKE_SOURCE_DIR}/resources"
    FILES "${CMAKE_SOURCE_DIR}/resources/lunar_features.json" "${CMAKE_SOURCE_DIR}/resources/mooninfo_2026.json"
)

set_target_properties(planetcapture_sparse_solver PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
add_dependencies(planetcapture planetcapture_sparse_solver)

if(WIN32)
    target_link_libraries(planetcapture PRIVATE ole32 oleaut32 advapi32 dbghelp crypt32 bcrypt)
endif()

target_link_libraries(planetcapture
    PRIVATE
        Qt6::Widgets
        Qt6::Network
        Qt6::Multimedia
        Qt6::MultimediaWidgets
        Qt6::Concurrent
        planetcapture_lunar_surface
        planetcapture_planetary_analysis
        planetcapture_core
        planetcapture_simulator
        planetcapture_ser
        planetcapture_automation
        planetcapture_processing
)

target_compile_features(planetcapture PRIVATE cxx_std_20)
if(WIN32)
    planetcapture_deploy_preview_tls(planetcapture)
    install(FILES
        "${PLANETCAPTURE_PREVIEW_TLS_ROOT}/bin/libssl-3-x64.dll"
        "${PLANETCAPTURE_PREVIEW_TLS_ROOT}/bin/libcrypto-3-x64.dll" DESTINATION bin)
    install(FILES "${Qt6_DIR}/../../../plugins/tls/qopensslbackend.dll" DESTINATION plugins/tls)
    install(FILES "${PLANETCAPTURE_PREVIEW_TLS_ROOT}/share/licenses/openssl/LICENSE"
        DESTINATION licenses RENAME OpenSSL-LICENSE.txt)
endif()
planetcapture_set_warnings(planetcapture)
if(MSVC)
    # The main window intentionally aggregates the complete dock-workspace UI.
    # Instrumented builds can exceed COFF's default section count.
    target_compile_options(planetcapture PRIVATE /bigobj)
endif()

if(TARGET planetcapture_zwo)
    target_link_libraries(planetcapture PRIVATE planetcapture_zwo)
    target_compile_definitions(planetcapture PRIVATE PLANETCAPTURE_WITH_ZWO=1)
    get_target_property(_planetcapture_zwo_runtime
        planetcapture_zwo PLANETCAPTURE_ZWO_RUNTIME)
    add_custom_command(
        TARGET planetcapture
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_zwo_runtime}"
                "$<TARGET_FILE_DIR:planetcapture>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${PLANETCAPTURE_ZWO_SDK_ROOT}/license.txt"
                "$<TARGET_FILE_DIR:planetcapture>/ZWO-ASI-SDK-LICENSE.txt"
        COMMENT "Deploying the ZWO ASI runtime beside PlanetCapture"
        VERBATIM
    )
endif()

if(TARGET planetcapture_qhy)
    target_link_libraries(planetcapture PRIVATE planetcapture_qhy)
    target_compile_definitions(planetcapture PRIVATE PLANETCAPTURE_WITH_QHY=1)
    get_target_property(_planetcapture_qhy_runtimes planetcapture_qhy PLANETCAPTURE_QHY_RUNTIME_FILES)
    foreach(_planetcapture_qhy_runtime IN LISTS _planetcapture_qhy_runtimes)
        add_custom_command(TARGET planetcapture POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_planetcapture_qhy_runtime}" "$<TARGET_FILE_DIR:planetcapture>"
            VERBATIM)
    endforeach()
    add_custom_command(TARGET planetcapture POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${PLANETCAPTURE_QHY_SDK_ROOT}/x64/qhyccd.ini" "$<TARGET_FILE_DIR:planetcapture>"
        COMMENT "Deploying the QHYCCD runtime beside PlanetCapture" VERBATIM)
endif()

if(TARGET planetcapture_touptek)
    target_link_libraries(planetcapture PRIVATE planetcapture_touptek)
    target_compile_definitions(planetcapture PRIVATE PLANETCAPTURE_WITH_TOUPTEK=1)
    get_target_property(_planetcapture_touptek_runtime planetcapture_touptek PLANETCAPTURE_TOUPTEK_RUNTIME)
    add_custom_command(TARGET planetcapture POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_touptek_runtime}" "$<TARGET_FILE_DIR:planetcapture>"
        COMMENT "Deploying the ToupTek runtime beside PlanetCapture" VERBATIM)
endif()

if(NOT PLANETCAPTURE_UI_CONSOLE)
    set_target_properties(planetcapture PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

install(TARGETS planetcapture
        RUNTIME DESTINATION bin)
planetcapture_deploy_opencv(planetcapture)
foreach(opencv_target IN LISTS OpenCV_LIBS)
    install(FILES "$<TARGET_FILE:${opencv_target}>" DESTINATION bin)
endforeach()
install(FILES "${PLANETCAPTURE_OPENCV_ROOT}/../sources/LICENSE" DESTINATION licenses RENAME OpenCV-LICENSE.txt)
install(FILES "${PLANETCAPTURE_OPENCV_ROOT}/../LICENSE.txt" DESTINATION licenses RENAME OpenCV-runtime-LICENSE.txt)

if(TARGET planetcapture_zwo)
    install(FILES "${_planetcapture_zwo_runtime}" DESTINATION bin)
    install(FILES "${PLANETCAPTURE_ZWO_SDK_ROOT}/license.txt"
            DESTINATION licenses RENAME ZWO-ASI-SDK-LICENSE.txt)
endif()

if(TARGET planetcapture_qhy)
    install(FILES ${_planetcapture_qhy_runtimes}
                  "${PLANETCAPTURE_QHY_SDK_ROOT}/x64/qhyccd.ini" DESTINATION bin)
endif()
if(TARGET planetcapture_touptek)
    install(FILES "${_planetcapture_touptek_runtime}" DESTINATION bin)
endif()

if(WIN32)
    get_target_property(_planetcapture_qmake Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(_planetcapture_qt_bin "${_planetcapture_qmake}" DIRECTORY)
    get_filename_component(_planetcapture_qt_prefix "${_planetcapture_qt_bin}" DIRECTORY)
    foreach(_planetcapture_qt_sbom
            qtbase-6.8.3.spdx
            qtbase-6.8.3.spdx.json
            qtsvg-6.8.3.spdx
            qtsvg-6.8.3.spdx.json)
        install(
            FILES "${_planetcapture_qt_prefix}/sbom/${_planetcapture_qt_sbom}"
            DESTINATION licenses/Qt
            OPTIONAL)
    endforeach()
    find_program(
        PLANETCAPTURE_WINDEPLOYQT
        windeployqt
        HINTS "${_planetcapture_qt_bin}"
        NO_DEFAULT_PATH
    )
    if(PLANETCAPTURE_WINDEPLOYQT)
        add_custom_command(
            TARGET planetcapture
            POST_BUILD
            COMMAND "${PLANETCAPTURE_WINDEPLOYQT}"
                    --no-translations
                    --no-compiler-runtime
                    "$<TARGET_FILE:planetcapture>"
            COMMENT "Deploying the Qt runtime beside PlanetCapture"
            VERBATIM
        )
    endif()
    # Keep the release executable testable without attaching a visible window
    # to the observer's desktop. The offscreen plugin is only selected when a
    # smoke test explicitly sets QT_QPA_PLATFORM=offscreen.
    add_custom_command(
        TARGET planetcapture
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:planetcapture>/platforms"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_qt_prefix}/plugins/platforms/qoffscreen.dll"
                "$<TARGET_FILE_DIR:planetcapture>/platforms/qoffscreen.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_qt_prefix}/plugins/platforms/qoffscreend.dll"
                "$<TARGET_FILE_DIR:planetcapture>/platforms/qoffscreend.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_qt_prefix}/plugins/platforms/qminimal.dll"
                "$<TARGET_FILE_DIR:planetcapture>/platforms/qminimal.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_qt_prefix}/plugins/platforms/qminimald.dll"
                "$<TARGET_FILE_DIR:planetcapture>/platforms/qminimald.dll"
        COMMENT "Deploying Qt headless platforms for isolated UI tests"
        VERBATIM
    )
    install(FILES "${_planetcapture_qt_prefix}/plugins/platforms/qoffscreen.dll"
            DESTINATION bin/platforms)
    install(FILES "${_planetcapture_qt_prefix}/plugins/platforms/qoffscreend.dll"
            DESTINATION bin/platforms)
    install(FILES "${_planetcapture_qt_prefix}/plugins/platforms/qminimal.dll"
            DESTINATION bin/platforms)
    install(FILES "${_planetcapture_qt_prefix}/plugins/platforms/qminimald.dll"
            DESTINATION bin/platforms)

    # windeployqt copies the DirectX Shader Compiler runtime beside the build
    # executable, but its generated install script searches the caller's PATH
    # again.  A clean `cmake --install` launched outside a Visual Studio shell
    # therefore omitted these files while an in-place upgrade accidentally
    # retained them from an older package.  Install the already-resolved build
    # copies explicitly so fresh and upgraded packages are identical.
    install(FILES
            "$<TARGET_FILE_DIR:planetcapture>/dxcompiler.dll"
            "$<TARGET_FILE_DIR:planetcapture>/dxil.dll"
            DESTINATION bin
            OPTIONAL)
endif()

qt_generate_deploy_app_script(
    TARGET planetcapture
    OUTPUT_SCRIPT PLANETCAPTURE_QT_DEPLOY_SCRIPT
    # InstallRequiredSystemLibraries already places the portable MSVC/UCRT
    # DLLs in bin.  Do not also ship Qt's 25 MB redistributable installer.
    NO_COMPILER_RUNTIME
    NO_UNSUPPORTED_PLATFORM_ERROR
)
install(SCRIPT ${PLANETCAPTURE_QT_DEPLOY_SCRIPT})

if(PLANETCAPTURE_ASTAP_ROOT)
    add_custom_target(planetcapture_astap_runtime
        COMMAND ${CMAKE_COMMAND} "-Dsource=${PLANETCAPTURE_ASTAP_ROOT}"
                "-Ddest=$<TARGET_FILE_DIR:planetcapture>/astap"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/stage_astap.cmake"
        COMMENT "Staging the ASTAP CLI and its wide- and narrow-field databases"
        VERBATIM)
    add_dependencies(planetcapture planetcapture_astap_runtime)
endif()
