include(FetchContent)

FetchContent_Declare(Catch2
    URL https://github.com/catchorg/Catch2/archive/refs/tags/v3.5.4.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(Catch2)

# The tests' own code is built without inlining in Release (/Ob0): the build tests, then one file, compiled in 12 s
# instead of 23 s, and the test run takes about 1.3 s longer (6.7 s against 5.4 s; /Od compiles in 10 s but runs 8 s).
# The engine they call keeps /Ob2 (it is built in engine/; Catch2 above keeps its flags too). Directory-scoped, so only
# the targets below take it.
if(MSVC)
    string(REPLACE "/Ob2" "/Ob0" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
endif()

# The build tests are one file per area (test_build_*.cpp; whole builds in test_build.cpp), with their helpers in
# build_fixtures.cpp: a change to one area recompiles only its file, and the files compile in parallel.
add_executable(tob_tests
    test_moddb.cpp
    test_calc.cpp
    test_parser.cpp
    test_parser_golden.cpp
    build_fixtures.h
    build_fixtures.cpp
    test_build.cpp
    test_build_boards.cpp
    test_build_attacks.cpp
    test_build_skills.cpp
    test_build_ailments.cpp
    test_build_buffs.cpp
    test_build_damage.cpp
    test_build_defences.cpp
    test_build_heroes.cpp
    test_build_minions.cpp
    test_build_legendaries.cpp
    test_build_rulings.cpp
    test_build_dummy.cpp
    test_upgrades.cpp
    test_loadouts.cpp
    no_dialogs.cpp
)
target_link_libraries(tob_tests PRIVATE tob_engine Catch2::Catch2WithMain)
target_compile_definitions(tob_tests PRIVATE TOB_DATA_DIR="${CMAKE_SOURCE_DIR}/data")
# The test files all include the same big headers: those are compiled once, into a precompiled header, instead of in
# every file (a test file then compiles in ~2 s instead of ~4.5 s). Not the engine's own headers: they change often,
# and every change would rebuild it.
target_precompile_headers(tob_tests PRIVATE
    <catch2/catch_approx.hpp> <catch2/catch_test_macros.hpp> <nlohmann/json.hpp>
    <algorithm> <cmath> <format> <fstream> <map> <memory> <set> <string> <string_view> <vector>)
set_source_files_properties(no_dialogs.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
# The build tests held more sections than MSVC's default object format allows while they were one file; kept so a
# growing file never hits the limit.
if(MSVC)
    target_compile_options(tob_tests PRIVATE /bigobj)
endif()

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
