cmake_minimum_required(VERSION 3.14)
project(OmniPayWorkspace VERSION 2.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

enable_testing()

add_subdirectory(core-cpp)
