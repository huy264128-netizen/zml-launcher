#include "JvmtiSnapshot_p.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>

namespace zml::jni {
namespace {
QString stateName(jint bits) {
    if (bits & JVMTI_THREAD_STATE_BLOCKED_ON_MONITOR_ENTER) return "BLOCKED";
    if (bits & JVMTI_THREAD_STATE_WAITING_WITH_TIMEOUT) return "TIMED_WAITING";
    if (bits & JVMTI_THREAD_STATE_WAITING_INDEFINITELY) return "WAITING";
    if (bits & JVMTI_THREAD_STATE_RUNNABLE) return "RUNNABLE";
    if (bits & JVMTI_THREAD_STATE_TERMINATED) return "TERMINATED";
    return "UNKNOWN";
}

// JVMTI 字符串是 modified UTF-8，由 JVM 解码以保留补充平面字符。
QString takeText(JNIEnv *env, jvmtiEnv *tools, char *raw) {
    if (!raw) return {};
    const auto text = env->NewStringUTF(raw);
    tools->Deallocate(reinterpret_cast<unsigned char *>(raw));
    if (!text) return {};
    const auto size = qMin<jsize>(env->GetStringLength(text), 512);
    jchar chars[512];
    env->GetStringRegion(text, 0, size, chars);
    env->DeleteLocalRef(text);
    return QString::fromUtf16(reinterpret_cast<const char16_t *>(chars), size);
}

QString frameName(JNIEnv *env, jvmtiEnv *tools, jmethodID method) {
    jclass type = nullptr;
    if (tools->GetMethodDeclaringClass(method, &type) != JVMTI_ERROR_NONE) return "?";
    char *signature = nullptr;
    const auto status = tools->GetClassSignature(type, &signature, nullptr);
    env->DeleteLocalRef(type);
    if (status != JVMTI_ERROR_NONE) return "?";
    auto name = takeText(env, tools, signature);
    if (name.startsWith('L') && name.endsWith(';')) name = name.sliced(1, name.size() - 2);
    char *member = nullptr;
    if (env->ExceptionCheck() || tools->GetMethodName(method, &member, nullptr, nullptr) != JVMTI_ERROR_NONE)
        return name;
    return name.replace('/', '.') + '.' + takeText(env, tools, member);
}
}

QByteArray captureThreads(JNIEnv *env, jvmtiEnv *tools) {
    if (!tools) return R"({"error":"JVMTI unavailable"})";
    constexpr int depth = 32;
    jvmtiStackInfo *stacks = nullptr;
    jint count = 0;
    const auto status = tools->GetAllStackTraces(depth, &stacks, &count);
    if (status != JVMTI_ERROR_NONE)
        return QJsonDocument(QJsonObject{{"error", "GetAllStackTraces"}, {"code", int(status)}})
            .toJson(QJsonDocument::Compact);
    auto cleanup = qScopeGuard([&] {
        tools->Deallocate(reinterpret_cast<unsigned char *>(stacks));
    });
    // 逐线程编码并限制总字节数。所有局部引用随本次 native 回调返回而释放。
    QByteArray json = "{\"total\":" + QByteArray::number(count) + ",\"threads\":[";
    int i = 0;
    for (; i < count && i < 256; ++i) {
        const auto &stack = stacks[i];
        jvmtiThreadInfo info{};
        QString name;
        if (tools->GetThreadInfo(stack.thread, &info) == JVMTI_ERROR_NONE) {
            name = takeText(env, tools, info.name);
            env->DeleteLocalRef(info.thread_group);
            env->DeleteLocalRef(info.context_class_loader);
        }
        QJsonArray frames;
        for (int j = 0; j < stack.frame_count && !env->ExceptionCheck(); ++j)
            frames.append(frameName(env, tools, stack.frame_buffer[j].method));
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            return R"({"error":"JVMTI string conversion failed"})";
        }
        auto entry = QJsonDocument(QJsonObject{{"name", name}, {"state", stateName(stack.state)},
            {"stateBits", int(stack.state)}, {"frames", frames}, {"depthLimitReached", stack.frame_count == depth}})
            .toJson(QJsonDocument::Compact);
        if (json.size() + entry.size() + 64 > 2 * 1024 * 1024) break;
        if (i) json += ',';
        json += entry;
    }
    json += i < count ? "],\"truncated\":true}" : "],\"truncated\":false}";
    return json;
}
}
