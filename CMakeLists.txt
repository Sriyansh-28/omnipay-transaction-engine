cmake_minimum_required(VERSION 3.16)
project(OmniPayWorkspace VERSION 2.4.0 LANGUAGES CXX)

enable_testing()

add_subdirectory(core-cpp)

# cmake --build build --config Release --target benchmark
add_custom_target(benchmark
    COMMAND omnipay_benchmarks --output "${CMAKE_CURRENT_SOURCE_DIR}/benchmark_report.csv"
    USES_TERMINAL)

# A very short benchmark run. It proves that the program works, its numbers mean nothing.
set(SMOKE_REPORT "${CMAKE_CURRENT_BINARY_DIR}/smoke_report.csv")
add_test(NAME benchmark_smoke COMMAND omnipay_benchmarks --runs 5 --seconds 0.01 --batch 500 --output "${SMOKE_REPORT}")
set_tests_properties(benchmark_smoke PROPERTIES FIXTURES_SETUP smoke_report)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    set(REPORT_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/scripts/run_benchmarks.py")

    add_test(NAME benchmark_smoke_report COMMAND Python3::Interpreter "${REPORT_SCRIPT}" "${SMOKE_REPORT}")
    set_tests_properties(benchmark_smoke_report PROPERTIES FIXTURES_REQUIRED smoke_report)

    add_test(NAME report_script_tests
             COMMAND Python3::Interpreter -m unittest discover -s "${CMAKE_CURRENT_SOURCE_DIR}/scripts")
else()
    message(WARNING "Python 3 was not found, so the tests for the benchmark report and the README are left out")
endif()
