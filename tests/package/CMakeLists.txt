cmake_minimum_required(VERSION 3.16)
project(openkv_consumer LANGUAGES C CXX)

find_package(openkv 1.0 CONFIG REQUIRED)

add_executable(openkv_c_consumer main.c)
target_compile_features(openkv_c_consumer PRIVATE c_std_11)
target_link_libraries(openkv_c_consumer PRIVATE openkv::openkv)

add_executable(openkv_cpp_consumer main.cpp)
target_compile_features(openkv_cpp_consumer PRIVATE cxx_std_11)
target_link_libraries(openkv_cpp_consumer PRIVATE openkv::openkv)
