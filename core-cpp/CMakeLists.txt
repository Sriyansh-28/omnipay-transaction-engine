cmake_minimum_required(VERSION 3.20)
project(OmniPayCore VERSION 2.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The benchmark is only worth running with optimization on, so make that the default.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

if(MSVC)
    add_compile_options(/W4 /permissive-)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(Threads REQUIRED)

# Core static library
set(CORE_SOURCES
    src/money.cpp
    src/instrument/IPaymentInstrument.cpp
    src/instrument/CreditCardPayment.cpp
    src/instrument/DebitCardPayment.cpp
    src/instrument/NFCTokenPayment.cpp
    src/instrument/QRWalletPayment.cpp
    src/instrument/PaymentInstrumentFactory.cpp
    src/risk/VelocityCheckStrategy.cpp
    src/risk/GeoAnomalyStrategy.cpp
    src/risk/CompositeRiskStrategy.cpp
    src/observer/AuditLoggingObserver.cpp
    src/observer/LatencyTelemetryObserver.cpp
    src/observer/AlertDispatchObserver.cpp
    src/concurrency/TransactionProcessorPool.cpp
    src/engine/TransactionEngine.cpp
)

add_library(omnipay_core STATIC ${CORE_SOURCES})
target_include_directories(omnipay_core PUBLIC include)
target_link_libraries(omnipay_core PUBLIC Threads::Threads)

# Unit test binary
add_executable(omnipay_tests tests/test_main.cpp)
target_link_libraries(omnipay_tests PRIVATE omnipay_core)

enable_testing()
add_test(NAME unit_tests COMMAND omnipay_tests)

# Benchmark binary
add_executable(omnipay_benchmarks benchmarks/benchmark_suite.cpp)
target_link_libraries(omnipay_benchmarks PRIVATE omnipay_core)

if(WIN32)
    target_link_libraries(omnipay_benchmarks PRIVATE psapi advapi32)
endif()
