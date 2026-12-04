#pragma once
#include <ctime>
#include <cstdio>
#include <cstdlib>
#ifdef _WIN32
#include <io.h>
#include <process.h>
#else
#include <unistd.h>
#endif
namespace platform {
inline std::tm* local_time(const std::time_t* t,std::tm* out){
#ifdef _WIN32
    return localtime_s(out,t)==0?out:nullptr;
#else
    return localtime_r(t,out);
#endif
}
inline std::time_t utc_time(std::tm* t){
#ifdef _WIN32
    return _mkgmtime(t);
#else
    return timegm(t);
#endif
}
inline int env_set(const char* key,const char* value,bool overwrite){
    if(!overwrite&&std::getenv(key))return 0;
#ifdef _WIN32
    return _putenv_s(key,value);
#else
    return setenv(key,value,1);
#endif
}
inline int process_id(){
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}
inline bool truncate_file(FILE* file){
#ifdef _WIN32
    return _chsize_s(_fileno(file),0)==0;
#else
    return ftruncate(fileno(file),0)==0;
#endif
}
}
