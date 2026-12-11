#include "pulse.hpp"
#include <array>
#include <atomic>
#include <system_error>

namespace {
std::atomic<bool> closing=false;
void require(BOOL result, const char* message) {
    if (!result) throw std::system_error(GetLastError(), std::system_category(), message);
}
struct Pipe {
    Handle read, write;
    Pipe() {
        SECURITY_ATTRIBUTES attr{sizeof(attr), nullptr, TRUE};
        HANDLE r, w;
        require(CreatePipe(&r,&w,&attr,0),"CreatePipe");
        read.reset(r); write.reset(w);
    }
};
}
void cancelReads(){closing.store(true);}
bool readCancelled(){return closing.load();}
std::string utf8(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8,0,w.data(),int(w.size()),nullptr,0,nullptr,nullptr);
    std::string s(n,0);
    WideCharToMultiByte(CP_UTF8,0,w.data(),int(w.size()),s.data(),n,nullptr,nullptr);
    return s;
}
std::wstring wide(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
    if (!n) throw std::runtime_error("Invalid UTF-8");
    std::wstring w(n,0);
    MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),w.data(),n);
    return w;
}
std::wstring windowsDir() {
    wchar_t path[MAX_PATH]{};
    if (!GetWindowsDirectoryW(path,MAX_PATH)) throw std::runtime_error("GetWindowsDirectory");
    return path;
}
std::string resource(int id) {
    auto entry = FindResourceW(nullptr,MAKEINTRESOURCEW(id),RT_RCDATA);
    auto ptr = entry ? LockResource(LoadResource(nullptr,entry)) : nullptr;
    if (!ptr) throw std::runtime_error("Embedded resource missing");
    return {static_cast<const char*>(ptr),SizeofResource(nullptr,entry)};
}
Json invoke(const Json& request) {
    auto localized=request;
    localized["language"]=englishUi()?"en":"ru";
    auto payload = Json{{"source",resource(101)},{"request",localized},{"catalog",Json::parse(resource(102))}}.dump();
    Pipe in,out;
    require(SetHandleInformation(in.write.get(),HANDLE_FLAG_INHERIT,0),"stdin");
    require(SetHandleInformation(out.read.get(),HANDLE_FLAG_INHERIT,0),"stdout");
    wchar_t sys[MAX_PATH]{};
    require(GetSystemDirectoryW(sys,MAX_PATH),"System32");
    std::wstring exe = std::wstring(sys) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    // Only the embedded worker is compiled as a script. All request fields remain data.
    std::wstring command = L"\"" + exe + LR"PS(" -NoLogo -NoProfile -NonInteractive -Command "$ErrorActionPreference='Stop'; $env:PSModulePath=$PSHOME+'\Modules'; [Console]::InputEncoding=New-Object Text.UTF8Encoding($false); [Console]::OutputEncoding=[Console]::InputEncoding; try { $p=ConvertFrom-Json -InputObject ([Console]::In.ReadToEnd()); $d=& ([scriptblock]::Create($p.source)) $p.request $p.catalog; $r=@{ok=$true;data=$d} } catch { $r=@{ok=$false;error=$_.Exception.Message} }; [Console]::Write((ConvertTo-Json -InputObject $r -Depth 14 -Compress))")PS";
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags=STARTF_USESTDHANDLES; si.hStdInput=in.read.get();
    si.hStdOutput=out.write.get(); si.hStdError=out.write.get();
    PROCESS_INFORMATION pi{};
    require(CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,sys,&si,&pi),"PowerShell");
    Handle process(pi.hProcess), thread(pi.hThread);
    in.read.reset(); out.write.reset();
    // Write on a separate thread so startup errors on stderr cannot deadlock the pipes.
    auto writer = std::async(std::launch::async,[h=std::move(in.write),p=std::move(payload)]() mutable {
        DWORD n=0;
        bool sent=WriteFile(h.get(),p.data(),DWORD(p.size()),&n,nullptr) && n==p.size();
        h.reset();
        return sent;
    });
    std::string response;
    std::array<char,8192> buffer;
    auto deadline=std::chrono::steady_clock::now()+std::chrono::minutes(5);
    for (;;) {
        DWORD available=0,n=0;
        if (!PeekNamedPipe(out.read.get(),nullptr,0,nullptr,&available,nullptr)) break;
        if (available) {
            if (!ReadFile(out.read.get(),buffer.data(),std::min<DWORD>(available,buffer.size()),&n,nullptr)) break;
            response.append(buffer.data(),n);
        } else if (WaitForSingleObject(process.get(),20)==WAIT_OBJECT_0) {
            if (!PeekNamedPipe(out.read.get(),nullptr,0,nullptr,&available,nullptr) || !available) break;
        }
        if((request.at("action")=="snapshot"||request.at("action")=="programs")&&readCancelled()){
            TerminateProcess(process.get(),ERROR_CANCELLED);
            throw std::runtime_error(tr("Чтение отменено."));
        }
        if (response.size()>4*1024*1024 || std::chrono::steady_clock::now()>deadline) {
            TerminateProcess(process.get(),ERROR_TIMEOUT);
            throw std::runtime_error(tr("Превышен лимит ожидания или размера ответа PowerShell. Проверьте текущее состояние."));
        }
    }
    if (!writer.get() || response.empty()) throw std::runtime_error(tr("Нет ответа системного процесса PowerShell."));
    auto result=Json::parse(response,nullptr,false);
    if (result.is_discarded()) throw std::runtime_error(tr("Некорректный ответ PowerShell: ")+response.substr(0,640));
    if (!result.value("ok",false)) throw std::runtime_error(result.value("error",std::string("PowerShell error")));
    return result.at("data");
}
