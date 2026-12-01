#pragma once
#include <cstdint>
#include <string>
#include <vector>
// Recording renderer fixture: JPEG signatures with distinct payload bytes.
inline std::string test_bif(std::vector<uint32_t> timestamps={0,20,40}){
    const size_t table_end=64+8*(timestamps.size()+1);
    std::string b(table_end+6*timestamps.size(),'\0');
    b.replace(0,8,"\x89" "BIF\r\n\x1a\n",8);
    auto le=[&](size_t p,uint32_t v){for(int i=0;i<4;++i)b[p+i]=char((v>>(i*8))&255);};
    le(12,timestamps.size());le(16,1000);
    for(size_t i=0;i<timestamps.size();++i){le(64+i*8,timestamps[i]);le(68+i*8,table_end+6*i);b.replace(table_end+6*i,6,std::string("\xff\xd8\xff",3)+char('a'+i)+"\xff\xd9");}
    le(64+8*timestamps.size(),0xffffffffu);le(68+8*timestamps.size(),b.size());
    return b;
}
