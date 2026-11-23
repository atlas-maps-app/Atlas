#!/bin/sh
# The interface from C: the static library as an app links it (release, core and alloc alone), a C program that sees
# only the header (tests/host.c), and what it says on the hand-written feed held to tests/host.expected.
#   ./check.sh            builds, links, runs, compares
#   ./check.sh --write    writes tests/host.expected anew (read the difference before it is kept)
#   ./check.sh --android  the same, and fails where the Android targets are not installed (see below)
# It needs cargo and the C and C++ compilers of the machine (cc and c++; CC and CXX choose others): nothing is
# fetched.
set -eu
cd "$(dirname "$0")"
cargo build --locked --release >&2
T="${CARGO_TARGET_DIR:-target}/release"
LIB="$T/libatlas_transit_abi.a"

# the header is C and C++, and the library links into either with nothing beside it
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pedantic -Iinclude tests/host.c "$LIB" -o "$T/atlas-transit-host"
printf '#include "atlas_transit.h"\nint main() { return atlas_transit_abi() == ATLAS_TRANSIT_ABI ? 0 : 1; }\n' > "$T/host.cpp"
${CXX:-c++} -std=c++17 -Wall -Wextra -Werror -pedantic -Iinclude "$T/host.cpp" "$LIB" -o "$T/atlas-transit-host-cpp"
"$T/atlas-transit-host-cpp"

# What the library asks of whoever links it, read off the C program: the C library's memory and a few of its calls
# (and what the program itself calls to read a file and print). Nothing of an unwinder, of the C++ runtime or of
# Rust's standard library: those would be megabytes in the app, or a link that fails there.
# Names as C has them: a Mach-O file puts an underscore before each, an ELF file a version after some.
UNDERSCORE=''
[ "$(uname -s)" = Darwin ] && UNDERSCORE='s/^_//'
ASKS="$(nm -u "$T/atlas-transit-host" | awk '{ print $NF }' | sed -e 's/@.*//' -e "$UNDERSCORE" | sort -u)"
echo "check.sh: the C program and the library in it ask for:" $ASKS >&2
# (__cxa_finalize and __cxa_atexit are the C library's own, for a program's end)
if echo "$ASKS" | grep -E '^(_Unwind|_?_?rust_|_ZN|_R[a-zA-Z0-9]|__cxa|__gxx)' | grep -vE '^__cxa_(finalize|atexit)$' >&2; then
    echo "check.sh: the library asks for more than the C library has (the lines above)" >&2
    exit 1
fi

# On a phone nobody reads the standard error, so there a panic's line goes to bionic as well, for the crash's
# record (android_set_abort_message; the panic handler in src/lib.rs). The library built for Android must ask for
# that call, and this machine's must not. A static library needs no linker, so no NDK: only the target's own core
# and alloc, which a machine that builds the app has (rustup target add). Where a target is not installed its
# library is not checked, and that is said; with --android it fails there instead.
if echo "$ASKS" | grep -qx android_set_abort_message; then
    echo "check.sh: this machine's library asks for android_set_abort_message" >&2
    exit 1
fi
for target in aarch64-linux-android x86_64-linux-android; do
    if [ ! -d "$(rustc --print target-libdir --target "$target")" ]; then
        echo "check.sh: $target is not installed here, and its library is not checked" >&2
        [ "${1:-}" != "--android" ] || exit 1
        continue
    fi
    cargo build --locked --release --target "$target" >&2
    nm -u "${CARGO_TARGET_DIR:-target}/$target/release/libatlas_transit_abi.a" > "$T/asks-$target.txt"
    if ! awk 'NF { print $NF }' "$T/asks-$target.txt" | grep -qx android_set_abort_message; then
        echo "check.sh: the library for $target does not give a panic's line to android_set_abort_message" >&2
        exit 1
    fi
    echo "check.sh: the library for $target gives a panic's line to android_set_abort_message" >&2
done

if [ "${1:-}" = "--write" ]; then
    "$T/atlas-transit-host" ../planner/tests/data/edges.tt > tests/host.expected
    echo "check.sh: wrote tests/host.expected" >&2
else
    "$T/atlas-transit-host" ../planner/tests/data/edges.tt | diff tests/host.expected -
    echo "check.sh: the C program says what tests/host.expected has" >&2
fi
