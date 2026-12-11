#pragma once
#include <windows.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <set>
#include <string>
#include <vector>

using Json = nlohmann::json;
struct CloseHandleFn {
    void operator()(void* h) const { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};
using Handle = std::unique_ptr<void, CloseHandleFn>;
std::string utf8(std::wstring_view value);
std::wstring wide(std::string_view value);
std::string resource(int id);
bool englishUi();
bool setUiLanguage(bool english,bool persist=true);
const char* tr(const char* original);
const std::string& tweakText(const Json& tweak,const char* field);
std::wstring windowsDir();
Json invoke(const Json& request);
void cancelReads();
bool readCancelled();
Json clean(const std::set<std::string>& ids, bool remove);
constexpr size_t cleanupPageSize=500;
Json previewCleanup(const std::string& id,size_t offset);
const std::vector<std::pair<std::string,std::string>>& categories();
struct DriveSpace {
    char letter;
    uint64_t available = 0, capacity = 0;
};
struct Metrics {
    std::string cpu, gpu, os;
    std::vector<DriveSpace> drives;
    double cpuLoad = -1, gpuLoad = -1, usedGB = 0, totalGB = 0;
    int memoryLoad = -1;
    bool hagsKnown=false,hagsSupported=false,hagsEnabled=false;
};
Metrics sample(bool refreshDrives);
void drawApp(HWND hwnd);
bool workPending();
float uiScale();
bool uiAnimationsAllowed();
bool uiMotionPending();
void configureUi(float scale);
