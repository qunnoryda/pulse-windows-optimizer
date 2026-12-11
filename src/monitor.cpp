#include "pulse.hpp"
#include <dxgi.h>
#include <wrl/client.h>
#include <cmath>
#include <map>
#include <winternl.h>
#include <d3dkmthk.h>

namespace {
std::wstring reg(HKEY hive,const wchar_t* path,const wchar_t* name) {
    wchar_t buffer[512]{};
    DWORD size=sizeof(buffer);
    return RegGetValueW(hive,path,name,RRF_RT_REG_SZ,nullptr,buffer,&size)==ERROR_SUCCESS ? buffer : L"";
}
unsigned long long ticks(FILETIME t) { return (static_cast<unsigned long long>(t.dwHighDateTime)<<32)|t.dwLowDateTime; }
std::vector<DriveSpace> readDriveSpace(){
    std::vector<DriveSpace> drives;
    const DWORD mask=GetLogicalDrives();
    for(unsigned i=0;i<26;++i){
        if(!(mask&(1u<<i)))continue;
        const wchar_t root[]={wchar_t(L'A'+i),L':',L'\\',L'\0'};
        if(GetDriveTypeW(root)!=DRIVE_FIXED)continue;
        DriveSpace drive{char('A'+i)};
        ULARGE_INTEGER available{},capacity{};
        if(GetDiskFreeSpaceExW(root,&available,&capacity,nullptr)){
            drive.capacity=capacity.QuadPart;
            drive.available=std::min(available.QuadPart,capacity.QuadPart);
        }
        drives.push_back(drive);
    }
    return drives;
}
struct GpuNode {LUID adapter;ULONG index;LONGLONG previous=-1;};
struct GraphicsMonitor {
    Metrics info;
    std::vector<GpuNode> nodes;
    std::chrono::steady_clock::time_point sampled{};
    GraphicsMonitor() {
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))return;
        std::set<std::pair<LONG,DWORD>> seen;
        std::map<std::wstring,unsigned> models;
        for(UINT i=0;;++i){
            Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
            if(factory->EnumAdapters1(i,&adapter)!=S_OK)break;
            DXGI_ADAPTER_DESC1 desc{};
            if(FAILED(adapter->GetDesc1(&desc)) || (desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE))continue;
            if(!seen.emplace(desc.AdapterLuid.HighPart,desc.AdapterLuid.LowPart).second)continue;
            D3DKMT_OPENADAPTERFROMLUID open{};open.AdapterLuid=desc.AdapterLuid;
            const bool opened=D3DKMTOpenAdapterFromLuid(&open)>=0;
            if(opened){
                // Virtual monitors (emulators, remote desktop tools) are listed under the name
                // of the GPU that renders for them and must not be counted as another card.
                D3DKMT_ADAPTERTYPE type{};
                D3DKMT_QUERYADAPTERINFO query{open.hAdapter,KMTQAITYPE_ADAPTERTYPE,&type,sizeof(type)};
                if(D3DKMTQueryAdapterInfo(&query)>=0&&type.IndirectDisplayDevice){
                    D3DKMT_CLOSEADAPTER close{open.hAdapter};D3DKMTCloseAdapter(&close);
                    continue;
                }
            }
            ++models[desc.Description];
            D3DKMT_QUERYSTATISTICS stats{};
            stats.Type=D3DKMT_QUERYSTATISTICS_ADAPTER;stats.AdapterLuid=desc.AdapterLuid;
            if(D3DKMTQueryStatistics(&stats)>=0)
                for(ULONG n=0;n<stats.QueryResult.AdapterInformation.NodeCount;++n)nodes.push_back({desc.AdapterLuid,n});
            if(opened){
                D3DKMT_WDDM_2_7_CAPS caps{};
                D3DKMT_QUERYADAPTERINFO query{open.hAdapter,KMTQAITYPE_WDDM_2_7_CAPS,&caps,sizeof(caps)};
                if(D3DKMTQueryAdapterInfo(&query)>=0){
                    info.hagsKnown=true;info.hagsSupported|=bool(caps.HwSchSupported);info.hagsEnabled|=bool(caps.HwSchEnabled);
                }
                D3DKMT_CLOSEADAPTER close{open.hAdapter};D3DKMTCloseAdapter(&close);
            }
        }
        for(const auto& [name,count]:models){
            if(!info.gpu.empty())info.gpu+=" / ";
            if(count>1)info.gpu+=std::to_string(count)+" × ";
            info.gpu+=utf8(name);
        }
    }
    double load(){
        auto now=std::chrono::steady_clock::now();
        double elapsed=std::chrono::duration<double>(now-sampled).count()*10000000.;
        double busiest=-1;
        for(auto& n:nodes){
            D3DKMT_QUERYSTATISTICS stats{};
            stats.Type=D3DKMT_QUERYSTATISTICS_NODE;stats.AdapterLuid=n.adapter;stats.QueryNode.NodeId=n.index;
            if(D3DKMTQueryStatistics(&stats)<0){n.previous=-1;continue;}
            auto current=stats.QueryResult.NodeInformation.GlobalInformation.RunningTime.QuadPart;
            if(n.previous>=0 && current>=n.previous && elapsed>0)
                busiest=std::max(busiest,(current-n.previous)*100./elapsed);
            n.previous=current;
        }
        sampled=now;return std::min(busiest,100.);
    }
};
}
Metrics sample(bool refreshDrives) {
    static Metrics info=[] {
        Metrics m;
        m.cpu=utf8(reg(HKEY_LOCAL_MACHINE,L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",L"ProcessorNameString"));
        auto path=L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
        auto build=reg(HKEY_LOCAL_MACHINE,path,L"CurrentBuild");
        auto edition=reg(HKEY_LOCAL_MACHINE,path,L"EditionID");
        m.os=utf8((wcstol(build.c_str(),nullptr,10)>=22000?L"Windows 11 ":L"Windows 10 ")+edition+
            L" · "+reg(HKEY_LOCAL_MACHINE,path,L"DisplayVersion")+L" ("+build+L")");
        return m;
    }();
    Metrics m=info;
    static std::vector<DriveSpace> drives;
    if(refreshDrives)drives=readDriveSpace();
    m.drives=drives;
    static GraphicsMonitor gpu;
    m.gpu=gpu.info.gpu.empty()?"Нет данных DXGI":gpu.info.gpu;
    m.hagsKnown=gpu.info.hagsKnown;m.hagsSupported=gpu.info.hagsSupported;m.hagsEnabled=gpu.info.hagsEnabled;
    m.gpuLoad=gpu.load();
    static unsigned long long lastTotal=0,lastIdle=0;
    FILETIME idle,kernel,user;
    if (GetSystemTimes(&idle,&kernel,&user)) {
        auto total=ticks(kernel)+ticks(user), nowIdle=ticks(idle);
        if (lastTotal && total>lastTotal) m.cpuLoad=std::clamp(100.0*(1.0-double(nowIdle-lastIdle)/(total-lastTotal)),0.0,100.0);
        lastTotal=total; lastIdle=nowIdle;
    }
    MEMORYSTATUSEX mem{sizeof(mem)};
    if (GlobalMemoryStatusEx(&mem)) {
        m.memoryLoad=mem.dwMemoryLoad; m.totalGB=mem.ullTotalPhys/1073741824.0;
        m.usedGB=(mem.ullTotalPhys-mem.ullAvailPhys)/1073741824.0;
    }
    return m;
}
