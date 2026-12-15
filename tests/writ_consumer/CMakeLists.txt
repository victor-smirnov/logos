# ADR 0062 R8: an out-of-tree consumer of Writ/C++, linked the way Memoria/C++ will
# link it — find_package(LogosWrit) from a Logos build tree or an install prefix.
cmake_minimum_required(VERSION 3.24)
project(writ_consumer CXX)
find_package(LogosWrit CONFIG REQUIRED)
add_executable(writ_consumer main.cpp)
target_link_libraries(writ_consumer PRIVATE Logos::writ)
