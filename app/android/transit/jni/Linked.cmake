# cmake -DLIB=<libatlastransit.so> -DREADELF=<llvm-readelf> -DNM=<llvm-nm> -DHEADER=<atlas_transit.h>
#       -DWHAT=<its name in the line> -DOUT=<a file for the line> -P Linked.cmake
#
# What the linked Android library asks of the phone and gives the linker, held after every link (CMakeLists.txt runs
# this as the library is built, so on every machine that builds an APK and on CI; batch 6, I7 d). ../abi/check.sh
# holds the Rust archive the same way before any link; this is the library an app really loads.
#
# - **It needs** the C library, and nothing but what bionic splits from it (libm.so, libdl.so). A C++ library or
#   liblog.so among them means the link took in what the planner must not want.
# - **It gives** JNI_OnLoad and the functions the header declares: each of them, and no other name. Without the
#   version script (exports.map) Rust's own would be among them (rust_eh_personality, __rust_alloc and the like).
# - **It asks for** names of the C library alone: malloc is among them (a list without it was not read), and none
#   is an unwinder's, a C++ name, the C++ runtime's or Rust's.
#
# The judgment is tried before it is trusted, every time: a made-up library of each wrong kind must be refused.
# Prints one line, which OUT keeps; fails the build with what is wrong, and puts the library aside (<LIB>.refused):
# one it refuses, and one it could not judge. Gradle asks for OUT after each native build (../build.gradle.kts): a
# library without it, or newer than it, was not judged.
foreach(_var LIB READELF NM HEADER WHAT OUT)
    if(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
        message(FATAL_ERROR "Linked.cmake: -D${_var}=… is missing")
    endif()
endforeach()

# A library that is refused, or that could not be judged, does not stay where a build looks for one: it is put
# aside (<LIB>.refused) and its word taken away, and the build fails with what is wrong.
function(refuse said)
    file(REMOVE "${OUT}")
    if(EXISTS "${LIB}")
        file(RENAME "${LIB}" "${LIB}.refused")
        string(APPEND said "\n(the library was put aside as ${LIB}.refused)")
    endif()
    message(FATAL_ERROR "${said}")
endfunction()

set(_may_need libc.so libm.so libdl.so)
set(_refused "^(_Unwind|_?_?unw_|_Z|__cxa|__gxx|__dynamic_cast|__gcc_personality|_R[A-Za-z0-9]|_?_?rust_)")
set(_c_library_own __cxa_finalize __cxa_atexit) # the C library's own, for a library's end

# judge(<out> NEEDS … GIVES … ASKS … DECLARED …): what is wrong with a library of these lists, or nothing.
function(judge out)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "NEEDS;GIVES;ASKS;DECLARED")
    set(wrong "")
    if(NOT "libc.so" IN_LIST arg_NEEDS)
        list(APPEND wrong "it does not need libc.so, so what it needs was not read")
    endif()
    foreach(library IN LISTS arg_NEEDS)
        if(NOT library IN_LIST _may_need)
            list(APPEND wrong "it needs ${library}")
        endif()
    endforeach()
    if(NOT arg_DECLARED)
        list(APPEND wrong "the header declares no function, so it was not read")
    endif()
    set(owed JNI_OnLoad ${arg_DECLARED})
    foreach(name IN LISTS owed)
        if(NOT name IN_LIST arg_GIVES)
            list(APPEND wrong "it does not give ${name}")
        endif()
    endforeach()
    foreach(name IN LISTS arg_GIVES)
        if(NOT name IN_LIST owed)
            list(APPEND wrong "it gives ${name}")
        endif()
    endforeach()
    if(NOT "malloc" IN_LIST arg_ASKS)
        list(APPEND wrong "it does not ask for malloc, so what it asks for was not read")
    endif()
    foreach(name IN LISTS arg_ASKS)
        if(name MATCHES "${_refused}" AND NOT name IN_LIST _c_library_own)
            list(APPEND wrong "it asks for ${name}")
        endif()
    endforeach()
    list(JOIN wrong "; " wrong)
    set(${out} "${wrong}" PARENT_SCOPE)
endfunction()

# The judgment, tried: a good library passes, and each of these is refused for the thing that is wrong with it.
set(_good_needs libc.so libm.so)
set(_good_declared atlas_transit_abi atlas_transit_open atlas_transit_plan)
set(_good_gives JNI_OnLoad ${_good_declared})
set(_good_asks abort free malloc memcpy mmap __cxa_finalize)
judge(_tried NEEDS ${_good_needs} GIVES ${_good_gives} ASKS ${_good_asks} DECLARED ${_good_declared})
if(_tried)
    refuse("Linked.cmake: the judgment refuses a good library: ${_tried}")
endif()
function(must_refuse what)
    judge(tried ${ARGN})
    if(NOT tried)
        refuse("Linked.cmake: the judgment passes ${what}")
    endif()
endfunction()
foreach(_library IN ITEMS liblog.so libc++_shared.so libunwind.so libandroid.so)
    must_refuse("a library that needs ${_library}" NEEDS ${_good_needs} ${_library} GIVES ${_good_gives} ASKS ${_good_asks} DECLARED ${_good_declared})
endforeach()
must_refuse("a library that needs nothing" NEEDS GIVES ${_good_gives} ASKS ${_good_asks} DECLARED ${_good_declared})
must_refuse("a library without libc.so" NEEDS libm.so GIVES ${_good_gives} ASKS ${_good_asks} DECLARED ${_good_declared})
foreach(_name IN ITEMS rust_eh_personality __rust_alloc __rust_no_alloc_shim_is_unstable _ZN4core9panicking5panic17h0123456789abcdefE
        Java_app_atlas_transit_Native_abi atlas_transit_secret malloc)
    must_refuse("a library that gives ${_name}" NEEDS ${_good_needs} GIVES ${_good_gives} ${_name} ASKS ${_good_asks} DECLARED ${_good_declared})
endforeach()
must_refuse("a library that gives nothing" NEEDS ${_good_needs} GIVES ASKS ${_good_asks} DECLARED ${_good_declared})
must_refuse("a library without one of the header's functions" NEEDS ${_good_needs} GIVES JNI_OnLoad atlas_transit_abi atlas_transit_open
    ASKS ${_good_asks} DECLARED ${_good_declared})
must_refuse("a library without JNI_OnLoad" NEEDS ${_good_needs} GIVES ${_good_declared} ASKS ${_good_asks} DECLARED ${_good_declared})
must_refuse("a header that declares nothing" NEEDS ${_good_needs} GIVES JNI_OnLoad ASKS ${_good_asks} DECLARED)
foreach(_name IN ITEMS _Unwind_Resume _Unwind_GetIP unw_getcontext __unw_step _Znwm _ZdlPv _ZSt9terminatev
        _ZTVN10__cxxabiv117__class_type_infoE __cxa_begin_catch __cxa_pure_virtual __gxx_personality_v0 __dynamic_cast
        __gcc_personality_v0 _RNvCs1234_4core5panic rust_begin_unwind __rust_alloc)
    must_refuse("a library that asks for ${_name}" NEEDS ${_good_needs} GIVES ${_good_gives} ASKS ${_good_asks} ${_name} DECLARED ${_good_declared})
endforeach()
must_refuse("a library that asks for nothing" NEEDS ${_good_needs} GIVES ${_good_gives} ASKS DECLARED ${_good_declared})
must_refuse("a library that does not ask for malloc" NEEDS ${_good_needs} GIVES ${_good_gives} ASKS abort free DECLARED ${_good_declared})

# A tool's lines; a tool that fails is a failure here, since its list would be empty.
function(lines_of out)
    execute_process(COMMAND ${ARGN} OUTPUT_VARIABLE text RESULT_VARIABLE status ERROR_VARIABLE said)
    if(NOT status EQUAL 0)
        list(JOIN ARGN " " command)
        refuse("Linked.cmake: `${command}` failed (${status}): ${said}")
    endif()
    string(REPLACE ";" "?" text "${text}") # (no name has one; a line is one element whatever it holds)
    string(REGEX REPLACE "\r?\n" ";" text "${text}")
    set(${out} "${text}" PARENT_SCOPE)
endfunction()

# the dynamic names of one kind, as C has them: the first word of each line, without the version a C library's has
function(names_of out kind)
    lines_of(lines "${NM}" --dynamic "${kind}" --format=posix "${LIB}")
    set(names "")
    foreach(line IN LISTS lines)
        if(line MATCHES "^([^ @]+)")
            list(APPEND names "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    list(SORT names)
    list(REMOVE_DUPLICATES names)
    set(${out} "${names}" PARENT_SCOPE)
endfunction()

lines_of(_dynamic "${READELF}" --dynamic "${LIB}")
set(_needs "")
foreach(_line IN LISTS _dynamic)
    if(_line MATCHES "\\(NEEDED\\)[^[]*\\[([^]]+)\\]")
        list(APPEND _needs "${CMAKE_MATCH_1}")
    endif()
endforeach()
names_of(_gives --defined-only)
names_of(_asks --undefined-only)

file(READ "${HEADER}" _header)
string(REGEX MATCHALL "atlas_transit_[a-z_]+\\(" _declared "${_header}")
list(TRANSFORM _declared REPLACE "\\($" "")
list(SORT _declared)
list(REMOVE_DUPLICATES _declared)

judge(_wrong NEEDS ${_needs} GIVES ${_gives} ASKS ${_asks} DECLARED ${_declared})
file(SIZE "${LIB}" _bytes)
list(LENGTH _gives _given)
list(JOIN _needs " " _needs_said)
list(JOIN _asks " " _asks_said)
set(_line "${WHAT}: ${_bytes} bytes before it is stripped; needs ${_needs_said}; gives ${_given} names (JNI_OnLoad and the header's); asks for ${_asks_said}")
if(_wrong)
    refuse("Linked.cmake: ${_line}\nLinked.cmake: ${LIB} is not what an app may load: ${_wrong}")
endif()
file(WRITE "${OUT}" "${_line}\n")
message(STATUS "${_line}")
