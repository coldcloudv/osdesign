cmake_minimum_required(VERSION 3.16)
project(paged_vm LANGUAGES C CXX)

add_library(core STATIC core.c core.h)
set_target_properties(core PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
    PREFIX ""
    SUFFIX ".lib"
    ARCHIVE_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_SOURCE_DIR}/target/lib>"
)

add_executable(vm demo.cpp storage.cpp)
set_target_properties(vm PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_SOURCE_DIR}/target/bin>"
)
add_dependencies(vm core)
target_link_libraries(vm PRIVATE core)

if(MINGW)
    target_link_options(vm PRIVATE -static-libgcc -static-libstdc++)
endif()
