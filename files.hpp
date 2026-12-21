#pragma once
#include <unistd.h>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <filesystem>
static int createTemp(string& name){
    auto wide=std::filesystem::u8path(name).wstring();
    if(_wmktemp_s(wide.data(),wide.size()+1)) return -1;
    name=std::filesystem::path(wide).u8string();
    return _wopen(wide.c_str(),_O_BINARY|_O_CREAT|_O_EXCL|_O_WRONLY,_S_IREAD|_S_IWRITE);
}
static void removeTemp(const string& name){_wunlink(std::filesystem::u8path(name).c_str());}
static bool publishTemp(const string& name,const string& path,bool replace){
    return MoveFileExW(std::filesystem::u8path(name).c_str(),std::filesystem::u8path(path).c_str(),
                       MOVEFILE_WRITE_THROUGH|(replace?MOVEFILE_REPLACE_EXISTING:0));
}
static int syncTemp(int fd){return _commit(fd);}
#else
static int createTemp(string& name){return mkstemp(name.data());}
static void removeTemp(const string& name){unlink(name.c_str());}
static bool publishTemp(const string& name,const string& path,bool replace){
    return (replace?rename(name.c_str(),path.c_str()):link(name.c_str(),path.c_str()))==0;
}
[[maybe_unused]] static int syncTemp(int fd){return fsync(fd);}
#endif
