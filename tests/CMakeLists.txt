include(FetchContent)

FetchContent_Declare(Catch2
    URL https://github.com/catchorg/Catch2/archive/refs/tags/v3.5.4.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(Catch2)

add_executable(tob_tests
    test_moddb.cpp
    test_calc.cpp
    test_parser.cpp
    test_build.cpp
    test_upgrades.cpp
    no_dialogs.cpp
)
target_link_libraries(tob_tests PRIVATE tob_engine Catch2::Catch2WithMain)
target_compile_definitions(tob_tests PRIVATE TOB_DATA_DIR="${CMAKE_SOURCE_DIR}/data")

include(${catch2_SOURCE_DIR}/extras/Catch.cmake)
catch_discover_tests(tob_tests)

# Every build's main skill DPS against its pinned value (tests/dps_baselines.json), one test per build so they run in
# parallel. A build with no pinned value is skipped. Re-pin only when a DPS change is meant:
#   tob_coverage data --pin-dps tests/dps_baselines.json
file(GLOB TOB_BUILD_FILES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/data/builds/*.json")
foreach(build ${TOB_BUILD_FILES})
    get_filename_component(name ${build} NAME_WE)
    add_test(NAME "DPS pinned: ${name}"
             COMMAND tob_coverage "${CMAKE_SOURCE_DIR}/data" --check-dps "${build}" "${CMAKE_CURRENT_SOURCE_DIR}/dps_baselines.json")
    set_tests_properties("DPS pinned: ${name}" PROPERTIES SKIP_RETURN_CODE 77 LABELS dps)
endforeach()
