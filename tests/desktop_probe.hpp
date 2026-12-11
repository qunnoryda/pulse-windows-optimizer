// Compiled only into build/qa/PulseProbe.exe. No input is sent to the desktop.
#pragma once
#include <psapi.h>
#include <filesystem>
#include <fstream>
#pragma comment(lib,"psapi.lib")
bool probePage(int page);
std::string probeState();
void verifyCleanerFixture();
void verifyCatalogSearch();
void verifyVisualPrimitives();
void verifyLocalization();
namespace probe {
using namespace std::chrono;
inline ULONGLONG first=0,settled=0,start=GetTickCount64();
inline int page=0;
inline bool captured=false;
inline int stableFrames=0;
inline SIZE_T idleWorkingSet=0;
inline std::chrono::steady_clock::time_point frameBegin;
inline std::vector<double> submission;
inline constexpr const char* shots[]={"dashboard","cleaner","performance","privacy","services",
    "interface","catalog","catalog-experimental","catalog-compact","performance-125","dialog-125",
    "dashboard-en","drive-space-en","cleanup-preview-en","programs-en",
    "dashboard-compact","programs-compact","cleaner-compact","startup-en","cleanup-preview-compact",
    "services-compact","services-125"};
inline int appliedLayout=-1;
inline bool benchmarking(){return page==2&&stableFrames>=3&&submission.size()<120;}
inline void writeReport(Json report){
    std::ofstream out("build/qa/report.json",std::ios::binary);
    out<<report.dump(2);
}
inline ULONGLONG ageMs(){
    FILETIME creation,exit,kernel,user,now;
    GetProcessTimes(GetCurrentProcess(),&creation,&exit,&kernel,&user);
    GetSystemTimePreciseAsFileTime(&now);
    auto ticks=[](FILETIME t){return (ULONGLONG(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
    return (ticks(now)-ticks(creation))/10000;
}
inline void capture(ID3D11Device* device,ID3D11DeviceContext* ctx,IDXGISwapChain* chain,const char* path){
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Texture2D> back,staging;
    if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back))))throw std::runtime_error("get screenshot buffer");
    D3D11_TEXTURE2D_DESC desc;back->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.MiscFlags=0;
    if(FAILED(device->CreateTexture2D(&desc,nullptr,&staging)))throw std::runtime_error("create screenshot buffer");
    ctx->CopyResource(staging.Get(),back.Get());D3D11_MAPPED_SUBRESOURCE map{};
    if(FAILED(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&map)))throw std::runtime_error("read screenshot buffer");
    BITMAPFILEHEADER file{};file.bfType=0x4D42;file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER);
    file.bfSize=file.bfOffBits+desc.Width*desc.Height*4;
    BITMAPINFOHEADER info{sizeof(info)};info.biWidth=desc.Width;info.biHeight=-LONG(desc.Height);info.biPlanes=1;info.biBitCount=32;
    std::ofstream out(path,std::ios::binary);out.write((char*)&file,sizeof(file));out.write((char*)&info,sizeof(info));
    std::vector<unsigned char> row(desc.Width*4);
    for(UINT y=0;y<desc.Height;++y){
        memcpy(row.data(),(char*)map.pData+y*map.RowPitch,row.size());
        for(UINT x=0;x<desc.Width;++x)std::swap(row[x*4],row[x*4+2]);
        out.write((char*)row.data(),row.size());
    }
    ctx->Unmap(staging.Get(),0);
}
inline void beforePresent(ID3D11Device* d,ID3D11DeviceContext* ctx,IDXGISwapChain* swap){
    if(!first || !probePage(page))return;
    if(!settled){settled=GetTickCount64();return;}
    if(GetTickCount64()-settled<(page==0?2600:235))return;
    ++stableFrames;
    if(benchmarking()){
        submission.push_back(duration<double,std::milli>(steady_clock::now()-frameBegin).count());
        return;
    }
    if(stableFrames<12)return;
    if(!captured){
        if(page==0){
            PROCESS_MEMORY_COUNTERS mem{};
            if(GetProcessMemoryInfo(GetCurrentProcess(),&mem,sizeof(mem)))idleWorkingSet=mem.WorkingSetSize;
        }
        auto path=std::string("build/qa/")+shots[page]+".bmp";
        capture(d,ctx,swap,path.c_str());
        captured=true;
    }
}
inline bool afterPresent(){
    if(!first)first=ageMs();
    if(GetTickCount64()-start>120000){writeReport({{"ok",false},{"error",probeState()}});return true;}
    if(!captured)return false;
    captured=false;stableFrames=0;settled=0;
    if(++page<int(std::size(shots))){probePage(page);return false;}
    PROCESS_MEMORY_COUNTERS_EX mem{};GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&mem,sizeof(mem));
    std::set<std::string> ids;for(auto& [id,name]:categories())ids.insert(id);
    verifyCleanerFixture();
    verifyCatalogSearch();
    verifyVisualPrimitives();
    verifyLocalization();
    const auto recycle=previewCleanup("recycle",0);
    if(recycle.at("locations").empty()||!recycle.at("entries").is_array())
        throw std::runtime_error("Recycle Bin preview is missing its location or entries");
    auto scan=clean(ids,false);
    std::sort(submission.begin(),submission.end());
    writeReport({{"ok",true},{"pages",8},{"screens",std::size(shots)},{"fonts_and_motion","passed"},{"scan",scan},{"first_present_ms",first},{"working_set_bytes",idleWorkingSet},{"after_capture_bytes",mem.WorkingSetSize},
        {"private_bytes",mem.PrivateUsage},{"fixture","passed"},{"catalog_search","passed"},{"catalog_risk_groups","passed"},{"section_grids","passed"},
        {"localization","passed"},{"cleanup_preview","passed"},
        {"frame_submission_p95_ms",submission.at(113)},{"state",probeState()}});
    return true;
}
}
