cmake_minimum_required(VERSION 3.16)
project(paged_vm LANGUAGES C CXX)

add_executable(vm core.c demo.cpp storage.cpp)
set_target_properties(vm PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO
)
