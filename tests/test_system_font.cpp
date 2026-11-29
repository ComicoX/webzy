#include "platform/system_font.h"
#include <filesystem>
#include <iostream>
int main(){
    // Each script requires actual glyph coverage, not a successful generic font match.
    for(uint32_t cp:{0x4e2du,0x65e5u,0xd55cu,0x0627u,0x05d0u,0x0416u,0x0915u,0x0e01u}){
        auto face=platform::system_font(cp);
        if(face.path.empty()||!std::filesystem::is_regular_file(face.path)){std::cerr<<"No installed face for U+"<<std::hex<<cp<<'\n';return 1;}
        std::cout<<"U+"<<std::hex<<cp<<" -> "<<face.path<<" #"<<std::dec<<face.index<<'\n';
    }
    if(!platform::system_font(0x10ffff).path.empty())return 2;
}
