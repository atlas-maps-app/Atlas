# libatlastransit.so: the public transport planner as the app loads it (module :transit, ../build.gradle.kts). One
# C++ file of JNI (atlastransit.cpp) and the planner behind its C interface, a Rust static library that cargo builds
# from ../abi (with ../planner, by its path, without Rust's standard library) and this link takes in whole.
#
#   Android (AGP runs this for each variant and ABI): libatlastransit.so, which asks the linker for the C library
#     alone and gives it JNI_OnLoad and the interface's own functions; Linked.cmake holds both after every link.
#   A host (Gradle's :transit:transitHost, for the module's JVM tests): libatlastransit_host, against the jni.h of
#     the JDK that runs the tests.
#
# The Rust is built the way the core builds its own (the engine's cmake/Rust.cmake, included from where it is: the
# engine maintainer's word, 19 Nov 2026): `cargo build --release --offline --locked --lib`, for the ABI's target on
# Android, with the Rust that app/android/rust-toolchain.toml pins, and nothing installed behind the build's back.
cmake_minimum_required(VERSION 3.28...4.1)
project(atlastransit VERSION 0.1.0 DESCRIPTION "Atlas's public transport planner, behind JNI" LANGUAGES CXX)

include("${CMAKE_CURRENT_SOURCE_DIR}/../../mapcore/cpp/cmake/Rust.cmake")
atlas_rust_library(atlas_transit_abi CRATE ../abi LIB atlas_transit_abi)

# The crate's own sources rebuild the library (Rust.cmake); the planner is a crate beside it that it takes by path,
# and a change there must rebuild it too: its sources join what the cargo build depends on. (Appended to the
# function's own command, by the file it says it makes. If the function ever makes its library another way, this
# line fails the configure and says so, which is the wish: a planner that silently stays an old one is worse.)
get_target_property(_transit_archive atlas_transit_abi IMPORTED_LOCATION)
file(GLOB_RECURSE _planner_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../planner/src/*.rs")
if(NOT _planner_sources)
    message(FATAL_ERROR "No planner in ${CMAKE_CURRENT_SOURCE_DIR}/../planner/src.")
endif()
add_custom_command(OUTPUT "${_transit_archive}" APPEND
    DEPENDS ${_planner_sources} "${CMAKE_CURRENT_SOURCE_DIR}/../planner/Cargo.toml")

add_library(atlastransit SHARED atlastransit.cpp)
target_include_directories(atlastransit PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../abi/include")
target_compile_features(atlastransit PRIVATE cxx_std_17)
set_target_properties(atlastransit PROPERTIES CXX_EXTENSIONS OFF CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
# C++ as C (atlastransit.cpp's head): nothing that would ask for the C++ library or an unwinder. A warning fails the
# build under Clang, which is the NDK's compiler, CI's for a host (ATLAS_HOST_CXX) and a Mac's own. A host build with
# another compiler (GCC, where a job sets none: release.yml's tests) shows its warnings and goes on: the file has
# not been held to a compiler nobody here builds with, and a release must not stop at a warning of one.
target_compile_options(atlastransit PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(atlastransit PRIVATE -Werror)
endif()
target_link_libraries(atlastransit PRIVATE atlas_transit_abi)

if(CMAKE_SYSTEM_NAME STREQUAL "Android")
    # No C++ library is linked (ANDROID_STL=none from Gradle; said here too, for whoever configures by hand), and a
    # library the link names without using is not asked for at load: the Rust function names what Rust's standard
    # library would want (dl, log, m), and the planner has none of it.
    target_link_options(atlastransit PRIVATE -nostdlib++ -Wl,--as-needed -Wl,--gc-sections -Wl,-z,max-page-size=16384
        "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
    # (the link is made again when the names it may give change, and when the judgment of it does: a stricter
    # Linked.cmake judges the library of a build folder that is already there, not only the next one linked)
    set_target_properties(atlastransit PROPERTIES
        LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/exports.map;${CMAKE_CURRENT_SOURCE_DIR}/Linked.cmake")
    # What the linked library asks for and gives, held after every link (batch 6, I7 d): a build whose library asks
    # for more than the C library, or gives a name that is not the interface's, fails here, on every machine and
    # on CI, which builds the library with the APKs.
    add_custom_command(TARGET atlastransit POST_BUILD
        COMMAND "${CMAKE_COMMAND}" "-DLIB=$<TARGET_FILE:atlastransit>" "-DREADELF=${CMAKE_READELF}" "-DNM=${CMAKE_NM}"
                "-DHEADER=${CMAKE_CURRENT_SOURCE_DIR}/../abi/include/atlas_transit.h"
                "-DWHAT=libatlastransit.so (${CMAKE_BUILD_TYPE}, ${ANDROID_ABI})" "-DOUT=${CMAKE_BINARY_DIR}/linked.txt"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/Linked.cmake"
        BYPRODUCTS "${CMAKE_BINARY_DIR}/linked.txt"
        VERBATIM)
else()
    set_target_properties(atlastransit PROPERTIES OUTPUT_NAME atlastransit_host)
    # jni.h from the JDK that runs the tests (JAVA_HOME; on macOS, else the one java_home names), as the core's host
    # build finds it; Android's comes with the NDK.
    if(NOT JAVA_HOME AND NOT DEFINED ENV{JAVA_HOME} AND CMAKE_HOST_APPLE AND EXISTS /usr/libexec/java_home)
        execute_process(COMMAND /usr/libexec/java_home OUTPUT_VARIABLE JAVA_HOME OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    endif()
    find_package(JNI REQUIRED COMPONENTS JVM)
    target_include_directories(atlastransit SYSTEM PRIVATE ${JNI_INCLUDE_DIRS})
endif()
