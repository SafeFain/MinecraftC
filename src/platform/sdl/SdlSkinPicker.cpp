#include "core/SkinPicker.h"
#include "core/PlayerSkin.h"
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_iostream.h>
#include <memory>

namespace Platform {
namespace {
using Result=std::promise<SkinFile>;
void SDLCALL selected(void* user,const char* const* paths,int) {
    std::unique_ptr<Result> result(static_cast<Result*>(user));
    SkinFile file;
    if(!paths) file.status=SkinFile::Status::Unavailable;
    else if(paths[0]) {
        file.status=SkinFile::Status::Failed;
        // Android returns a content URI. Do not reinterpret it as a native path.
        std::unique_ptr<SDL_IOStream,decltype(&SDL_CloseIO)> stream(SDL_IOFromFile(paths[0],"rb"),SDL_CloseIO);
        if(stream) {
            file.bytes.resize(Skins::MaxFile+1);
            size_t n=0;
            while(n<file.bytes.size()) {
                auto count=SDL_ReadIO(stream.get(),file.bytes.data()+n,file.bytes.size()-n);
                if(!count) break;
                n+=count;
            }
            if(n<=Skins::MaxFile && SDL_GetIOStatus(stream.get())==SDL_IO_STATUS_EOF) {
                file.bytes.resize(n);
                file.status=SkinFile::Status::Selected;
            }
        }
    }
    result->set_value(std::move(file));
}
}
std::future<SkinFile> pickSkin() {
    auto result=std::make_unique<Result>();
    auto future=result->get_future();
    static const SDL_DialogFileFilter filters[]={{"PNG","png"}};
    SDL_ShowOpenFileDialog(selected,result.release(),nullptr,filters,1,nullptr,false);
    return future;
}
}
