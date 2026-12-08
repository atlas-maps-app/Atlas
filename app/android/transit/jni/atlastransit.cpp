// libatlastransit.so: the planner behind JNI, for the Kotlin façade in ../src/main/kotlin/app/atlas/transit (Native.kt
// names each function here; Timetable.kt is what an app calls). The planner itself is the Rust library of ../abi,
// linked whole into this one; ../abi/include/atlas_transit.h says what it owes and what a caller owes it. This file
// is the caller, and holds to the header's side for Kotlin:
//
// - **The file's bytes are native memory until close.** open() maps the file read-only and hands the planner the
//   mapping; close() closes the planner first and unmaps after. No byte of a timetable is ever a Java array's
//   element, which the collector may move. (Whoever replaces a timetable writes the new file beside the old one
//   and renames it: a mapped file rewritten in place changes under the planner, and cut short it is a fault of
//   the bus, as it is where the storage it lies on goes away. Timetable.kt says so where an app reads it.) A path
//   that names no regular file is refused without a wait, a pipe too.
// - **An array is copied out before a plan begins,** by Get<Type>ArrayRegion into memory of malloc's: nothing of the
//   JVM is held while a plan runs, which may be seconds. Where memory is short nothing is planned (null): never a
//   query without its wishes.
// - **A name crosses as bytes.** The file's names are UTF-8 with no zero after them; NewStringUTF wants zero-ended
//   "modified UTF-8", which has no characters of four bytes (CheckJNI ends the app on one). Kotlin decodes them.
// - **A handle is a number.** Kotlin holds it, and holds the lock under which no call here meets a close
//   (Timetable.kt); 0 is no timetable, and every function here answers "nothing" for it, as the planner does.
//
// C++ as C: no exceptions, no run-time types, nothing of the C++ library (the Android build links none:
// ANDROID_STL=none), so that the library asks for the C library alone, as the planner in it does (Linked.cmake holds
// that after every Android link). The functions are registered in JNI_OnLoad, so a name or a signature that Native.kt
// has otherwise fails when the library is loaded, not at the first plan; the library gives the linker JNI_OnLoad and
// the header's own functions, and nothing else (exports.map).
#include <jni.h>

#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "atlas_transit.h"

namespace {

static_assert(sizeof(jint) == sizeof(int32_t), "a query's numbers are Java's ints");
static_assert(sizeof(jbyte) == sizeof(uint8_t), "a name's bytes are Java's bytes");
static_assert(sizeof(jlong) >= sizeof(void *), "a handle fits in a Java long");

// Why open() gave no timetable, beside the planner's own reasons (ATLAS_TRANSIT_NOT_A_TIMETABLE and on, all above
// 0): the glue's are below 0. Native.kt has the same numbers.
constexpr jint kNoPath = -1;   // the path is empty, longer than 4,096 bytes, or has a zero in it
constexpr jint kNoFile = -2;   // no such file, or it may not be read
constexpr jint kNotMapped = -3; // not a regular file, an empty one, or the system would not map it
constexpr jint kNoMemory = -4;

// Why plan() gave no answer, beside the planner's own reasons (ATLAS_TRANSIT_BUSY and on, -1 to -4): the glue's is
// far below them. Native.kt has the same number.
constexpr jint kNoMemoryToPlan = -100;

constexpr jsize kPathMost = 4096;
constexpr jsize kKeyMost = 4096; // (the planner gives no bytes for a longer key: it is not sent)

// An open timetable: the planner's, and the mapping its bytes are in.
struct Open {
    atlas_transit *timetable;
    void *bytes;
    size_t len;
};

Open *opened(jlong handle) { return reinterpret_cast<Open *>(static_cast<intptr_t>(handle)); }

atlas_transit *timetable(jlong handle) {
    Open *o = opened(handle);
    return o == nullptr ? nullptr : o->timetable;
}

void say(JNIEnv *env, jintArray why, jint reason) {
    if (why != nullptr && env->GetArrayLength(why) > 0) env->SetIntArrayRegion(why, 0, 1, &reason);
}

// A Java array of bytes for `len` bytes at `p`; null for no bytes, and where the JVM has no memory for them (it
// has thrown by then).
jbyteArray bytes_of(JNIEnv *env, const uint8_t *p, size_t len) {
    if (len == 0 || len > static_cast<size_t>(INT32_MAX)) return nullptr;
    jbyteArray out = env->NewByteArray(static_cast<jsize>(len));
    if (out != nullptr) env->SetByteArrayRegion(out, 0, static_cast<jsize>(len), reinterpret_cast<const jbyte *>(p));
    return out;
}

// A Java array's numbers, copied into memory of malloc's (aligned for a number, and the JVM's no longer). An array
// that is null or empty is the empty array: no memory, length 0. False where there is no memory for the copy: the
// caller plans nothing.
struct Numbers {
    int32_t *p = nullptr;
    size_t len = 0;
};

bool copy(JNIEnv *env, jintArray from, Numbers *to) {
    if (from == nullptr) return true;
    jsize n = env->GetArrayLength(from);
    if (n <= 0) return true;
    auto *p = static_cast<int32_t *>(malloc(static_cast<size_t>(n) * sizeof(int32_t)));
    if (p == nullptr) return false;
    env->GetIntArrayRegion(from, 0, n, reinterpret_cast<jint *>(p));
    to->p = p;
    to->len = static_cast<size_t>(n);
    return true;
}

jint abi(JNIEnv *, jclass) { return static_cast<jint>(atlas_transit_abi()); }

// Opens the timetable in the file at `path` (the path's bytes as the system has them: UTF-8 on Android, no zero
// after them). 0 where there is none, with the reason in why[0]: the glue's (below 0) or the planner's.
jlong open_file(JNIEnv *env, jclass, jbyteArray path, jint memory_most, jintArray why) {
    jsize n = path == nullptr ? 0 : env->GetArrayLength(path);
    if (n <= 0 || n > kPathMost) {
        say(env, why, kNoPath);
        return 0;
    }
    char name[kPathMost + 1];
    env->GetByteArrayRegion(path, 0, n, reinterpret_cast<jbyte *>(name));
    name[n] = 0;
    if (memchr(name, 0, static_cast<size_t>(n)) != nullptr) {
        say(env, why, kNoPath);
        return 0;
    }
    // (without waiting: what the path names is asked below, of what is open, and a pipe opened as a file is waits
    // for its writer before that, for good where none comes; a terminal's line is not made this process's)
    int fd = open(name, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) {
        say(env, why, kNoFile);
        return 0;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        close(fd);
        say(env, why, kNotMapped);
        return 0;
    }
    auto len = static_cast<size_t>(st.st_size);
    // (private and read-only: nothing here writes it, and what another writes to the file is not promised to show
    // or not to show, which is why a timetable is replaced by a rename and never rewritten)
    void *bytes = mmap(nullptr, len, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd); // the mapping holds the file by itself
    if (bytes == MAP_FAILED) {
        say(env, why, kNotMapped);
        return 0;
    }
    auto *o = static_cast<Open *>(malloc(sizeof(Open)));
    if (o == nullptr) {
        munmap(bytes, len);
        say(env, why, kNoMemory);
        return 0;
    }
    int32_t reason = ATLAS_TRANSIT_OPENED;
    atlas_transit *t = atlas_transit_open(static_cast<const uint8_t *>(bytes), len, memory_most, &reason);
    if (t == nullptr) {
        free(o);
        munmap(bytes, len);
        // (a planner that gave none and no reason would read as opened: it does not, and this says so if it did)
        say(env, why, reason == ATLAS_TRANSIT_OPENED ? ATLAS_TRANSIT_NOT_A_TIMETABLE : reason);
        return 0;
    }
    *o = Open{t, bytes, len};
    say(env, why, ATLAS_TRANSIT_OPENED);
    return static_cast<jlong>(reinterpret_cast<intptr_t>(o));
}

// Closes it: the planner first, then the bytes it read. After every other call on it has returned (Timetable.kt's
// lock). 0 closes nothing.
void close_file(JNIEnv *, jclass, jlong handle) {
    Open *o = opened(handle);
    if (o == nullptr) return;
    atlas_transit_close(o->timetable);
    munmap(o->bytes, o->len);
    free(o);
}

jint number(JNIEnv *, jclass, jlong handle, jint what, jint id, jint at) {
    return atlas_transit_number(timetable(handle), static_cast<uint32_t>(what), static_cast<uint32_t>(id), static_cast<uint32_t>(at));
}

jbyteArray text(JNIEnv *env, jclass, jlong handle, jint what, jint id, jint at) {
    size_t len = 0;
    const uint8_t *p = atlas_transit_text(timetable(handle), static_cast<uint32_t>(what), static_cast<uint32_t>(id), static_cast<uint32_t>(at), &len);
    return bytes_of(env, p, len);
}

jbyteArray meta(JNIEnv *env, jclass, jlong handle, jbyteArray key) {
    jsize n = key == nullptr ? 0 : env->GetArrayLength(key);
    if (n <= 0 || n > kKeyMost) return nullptr;
    uint8_t name[kKeyMost];
    env->GetByteArrayRegion(key, 0, n, reinterpret_cast<jbyte *>(name));
    size_t len = 0;
    const uint8_t *p = atlas_transit_meta(timetable(handle), name, static_cast<size_t>(n), &len);
    return bytes_of(env, p, len);
}

// Plans, and gives the answer's numbers: the planner writes them into memory of this call's own, with room for the
// most an answer to this query has, and they are copied into a Java array of the answer's length. Null where
// nothing was planned, with the reason in `why`: the planner's own (the query could not be read; a plan on this
// timetable is under way, which Timetable.kt's lock lets none meet; no timetable), or that there was no memory
// here for the arrays or the answer. Where the JVM has none for the answer's array, it throws.
jintArray plan(JNIEnv *env, jclass, jlong handle, jintArray query, jintArray from_walks, jintArray to_walks, jintArray wishes, jintArray why) {
    Numbers q, fw, tw, w;
    int32_t *numbers = nullptr;
    jint n = kNoMemoryToPlan;
    if (copy(env, query, &q) && copy(env, from_walks, &fw) && copy(env, to_walks, &tw) && copy(env, wishes, &w)) {
        // (no room for a query that cannot be read: the planner is asked all the same, and says which it is)
        size_t room = atlas_transit_answer_most(q.p, q.len);
        if (room != 0) numbers = static_cast<int32_t *>(malloc(room * sizeof(int32_t)));
        if (room == 0 || numbers != nullptr) {
            n = atlas_transit_plan(timetable(handle), q.p, q.len, fw.p, fw.len, tw.p, tw.len, w.p, w.len, numbers, room);
        }
    }
    free(q.p);
    free(fw.p);
    free(tw.p);
    free(w.p);
    jintArray out = nullptr;
    if (n >= 0) {
        // (where the JVM has no memory for the array it has thrown by then, and nothing more is asked of it)
        out = env->NewIntArray(n);
        if (out != nullptr) env->SetIntArrayRegion(out, 0, n, reinterpret_cast<const jint *>(numbers));
    } else {
        say(env, why, n);
    }
    free(numbers);
    return out;
}

void stop(JNIEnv *, jclass, jlong handle) { atlas_transit_stop(timetable(handle)); }

jint trim(JNIEnv *, jclass, jlong handle) { return atlas_transit_trim(timetable(handle)); }

// (a JDK's jni.h has the names and signatures as `char *`, the NDK's as `const char *`: one cast serves both)
JNINativeMethod method(const char *name, const char *signature, void *function) {
    return JNINativeMethod{const_cast<char *>(name), const_cast<char *>(signature), function};
}

} // namespace

// Registers Native.kt's functions. An error, and so no library for the façade (which then says "no public transport"
// and goes on), where the class has another function or signature than these, or where the planner linked in is
// of another interface than the header this file was built with.
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *) {
    JNIEnv *env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK || env == nullptr) return JNI_ERR;
    if (atlas_transit_abi() != ATLAS_TRANSIT_ABI) return JNI_ERR;
    jclass native = env->FindClass("app/atlas/transit/Native");
    if (native == nullptr) return JNI_ERR;
    const JNINativeMethod methods[] = {
        method("abi", "()I", reinterpret_cast<void *>(abi)),
        method("open", "([BI[I)J", reinterpret_cast<void *>(open_file)),
        method("close", "(J)V", reinterpret_cast<void *>(close_file)),
        method("number", "(JIII)I", reinterpret_cast<void *>(number)),
        method("text", "(JIII)[B", reinterpret_cast<void *>(text)),
        method("meta", "(J[B)[B", reinterpret_cast<void *>(meta)),
        method("plan", "(J[I[I[I[I[I)[I", reinterpret_cast<void *>(plan)),
        method("stop", "(J)V", reinterpret_cast<void *>(stop)),
        method("trim", "(J)I", reinterpret_cast<void *>(trim)),
    };
    if (env->RegisterNatives(native, methods, static_cast<jint>(sizeof(methods) / sizeof(methods[0]))) != JNI_OK) return JNI_ERR;
    return JNI_VERSION_1_6;
}
