#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <bcrypt.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>
#include <cstdio>
#include <stdexcept>
namespace fs=std::filesystem;
struct Handle {HANDLE h=nullptr;~Handle(){if(h && h!=INVALID_HANDLE_VALUE)CloseHandle(h);}};
static void Need(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
static std::string Sha256(const wchar_t* path) {
 BCRYPT_ALG_HANDLE algorithm=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;
 Need(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0,"SHA256 provider unavailable");
 auto status=BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0);
 if(status<0){BCryptCloseAlgorithmProvider(algorithm,0);throw std::runtime_error("SHA256 initialization failed");}
 std::ifstream stream(path,std::ios::binary);std::vector<unsigned char> data(1024*1024);bool ok=stream.good();
 while(stream){stream.read((char*)data.data(),data.size());auto count=stream.gcount();if(count && BCryptHashData(hash,data.data(),(ULONG)count,0)<0){ok=false;break;}}
 unsigned char digest[32]{};if(BCryptFinishHash(hash,digest,sizeof(digest),0)<0)ok=false;
 BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(algorithm,0);Need(ok,"Cannot hash the Subnautica 2 executable");
 std::string result;char hex[3];for(auto c:digest){sprintf_s(hex,"%02X",c);result+=hex;}return result;
}
int wmain(int argc,wchar_t** argv)try {
 Need(argc==2,"Usage: LoadReflections.exe SUBNAUTICA2_PID");
 auto pid=wcstoul(argv[1],nullptr,10);wchar_t self[32768]; Need(GetModuleFileNameW(nullptr,self,32768)>0,"Cannot locate NRD runtime"); auto dll=fs::canonical(fs::path(self).parent_path()/L"SN2NRD.dll");
 Handle process{OpenProcess(PROCESS_CREATE_THREAD|PROCESS_QUERY_INFORMATION|PROCESS_VM_OPERATION|PROCESS_VM_WRITE|PROCESS_VM_READ,FALSE,pid)};
 Need(process.h!=nullptr,"Cannot open Subnautica 2; run this loader as administrator if Subnautica 2 is elevated");
 wchar_t exe[32768];DWORD size=32768;Need(QueryFullProcessImageNameW(process.h,0,exe,&size)!=0,"Cannot inspect target process");
 Need(_wcsicmp(fs::path(exe).filename().c_str(),L"Subnautica2-Win64-Test.exe")==0,"Target is not Subnautica2-Win64-Test.exe");
 Need(Sha256(exe)=="5D2E35B4FCFC6049436ECDC1FDC03A30A3C2E147FC793ED220739D9284FFAC14","Unsupported Subnautica 2 executable hash; bridge was not loaded");
 Handle modules{CreateToolhelp32Snapshot(TH32CS_SNAPMODULE|TH32CS_SNAPMODULE32,pid)};Need(modules.h!=INVALID_HANDLE_VALUE,"Cannot enumerate game modules");
 auto load=(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"LoadLibraryW");HMODULE owner=nullptr;
 Need(load && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)load,&owner),"Cannot resolve native loader");
 wchar_t ownerPath[32768];GetModuleFileNameW(owner,ownerPath,32768);void* remoteLoad=nullptr;
 MODULEENTRY32W module{};module.dwSize=sizeof(module);
 for(BOOL more=Module32FirstW(modules.h,&module);more;more=Module32NextW(modules.h,&module)) {
  if(_wcsicmp(module.szExePath,dll.c_str())==0){std::puts("NRD bridge already loaded.");return 0;}
  if(_wcsicmp(module.szModule,fs::path(ownerPath).filename().c_str())==0)remoteLoad=module.modBaseAddr+((char*)load-(char*)owner);
 }
 Need(remoteLoad!=nullptr,"Cannot locate native loader module in Subnautica 2");
 auto bytes=(dll.native().size()+1)*sizeof(wchar_t);void* remote=VirtualAllocEx(process.h,nullptr,bytes,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);Need(remote!=nullptr,"Cannot allocate DLL path");
 SIZE_T written=0;if(!WriteProcessMemory(process.h,remote,dll.c_str(),bytes,&written) || written!=bytes){VirtualFreeEx(process.h,remote,0,MEM_RELEASE);throw std::runtime_error("Cannot write DLL path");}
 Handle thread{CreateRemoteThread(process.h,nullptr,0,(LPTHREAD_START_ROUTINE)remoteLoad,remote,0,nullptr)};
 if(!thread.h){VirtualFreeEx(process.h,remote,0,MEM_RELEASE);throw std::runtime_error("Cannot start authorized Subnautica 2 bridge loader");}
 Need(WaitForSingleObject(thread.h,30000)==WAIT_OBJECT_0,"Bridge loading timed out; path retained while the game loader finishes");
 DWORD code=0;GetExitCodeThread(thread.h,&code);VirtualFreeEx(process.h,remote,0,MEM_RELEASE);Need(code!=0,"Windows could not load the NRD bridge");
 std::puts("NRD bridge loaded. Check its log for compatibility and dispatch status.");return 0;
}catch(const std::exception& e){std::fprintf(stderr,"ERROR: %s (Windows error %lu)\n",e.what(),GetLastError());return 1;}
