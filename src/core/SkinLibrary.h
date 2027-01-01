#pragma once
#include "core/PlayerSkin.h"
#include <filesystem>
#include <string>
#include <vector>

namespace Skins {
struct Entry {
    std::string name;
    Appearance skin;
};
class Library {
public:
    explicit Library(const std::filesystem::path& data);
    const auto& entries() const { return items; }
    size_t current() const { return selected; }
    const Appearance& active() const { return items[selected].skin; }
    bool add(std::string name,Appearance skin);
    bool rename(size_t i,std::string name);
    bool remove(size_t i);
    bool apply(size_t i,bool slim,uint8_t layers);
    bool readable() const { return loaded; }
private:
    bool commit(std::vector<Entry> next,size_t choice);
    std::filesystem::path file;
    std::vector<Entry> items;
    size_t selected=0;
    bool loaded=true;
};
}
