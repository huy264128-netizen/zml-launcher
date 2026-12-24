#pragma once

#include <QByteArray>
#include <jvmti.h>

namespace zml::jni {
// 仅在 JVM 守护线程调用。引用的有效期限于本次 native 方法。
QByteArray captureThreads(JNIEnv *env, jvmtiEnv *tools);
}
