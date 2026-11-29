#include "media/http_range.h"
#include <curl/curl.h>
#include <fstream>
#include <iostream>
#include <vector>
#include <algorithm>
int main(int argc,char** argv){
    if(argc!=3){std::cerr<<"usage: webzy_rangecheck URL EXPECTED_FILE\n";return 2;}
    if(curl_global_init(CURL_GLOBAL_DEFAULT)!=0)return 1;
    int result=0;
    {
        media::HttpRange input;bool cancel=false;
        std::ifstream f(argv[2],std::ios::binary|std::ios::ate);
        if(!f||!input.open(argv[1],[&]{return cancel;})||input.size()!=static_cast<int64_t>(f.tellg()))result=1;
        std::vector<unsigned char> buf(65537),expected(buf.size());
        for(int64_t offset: {int64_t{0},int64_t{524270},int64_t{1048576},int64_t{3},input.size()-47,input.size()}){
            if(result||offset<0||offset>input.size())continue;
            if(!input.seek(offset)){result=1;break;}
            f.clear();f.seekg(offset);
            f.read(reinterpret_cast<char*>(expected.data()),expected.size());
            auto want=f.gcount();int got=0;
            while(got<want){int n=input.read(buf.data()+got,static_cast<int>(want-got));if(n<=0){result=1;break;}got+=n;}
            if(got!=want||!std::equal(buf.begin(),buf.begin()+got,expected.begin())||input.tell()!=offset+got){result=1;break;}
            if(offset==input.size()&&input.read(buf.data(),1)!=0){result=1;break;}
        }
        cancel=true;if(!result&&(input.seek(0)||input.read(buf.data(),1)!=-1))result=1;
        if(result)std::cerr<<"range check failed: "<<input.error()<<'\n';
        else std::cout<<"HTTP range reads, cross-block reads, random seeks, EOF and cancellation passed\n";
    }
    curl_global_cleanup();return result;
}
