add_library(planetcapture_processing STATIC
    src/calibration.cpp
    src/live_stack.cpp
    src/mosaic_planner.cpp
    src/plate_solver.cpp
)

target_include_directories(planetcapture_processing
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(planetcapture_processing PUBLIC planetcapture_core)
target_compile_features(planetcapture_processing PUBLIC cxx_std_20)
planetcapture_set_warnings(planetcapture_processing)
