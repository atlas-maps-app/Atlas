#!/bin/sh
# The interface from C: the static library as an app links it (release, core and alloc alone), a C program that sees
# only the header (tests/host.c), and what it says on the hand-written feed held to tests/host.expected. And the
# library's panic, run: a second library with a panic that can be called (the feature `probe`) and a C program that
# calls it (tests/probe.c).
#   ./check.sh            builds, links, runs, compares
#   ./check.sh --write    writes tests/host.expected anew (read the difference before it is kept)
#   ./check.sh --android  the same, and fails where the Android targets are not installed (see below)
# It needs cargo, the C and C++ compilers of the machine (cc and c++; CC and CXX choose others), and its nm and ar
# (NM and AR choose others): nothing is fetched.
set -eu
export LC_ALL=C   # (lists are sorted and compared: by bytes, on every machine)
cd "$(dirname "$0")"
T="${CARGO_TARGET_DIR:-target}/release"
LIB="$T/libatlas_transit_abi.a"
PROBE="$T/libatlas_transit_abi_probe.a"
# (the probe's library first and set aside: both builds leave their library under the one name, and the one an app
# links is the one that stays there)
cargo build --locked --release --features probe >&2
cp "$LIB" "$PROBE"
cargo build --locked --release >&2
NM="${NM:-nm}"
AR="${AR:-ar}"

# the header is C and C++, and the library links into either with nothing beside it
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pedantic -Iinclude tests/host.c "$LIB" -o "$T/atlas-transit-host"
printf '#include "atlas_transit.h"\nint main() { return atlas_transit_abi() == ATLAS_TRANSIT_ABI ? 0 : 1; }\n' > "$T/host.cpp"
${CXX:-c++} -std=c++17 -Wall -Wextra -Werror -pedantic -Iinclude "$T/host.cpp" "$LIB" -o "$T/atlas-transit-host-cpp"
"$T/atlas-transit-host-cpp"

# What the library asks of whoever links it: the C library's memory and a few of its calls. Nothing of an unwinder,
# of the C++ runtime or of Rust's standard library: those would be megabytes in the app, or a link that fails there.
# It is read twice. Off the C program, which shows what a link really leaves open (and what the program itself calls
# to read a file and print); but a linker that finds an unwinder in a static archive of the machine takes it in,
# and then nothing is left open. So off the library too: the names its own parts leave open and none of them gives.

# On a Mac some parts of a Rust library carry LLVM's bitcode beside their code, newer than the machine's nm reads:
# it is told to read the code alone (without that it fails on those parts, and lists the rest).
BITCODE=''
[ "$(uname -s)" = Darwin ] && BITCODE='--no-llvm-bc'

# The names a file leaves open as the file has them, one a line (an ELF file puts a version after some: taken
# off). A tool that fails is a failure here: its list would be empty, and an empty list asks for nothing.
open_in() {
    "$NM" $BITCODE -u "$1" > "$T/nm-open.txt" || { echo "check.sh: $NM could not read $1" >&2; return 1; }
    awk 'NF && $NF !~ /:$/ { print $NF }' "$T/nm-open.txt" | sed -e 's/@.*//' | sort -u
}

# Names as C has them: a Mach-O file puts an underscore before each, which is told by the file's own names
# (_malloc among them) and not by the machine, since a Mac reads the Android libraries too.
as_c() {
    cat > "$T/nm-names.txt"
    if grep -qx _malloc "$T/nm-names.txt"; then
        sed -e 's/^_//' "$T/nm-names.txt" | sort -u
    else
        cat "$T/nm-names.txt"
    fi
}

# What a program asks for.
asks() {
    open_in "$1" > "$T/nm-asked.txt" || return 1
    as_c < "$T/nm-asked.txt"
}

# What a library asks for: what its parts leave open, less what any of them gives. Every part must have been read:
# nm names each part of an archive on a line of its own ("<part>:") and ar lists them, so a tool that reads some of
# the parts and says that all went well is seen by the count. (A Mac's ar lists an archive's own tables among the
# parts: __.SYMDEF, and / and // of an ELF archive.) What the library gives is left in nm-library-gives.txt, as C
# has the names.
asks_of_library() {
    open_in "$1" > "$T/nm-asked.txt" || return 1
    "$NM" $BITCODE --defined-only "$1" > "$T/nm-given.txt" || { echo "check.sh: $NM could not read $1" >&2; return 1; }
    "$AR" t "$1" > "$T/ar-parts.txt" || { echo "check.sh: $AR could not read $1" >&2; return 1; }
    PARTS="$(grep -cvE '^(__\.SYMDEF.*|/|//)$' "$T/ar-parts.txt" || true)"
    for list in nm-open.txt nm-given.txt; do
        READ="$(grep -c ':$' "$T/$list" || true)"
        if [ "$READ" != "$PARTS" ] || [ "$PARTS" = 0 ]; then
            echo "check.sh: $NM read $READ of the $PARTS parts of $1" >&2
            return 1
        fi
    done
    awk 'NF >= 3 { print $NF }' "$T/nm-given.txt" | sed -e 's/@.*//' | sort -u > "$T/nm-gives.txt"
    if grep -qx _malloc "$T/nm-asked.txt"; then
        sed -e 's/^_//' "$T/nm-gives.txt" | sort -u > "$T/nm-library-gives.txt"
    else
        cp "$T/nm-gives.txt" "$T/nm-library-gives.txt"
    fi
    comm -23 "$T/nm-asked.txt" "$T/nm-gives.txt" | as_c
}

# The judgment, of a list on its standard input (`$1` says whose). Refused: the unwinder's names (_Unwind…, and
# libunwind's unw_… and __unw_…), every C++ name (_Z…: operator new and delete, std::, the tables of virtual
# functions and of types), the C++ runtime's (__cxa…, __gxx…, __dynamic_cast, __gcc_personality_v0), and Rust's
# own, mangled the old way (_ZN…, among the C++ names) or the new (_R…) or plain (rust_…, __rust_…).
# (__cxa_finalize and __cxa_atexit are the C library's own, for a program's end.) And a list without malloc is no
# list of this library's: it was not read.
REFUSED='^(_Unwind|_?_?unw_|_Z|__cxa|__gxx|__dynamic_cast|__gcc_personality|_R[A-Za-z0-9]|_?_?rust_)'
judge() {
    cat > "$T/nm-judged.txt"
    if ! grep -qx malloc "$T/nm-judged.txt"; then
        echo "check.sh: $1: malloc is not among the names, so they were not read" >&2
        return 1
    fi
    if grep -E "$REFUSED" "$T/nm-judged.txt" | grep -vE '^__cxa_(finalize|atexit)$' >&2; then
        echo "check.sh: $1 asks for more than the C library has (the lines above)" >&2
        return 1
    fi
}

# What a library must not have in it (a list of what it gives on the standard input, `$1` says whose): the
# unwinder or the C++ runtime. What a part gives is taken off what the library asks for, so a library that brought
# its own would ask for none of it and pass the judgment above. Rust's own names are the library itself; of the
# C++ names (_Z…) the ones refused here are those every C++ runtime gives: operator new and delete, std::, and the
# tables of types and of virtual functions.
BROUGHT='^(_Unwind|_?_?unw_|__cxa|__gxx|__dynamic_cast|__gcc_personality|_Zn[wa]|_Zd[la]|_ZSt|_ZT[VIS])'
judge_given() {
    cat > "$T/nm-judged-given.txt"
    if grep -E "$BROUGHT" "$T/nm-judged-given.txt" >&2; then
        echo "check.sh: $1 has an unwinder or the C++ runtime in it (the lines above)" >&2
        return 1
    fi
}

# A library, held: what its parts leave open is said, judged, and left in nm-library.txt for whoever asks more of
# it; and what it gives is judged. (`$1` says whose, `$2` is the archive.)
library_asks_for_c_alone() {
    asks_of_library "$2" > "$T/nm-library.txt" || return 1
    echo "check.sh: $1 leaves open:" $(cat "$T/nm-library.txt") >&2
    judge "$1" < "$T/nm-library.txt" || return 1
    judge_given "$1" < "$T/nm-library-gives.txt"
}

# One Android target's library (`$1`): built, held as this machine's is, and held to ask for the call that takes a
# panic's line (see below). Where the target is not installed that is said, and it is a failure with --android (`$2`).
android_library() {
    if [ ! -d "$(rustc --print target-libdir --target "$1" 2> /dev/null)" ]; then
        echo "check.sh: $1 is not installed here, and its library is not checked" >&2
        [ "$2" != "--android" ] || return 1
        return 0
    fi
    cargo build --locked --release --target "$1" >&2
    library_asks_for_c_alone "the library for $1" "${CARGO_TARGET_DIR:-target}/$1/release/libatlas_transit_abi.a" || return 1
    if ! grep -qx android_set_abort_message "$T/nm-library.txt"; then
        echo "check.sh: the library for $1 does not give a panic's line to android_set_abort_message" >&2
        return 1
    fi
}

# The judgment is tried before it is trusted, every time: each of these must be refused. A name of each kind beside
# the names a good library asks for (of Rust's new names one for each letter a path begins with, and one with the
# number of a later form; of the C++ runtime's more than the two the C library has, and two that only begin as
# those do); a list with nothing in it; a tool that fails, and one that reads an archive's first part alone; a
# library one of whose parts asks for the unwinder while another gives what it asks for besides (so that what is
# taken away is seen to be only what is given), held as the real ones are below; a library that brings the unwinder
# it asks for; and a target that is not installed, with --android.
GOOD='abort free malloc memcpy posix_memalign realloc write __cxa_atexit __cxa_finalize'
for name in _Unwind_Resume _Unwind_GetIP unw_getcontext __unw_step \
    _Znwm _ZdlPv _ZdaPvm _ZSt9terminatev _ZTVN10__cxxabiv117__class_type_infoE _ZTISt9exception _ZN4core9panicking5panic17h0123456789abcdefE \
    __cxa_begin_catch __cxa_pure_virtual __cxa_throw __cxa_allocate_exception __cxa_guard_acquire __cxa_finalize_ranges __cxa_atexit_impl \
    __gxx_personality_v0 __dynamic_cast __gcc_personality_v0 \
    _RNvCs1234_4core5panic _RINvCs1234_4core3ptr13drop_in_placeNtB2_3FooE _RC4core _RMs_Cs1234_4coreNtB4_3Foo3new \
    _RXs_Cs1234_4coreNtB4_3FooNtB4_4Drop4drop _RYNtCs1234_4core3FooNtB4_5Clone5clone _RB_ _R1NvCs1234_4core5panic \
    rust_begin_unwind __rust_alloc __rust_no_alloc_shim_is_unstable; do
    if printf '%s\n' $GOOD "$name" | judge "a list with $name" 2> /dev/null; then
        echo "check.sh: the judgment lets $name through" >&2
        exit 1
    fi
done
if printf '' | judge "an empty list" 2> /dev/null || printf '%s\n' abort free write | judge "a list without malloc" 2> /dev/null; then
    echo "check.sh: the judgment passes a list that was not read" >&2
    exit 1
fi
if ! printf '%s\n' $GOOD | judge "a good list"; then
    echo "check.sh: the judgment refuses what a good library asks for" >&2
    exit 1
fi
if (NM=false; asks "$T/atlas-transit-host" > /dev/null 2>&1) || (NM=false; asks_of_library "$LIB" > /dev/null 2>&1) || (AR=false; asks_of_library "$LIB" > /dev/null 2>&1); then
    echo "check.sh: a tool that fails passes for a program that asks for nothing" >&2
    exit 1
fi
for name in _Unwind_Resume __unw_step __cxa_throw __cxa_atexit __gxx_personality_v0 __dynamic_cast __gcc_personality_v0 \
    _Znwm _Znam _ZdlPv _ZdaPv _ZSt9terminatev _ZTVN10__cxxabiv117__class_type_infoE _ZTISt9exception _ZTSSt9exception; do
    if printf '%s\n' atlas_transit_open "$name" | judge_given "a library with $name" 2> /dev/null; then
        echo "check.sh: a library that has $name in it passes" >&2
        exit 1
    fi
done
if ! printf '%s\n' atlas_transit_open rust_eh_personality memcpy __udivti3 _ZN4core9panicking5panic17h0123456789abcdefE _RNvCs1234_4core5panic | judge_given "a good library"; then
    echo "check.sh: what a good library gives is refused" >&2
    exit 1
fi
printf '#include <stdlib.h>\nvoid _Unwind_Resume(void *); void given(void);\nvoid *asks(void) { void *p = malloc(8); given(); _Unwind_Resume(p); return p; }\n' > "$T/tried-asks.c"
printf 'void given(void) {}\n' > "$T/tried-gives.c"
${CC:-cc} -c "$T/tried-asks.c" -o "$T/tried-asks.o"
${CC:-cc} -c "$T/tried-gives.c" -o "$T/tried-gives.o"
rm -f "$T/tried.a"
"$AR" rcs "$T/tried.a" "$T/tried-asks.o" "$T/tried-gives.o"
rm -f "$T/nm-library.txt"
if library_asks_for_c_alone "the library made to try it" "$T/tried.a" 2> /dev/null; then
    echo "check.sh: a library whose part asks for the unwinder passes" >&2
    exit 1
fi
TRIED="$(tr '\n' ' ' < "$T/nm-library.txt")"
if [ "$TRIED" != "_Unwind_Resume malloc " ]; then
    echo "check.sh: a library whose parts leave open _Unwind_Resume and malloc is read as leaving open: $TRIED" >&2
    exit 1
fi
# (the same library with a part that gives the unwinder's call: now it asks for malloc alone, and has it in it)
printf 'void _Unwind_Resume(void *p);\nvoid _Unwind_Resume(void *p) { (void)p; }\n' > "$T/tried-brings.c"
${CC:-cc} -c "$T/tried-brings.c" -o "$T/tried-brings.o"
rm -f "$T/tried-brought.a"
"$AR" rcs "$T/tried-brought.a" "$T/tried-asks.o" "$T/tried-gives.o" "$T/tried-brings.o"
if library_asks_for_c_alone "the library made to try it, with an unwinder of its own" "$T/tried-brought.a" 2> "$T/tried-brought.txt"; then
    echo "check.sh: a library that brings the unwinder it asks for passes" >&2
    exit 1
fi
if [ "$(tr '\n' ' ' < "$T/nm-library.txt")" != "malloc " ] || ! grep -q 'has an unwinder' "$T/tried-brought.txt"; then
    echo "check.sh: a library that brings the unwinder it asks for is refused for another reason:" >&2
    cat "$T/tried-brought.txt" >&2
    exit 1
fi
# (a library whose first part asks for malloc alone and whose second asks for the unwinder, read by an nm that
# lists the first part of an archive and says that all went well: refused, and for the parts it did not read)
printf '#include <stdlib.h>\nvoid *good(void);\nvoid *good(void) { return malloc(8); }\n' > "$T/tried-good.c"
${CC:-cc} -c "$T/tried-good.c" -o "$T/tried-good.o"
rm -f "$T/tried-partly.a"
"$AR" rcs "$T/tried-partly.a" "$T/tried-good.o" "$T/tried-asks.o" "$T/tried-gives.o"
printf '#!/bin/sh\n"%s" "$@" | awk "/:\\$/ { parts++ } parts <= 1 { print }"\n' "$NM" > "$T/nm-partly"
chmod +x "$T/nm-partly"
if (NM="$T/nm-partly"; library_asks_for_c_alone "a library read in part" "$T/tried-partly.a") 2> "$T/tried-partly.txt"; then
    echo "check.sh: a library of which nm read the first part alone passes" >&2
    exit 1
fi
if ! grep -q 'read 1 of the 3 parts' "$T/tried-partly.txt"; then
    echo "check.sh: a library of which nm read the first part alone is refused for another reason:" >&2
    cat "$T/tried-partly.txt" >&2
    exit 1
fi
# (a target nobody has: said and passed over, and with --android a failure)
if (android_library no-such-android-target --android) 2> /dev/null; then
    echo "check.sh: with --android a target that is not installed passes" >&2
    exit 1
fi
if ! (android_library no-such-android-target "") 2> "$T/tried-target.txt" || ! grep -q 'is not installed here' "$T/tried-target.txt"; then
    echo "check.sh: without --android a target that is not installed is not passed over and said" >&2
    exit 1
fi

ASKS="$(asks "$T/atlas-transit-host")"
echo "check.sh: the C program and the library in it ask for:" $ASKS >&2
echo "$ASKS" | judge "the C program"
library_asks_for_c_alone "the library" "$LIB"

# On a phone nobody reads the standard error, so there a panic's line goes to bionic as well, for the crash's
# record (android_set_abort_message; the panic handler in src/lib.rs). The library built for Android must ask for
# that call, and this machine's must not. A static library needs no linker, so no NDK: only the target's own core
# and alloc, which a machine that builds the app has (rustup target add). Where a target is not installed its
# library is not checked, and that is said; with --android it fails there instead. What an Android library's parts
# leave open is judged as this machine's is.
if echo "$ASKS" | grep -qx android_set_abort_message || grep -qx android_set_abort_message "$T/nm-library.txt"; then
    echo "check.sh: this machine's library asks for android_set_abort_message" >&2
    exit 1
fi
for target in aarch64-linux-android x86_64-linux-android; do
    android_library "$target" "${1:-}"
done

# The panic, run (tests/probe.c says what the program does): the line on the standard error, the same line given
# as the abort message, and then an abort and no return. The line names the place of the panic that was called.
# The library an app links has no such call in it, and the probe's has (so the name is seen where it is).
asks_of_library "$LIB" > /dev/null
if grep -q atlas_transit_probe "$T/nm-library-gives.txt"; then
    echo "check.sh: the library has the probe's panic in it" >&2
    exit 1
fi
asks_of_library "$PROBE" > /dev/null
if ! grep -qx atlas_transit_probe_panic "$T/nm-library-gives.txt"; then
    echo "check.sh: the probe's library does not have the probe's panic in it" >&2
    exit 1
fi
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pedantic tests/probe.c "$PROBE" -o "$T/atlas-transit-probe"
AT="$(grep -n 'panic!("the probe' src/lib.rs | cut -d: -f1)"
printf 'atlas_transit: panic at src/lib.rs:%s\nthe abort message: atlas_transit: panic at src/lib.rs:%s\naborted\n' "$AT" "$AT" > "$T/probe.expected"
STATUS=0
"$T/atlas-transit-probe" > "$T/probe.out" 2> "$T/probe.err" || STATUS=$?
if [ "$STATUS" != 42 ] || ! cmp -s "$T/probe.err" "$T/probe.expected" || [ -s "$T/probe.out" ]; then
    echo "check.sh: a panic in the library ended the program with $STATUS (an abort that was caught gives 42) and said:" >&2
    cat "$T/probe.err" >&2
    echo "check.sh: and should have said:" >&2
    cat "$T/probe.expected" >&2
    exit 1
fi
echo "check.sh: a panic says its line, gives it as the abort message, and aborts" >&2

if [ "${1:-}" = "--write" ]; then
    "$T/atlas-transit-host" ../planner/tests/data/edges.tt > tests/host.expected
    echo "check.sh: wrote tests/host.expected" >&2
else
    "$T/atlas-transit-host" ../planner/tests/data/edges.tt | diff tests/host.expected -
    echo "check.sh: the C program says what tests/host.expected has" >&2
fi
