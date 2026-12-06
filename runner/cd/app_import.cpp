#include "app_import.h"
#include <SDL2/SDL.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <cstdio>
#include <cerrno>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
extern char **environ;
#endif

namespace {
std::string text(const std::filesystem::path& path){auto s=path.u8string();return {reinterpret_cast<const char*>(s.data()),s.size()};}
#ifdef _WIN32
std::wstring quoted(const std::wstring& value)
{
    std::wstring out=L"\"";size_t slashes=0;
    for(wchar_t c:value){
        if(c==L'\\'){++slashes;continue;}
        out.append(c==L'\"'?slashes*2+1:slashes,L'\\');slashes=0;out+=c;
    }
    out.append(slashes*2,L'\\');out+=L'\"';return out;
}
int run_helper(const std::filesystem::path& supplied,const std::vector<std::string>& args,const std::filesystem::path& log)
{
    const char *environment=SDL_getenv("PATH");std::string paths=environment?environment:"";
    std::filesystem::path executable=supplied;
    for(size_t start=0;start<=paths.size()&&executable.empty();){
        size_t end=paths.find(';',start);if(end==std::string::npos)end=paths.size();
        std::string directory=paths.substr(start,end-start),lower=directory;
        for(char& c:lower)if(c>='A'&&c<='Z')c+=32;
        if(!directory.empty()&&lower.find("windowsapps")==std::string::npos)
            for(const char *name:{"python.exe","python3.exe"}){
                auto path=std::filesystem::u8path(directory)/name;
                if(std::filesystem::is_regular_file(path)){executable=path;break;}
            }
        if(end==paths.size())break;start=end+1;
    }
    if(executable.empty())return -2;
    std::wstring command=quoted(executable.wstring());
    for(const auto& arg:args){command+=L' ';command+=quoted(std::filesystem::u8path(arg).wstring());}
    SECURITY_ATTRIBUTES sa{sizeof sa,nullptr,TRUE};
    HANDLE output=CreateFileW(log.c_str(),GENERIC_WRITE,FILE_SHARE_READ,&sa,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    HANDLE input=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(output==INVALID_HANDLE_VALUE||input==INVALID_HANDLE_VALUE){
        if(output!=INVALID_HANDLE_VALUE)CloseHandle(output);if(input!=INVALID_HANDLE_VALUE)CloseHandle(input);return -1;
    }
    STARTUPINFOW startup{};startup.cb=sizeof startup;startup.dwFlags=STARTF_USESTDHANDLES;
    startup.hStdInput=input;startup.hStdOutput=output;startup.hStdError=output;
    PROCESS_INFORMATION process{};
    BOOL started=CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process);
    CloseHandle(output);CloseHandle(input);if(!started)return -1;
    WaitForSingleObject(process.hProcess,INFINITE);DWORD code=1;GetExitCodeProcess(process.hProcess,&code);
    CloseHandle(process.hThread);CloseHandle(process.hProcess);return static_cast<int>(code);
}
#else
int run_helper(const std::filesystem::path& supplied,const std::vector<std::string>& args,const std::filesystem::path& log)
{
    std::string executable=supplied.empty()?"python3":text(supplied);
    std::vector<char*> argv{executable.data()};
    for(const auto& arg:args)argv.push_back(const_cast<char*>(arg.c_str()));argv.push_back(nullptr);
    posix_spawn_file_actions_t files;posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files,STDIN_FILENO,"/dev/null",O_RDONLY,0);
    posix_spawn_file_actions_addopen(&files,STDOUT_FILENO,log.c_str(),O_WRONLY|O_CREAT|O_TRUNC,0600);
    posix_spawn_file_actions_adddup2(&files,STDOUT_FILENO,STDERR_FILENO);
    pid_t child;int result=posix_spawnp(&child,executable.c_str(),&files,nullptr,argv.data(),environ);
    posix_spawn_file_actions_destroy(&files);if(result)return result==ENOENT?-2:-1;
    int status;do{result=waitpid(child,&status,0);}while(result<0&&errno==EINTR);
    return result==child&&WIFEXITED(status)?WEXITSTATUS(status):-1;
}
#endif
}
extern "C" int segacd_app_import_disc(const char *source,char *out,size_t capacity,
    char *error,size_t error_capacity,RecompLauncherCPrepareProgressFn progress,void *context)
{
    try{
        auto image=std::filesystem::u8path(source);
        if(SDL_strcasecmp(text(image.extension()).c_str(),".sgcd")){
            if(SDL_strcasecmp(text(image.extension()).c_str(),".cue"))throw std::runtime_error("Choose the original CUE/BIN set or an SGCD image.");
            char prefix[4096];if(!segacd_app_library_directory(prefix,sizeof prefix))throw std::runtime_error("Cannot open the disc library.");
            auto cache=std::filesystem::u8path(prefix)/"discs";
            std::filesystem::create_directories(cache);
            char *base=SDL_GetBasePath();if(!base)throw std::runtime_error("Cannot find the disc converter.");
            auto root=std::filesystem::u8path(base);SDL_free(base);
            auto converter=root/"tools/segacd/disc_image.py";
#ifdef _WIN32
            auto frozen=root/"DiscImageConverter.exe";
#else
            auto frozen=root/"DiscImageConverter";
#endif
            auto result=cache/("import-"+std::to_string(SDL_GetPerformanceCounter())+".cfg");
            if(progress)progress(context,-1,"Preparing your disc image...");
            std::vector<std::string> args={"prepare",text(image),text(cache),text(result)};
            if(!std::filesystem::is_regular_file(frozen)){
                frozen.clear();args.insert(args.begin(),text(converter));args.insert(args.begin(),"-B");
            }
            int status=run_helper(frozen,args,cache/"import.log");
            if(status==-2)throw std::runtime_error("CUE conversion needs Python 3. Install Python 3 or choose an SGCD image.");
            if(status)throw std::runtime_error("Disc conversion failed. See the disc library import.log.");
            std::ifstream file(result);std::string path;std::getline(file,path);file.close();
            std::filesystem::remove(result);if(path.empty())throw std::runtime_error("The disc converter returned no image.");
            image=std::filesystem::u8path(path);
        }
        std::string path=text(image);
        if(path.size()>=capacity)throw std::runtime_error("The disc path is too long.");
        std::snprintf(out,capacity,"%s",path.c_str());return 1;
    }catch(const std::exception& failure){std::snprintf(error,error_capacity,"%s",failure.what());return 0;}
}
extern "C" int segacd_app_make_directory(const char *path)
{
    try{std::filesystem::create_directories(std::filesystem::u8path(path));return 1;}
    catch(const std::exception& error){std::fprintf(stderr,"Profile folder: %s\n",error.what());return 0;}
}
extern "C" int segacd_app_library_directory(char *out,size_t capacity)
{
    try{
        std::filesystem::path root;
        const char *data=SDL_getenv("XDG_DATA_HOME");
        if(data&&*data)root=std::filesystem::u8path(data)/"Recomp/SegaCD";
        else{
            char *path=SDL_GetPrefPath("Recomp","SegaCD");if(!path)return 0;
            root=std::filesystem::u8path(path);SDL_free(path);
        }
        std::string value=text(root)+"/";if(value.size()>=capacity)return 0;
        if(!root.is_absolute())throw std::runtime_error("The data directory must be an absolute path.");
        std::filesystem::create_directories(root);
        std::snprintf(out,capacity,"%s",value.c_str());return 1;
    }catch(const std::exception& error){std::fprintf(stderr,"File library: %s\n",error.what());return 0;}
}
extern "C" int segacd_app_profile_path(const char *name,char *out,size_t capacity)
{
    try{
        char *base=SDL_GetBasePath();if(!base)return 0;
        auto root=std::filesystem::u8path(base);SDL_free(base);
        const char *appimage=SDL_getenv("APPIMAGE");
        if(appimage&&*appimage)root=std::filesystem::u8path(appimage).parent_path();
        auto path=root/name;
        if(!std::filesystem::is_regular_file(path))path=root/"userdata"/name;
        std::string value=text(path);if(value.size()>=capacity)return 0;
        std::filesystem::create_directories(path.parent_path());
        std::snprintf(out,capacity,"%s",value.c_str());return 1;
    }catch(const std::exception& error){std::fprintf(stderr,"Profile path: %s\n",error.what());return 0;}
}
