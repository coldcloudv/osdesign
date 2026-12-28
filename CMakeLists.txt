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
add_library(engine engine/vm.cpp engine/snapshot.cpp)
target_include_directories(engine PUBLIC engine)
target_compile_features(engine PUBLIC cxx_std_17)
if(MSVC)
  add_compile_options(/utf-8)
  target_compile_options(engine PRIVATE /utf-8)
endif()
enable_testing()
add_executable(check_vm tests/check.cpp)
target_link_libraries(check_vm PRIVATE engine)
add_test(NAME paging COMMAND check_vm)
if(WIN32)
  add_executable(PagingLab WIN32 ui/main.cpp)
  target_link_libraries(PagingLab PRIVATE engine comdlg32 gdi32)
  if(MINGW)
    target_link_options(PagingLab PRIVATE -static)
  endif()
endif()
