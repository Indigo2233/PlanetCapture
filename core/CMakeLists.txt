add_library(planetcapture_core STATIC
    src/auto_exposure.cpp
    src/capture_profile.cpp
    src/device_state_machine.cpp
    src/driver_registry.cpp
    src/frame_buffer_pool.cpp
    src/frame_analyzer.cpp
    src/frame_pipeline.cpp
    src/multi_camera_sync.cpp
    src/network_device_policy.cpp
    src/observing_assistant.cpp
    src/raw_bayer_balance.cpp
    src/scientific_tools.cpp
    src/storage_benchmark.cpp
    src/storage_preflight.cpp
    src/time_source.cpp
    src/logging.cpp
)

configure_file(
    include/planetcapture/core/version.hpp.in
    ${CMAKE_CURRENT_BINARY_DIR}/generated/planetcapture/core/version.hpp
    @ONLY
)

target_include_directories(planetcapture_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/generated
)

target_compile_features(planetcapture_core PUBLIC cxx_std_20)
planetcapture_set_warnings(planetcapture_core)
