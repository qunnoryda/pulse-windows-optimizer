#include "pulse.hpp"
#include <filesystem>
#include <shlobj.h>
#include <shellapi.h>
#include <userenv.h>
#include <winternl.h>
#include <winsvc.h>
#include <array>
#include <propkey.h>
#include <wrl/client.h>
namespace fs=std::filesystem;
namespace {
struct Root { std::string id; fs::path path; std::wstring suffix; bool single=false; };
struct Count { uint64_t bytes=0,files=0,skipped=0; };
struct Preview {
    size_t offset=0;
    Json entries=Json::array();
    Json locations=Json::array();
    void add(uint64_t index,const fs::path& path,Json size){
        if(index<offset||entries.size()>=cleanupPageSize)return;
        entries.push_back({{"name",utf8(path.filename().native())},{"folder",utf8(path.parent_path().native())},{"bytes",std::move(size)}});
    }
};
const std::vector<std::pair<std::string,std::string>> names={
    {"updates","Загрузки Центра обновления"},{"temp","Временные файлы пользователя"},
    {"wtemp","Временные файлы Windows"},{"prefetch","Prefetch · файлы запуска"},
    {"nvidia","Кэши шейдеров NVIDIA"},{"amd","Кэш шейдеров AMD"},{"directx","DirectX Shader Cache"},
    {"logs","Текстовые журналы Windows Logs"},{"dumps","Дампы сбоев Windows"},{"recycle","Корзина"}
};
std::vector<Root> roots() {
    HANDLE raw{};
    if (!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&raw)) throw std::runtime_error("OpenProcessToken");
    Handle token(raw);
    wchar_t buffer[32768]{}; DWORD size=std::size(buffer);
    if (!GetUserProfileDirectoryW(token.get(),buffer,&size)) throw std::runtime_error("GetUserProfileDirectory");
    fs::path local=fs::path(buffer)/L"AppData/Local", win=windowsDir();
    std::vector<Root> r={{"updates",win/L"SoftwareDistribution/Download"},
        {"wtemp",win/L"Temp"},{"prefetch",win/L"Prefetch",L".pf"},
        {"nvidia",local/L"NVIDIA/DXCache"},{"nvidia",local/L"NVIDIA/GLCache"},{"nvidia",local/L"NVIDIA Corporation/NV_Cache"},
        {"amd",local/L"AMD/DxCache"},{"directx",local/L"D3DSCache"},{"logs",win/L"Logs",L".log"},
        {"dumps",win/L"Minidump",L".dmp"},{"dumps",win/L"MEMORY.DMP",L"",true}};
    // Only accept a user TEMP directory named Temp/Tmp below this user's profile.
    // An inherited TEMP value may otherwise refer to an unrelated folder or drive root.
    wchar_t temp[32768]{};
    DWORD length=GetEnvironmentVariableW(L"TEMP",temp,std::size(temp));
    if(length && length<std::size(temp)){
        auto p=fs::path(temp).lexically_normal();
        if(p.filename().empty())p=p.parent_path();
        auto prefix=fs::path(buffer).lexically_normal().native()+L"\\";
        if(_wcsnicmp(p.c_str(),prefix.c_str(),prefix.size())==0 &&
            (!_wcsicmp(p.filename().c_str(),L"Temp")||!_wcsicmp(p.filename().c_str(),L"Tmp")))
            r.push_back({"temp",p});
    }
    PWSTR data{};
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData,KF_FLAG_DEFAULT_PATH,nullptr,&data))) {
        r.push_back({"nvidia",fs::path(data)/L"NVIDIA Corporation/NV_Cache"}); CoTaskMemFree(data);
    }
    return r;
}
// Relative opens prevent a junction or renamed path from redirecting an elevated delete.
// The parent handles remain open without delete sharing for the full traversal.
using NtOpen = NTSTATUS (NTAPI*)(PHANDLE,ACCESS_MASK,POBJECT_ATTRIBUTES,PIO_STATUS_BLOCK,ULONG,ULONG);
Handle child(HANDLE parent,const std::wstring& name,bool list,bool erase,NTSTATUS& status) {
    static auto open=reinterpret_cast<NtOpen>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtOpenFile"));
    if (!open) throw std::runtime_error("NtOpenFile unavailable");
    if (name.empty() || name==L"." || name==L".." || name.find_first_of(L"\\/:")!=std::wstring::npos || name.size()>32766) {
        status=NTSTATUS(0xC0000033); return {};
    }
    UNICODE_STRING us{USHORT(name.size()*2),USHORT(name.size()*2),const_cast<wchar_t*>(name.c_str())};
    OBJECT_ATTRIBUTES attr{sizeof(attr),parent,&us,OBJ_CASE_INSENSITIVE};
    IO_STATUS_BLOCK io{}; HANDLE handle{};
    constexpr ULONG openReparse=0x00200000, sync=0x20;
    status=open(&handle,FILE_READ_ATTRIBUTES|SYNCHRONIZE|(list?FILE_LIST_DIRECTORY:0)|(erase?DELETE:0),
        &attr,&io,FILE_SHARE_READ|FILE_SHARE_WRITE,openReparse|sync);
    return status>=0 ? Handle(handle) : Handle();
}
void walk(HANDLE handle,const fs::path& path,const Root& root,bool erase,Count& c,int depth,Preview* preview);
void visit(HANDLE parent,const fs::path& path,const std::wstring& name,bool directory,const Root& root,bool erase,Count& c,int depth,Preview* preview) {
    if (!directory && !root.suffix.empty() && _wcsicmp(fs::path(name).extension().c_str(),root.suffix.c_str())) return;
    NTSTATUS status{};
    auto h=child(parent,name,directory,(erase||preview)&&!directory,status);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!h && root.single && status==NTSTATUS(0xC0000034))return;
    if (!h || !GetFileInformationByHandle(h.get(),&info) || (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) {++c.skipped;return;}
    if (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) {
        if (directory && depth<96) walk(h.get(),preview?path/name:fs::path(),root,erase,c,depth+1,preview);
        else ++c.skipped;
        return;
    }
    if (directory) {++c.skipped;return;}
    if (preview&&(info.dwFileAttributes&FILE_ATTRIBUTE_READONLY)){++c.skipped;return;}
    if (erase) {
        FILE_DISPOSITION_INFO disposition{TRUE};
        if (!SetFileInformationByHandle(h.get(),FileDispositionInfo,&disposition,sizeof(disposition))) {++c.skipped;return;}
    }
    auto bytes=(uint64_t(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
    if(preview)preview->add(c.files,path/name,bytes);
    c.bytes+=bytes; ++c.files;
}
void walk(HANDLE h,const fs::path& path,const Root& root,bool erase,Count& c,int depth,Preview* preview) {
    std::vector<unsigned long long> buffer(8192);
    while (GetFileInformationByHandleEx(h,FileIdBothDirectoryInfo,buffer.data(),DWORD(buffer.size()*8))) {
        if(!erase&&readCancelled())throw std::runtime_error("Подсчёт отменён.");
        auto cursor=reinterpret_cast<FILE_ID_BOTH_DIR_INFO*>(buffer.data());
        for (;;) {
            std::wstring name(cursor->FileName,cursor->FileNameLength/sizeof(wchar_t));
            if (name!=L"." && name!=L"..") {
                if (cursor->FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) ++c.skipped;
                else visit(h,path,name,(cursor->FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0,root,erase,c,depth,preview);
            }
            if (!cursor->NextEntryOffset) break;
            cursor=reinterpret_cast<FILE_ID_BOTH_DIR_INFO*>(reinterpret_cast<char*>(cursor)+cursor->NextEntryOffset);
        }
    }
    if (GetLastError()!=ERROR_NO_MORE_FILES) ++c.skipped;
}
void examine(const Root& root,bool erase,Count& c,Preview* preview=nullptr) {
    auto path=root.path.lexically_normal();
    if (path.root_name().native().size()!=2 || !path.is_absolute()) {++c.skipped;return;}
    std::vector<Handle> parents;
    parents.emplace_back(CreateFileW(path.root_path().c_str(),FILE_READ_ATTRIBUTES|FILE_LIST_DIRECTORY,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr));
    if (parents.back().get()==INVALID_HANDLE_VALUE) {++c.skipped;return;}
    auto dirs=root.single?path.parent_path():path;
    for (const auto& part:dirs.relative_path()) {
        NTSTATUS status{};
        auto h=child(parents.back().get(),part.native(),true,false,status);
        if (!h) {
            if (status!=NTSTATUS(0xC0000034) && status!=NTSTATUS(0xC000003A)) ++c.skipped;
            return;
        }
        FILE_ATTRIBUTE_TAG_INFO info{};
        if (!GetFileInformationByHandleEx(h.get(),FileAttributeTagInfo,&info,sizeof(info)) ||
            !(info.FileAttributes&FILE_ATTRIBUTE_DIRECTORY) || (info.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) {++c.skipped;return;}
        parents.push_back(std::move(h));
    }
    if (root.single) visit(parents.back().get(),path.parent_path(),path.filename().native(),false,root,erase,c,0,preview);
    else walk(parents.back().get(),path,root,erase,c,0,preview);
}
bool serviceStopped(const wchar_t* name) {
    auto scm=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);
    auto svc=scm?OpenServiceW(scm,name,SERVICE_QUERY_STATUS):nullptr;
    SERVICE_STATUS status{};
    bool stopped=svc && QueryServiceStatus(svc,&status) && status.dwCurrentState==SERVICE_STOPPED;
    if(svc) CloseServiceHandle(svc);
    if(scm) CloseServiceHandle(scm);
    return stopped;
}
bool updatesIdle(){return serviceStopped(L"wuauserv")&&serviceStopped(L"BITS");}
void recyclePreview(Preview& preview,Count& count,std::string& note){
    using Microsoft::WRL::ComPtr;
    preview.locations.push_back({{"path","Корзина Windows (все диски)"},{"suffix",""}});
    SHQUERYRBINFO info{sizeof(info)};
    if(FAILED(SHQueryRecycleBinW(nullptr,&info))){note="Корзина недоступна";return;}
    count.bytes=info.i64Size;
    if(info.i64NumItems==0)return;
    ComPtr<IShellItem> bin;
    ComPtr<IEnumShellItems> items;
    if(FAILED(SHGetKnownFolderItem(FOLDERID_RecycleBinFolder,KF_FLAG_DEFAULT,nullptr,IID_PPV_ARGS(&bin)))||
        FAILED(bin->BindToHandler(nullptr,BHID_EnumItems,IID_PPV_ARGS(&items)))){
        note="Не удалось получить список элементов Корзины.";
        return;
    }
    // The Recycle Bin column for the location from which a shell item was deleted.
    constexpr PROPERTYKEY originalLocation={{0x9b174b33,0x40ff,0x11d2,{0xa2,0x7e,0x00,0xc0,0x4f,0xc3,0x08,0x71}},2};
    constexpr PROPERTYKEY itemSize=INIT_PKEY_Size;
    ComPtr<IShellItem> item;
    HRESULT next=S_OK;
    while((next=items->Next(1,item.ReleaseAndGetAddressOf(),nullptr))==S_OK){
        if(readCancelled())throw std::runtime_error("Подсчёт отменён.");
        const auto index=count.files++;
        if(index<preview.offset||preview.entries.size()>=cleanupPageSize)continue;
        PWSTR name=nullptr,original=nullptr;
        item->GetDisplayName(SIGDN_NORMALDISPLAY,&name);
        ULONGLONG bytes=0;
        Json size=nullptr;
        ComPtr<IShellItem2> properties;
        if(SUCCEEDED(item.As(&properties))){
            properties->GetString(originalLocation,&original);
            if(SUCCEEDED(properties->GetUInt64(itemSize,&bytes)))size=bytes;
        }
        std::string file=name?utf8(name):"";
        std::string dir=original?utf8(original):"";
        CoTaskMemFree(name);CoTaskMemFree(original);
        preview.entries.push_back({{"name",std::move(file)},{"folder",std::move(dir)},{"bytes",std::move(size)}});
    }
    if(FAILED(next))note="Не удалось получить список элементов Корзины.";
}
}
const std::vector<std::pair<std::string,std::string>>& categories() {return names;}
#ifdef PULSE_DESKTOP_TEST
#include "../tests/cleaner_fixture.hpp"
#endif
Json clean(const std::set<std::string>& ids,bool erase) {
    const auto paths=roots(); Json result=Json::object();
    for(const auto& [id,label]:names) {
        if (!ids.contains(id)) continue;
        Count c; std::string note;
        if (id=="updates" && erase && !updatesIdle()) {
            note="Пропущено: Windows Update или BITS работает."; ++c.skipped;
        } else if (id=="recycle") {
            SHQUERYRBINFO info{sizeof(info)};
            auto hr=SHQueryRecycleBinW(nullptr,&info);
            if (FAILED(hr)) {note="Корзина недоступна";++c.skipped;}
            else if (!erase || !info.i64NumItems || SUCCEEDED(SHEmptyRecycleBinW(nullptr,nullptr,SHERB_NOCONFIRMATION|SHERB_NOPROGRESSUI|SHERB_NOSOUND))) {
                c.bytes=info.i64Size;c.files=info.i64NumItems;
            } else {++c.skipped;note="Не удалось очистить корзину";}
        } else if(id=="temp" && std::none_of(paths.begin(),paths.end(),[](const Root& r){return r.id=="temp";})){
            note="Нестандартный путь TEMP за пределами поддерживаемых папок Temp/Tmp профиля."; ++c.skipped;
        } else {
            for(const auto& root:paths) if(root.id==id) examine(root,erase,c);
        }
        result[id]={{"bytes",c.bytes},{"files",c.files},{"skipped",c.skipped},{"note",note}};
    }
    return result;
}
Json previewCleanup(const std::string& id,size_t offset){
    if(std::none_of(names.begin(),names.end(),[&](const auto& entry){return entry.first==id;}))
        throw std::invalid_argument("Unknown cleanup category");
    Preview preview{offset};
    Count count;
    std::string note;
    if(id=="recycle")recyclePreview(preview,count,note);
    else{
        const bool blocked=id=="updates"&&!updatesIdle();
        for(const auto& root:roots()){
            if(root.id!=id)continue;
            preview.locations.push_back({{"path",utf8(root.path.lexically_normal().make_preferred().native())},
                {"suffix",utf8(root.suffix)}});
            if(!blocked)examine(root,false,count,&preview);
        }
        if(blocked)note="Пропущено: Windows Update или BITS работает.";
        else if(id=="temp"&&preview.locations.empty())
            note="Нестандартный путь TEMP за пределами поддерживаемых папок Temp/Tmp профиля.";
    }
    return {{"locations",std::move(preview.locations)},{"entries",std::move(preview.entries)},{"offset",offset},
        {"files",count.files},{"bytes",count.bytes},{"skipped",count.skipped},{"note",std::move(note)}};
}
