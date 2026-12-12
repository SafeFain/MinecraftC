#pragma once
#include <filesystem>
#include <memory>
#include <string>

namespace Platform {
#ifdef __ANDROID__
using PluginManifestCheck = bool (*)(const std::string&);
bool preparePluginImports(const std::filesystem::path& root, const std::string& reserved,
                          PluginManifestCheck validate);
bool authorizedPlugin(const std::string& id, const std::string& entry);
bool openPluginPicker(const std::string& labels);
#endif
class DynamicLibrary {
public:
    explicit DynamicLibrary(const std::filesystem::path& path);
    ~DynamicLibrary();
    DynamicLibrary(const DynamicLibrary&) = delete;
    DynamicLibrary& operator=(const DynamicLibrary&) = delete;
    void* symbol(const char* name) const;
    static bool supported();
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
}
