# ADR 0062 R8: Writ/C++ as an installed library shipped with logosc (User),
# found by Memoria/C++'s build from a Logos BUILD tree or an install prefix.
#
#   find_package(LogosWrit CONFIG REQUIRED)   # LogosWrit_DIR = <logos-build>  or
#                                             # CMAKE_PREFIX_PATH = <prefix>/lib/logos/<SLOT>
#   target_link_libraries(app PRIVATE Logos::writ)
#
# Logos::writ is liblogos-writ.so: the logos_writ, logos_writ_trama (ADR 0062 R10) and logos_verification objects
# (Writ/C++ has no other dependency than libdl), soname by the ABI version
# (0.<minor>: pre-1.0 every minor bump may break, see abi-check). Public headers:
# include/logos/writ/* and the two logos/core headers they include. Installed into
# the slot tree beside logosc, component `writ`.

set_target_properties(logos_writ logos_verification PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(logos_writ_shared SHARED $<TARGET_OBJECTS:logos_writ> $<TARGET_OBJECTS:logos_writ_trama> $<TARGET_OBJECTS:logos_verification>)
set_target_properties(logos_writ_shared PROPERTIES
    OUTPUT_NAME logos-writ
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    EXPORT_NAME writ
    LIBRARY_OUTPUT_DIRECTORY ${LOGOS_BUILD_LIB_DIR}/writ)
target_compile_features(logos_writ_shared INTERFACE cxx_std_23)
target_link_libraries(logos_writ_shared PRIVATE ${CMAKE_DL_LIBS})
target_include_directories(logos_writ_shared INTERFACE
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>)     # installed: INCLUDES DESTINATION below
add_library(Logos::writ ALIAS logos_writ_shared)

set(LOGOS_WRIT_CMAKEDIR ${LOGOS_TREE_RELDIR}/lib/cmake/LogosWrit)
install(TARGETS logos_writ_shared EXPORT LogosWritTargets COMPONENT writ
    LIBRARY DESTINATION ${LOGOS_TREE_RELDIR}/lib
    INCLUDES DESTINATION ${LOGOS_TREE_RELDIR}/include)
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/logos/writ DESTINATION ${LOGOS_TREE_RELDIR}/include/logos
    COMPONENT writ FILES_MATCHING PATTERN "*.hpp")
install(FILES ${CMAKE_SOURCE_DIR}/include/logos/core/expected.hpp ${CMAKE_SOURCE_DIR}/include/logos/core/err.hpp
    ${CMAKE_SOURCE_DIR}/include/logos/core/named_code.hpp
    DESTINATION ${LOGOS_TREE_RELDIR}/include/logos/core COMPONENT writ)
# ADR 0062 R12: peg_gen_cpp ships with Writ/C++ (Memoria generates its parsers with
# it), with the headers its generated parsers include beyond logos/writ.
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/logos/verification DESTINATION ${LOGOS_TREE_RELDIR}/include/logos
    COMPONENT writ FILES_MATCHING PATTERN "*.hpp")
install(TARGETS peg_gen_cpp RUNTIME DESTINATION ${LOGOS_TREE_RELDIR}/bin COMPONENT writ)
# ADR 0064 I4: the runtime of the C++ code `logos-idl --cxx` generates (header-only,
# over Writ/C++): a client of a Logos interface links Writ/C++ and nothing else.
install(DIRECTORY ${CMAKE_SOURCE_DIR}/include/logos/idl DESTINATION ${LOGOS_TREE_RELDIR}/include/logos
    COMPONENT writ FILES_MATCHING PATTERN "*.hpp")
install(EXPORT LogosWritTargets NAMESPACE Logos:: DESTINATION ${LOGOS_WRIT_CMAKEDIR} COMPONENT writ)

include(CMakePackageConfigHelpers)
write_basic_package_version_file(${CMAKE_BINARY_DIR}/LogosWritConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion)
# Logos::peg_gen_cpp, an imported executable: at `location` (a config-relative
# path in the installed config, the built binary in the build-tree one).
function(logos_writ_peg_gen_cpp_snippet out location)
    set(${out} "if(NOT TARGET Logos::peg_gen_cpp)\n  add_executable(Logos::peg_gen_cpp IMPORTED)\n  set_target_properties(Logos::peg_gen_cpp PROPERTIES IMPORTED_LOCATION \"${location}\")\nendif()\n" PARENT_SCOPE)
endfunction()
# The installed config: the export set beside it; bin/ is three levels up.
logos_writ_peg_gen_cpp_snippet(_peg_install "\${CMAKE_CURRENT_LIST_DIR}/../../../bin/peg_gen_cpp")
file(WRITE ${CMAKE_BINARY_DIR}/cmake/LogosWritConfig.install.cmake
    "include(\${CMAKE_CURRENT_LIST_DIR}/LogosWritTargets.cmake)\n${_peg_install}")
install(FILES ${CMAKE_BINARY_DIR}/cmake/LogosWritConfig.install.cmake RENAME LogosWritConfig.cmake
    DESTINATION ${LOGOS_WRIT_CMAKEDIR} COMPONENT writ)
install(FILES ${CMAKE_BINARY_DIR}/LogosWritConfigVersion.cmake DESTINATION ${LOGOS_WRIT_CMAKEDIR} COMPONENT writ)
# The build-tree config: LogosWrit_DIR = the Logos build directory.
export(EXPORT LogosWritTargets NAMESPACE Logos:: FILE ${CMAKE_BINARY_DIR}/LogosWritTargets.cmake)
logos_writ_peg_gen_cpp_snippet(_peg_build "$<TARGET_FILE:peg_gen_cpp>")
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/LogosWritConfig.cmake
    CONTENT "include(\${CMAKE_CURRENT_LIST_DIR}/LogosWritTargets.cmake)\n${_peg_build}")
