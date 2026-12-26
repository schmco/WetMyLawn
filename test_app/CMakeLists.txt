set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../components")
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/../sdkconfig.defaults;sdkconfig.defaults")

file(GLOB test_dirs LIST_DIRECTORIES true "${CMAKE_CURRENT_LIST_DIR}/../components/*/test")
foreach(dir ${test_dirs})
    get_filename_component(comp_dir "${dir}" DIRECTORY)
    get_filename_component(comp "${comp_dir}" NAME)
    list(APPEND TEST_COMPONENTS ${comp})
endforeach()