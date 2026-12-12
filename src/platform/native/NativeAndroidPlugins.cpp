#ifdef __ANDROID__
#include "platform/native/AndroidPlugins.h"
#include "core/DynamicLibrary.h"
#include <jni.h>
#include <atomic>

namespace Platform {
namespace {
// Only manifest validation runs on the Java extraction worker.
std::atomic<PluginManifestCheck> validator{nullptr};
jboolean JNICALL validateManifest(JNIEnv* env, jclass, jbyteArray bytes) {
    try {
        const auto check = validator.load();
        if (!check || !bytes) return JNI_FALSE;
        const auto size = env->GetArrayLength(bytes);
        std::string json(size, '\0');
        env->GetByteArrayRegion(bytes, 0, size, reinterpret_cast<jbyte*>(json.data()));
        return !env->ExceptionCheck() && check(json);
    } catch (const std::exception&) { return JNI_FALSE; }
}

JavaVM* vm = nullptr;
jclass importer = nullptr;

template<class... Args>
bool invoke(const char* method, const char* signature, Args... args) {
    JNIEnv* env = nullptr;
    if (!importer || vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK)
        return false;
    const auto id = env->GetStaticMethodID(importer, method, signature);
    bool ok = id && env->CallStaticBooleanMethod(importer, id, args...);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return false; }
    return ok;
}

bool request(const char* method, const std::string& first, const std::string& second) {
    JNIEnv* env = nullptr;
    if (!importer || vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK ||
        env->PushLocalFrame(4) < 0) return false;
    const auto a = env->NewStringUTF(first.c_str());
    const auto b = env->NewStringUTF(second.c_str());
    const bool ok = a && b && invoke(method, "(Ljava/lang/String;Ljava/lang/String;)Z", a, b);
    env->PopLocalFrame(nullptr);
    return ok;
}
}

void initializeAndroidPlugins(void* environment, void* activity) {
    auto* env = static_cast<JNIEnv*>(environment);
    const auto object = static_cast<jobject>(activity);
    if (!env || !object) return;
    if (!importer && env->GetJavaVM(&vm) == JNI_OK && env->PushLocalFrame(8) == JNI_OK) {
        const auto getter = env->GetMethodID(env->GetObjectClass(object), "getClassLoader",
                                             "()Ljava/lang/ClassLoader;");
        const auto loader = env->CallObjectMethod(object, getter);
        const auto load = env->GetMethodID(env->GetObjectClass(loader), "loadClass",
                                           "(Ljava/lang/String;)Ljava/lang/Class;");
        const auto type = env->CallObjectMethod(loader, load,
            env->NewStringUTF("org.minecraftc.PluginImportActivity"));
        if (!env->ExceptionCheck() && type)
            importer = static_cast<jclass>(env->NewGlobalRef(type));
        env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
    JNINativeMethod method{const_cast<char*>("validateManifest"), const_cast<char*>("([B)Z"),
                           reinterpret_cast<void*>(validateManifest)};
    if (!importer || env->RegisterNatives(importer, &method, 1) != JNI_OK ||
        !invoke("initialize", "(Landroid/app/Activity;Z)Z", object, DynamicLibrary::supported())) {
        env->ExceptionClear();
        if (importer) env->DeleteGlobalRef(importer);
        importer = nullptr;
    }
    env->DeleteLocalRef(object);
}

bool preparePluginImports(const std::filesystem::path& root, const std::string& reserved,
                          PluginManifestCheck validate) {
    validator.store(validate);
    return request("prepare", root.string(), reserved);
}
bool authorizedPlugin(const std::string& id, const std::string& entry) {
    return request("authorized", id, entry);
}
bool openPluginPicker(const std::string& labels) {
    return request("open", labels, "");
}
}
#endif
