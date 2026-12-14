// The façade's test entry points in the host build (plan-vector K1): the ABI check of JNI_OnLoad run against a class of
// the test's choosing, so :mapcorecheck's FacadeTest proves a façade of another ABI is refused at load. They bind to
// app.atlas.mapcorecheck.facade.FacadeHost by JNI's names; nothing of them is in the phone's library.
#include "jni/Bridge.hpp"

#include <jni.h>

#include <string>

extern "C" [[gnu::visibility("default")]] JNIEXPORT jstring JNICALL
Java_app_atlas_mapcorecheck_facade_FacadeHost_registerInto(JNIEnv* env, jclass /*cls*/, jclass target) {
    const std::string refused = atlas::jni::register_facade(env, target);
    return env->NewStringUTF(refused.c_str());
}

extern "C" [[gnu::visibility("default")]] JNIEXPORT jint JNICALL
Java_app_atlas_mapcorecheck_facade_FacadeHost_coreAbi(JNIEnv* /*env*/, jclass /*cls*/) {
    return atlas::jni::abi;
}

// The frame source's upcalls looked up as the frame loop looks them up at an attach (jni/Bridge.hpp's source_off and
// source_on), and both told ("" or which the source lacks): a phone's loop would tell it nothing of what it lacks.
extern "C" [[gnu::visibility("default")]] JNIEXPORT jstring JNICALL
Java_app_atlas_mapcorecheck_facade_FacadeHost_tellSource(JNIEnv* env, jclass /*cls*/, jobject source, jstring reason) {
    jclass cls = env->GetObjectClass(source);
    jmethodID off = env->GetMethodID(cls, atlas::jni::source_off, atlas::jni::source_off_signature);
    if (off == nullptr) env->ExceptionClear();
    jmethodID on = env->GetMethodID(cls, atlas::jni::source_on, atlas::jni::source_on_signature);
    if (on == nullptr) env->ExceptionClear();
    env->DeleteLocalRef(cls);
    std::string lacks;
    if (off == nullptr) lacks = "off";
    if (on == nullptr) lacks += lacks.empty() ? "on" : ", on";
    if (lacks.empty()) {
        env->CallVoidMethod(source, off, reason);
        env->CallVoidMethod(source, on);
    }
    return env->NewStringUTF(lacks.c_str());
}
