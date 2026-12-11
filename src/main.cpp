#include "pulse.hpp"
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include <d3d11.h>
#include <dwmapi.h>
#include <wrl/client.h>
#include <shellapi.h>
#ifdef PULSE_DESKTOP_TEST
#include "../tests/desktop_probe.hpp"
#endif

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND,UINT,WPARAM,LPARAM);
namespace {
using Microsoft::WRL::ComPtr;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;
ComPtr<IDXGISwapChain> swap;
ComPtr<ID3D11RenderTargetView> target;
UINT resizeW=0,resizeH=0;
ULONGLONG animatedUntil=0;
float scale=1;
bool clientAnimations=true;
void readMotionPreference(){
    BOOL value=TRUE;
    if(SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&value,0))clientAnimations=value!=FALSE;
}
void check(HRESULT hr) { if(FAILED(hr)) throw std::system_error(hr,std::system_category(),"Direct3D 11"); }
void buffer() {
    ComPtr<ID3D11Texture2D> texture;
    check(swap->GetBuffer(0,IID_PPV_ARGS(&texture)));
    check(device->CreateRenderTargetView(texture.Get(),nullptr,&target));
}
void graphics(HWND window) {
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount=2; desc.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.OutputWindow=window;
    desc.SampleDesc.Count=1; desc.Windowed=TRUE; desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
    HRESULT hr=E_FAIL;
    for(auto driver:{D3D_DRIVER_TYPE_HARDWARE,D3D_DRIVER_TYPE_WARP}) {
        hr=D3D11CreateDeviceAndSwapChain(nullptr,driver,nullptr,D3D11_CREATE_DEVICE_SINGLETHREADED,nullptr,0,D3D11_SDK_VERSION,
            &desc,&swap,&device,nullptr,&context);
        if(SUCCEEDED(hr)) break;
    }
    check(hr);buffer();
}
LRESULT CALLBACK procedure(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if ((msg>=WM_MOUSEFIRST&&msg<=WM_MOUSELAST)||(msg>=WM_KEYFIRST&&msg<=WM_KEYLAST)||
        msg==WM_MOUSELEAVE||msg==WM_PAINT||msg==WM_SIZE)
        animatedUntil=GetTickCount64()+220;
    if (ImGui_ImplWin32_WndProcHandler(w,msg,wp,lp)) return TRUE;
    switch(msg) {
        case WM_SETTINGCHANGE:readMotionPreference();break;
        case WM_GETMINMAXINFO: {
            auto m=reinterpret_cast<MINMAXINFO*>(lp);
            m->ptMinTrackSize={LONG(800*scale),LONG(520*scale)}; return 0;
        }
        case WM_DPICHANGED: {
            scale=HIWORD(wp)/96.f;
            if(ImGui::GetCurrentContext()) configureUi(scale);
            auto r=reinterpret_cast<RECT*>(lp);
            SetWindowPos(w,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER);return 0;
        }
        case WM_SIZE: if(wp!=SIZE_MINIMIZED) {resizeW=LOWORD(lp);resizeH=HIWORD(lp);} return 0;
        case WM_CLOSE:
            if(workPending()) { MessageBoxW(w,wide(tr("Дождитесь завершения текущей системной операции.")).c_str(),L"Pulse",MB_OK|MB_ICONINFORMATION);return 0; }
            cancelReads();DestroyWindow(w);return 0;
        case WM_DESTROY: PostQuitMessage(0);return 0;
        case WM_ERASEBKGND:return 1;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
}
float uiScale(){return scale;}
bool uiAnimationsAllowed(){return clientAnimations;}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
#ifdef PULSE_DESKTOP_TEST
    const wchar_t* mutexName=L"Global\\PulseOptimizer.Desktop.QA";
#else
    const wchar_t* mutexName=L"Global\\PulseOptimizer.Desktop.v1";
#endif
    Handle single(CreateMutexW(nullptr,FALSE,mutexName));
    if(!single || GetLastError()==ERROR_ALREADY_EXISTS) {
#ifdef PULSE_DESKTOP_TEST
        probe::writeReport({{"ok",false},{"error","Desktop test already running or its mutex is unavailable."}});
#else
        MessageBoxW(nullptr,wide(tr("Другой экземпляр Pulse уже работает или занят системный mutex.")).c_str(),L"Pulse",MB_OK);
#endif
        return 1;
    }
    try {
        CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        ImGui_ImplWin32_EnableDpiAwareness();
        readMotionPreference();
        scale=GetDpiForSystem()/96.f;
        WNDCLASSEXW wc{sizeof(wc)};wc.hInstance=instance;wc.lpfnWndProc=procedure;wc.lpszClassName=L"PulseOptimizerDesktop";
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(201));
        if(!RegisterClassExW(&wc)) throw std::runtime_error("RegisterClassEx");
        RECT area{};SystemParametersInfoW(SPI_GETWORKAREA,0,&area,0);
        RECT desired{0,0,LONG(1160*scale),LONG(760*scale)};
        AdjustWindowRectExForDpi(&desired,WS_OVERLAPPEDWINDOW,FALSE,0,UINT(scale*96));
        int width=std::min<LONG>(area.right-area.left,desired.right-desired.left);
        int height=std::min<LONG>(area.bottom-area.top,desired.bottom-desired.top);
        HWND w=CreateWindowExW(0,wc.lpszClassName,L"Pulse — Windows Optimizer",WS_OVERLAPPEDWINDOW,
            area.left+(area.right-area.left-width)/2,area.top+(area.bottom-area.top-height)/2,width,height,nullptr,nullptr,instance,nullptr);
        if(!w) throw std::runtime_error("CreateWindow");
        BOOL dark=TRUE;DwmSetWindowAttribute(w,20,&dark,sizeof(dark));
        const COLORREF caption=RGB(13,20,31);
        DwmSetWindowAttribute(w,35,&caption,sizeof(caption));
        graphics(w);IMGUI_CHECKVERSION();ImGui::CreateContext();
        auto& io=ImGui::GetIO();io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;io.IniFilename=nullptr;io.LogFilename=nullptr;
        const auto fontDirectory=windowsDir()+L"\\Fonts\\";
        for(int id:{106,107}){
            auto res=FindResourceW(instance,MAKEINTRESOURCEW(id),RT_RCDATA);
            auto data=LockResource(LoadResource(instance,res));
            ImFontConfig cfg;cfg.FontDataOwnedByAtlas=false;
            if(!data||!io.Fonts->AddFontFromMemoryTTF(data,SizeofResource(instance,res),0,&cfg))
                throw std::runtime_error("Embedded Golos Text font unavailable");
            const auto path=fontDirectory+(id==106?L"segoeui.ttf":L"segoeuib.ttf");
            ImFontConfig fallback;
            fallback.MergeMode=true;
            if(GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)
                io.Fonts->AddFontFromFileTTF(utf8(path).c_str(),0,&fallback);
        }
        configureUi(scale);ImGui_ImplWin32_Init(w);ImGui_ImplDX11_Init(device.Get(),context.Get());
        ShowWindow(w,show);UpdateWindow(w);
        MSG msg{};
        while(msg.message!=WM_QUIT) {
            while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                if(msg.message==WM_QUIT) break;
                TranslateMessage(&msg);DispatchMessageW(&msg);
            }
            if(msg.message==WM_QUIT) break;
            if(IsIconic(w)) {MsgWaitForMultipleObjectsEx(0,nullptr,350,QS_ALLINPUT,MWMO_INPUTAVAILABLE);continue;}
#ifdef PULSE_DESKTOP_TEST
            if(probe::page>=8&&probe::page<int(std::size(probe::shots))&&probe::appliedLayout!=probe::page){
                probe::appliedLayout=probe::page;
                bool compact=probe::page==8||(probe::page>=15&&probe::page<=17)||probe::page==19||probe::page==20;
                scale=compact?1.f:1.25f;
                configureUi(scale);
                RECT client{0,0,compact?804L:1450L,compact?520L:950L};
                AdjustWindowRectExForDpi(&client,WS_OVERLAPPEDWINDOW,FALSE,0,GetDpiForWindow(w));
                SetWindowPos(w,nullptr,0,0,client.right-client.left,client.bottom-client.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            }
#endif
            if(resizeW && resizeH) {
                context->OMSetRenderTargets(0,nullptr,nullptr);target.Reset();
                check(swap->ResizeBuffers(0,resizeW,resizeH,DXGI_FORMAT_UNKNOWN,0));buffer();resizeW=resizeH=0;
            }
            ImGui_ImplDX11_NewFrame();ImGui_ImplWin32_NewFrame();ImGui::NewFrame();
#ifdef PULSE_DESKTOP_TEST
            probe::frameBegin=std::chrono::steady_clock::now();
#endif
            drawApp(w);ImGui::Render();
            float bg[]={.043f,.063f,.094f,1};
            context->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);context->ClearRenderTargetView(target.Get(),bg);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
#ifdef PULSE_DESKTOP_TEST
            probe::beforePresent(device.Get(),context.Get(),swap.Get());
#endif
            check(swap->Present(1,0));
#ifdef PULSE_DESKTOP_TEST
            if(probe::afterPresent())PostQuitMessage(0);
            if(probe::benchmarking())animatedUntil=GetTickCount64()+50;
#endif
            const bool dragging=ImGui::IsMouseDown(ImGuiMouseButton_Left)&&ImGui::IsAnyItemActive();
            if(GetTickCount64()>animatedUntil&&!uiMotionPending()&&!dragging)
                MsgWaitForMultipleObjectsEx(0,nullptr,180,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        }
        ImGui_ImplDX11_Shutdown();ImGui_ImplWin32_Shutdown();ImGui::DestroyContext();CoUninitialize();
        return 0;
    } catch (const std::exception& e) {
#ifdef PULSE_DESKTOP_TEST
        probe::writeReport({{"ok",false},{"error",e.what()}});
#else
        MessageBoxW(nullptr,wide(e.what()).c_str(),L"Pulse",MB_ICONERROR);
#endif
        return 1;
    }
}
