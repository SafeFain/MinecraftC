#include "core/SkinLibrary.h"
#include "core/Platform.h"
#include <fstream>
#include <nlohmann/json.hpp>

namespace Skins {
namespace {
using Json=nlohmann::json;
constexpr size_t MaxEntries=256;
bool validName(const std::string& name) {
    return !name.empty() && name.size()<=128 && name.find_first_not_of(" \r\t\n")!=std::string::npos;
}
}
Library::Library(const std::filesystem::path& data):file(data/"skins"/"library.cbor") {
    for(uint8_t i=0;i<Custom;++i) items.push_back({{},preset(i)});
    try {
        if(!std::filesystem::exists(file)) return;
        if(std::filesystem::file_size(file)>MaxEntries*17000) throw std::runtime_error("Invalid library");
        std::ifstream input(file,std::ios::binary);
        auto root=Json::from_cbor(input);
        auto next=items;
        auto& list=root.at("entries");
        if(root.at("version")!=1 || !list.is_array() || list.size()<Custom || list.size()>MaxEntries)
            throw std::runtime_error("Invalid library");
        for(size_t i=0;i<list.size();++i) {
            const auto& e=list[i];
            if(i>=Custom) {
                auto p=std::make_shared<Pixels>();
                const auto& bytes=e.at("pixels").get_binary();
                auto name=e.at("name").get<std::string>();
                if(bytes.size()!=p->size() || !validName(name)) throw std::runtime_error("Invalid entry");
                std::copy(bytes.begin(),bytes.end(),p->begin());
                next.push_back({name,{Custom,false,All,p}});
            }
            next[i].skin.slim=e.at("slim").get<bool>();
            next[i].skin.layers=e.at("layers").get<uint8_t>()&All;
        }
        const size_t choice=root.at("selected").get<size_t>();
        items.swap(next);
        selected=choice<items.size()?choice:0;
    } catch(const std::exception&) { loaded=false; }
}

// Store the normalized source and the selection in one transaction. A failed edit
// must leave both the active appearance and the previous on-disk library intact.
bool Library::commit(std::vector<Entry> next,size_t choice) {
    if(!loaded) return false;
    try {
        Json list=Json::array();
        for(const auto& e:next) {
            Json item={{"name",e.name},{"slim",e.skin.slim},{"layers",e.skin.layers}};
            if(e.skin.custom) item["pixels"]=Json::binary(std::vector<uint8_t>(
                e.skin.custom->begin(),e.skin.custom->end()));
            list.push_back(std::move(item));
        }
        auto bytes=Json::to_cbor(Json{{"version",1},{"selected",choice},{"entries",std::move(list)}});
        std::filesystem::create_directories(file.parent_path());
        auto temp=file;
        temp+=".tmp";
        std::ofstream out(temp,std::ios::binary|std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
        out.close();
        std::error_code ec;
        if(!out || !Platform::replaceFileAtomically(temp,file,ec)) return false;
        items.swap(next);
        selected=choice;
        return true;
    } catch(const std::exception&) { return false; }
}
bool Library::add(std::string name,Appearance skin) {
    if(items.size()>=MaxEntries || !validName(name) || skin.preset!=Custom || !skin.custom) return false;
    auto next=items;
    next.push_back({std::move(name),std::move(skin)});
    return commit(std::move(next),selected);
}
bool Library::rename(size_t i,std::string name) {
    if(i<Custom || i>=items.size() || !validName(name)) return false;
    auto next=items;
    next[i].name=std::move(name);
    return commit(std::move(next),selected);
}
bool Library::remove(size_t i) {
    if(i<Custom || i>=items.size()) return false;
    auto next=items;
    next.erase(next.begin()+i);
    return commit(std::move(next),i==selected?0:selected-(i<selected));
}
bool Library::apply(size_t i,bool slim,uint8_t layers) {
    if(i>=items.size() || layers>All) return false;
    auto next=items;
    next[i].skin.slim=slim;
    next[i].skin.layers=layers;
    return commit(std::move(next),i);
}
}
