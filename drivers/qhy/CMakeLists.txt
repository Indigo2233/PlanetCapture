set(_planetcapture_qhy_header "${PLANETCAPTURE_QHY_SDK_ROOT}/include/qhyccd.h")
set(_planetcapture_qhy_library "${PLANETCAPTURE_QHY_SDK_ROOT}/x64/qhyccd.lib")
set(_planetcapture_qhy_runtime "${PLANETCAPTURE_QHY_SDK_ROOT}/x64/qhyccd.dll")
file(GLOB _planetcapture_qhy_runtime_files CONFIGURE_DEPENDS
    "${PLANETCAPTURE_QHY_SDK_ROOT}/x64/*.dll")

if(NOT WIN32)
    message(STATUS "QHYCCD driver is currently enabled only for Windows")
elseif(NOT EXISTS "${_planetcapture_qhy_header}" OR
       NOT EXISTS "${_planetcapture_qhy_library}" OR
       NOT EXISTS "${_planetcapture_qhy_runtime}")
    message(STATUS "QHYCCD SDK not found at ${PLANETCAPTURE_QHY_SDK_ROOT}; driver skipped")
else()
    add_library(planetcapture_qhy STATIC src/qhy_camera_driver.cpp)
    target_include_directories(planetcapture_qhy
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(planetcapture_qhy
        PUBLIC planetcapture_core
        PRIVATE "${_planetcapture_qhy_library}")
    target_compile_features(planetcapture_qhy PUBLIC cxx_std_20)
    planetcapture_set_warnings(planetcapture_qhy)
    set_property(TARGET planetcapture_qhy PROPERTY
        PLANETCAPTURE_QHY_RUNTIME "${_planetcapture_qhy_runtime}")
    set_property(TARGET planetcapture_qhy PROPERTY
        PLANETCAPTURE_QHY_RUNTIME_FILES "${_planetcapture_qhy_runtime_files}")
    message(STATUS "QHYCCD camera support enabled")
endif()
