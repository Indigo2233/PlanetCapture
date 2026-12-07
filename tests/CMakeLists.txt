add_executable(planetcapture_tests
    test_main.cpp
)

target_link_libraries(planetcapture_tests
    PRIVATE
        planetcapture_core
        planetcapture_simulator
        planetcapture_ser
        planetcapture_automation
        planetcapture_processing
)

target_compile_features(planetcapture_tests PRIVATE cxx_std_20)
planetcapture_set_warnings(planetcapture_tests)

if(TARGET planetcapture_zwo)
    target_link_libraries(planetcapture_tests PRIVATE planetcapture_zwo)
    target_compile_definitions(planetcapture_tests PRIVATE PLANETCAPTURE_WITH_ZWO=1)
    get_target_property(_planetcapture_zwo_runtime
        planetcapture_zwo PLANETCAPTURE_ZWO_RUNTIME)
    add_custom_command(
        TARGET planetcapture_tests
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_zwo_runtime}"
                "$<TARGET_FILE_DIR:planetcapture_tests>"
        VERBATIM
    )
endif()

if(TARGET planetcapture_qhy)
    target_link_libraries(planetcapture_tests PRIVATE planetcapture_qhy)
    target_compile_definitions(planetcapture_tests PRIVATE PLANETCAPTURE_WITH_QHY=1)
    get_target_property(_planetcapture_qhy_runtime planetcapture_qhy PLANETCAPTURE_QHY_RUNTIME)
    add_custom_command(TARGET planetcapture_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_qhy_runtime}" "$<TARGET_FILE_DIR:planetcapture_tests>" VERBATIM)
endif()
if(TARGET planetcapture_touptek)
    target_link_libraries(planetcapture_tests PRIVATE planetcapture_touptek)
    target_compile_definitions(planetcapture_tests PRIVATE PLANETCAPTURE_WITH_TOUPTEK=1)
    get_target_property(_planetcapture_touptek_runtime planetcapture_touptek PLANETCAPTURE_TOUPTEK_RUNTIME)
    add_custom_command(TARGET planetcapture_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_touptek_runtime}" "$<TARGET_FILE_DIR:planetcapture_tests>" VERBATIM)
endif()

add_test(NAME planetcapture_tests COMMAND planetcapture_tests)

add_executable(planetcapture_sparse_match_tests sparse_match_test.cpp ../app/sparse_solver/match.cpp)
target_include_directories(planetcapture_sparse_match_tests PRIVATE ../app/sparse_solver)
target_compile_features(planetcapture_sparse_match_tests PRIVATE cxx_std_20)
add_test(NAME planetcapture_sparse_match_tests COMMAND planetcapture_sparse_match_tests)
add_executable(planetcapture_tuning_tests tuning_test.cpp)
target_link_libraries(planetcapture_tuning_tests PRIVATE planetcapture_core planetcapture_automation)
target_compile_features(planetcapture_tuning_tests PRIVATE cxx_std_20)
planetcapture_set_warnings(planetcapture_tuning_tests)
add_test(NAME planetcapture_tuning_tests COMMAND planetcapture_tuning_tests)

# Keep the producer/consumer shutdown path in the normal regression suite.  A
# short run is long enough to exercise queue saturation and, importantly, the
# final drain after the producer closes both channels.
if(TARGET planetcapture_stress)
    add_test(NAME planetcapture_stress_smoke COMMAND planetcapture_stress 2)
    set_tests_properties(planetcapture_stress_smoke PROPERTIES TIMEOUT 15)
endif()

if(Qt6_FOUND)
    add_executable(planetcapture_mosaic_pulse_tests mosaic_pulse_test.cpp)
    target_include_directories(planetcapture_mosaic_pulse_tests PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_mosaic_pulse_tests PRIVATE Qt6::Core)
    target_compile_features(planetcapture_mosaic_pulse_tests PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_mosaic_pulse_tests)
    add_custom_command(TARGET planetcapture_mosaic_pulse_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core>
            $<TARGET_FILE_DIR:planetcapture_mosaic_pulse_tests> VERBATIM)
    add_test(NAME planetcapture_mosaic_pulse_tests COMMAND planetcapture_mosaic_pulse_tests)
    add_executable(planetcapture_telescope_profile_tests
        telescope_profile_test.cpp
        ${PROJECT_SOURCE_DIR}/ui/telescope_profile_panel.cpp)
    target_include_directories(planetcapture_telescope_profile_tests PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_telescope_profile_tests PRIVATE Qt6::Widgets)
    target_compile_features(planetcapture_telescope_profile_tests PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_telescope_profile_tests)
    add_custom_command(TARGET planetcapture_telescope_profile_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Widgets>
            $<TARGET_FILE_DIR:planetcapture_telescope_profile_tests>
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:planetcapture_telescope_profile_tests>/platforms
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${Qt6_DIR}/../../../plugins/platforms/qoffscreen.dll"
            $<TARGET_FILE_DIR:planetcapture_telescope_profile_tests>/platforms VERBATIM)
    add_test(NAME planetcapture_telescope_profile_tests COMMAND planetcapture_telescope_profile_tests)
    set_tests_properties(planetcapture_telescope_profile_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 20)
    add_executable(planetcapture_quickstart_tests quickstart_scanner_test.cpp ${PROJECT_SOURCE_DIR}/quickstart/processing.cpp)
    target_link_libraries(planetcapture_quickstart_tests PRIVATE Qt6::Core)
    planetcapture_set_warnings(planetcapture_quickstart_tests)
    add_custom_command(TARGET planetcapture_quickstart_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE_DIR:planetcapture_quickstart_tests> VERBATIM)
    add_test(NAME planetcapture_quickstart_tests COMMAND planetcapture_quickstart_tests)
    add_executable(planetcapture_preview_acme_tests
        preview_acme_test.cpp
        ${PROJECT_SOURCE_DIR}/ui/preview_acme_client.cpp
        ${PROJECT_SOURCE_DIR}/ui/preview_acme_crypto.cpp
        ${PROJECT_SOURCE_DIR}/ui/preview_access_security.cpp
        ${PROJECT_SOURCE_DIR}/ui/preview_stream_panel.cpp)
    target_compile_definitions(planetcapture_preview_acme_tests PRIVATE PLANETCAPTURE_ACME_TESTING=1)
    target_include_directories(planetcapture_preview_acme_tests PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_preview_acme_tests PRIVATE planetcapture_core Qt6::Widgets Qt6::Network Qt6::Concurrent crypt32 bcrypt)
    target_compile_features(planetcapture_preview_acme_tests PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_preview_acme_tests)
    planetcapture_deploy_preview_tls(planetcapture_preview_acme_tests)
    add_custom_command(TARGET planetcapture_preview_acme_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui>
            $<TARGET_FILE:Qt6::Widgets> $<TARGET_FILE:Qt6::Network> $<TARGET_FILE:Qt6::Concurrent>
            $<TARGET_FILE_DIR:planetcapture_preview_acme_tests>
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:planetcapture_preview_acme_tests>/platforms
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${Qt6_DIR}/../../../plugins/platforms/qoffscreen.dll"
            $<TARGET_FILE_DIR:planetcapture_preview_acme_tests>/platforms VERBATIM)
    add_test(NAME planetcapture_preview_acme_tests COMMAND planetcapture_preview_acme_tests)
    set_tests_properties(planetcapture_preview_acme_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 90)
    add_executable(planetcapture_channel_preview_tests
        channel_preview_test.cpp
        ${PROJECT_SOURCE_DIR}/ui/filter_channel_panel.cpp
        ${PROJECT_SOURCE_DIR}/ui/solar_color_panel.cpp
        ${PROJECT_SOURCE_DIR}/ui/preview_stream_panel.cpp
        ${PROJECT_SOURCE_DIR}/ui/preview_access_security.cpp
        ${PROJECT_SOURCE_DIR}/ui/preview_acme_client.cpp
        ${PROJECT_SOURCE_DIR}/ui/preview_acme_crypto.cpp
        ${PROJECT_SOURCE_DIR}/ui/preview_widget.cpp
        ${PROJECT_SOURCE_DIR}/ui/tone_curve_panel.cpp
        ${PROJECT_SOURCE_DIR}/ui/lunar_feature_catalog.cpp
        ${PROJECT_SOURCE_DIR}/ui/lunar_reference_registration.cpp
        ${PROJECT_SOURCE_DIR}/ui/ascom_device_session.cpp
        ${PROJECT_SOURCE_DIR}/ui/ascom_operation_panel.cpp
        ${PROJECT_SOURCE_DIR}/ui/mount_target_catalog.cpp
        ${PROJECT_SOURCE_DIR}/ui/ascom_device_client.cpp
        ${PROJECT_SOURCE_DIR}/ui/phd2_protocol.cpp)
    target_include_directories(planetcapture_channel_preview_tests PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_channel_preview_tests PRIVATE
        planetcapture_core planetcapture_simulator planetcapture_automation
        planetcapture_processing Qt6::Widgets Qt6::Network Qt6::Concurrent)
    if(WIN32)
        target_link_libraries(planetcapture_channel_preview_tests PRIVATE ole32 oleaut32 advapi32 crypt32 bcrypt)
        planetcapture_deploy_preview_tls(planetcapture_channel_preview_tests)
    endif()
    target_compile_features(planetcapture_channel_preview_tests PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_channel_preview_tests)
    add_custom_command(TARGET planetcapture_channel_preview_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui>
            $<TARGET_FILE:Qt6::Widgets> $<TARGET_FILE:Qt6::Network>
            $<TARGET_FILE:Qt6::Concurrent>
            $<TARGET_FILE_DIR:planetcapture_channel_preview_tests>
        COMMAND ${CMAKE_COMMAND} -E make_directory
            $<TARGET_FILE_DIR:planetcapture_channel_preview_tests>/platforms
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${Qt6_DIR}/../../../plugins/platforms/qoffscreen.dll"
            $<TARGET_FILE_DIR:planetcapture_channel_preview_tests>/platforms
        VERBATIM)
    add_test(NAME planetcapture_channel_preview_tests COMMAND planetcapture_channel_preview_tests)
    set_tests_properties(planetcapture_channel_preview_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
    add_executable(planetcapture_lunar_reference_client_tests
        lunar_reference_client_test.cpp ${PROJECT_SOURCE_DIR}/ui/lunar_reference_client.cpp)
    target_include_directories(planetcapture_lunar_reference_client_tests PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_lunar_reference_client_tests PRIVATE planetcapture_core planetcapture_lunar_surface Qt6::Network Qt6::Gui)
    planetcapture_set_warnings(planetcapture_lunar_reference_client_tests)
    planetcapture_deploy_opencv(planetcapture_lunar_reference_client_tests)
    qt_add_resources(planetcapture_lunar_reference_client_tests "lunar_backup_test_data" PREFIX "/data"
        BASE "${PROJECT_SOURCE_DIR}/resources" FILES "${PROJECT_SOURCE_DIR}/resources/mooninfo_2026.json")
    add_custom_command(TARGET planetcapture_lunar_reference_client_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Network>
            $<TARGET_FILE_DIR:planetcapture_lunar_reference_client_tests> VERBATIM)
    add_test(NAME planetcapture_lunar_reference_client_tests COMMAND planetcapture_lunar_reference_client_tests)
    set_tests_properties(planetcapture_lunar_reference_client_tests PROPERTIES TIMEOUT 20)
    add_executable(planetcapture_lunar_surface_tests lunar_surface_matching_test.cpp)
    target_include_directories(planetcapture_lunar_surface_tests PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_lunar_surface_tests PRIVATE planetcapture_lunar_surface)
    planetcapture_set_warnings(planetcapture_lunar_surface_tests)
    planetcapture_deploy_opencv(planetcapture_lunar_surface_tests)
    add_test(NAME planetcapture_lunar_surface_tests COMMAND planetcapture_lunar_surface_tests)
    set_tests_properties(planetcapture_lunar_surface_tests PROPERTIES TIMEOUT 90)
    add_executable(planetcapture_planetary_analysis_tests planetary_analysis_test.cpp
        ${PROJECT_SOURCE_DIR}/ui/roi_overview.cpp)
    target_include_directories(planetcapture_planetary_analysis_tests PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_planetary_analysis_tests PRIVATE planetcapture_planetary_analysis Qt6::Widgets)
    planetcapture_set_warnings(planetcapture_planetary_analysis_tests)
    planetcapture_deploy_opencv(planetcapture_planetary_analysis_tests)
    add_custom_command(TARGET planetcapture_planetary_analysis_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Widgets>
            $<TARGET_FILE_DIR:planetcapture_planetary_analysis_tests>
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:planetcapture_planetary_analysis_tests>/platforms
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${Qt6_DIR}/../../../plugins/platforms/qoffscreen.dll"
            $<TARGET_FILE_DIR:planetcapture_planetary_analysis_tests>/platforms VERBATIM)
    add_test(NAME planetcapture_planetary_analysis_tests COMMAND planetcapture_planetary_analysis_tests)
    set_tests_properties(planetcapture_planetary_analysis_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 20)
    add_executable(planetcapture_lunar_feature_catalog_tests
        lunar_feature_catalog_test.cpp
        ${PROJECT_SOURCE_DIR}/ui/lunar_feature_catalog.cpp
    )
    target_include_directories(planetcapture_lunar_feature_catalog_tests
        PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_lunar_feature_catalog_tests PRIVATE Qt6::Gui)
    target_compile_features(planetcapture_lunar_feature_catalog_tests PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_lunar_feature_catalog_tests)
    qt_add_resources(planetcapture_lunar_feature_catalog_tests
        "lunar_feature_catalog_test_data"
        PREFIX "/data"
        BASE "${PROJECT_SOURCE_DIR}/resources"
        FILES "${PROJECT_SOURCE_DIR}/resources/lunar_features.json"
    )
    add_test(NAME planetcapture_lunar_feature_catalog_tests
             COMMAND planetcapture_lunar_feature_catalog_tests)

    add_executable(planetcapture_lunar_reference_registration_tests
        lunar_reference_registration_test.cpp
        ${PROJECT_SOURCE_DIR}/ui/lunar_reference_registration.cpp
    )
    target_include_directories(planetcapture_lunar_reference_registration_tests
        PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_lunar_reference_registration_tests
        PRIVATE Qt6::Gui)
    target_compile_features(planetcapture_lunar_reference_registration_tests
        PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_lunar_reference_registration_tests)
    add_custom_command(
        TARGET planetcapture_lunar_reference_registration_tests
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE:Qt6::Gui>
                $<TARGET_FILE_DIR:planetcapture_lunar_reference_registration_tests>
        VERBATIM
    )
    add_test(NAME planetcapture_lunar_reference_registration_tests
             COMMAND planetcapture_lunar_reference_registration_tests)

    add_executable(planetcapture_lunar_reference_live_diagnostic
        lunar_reference_live_diagnostic.cpp
        ${PROJECT_SOURCE_DIR}/ui/lunar_reference_registration.cpp
    )
    target_include_directories(planetcapture_lunar_reference_live_diagnostic
        PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_lunar_reference_live_diagnostic
        PRIVATE planetcapture_core Qt6::Gui planetcapture_lunar_surface)
    planetcapture_deploy_opencv(planetcapture_lunar_reference_live_diagnostic)
    target_compile_features(planetcapture_lunar_reference_live_diagnostic
        PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_lunar_reference_live_diagnostic)
    add_custom_command(
        TARGET planetcapture_lunar_reference_live_diagnostic
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE:Qt6::Gui>
                $<TARGET_FILE_DIR:planetcapture_lunar_reference_live_diagnostic>
        VERBATIM
    )

    add_executable(planetcapture_mosaic_registration_tests
        mosaic_registration_test.cpp
        ${PROJECT_SOURCE_DIR}/ui/mosaic_registration.cpp
    )
    target_include_directories(planetcapture_mosaic_registration_tests
        PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_mosaic_registration_tests PRIVATE Qt6::Gui)
    target_compile_features(planetcapture_mosaic_registration_tests PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_mosaic_registration_tests)
    add_custom_command(
        TARGET planetcapture_mosaic_registration_tests
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE:Qt6::Gui>
                $<TARGET_FILE_DIR:planetcapture_mosaic_registration_tests>
        VERBATIM
    )
    add_test(NAME planetcapture_mosaic_registration_tests
             COMMAND planetcapture_mosaic_registration_tests)

    add_executable(planetcapture_mosaic_workflow_tests
        mosaic_workflow_test.cpp
        ${PROJECT_SOURCE_DIR}/ui/mosaic_capture_panel.cpp
        ${PROJECT_SOURCE_DIR}/ui/mosaic_registration.cpp
    )
    target_include_directories(planetcapture_mosaic_workflow_tests
        PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_mosaic_workflow_tests
        PRIVATE planetcapture_processing Qt6::Widgets)
    target_compile_features(planetcapture_mosaic_workflow_tests PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_mosaic_workflow_tests)
    add_custom_command(TARGET planetcapture_mosaic_workflow_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE:Qt6::Gui>
                $<TARGET_FILE:Qt6::Widgets>
                $<TARGET_FILE_DIR:planetcapture_mosaic_workflow_tests>
        COMMAND ${CMAKE_COMMAND} -E make_directory
                $<TARGET_FILE_DIR:planetcapture_mosaic_workflow_tests>/platforms
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${Qt6_DIR}/../../../plugins/platforms/qoffscreen.dll"
                $<TARGET_FILE_DIR:planetcapture_mosaic_workflow_tests>/platforms
        VERBATIM)
    add_test(NAME planetcapture_mosaic_workflow_tests
             COMMAND planetcapture_mosaic_workflow_tests)
    set_tests_properties(planetcapture_mosaic_workflow_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 40)

    add_executable(planetcapture_mosaic_ser_diagnostic
        mosaic_ser_diagnostic.cpp
        ${PROJECT_SOURCE_DIR}/ui/mosaic_registration.cpp
    )
    target_include_directories(planetcapture_mosaic_ser_diagnostic
        PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_mosaic_ser_diagnostic PRIVATE Qt6::Gui)
    target_compile_features(planetcapture_mosaic_ser_diagnostic PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_mosaic_ser_diagnostic)
    add_custom_command(
        TARGET planetcapture_mosaic_ser_diagnostic POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE:Qt6::Gui>
                $<TARGET_FILE_DIR:planetcapture_mosaic_ser_diagnostic>
        VERBATIM
    )

    add_executable(planetcapture_phd2_tests
        phd2_protocol_test.cpp
        ${PROJECT_SOURCE_DIR}/ui/phd2_protocol.cpp
    )
    target_include_directories(planetcapture_phd2_tests
        PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_phd2_tests PRIVATE Qt6::Core)
    target_compile_features(planetcapture_phd2_tests PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_phd2_tests)
    add_custom_command(
        TARGET planetcapture_phd2_tests
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE_DIR:planetcapture_phd2_tests>
        VERBATIM
    )
    add_test(NAME planetcapture_phd2_tests COMMAND planetcapture_phd2_tests)

    add_executable(planetcapture_horizons_parser_tests
        horizons_parser_test.cpp
        ${PROJECT_SOURCE_DIR}/ui/horizons_parser.cpp
    )
    target_include_directories(planetcapture_horizons_parser_tests
        PRIVATE ${PROJECT_SOURCE_DIR}/ui)
    target_link_libraries(planetcapture_horizons_parser_tests PRIVATE Qt6::Core)
    target_compile_features(planetcapture_horizons_parser_tests PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_horizons_parser_tests)
    add_custom_command(
        TARGET planetcapture_horizons_parser_tests
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE_DIR:planetcapture_horizons_parser_tests>
        VERBATIM
    )
    add_test(NAME planetcapture_horizons_parser_tests
             COMMAND planetcapture_horizons_parser_tests)
endif()
