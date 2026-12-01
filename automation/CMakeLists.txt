add_library(planetcapture_automation STATIC
    src/device_action_state.cpp
    src/autofocus.cpp
    src/observation_scheduler.cpp
    src/peripheral_devices.cpp
    src/power_telemetry.cpp
    src/safety_interlock.cpp
    src/guiding_controller.cpp
    src/sequence_engine.cpp
    src/sequence_script.cpp
    src/sequence_blocks.cpp
)

target_include_directories(planetcapture_automation
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(planetcapture_automation PUBLIC cxx_std_20)
planetcapture_set_warnings(planetcapture_automation)
