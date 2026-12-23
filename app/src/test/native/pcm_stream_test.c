#include "../../main/cpp/pcm_stream.h"
#include "../../main/cpp/jni_text.h"
#include <string.h>
#include <stdio.h>

JNIEXPORT jint JNICALL Java_PcmStreamTest_check(JNIEnv *env, jclass cls, jobject sink) {
    (void)cls;
    pcm_stream stream;
    if (pcm_stream_init(&stream, env, sink)) return -1;
    return pcm_stream_cancelled(&stream);
}

JNIEXPORT jint JNICALL Java_PcmStreamTest_emit(JNIEnv *env, jclass cls, jobject sink) {
    (void)cls;
    pcm_stream stream;
    if (pcm_stream_init(&stream, env, sink)) return -1;
    int16_t samples[5003];
    for (size_t i = 0; i < 5003; i++)
        samples[i] = (int16_t)((i * 193u + 32768u) % 65536u - 32768);
    return pcm_stream_audio(samples, 5003, &stream);
}

JNIEXPORT jbyteArray JNICALL Java_PcmStreamTest_encode(JNIEnv *env, jclass cls, jstring text) {
    (void)cls;
    char *utf8 = jni_text_utf8(env, text);
    if (!utf8) return NULL;
    jsize n = (jsize)strlen(utf8);
    jbyteArray out = (*env)->NewByteArray(env, n);
    if (out) (*env)->SetByteArrayRegion(env, out, 0, n, (const jbyte *)utf8);
    free(utf8);
    return out;
}

JNIEXPORT jbyteArray JNICALL Java_PcmStreamTest_copyInto64(JNIEnv *env, jclass cls, jstring text) {
    (void)cls;
    char buf[64];
    if (!jni_copy_utf8(env, text, buf, sizeof buf)) return NULL;
    jsize n = (jsize)strlen(buf);
    jbyteArray out = (*env)->NewByteArray(env, n);
    if (out) (*env)->SetByteArrayRegion(env, out, 0, n, (const jbyte *)buf);
    return out;
}

JNIEXPORT jstring JNICALL Java_PcmStreamTest_profileTruncation(JNIEnv *env, jclass cls) {
    (void)cls;
#if PROF_ON
    char buf[80];
    prof_reset();
    for (int i = 0; i < 4; i++) {
        char name[64];
        snprintf(name, sizeof name, "a-very-long-profile-name-%02d", i);
        prof_merge(name, 1, 1, 1, 1);
    }
    prof_snapshot(buf, (int)sizeof buf);
    return (*env)->NewStringUTF(env, buf);
#else
    return (*env)->NewStringUTF(env, "");
#endif
}
