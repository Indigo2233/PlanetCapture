set(_planetcapture_zwo_header "${PLANETCAPTURE_ZWO_SDK_ROOT}/include/ASICamera2.h")
set(_planetcapture_zwo_library "${PLANETCAPTURE_ZWO_SDK_ROOT}/lib/x64/ASICamera2.lib")
set(_planetcapture_zwo_runtime "${PLANETCAPTURE_ZWO_SDK_ROOT}/lib/x64/ASICamera2.dll")

if(NOT WIN32)
    message(STATUS "ZWO ASI driver is currently enabled only for Windows")
elseif(NOT EXISTS "${_planetcapture_zwo_header}" OR
       NOT EXISTS "${_planetcapture_zwo_library}" OR
       NOT EXISTS "${_planetcapture_zwo_runtime}")
    message(STATUS "ZWO ASI SDK not found at ${PLANETCAPTURE_ZWO_SDK_ROOT}; driver skipped")
else()
    add_library(planetcapture_zwo STATIC
        src/zwo_camera_driver.cpp
    )

    target_include_directories(planetcapture_zwo
        PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/include
        PRIVATE
            "${PLANETCAPTURE_ZWO_SDK_ROOT}/include"
    )

    target_link_libraries(planetcapture_zwo
        PUBLIC planetcapture_core
        PRIVATE "${_planetcapture_zwo_library}"
    )
    target_compile_features(planetcapture_zwo PUBLIC cxx_std_20)
    planetcapture_set_warnings(planetcapture_zwo)

    set_property(TARGET planetcapture_zwo PROPERTY
        PLANETCAPTURE_ZWO_RUNTIME "${_planetcapture_zwo_runtime}")
    message(STATUS "ZWO ASI camera support enabled")
endif()
