add_library(planetcapture_ser STATIC
    src/avi_writer.cpp
    src/fits_sequence_writer.cpp
    src/ser_recovery.cpp
    src/ser_writer.cpp
)

target_include_directories(planetcapture_ser
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(planetcapture_ser PUBLIC planetcapture_core)

target_compile_features(planetcapture_ser PUBLIC cxx_std_20)
planetcapture_set_warnings(planetcapture_ser)
