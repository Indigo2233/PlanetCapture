qt_add_executable(planetcapture_quickstart main.cpp processing.cpp processing.hpp)
qt_add_resources(planetcapture_quickstart "quickstart_defaults" PREFIX "/quickstart" FILES as4_defaults.as3)
target_link_libraries(planetcapture_quickstart PRIVATE Qt6::Widgets Qt6::Network Qt6::Concurrent)
planetcapture_set_warnings(planetcapture_quickstart)
set_target_properties(planetcapture_quickstart PROPERTIES WIN32_EXECUTABLE TRUE)
add_custom_command(TARGET planetcapture_quickstart POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui>
        $<TARGET_FILE:Qt6::Widgets> $<TARGET_FILE:Qt6::Network> $<TARGET_FILE:Qt6::Concurrent>
        $<TARGET_FILE_DIR:planetcapture_quickstart>
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:planetcapture_quickstart>/platforms
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${Qt6_DIR}/../../../plugins/platforms/qoffscreen.dll"
        "${Qt6_DIR}/../../../plugins/platforms/qwindows.dll"
        $<TARGET_FILE_DIR:planetcapture_quickstart>/platforms VERBATIM)
install(TARGETS planetcapture_quickstart RUNTIME DESTINATION bin)
install(FILES START_QUICKSTART.cmd DESTINATION . RENAME "启动快速处理中心.cmd")
install(FILES START_CAPTURE.cmd DESTINATION . RENAME "启动观测工作台.cmd")
install(FILES "启动说明.txt" DESTINATION .)
