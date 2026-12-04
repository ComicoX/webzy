#pragma once
#ifdef _WIN32
#include <windows.h>
#include <cstring>
namespace platform {
inline void* load_library(const char* name){
    // Use the app's staged DLLs and Windows system libraries, never the CWD.
    return LoadLibraryExA(name,nullptr,LOAD_LIBRARY_SEARCH_APPLICATION_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
}
inline void unload_library(void* lib){FreeLibrary(static_cast<HMODULE>(lib));}
template<class T> T library_symbol(void* lib,const char* name){auto p=GetProcAddress(static_cast<HMODULE>(lib),name);T result{};static_assert(sizeof result==sizeof p);std::memcpy(&result,&p,sizeof result);return result;}
}
#else
#include <dlfcn.h>
namespace platform {
inline void* load_library(const char* name){return dlopen(name,RTLD_NOW|RTLD_LOCAL);}
inline void unload_library(void* lib){dlclose(lib);}
template<class T> T library_symbol(void* lib,const char* name){return reinterpret_cast<T>(dlsym(lib,name));}
}
#endif
