add_executable(planetcapture_sparse_solver
    sparse_solver/main.cpp
    sparse_solver/image.cpp
    sparse_solver/catalog.cpp
    sparse_solver/match.cpp
)
target_compile_features(planetcapture_sparse_solver PRIVATE cxx_std_20)
if(MSVC)
    set_property(TARGET planetcapture_sparse_solver PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
install(TARGETS planetcapture_sparse_solver RUNTIME DESTINATION bin)

add_executable(planetcapture_cli
    cli_main.cpp
)

target_link_libraries(planetcapture_cli
    PRIVATE
        planetcapture_core
        planetcapture_simulator
        planetcapture_ser
)

target_compile_features(planetcapture_cli PRIVATE cxx_std_20)
planetcapture_set_warnings(planetcapture_cli)

add_executable(planetcapture_ser_repair
    ser_repair_main.cpp
)

add_executable(planetcapture_stress
    stress_main.cpp
)
target_link_libraries(planetcapture_stress
    PRIVATE
        planetcapture_core
        planetcapture_simulator
)
target_compile_features(planetcapture_stress PRIVATE cxx_std_20)
planetcapture_set_warnings(planetcapture_stress)

install(TARGETS planetcapture_cli planetcapture_ser_repair planetcapture_stress
        RUNTIME DESTINATION tools)

if(TARGET planetcapture_qhy OR TARGET planetcapture_touptek)
    add_executable(planetcapture_camera_probe camera_probe.cpp)
    target_link_libraries(planetcapture_camera_probe PRIVATE planetcapture_core planetcapture_ser)
    if(TARGET planetcapture_qhy)
        target_link_libraries(planetcapture_camera_probe PRIVATE planetcapture_qhy)
        target_compile_definitions(planetcapture_camera_probe PRIVATE PLANETCAPTURE_WITH_QHY=1)
        get_target_property(_qhy_probe_runtimes planetcapture_qhy PLANETCAPTURE_QHY_RUNTIME_FILES)
        foreach(_qhy_probe_runtime IN LISTS _qhy_probe_runtimes)
            add_custom_command(TARGET planetcapture_camera_probe POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_qhy_probe_runtime}" "$<TARGET_FILE_DIR:planetcapture_camera_probe>" VERBATIM)
        endforeach()
        add_custom_command(TARGET planetcapture_camera_probe POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${PLANETCAPTURE_QHY_SDK_ROOT}/x64/qhyccd.ini"
                    "$<TARGET_FILE_DIR:planetcapture_camera_probe>" VERBATIM)
    endif()
    if(TARGET planetcapture_touptek)
        target_link_libraries(planetcapture_camera_probe PRIVATE planetcapture_touptek)
        target_compile_definitions(planetcapture_camera_probe PRIVATE PLANETCAPTURE_WITH_TOUPTEK=1)
        get_target_property(_touptek_probe_runtime planetcapture_touptek PLANETCAPTURE_TOUPTEK_RUNTIME)
        add_custom_command(TARGET planetcapture_camera_probe POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_touptek_probe_runtime}" "$<TARGET_FILE_DIR:planetcapture_camera_probe>" VERBATIM)
    endif()
    target_compile_features(planetcapture_camera_probe PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_camera_probe)
    install(TARGETS planetcapture_camera_probe RUNTIME DESTINATION tools)
    if(TARGET planetcapture_qhy)
        install(FILES ${_qhy_probe_runtimes}
                      "${PLANETCAPTURE_QHY_SDK_ROOT}/x64/qhyccd.ini"
                DESTINATION tools)
    endif()
    if(TARGET planetcapture_touptek)
        install(FILES "${_touptek_probe_runtime}" DESTINATION tools)
    endif()
endif()

if(TARGET planetcapture_zwo)
    add_executable(planetcapture_zwo_smoke
        zwo_hardware_smoke.cpp
    )
    target_link_libraries(planetcapture_zwo_smoke
        PRIVATE
            planetcapture_zwo
            planetcapture_ser
    )
    target_compile_features(planetcapture_zwo_smoke PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_zwo_smoke)
    get_target_property(_planetcapture_zwo_runtime
        planetcapture_zwo PLANETCAPTURE_ZWO_RUNTIME)
    add_custom_command(
        TARGET planetcapture_zwo_smoke
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_zwo_runtime}"
                "$<TARGET_FILE_DIR:planetcapture_zwo_smoke>"
        VERBATIM
    )
    install(TARGETS planetcapture_zwo_smoke RUNTIME DESTINATION tools)

    add_executable(planetcapture_zwo_matrix
        zwo_hardware_matrix.cpp
    )
    target_link_libraries(planetcapture_zwo_matrix
        PRIVATE
            planetcapture_zwo
            planetcapture_ser
    )
    target_compile_features(planetcapture_zwo_matrix PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_zwo_matrix)
    add_custom_command(
        TARGET planetcapture_zwo_matrix
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_zwo_runtime}"
                "$<TARGET_FILE_DIR:planetcapture_zwo_matrix>"
        VERBATIM
    )
    install(TARGETS planetcapture_zwo_matrix RUNTIME DESTINATION tools)

    add_executable(planetcapture_zwo_endurance
        zwo_hardware_endurance.cpp
    )
    target_link_libraries(planetcapture_zwo_endurance
        PRIVATE
            planetcapture_zwo
    )
    target_compile_features(planetcapture_zwo_endurance PRIVATE cxx_std_20)
    planetcapture_set_warnings(planetcapture_zwo_endurance)
    add_custom_command(
        TARGET planetcapture_zwo_endurance
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_planetcapture_zwo_runtime}"
                "$<TARGET_FILE_DIR:planetcapture_zwo_endurance>"
        VERBATIM
    )
    install(TARGETS planetcapture_zwo_endurance RUNTIME DESTINATION tools)
    install(FILES "${_planetcapture_zwo_runtime}" DESTINATION tools)
endif()

target_link_libraries(planetcapture_ser_repair PRIVATE planetcapture_ser)
target_compile_features(planetcapture_ser_repair PRIVATE cxx_std_20)
planetcapture_set_warnings(planetcapture_ser_repair)
