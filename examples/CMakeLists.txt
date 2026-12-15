# Copyright 2026 Victor Smirnov
# Logos examples — compiled to runnable executables.

if (NOT TARGET logosc)
    message(STATUS "logos examples: logosc not built — skipping")
    return()
endif()

set(STDLIB ${CMAKE_SOURCE_DIR}/stdlib)
set(STDLIB_BIN_DIR ${LOGOS_BUILD_LIB_DIR})

# Rebuild when any Writ stdlib file changes.
file(GLOB WRIT_STDLIB CONFIGURE_DEPENDS ${STDLIB}/writ/*.logos)

# `metaprog` examples additionally link against liblstdlib_rt.a (asm /
# weak metaprog stubs) since some of those symbols are referenced from
# the user-level code path (fiber switch, etc.).  The system module
# library is auto-discovered by logosc and linked transparently below.
function(logos_add_example NAME)
    set(_options METAPROG)
    # ARCHIVES: extra binary modules this example compiles and links against —
    # a `-l <archive>` per entry, passed to BOTH logosc (symbol discovery) and
    # the link line. An example that uses a library outside the stdlib needs
    # both halves, and giving it only one half fails late and confusingly.
    cmake_parse_arguments(EX "${_options}" "" "ARCHIVES" ${ARGN})

    set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/${NAME}.logos)
    set(OBJ ${CMAKE_CURRENT_BINARY_DIR}/${NAME}.o)
    set(BIN ${CMAKE_CURRENT_BINARY_DIR}/${NAME})

    # logosc auto-discovers the system stdlib (liblstdlib.a) via its
    # baked-in argv[0]-relative path. METAPROG examples additionally need
    # source access to std.compiler.metaprog (excluded from liblstdlib.a
    # because its bodies reference host-only externs); they get -I source.
    # Native runtime archives (fiber switch, liburing wrappers) sit
    # alongside liblstdlib.a and feed the link line.
    set(_compile_deps logosc ${SRC} ${WRIT_STDLIB} stdlib_binary ${LOGOS_STDLIB_ARCHIVES} stdlib_uring logos_rt logos_fibers)
    set(_compile_extra)
    foreach(_a IN LISTS EX_ARCHIVES)
        list(APPEND _compile_extra -l ${_a})
        list(APPEND _compile_deps ${_a})
    endforeach()
    set(_link_archives
        ${LOGOS_BUILD_LIB_DIR}/liblogos-lang.a
        ${LOGOS_BUILD_LIB_DIR}/liblogos-mem.a
        ${LOGOS_BUILD_LIB_DIR}/liblogos-lcm.a
        ${LOGOS_BUILD_LIB_DIR}/liblogos-std.a
        ${LOGOS_BUILD_LIB_DIR}/liblstdlib_fibers.a
        ${LOGOS_BUILD_LIB_DIR}/liblstdlib_rt.a)
    # liburing: bundled static where available, else shared -luring (Fedora).
    list(APPEND _link_archives ${EX_ARCHIVES})
    set(_extra_link_libs -lpthread -lm -lstdc++)
    if(LOGOS_BUNDLE_URING_STATIC)
        list(APPEND _link_archives ${LOGOS_BUILD_LIB_DIR}/liblstdlib_uring.a)
    else()
        list(APPEND _extra_link_libs -luring)
    endif()

    add_custom_command(
        OUTPUT ${OBJ}
        COMMAND $<TARGET_FILE:logosc> ${SRC} ${_compile_extra} -o ${OBJ}
        DEPENDS ${_compile_deps}
        COMMENT "logosc: ${NAME}.logos"
    )

    add_custom_command(
        OUTPUT ${BIN}
        COMMAND ${CMAKE_CXX_COMPILER} -Wl,--gc-sections ${OBJ} -Wl,--start-group ${_link_archives} -Wl,--end-group -Wl,--allow-multiple-definition ${_extra_link_libs} -o ${BIN}
        DEPENDS ${OBJ} ${_link_archives}
        COMMENT "link: ${NAME}"
    )

    add_custom_target(example_${NAME} ALL DEPENDS ${BIN})
endfunction()

logos_add_example(writ_round_trip)
logos_add_example(writ_showcase)
logos_add_example(writ_container_showcase)
logos_add_example(logos_showcase METAPROG)
logos_add_example(persistent_showcase)
logos_add_example(dynmap_showcase)
logos_add_example(deem_writ_showcase)

# Deem over MEMORIA: filter, join, aggregate over a store-backed container.
# Needs the memoria port's three archives, which tests/logos builds from
# conuco/memoria/src as fixtures — the same ones the memoria corpus links.
set(MEMORIA_ARCHIVES
    ${CMAKE_BINARY_DIR}/tests/logos/libmemoria-ctr.a
    ${CMAKE_BINARY_DIR}/tests/logos/libmemoria-store.a
    ${CMAKE_BINARY_DIR}/tests/logos/libmemoria-testkit.a)
logos_add_example(deem_memoria_showcase ARCHIVES ${MEMORIA_ARCHIVES})
add_dependencies(example_deem_memoria_showcase memoria_binaries)
logos_add_example(deem_incremental_showcase)
