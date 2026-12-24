cmake_minimum_required(VERSION 3.20)
project(OmniPayWorkspace VERSION 2.4.0 LANGUAGES CXX)

enable_testing()

add_subdirectory(core-cpp)

find_package(Python3 COMPONENTS Interpreter)
if(NOT Python3_FOUND)
    message(WARNING "Python 3 was not found, so the benchmark and the tests for its report are left out")
    return()
endif()

set(REPORT_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/scripts/run_benchmarks.py")

# cmake --build build --config Release --target benchmark
add_custom_target(benchmark
    COMMAND Python3::Interpreter "${REPORT_SCRIPT}" "${CMAKE_CURRENT_BINARY_DIR}/benchmark_report.csv"
            --measure $<TARGET_FILE:omnipay_benchmarks>
    DEPENDS omnipay_benchmarks
    USES_TERMINAL)

# A very short benchmark. It proves that everything works together. Its numbers mean nothing.
add_test(NAME benchmark_smoke
         COMMAND Python3::Interpreter "${REPORT_SCRIPT}" "${CMAKE_CURRENT_BINARY_DIR}/smoke_report.csv"
                 --measure $<TARGET_FILE:omnipay_benchmarks> --seconds 0.01 --batch 500)

add_test(NAME report_script_tests
         COMMAND Python3::Interpreter -m unittest discover -s "${CMAKE_CURRENT_SOURCE_DIR}/scripts")

# Fails when a result in the README was changed by hand.
add_test(NAME readme_matches_reports COMMAND Python3::Interpreter "${REPORT_SCRIPT}" --check-readme)
