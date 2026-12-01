add_library(planetcapture_simulator STATIC
    src/simulator_camera_driver.cpp
)

target_include_directories(planetcapture_simulator
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(planetcapture_simulator PUBLIC planetcapture_core)
target_compile_features(planetcapture_simulator PUBLIC cxx_std_20)
planetcapture_set_warnings(planetcapture_simulator)

