#include "pulse.hpp"
#include "imgui.h"
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <format>
#include <map>
#include <sstream>

namespace ui {
constexpr ImU32 bg=IM_COL32(11,16,24,255),panel=IM_COL32(14,22,34,255),card=IM_COL32(20,30,46,255),
    control=IM_COL32(27,39,57,255),line=IM_COL32(43,58,79,255),
    fg=IM_COL32(243,248,255,255),muted=IM_COL32(177,191,211,255),cyan=IM_COL32(83,232,248,255),
    violet=IM_COL32(174,157,255,255),green=IM_COL32(102,228,175,255),amber=IM_COL32(255,201,119,255),red=IM_COL32(255,137,156,255);
const char* nav[]={"Обзор","Очистка","Производительность","Приватность","Службы","Интерфейс","Все твики"};
const char* keys[]={"dashboard","clean","performance","privacy","services","interface","catalog"};
constexpr int catalogPage=6;
constexpr float sidebarWidth=240,contentLeft=266,contentMargin=28;
const char* riskLabels[]={"Безопасно","Продвинутый","Экспериментально"};
const char* riskHints[]={"Подходит большинству пользователей","Может отключить редко используемую функцию","Только для опытных пользователей"};
const char* riskIcons[]={"safe","advanced","danger"};
const ImU32 riskColors[]={green,amber,red};
float px(float v){return v*uiScale();}
ImVec2 vec(float x,float y){return {px(x),px(y)};}
ImVec4 color(ImU32 c){return ImGui::ColorConvertU32ToFloat4(c);}
template<typename... Args>
std::string tf(const char* pattern,Args&&... args){
    return std::vformat(tr(pattern),std::make_format_args(args...));
}
ImU32 mix(ImU32 source,ImU32 target,float ratio){
    auto a=color(source),b=color(target);
    return ImGui::ColorConvertFloat4ToU32({std::lerp(a.x,b.x,ratio),std::lerp(a.y,b.y,ratio),
        std::lerp(a.z,b.z,ratio),std::lerp(a.w,b.w,ratio)});
}
bool frameMotion=false;
ULONGLONG frameTime=0;
float progressSince(ULONGLONG start,DWORD duration,DWORD delay=0,bool enabled=uiAnimationsAllowed()){
    if(!start||!enabled)return 1.f;
    const auto elapsed=frameTime>=start?frameTime-start:0;
    if(elapsed>=duration+delay)return 1.f;
    frameMotion=true;
    return elapsed<=delay?0.f:float(elapsed-delay)/float(duration);
}
float easeOut(float progress){
    float left=1.f-progress;
    return 1.f-left*left*left;
}
struct Tween {
    float from=0,target=0;
    ULONGLONG start=0;
    bool initialized=false;

    float value(ULONGLONG now,DWORD duration) const {
        float progress=std::min(1.f,float(now-start)/float(duration));
        return std::lerp(from,target,easeOut(progress));
    }
    float toward(float next,DWORD duration=175,bool enabled=uiAnimationsAllowed()) {
        if(!initialized||!enabled){
            from=target=next;start=frameTime;initialized=true;
            return next;
        }
        float current=value(frameTime,duration);
        if(next!=target){from=current;target=next;start=frameTime;}
        if(from!=target&&frameTime-start<duration)frameMotion=true;
        return current;
    }
};
struct App {
    Json catalog=Json::parse(resource(102)), icons=Json::parse(resource(103));
    Json snapshot=Json::object(), sizes=Json::object(), pending,cleanupPreview;
    int tab=0;
    bool started=false,mutation=false,error=false,openConfirm=false,openDetail=false;
    std::string status="Чтение параметров Windows…", detail,confirmTitle,confirmBody;
    std::set<std::string> files,apps;
    std::set<std::string> selected;
    std::array<char,160> query{};
    int category=0, riskFilter=0, stateFilter=0;
    bool focusSearch=false, catalogScrollTop=false;
    bool localeRefresh=false,openCleanupPreview=false,previewScrollTop=false;
    std::string cleanupCategory,cleanupError;
    std::array<std::array<float,48>,3> readings{};
    std::array<Tween,7> navHover,navActive;
    std::array<Tween,3> graphLevel;
    Tween indexRing,pageAccent;
    ULONGLONG pageEnteredAt=0,catalogRevealAt=0,refreshAt=0,modalOpenedAt=0;
    std::map<std::string,Tween> tileHover;
    int animatedPage=-1;
    size_t readPos=0, readSize=0;
    std::future<Json> job;
    std::future<Metrics> metricsJob;
    ULONGLONG nextMetric=0;
    Metrics metrics;
};
App& app(){static App a;return a;}
bool busy(){return app().job.valid();}
bool ready(){return app().snapshot.contains("settings");}
void label(const std::string& s,ImU32 c=fg,float size=18) {
    ImGui::PushFont(size>=19?ImGui::GetIO().Fonts->Fonts[1]:nullptr,size);ImGui::TextColored(color(c),"%s",s.c_str());ImGui::PopFont();
}
void wrap(const std::string& s,ImU32 c=muted,float size=17){
    ImGui::PushStyleColor(ImGuiCol_Text,c);ImGui::PushFont(size>=19?ImGui::GetIO().Fonts->Fonts[1]:nullptr,size);
    ImGui::TextWrapped("%s",s.c_str());ImGui::PopFont();ImGui::PopStyleColor();
}
std::string fitLabel(const std::string& text,float width){
    const auto newline=text.find_first_of("\r\n");
    const char* first=text.data();
    const char* last=first+(newline==std::string::npos?text.size():newline);
    if(newline==std::string::npos&&ImGui::CalcTextSize(first,last).x<=width)return text;
    constexpr char dots[]="…";
    const float reserve=ImGui::CalcTextSize(dots).x;
    if(width<=reserve)return {};
    const char* stop=last;
    ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(),width-reserve,0,first,last,&stop);
    return std::string(first,stop)+dots;
}
float centeredText(const std::string& text,float x,float y,float maxWidth,float size,ImU32 tint){
    ImGui::PushFont(size>=19?ImGui::GetIO().Fonts->Fonts[1]:nullptr,size);
    auto clipped=fitLabel(text,maxWidth);
    auto bounds=ImGui::CalcTextSize(clipped.c_str());
    ImGui::GetWindowDrawList()->AddText({x,y-bounds.y*.5f},tint,clipped.c_str());
    ImGui::PopFont();
    return bounds.x;
}
void gap(float h=6){ImGui::Dummy(vec(0,h));}
void icon(const std::string& k,ImVec2 p,float size,ImU32 tint,float angle=0){
    auto d=ImGui::GetWindowDrawList();
    const float cosA=std::cos(angle),sinA=std::sin(angle);
    const float radius=px(size)/24.f;
    const ImVec2 center{p.x+px(size)*.5f,p.y+px(size)*.5f};
    for(const auto& path:app().icons.at(k)){
        for(const auto& v:path){
            float x=(v[0].get<float>()-12)*radius,y=(v[1].get<float>()-12)*radius;
            d->PathLineTo({center.x+x*cosA-y*sinA,center.y+x*sinA+y*cosA});
        }
        d->PathStroke(tint,0,px(size*(k=="pulse"?.063f:.072f)));
    }
}
void iconRow(const char* glyph,const std::string& title,ImU32 tint,float height=32,float fontSize=17,
    const std::string& count={},const char* hint=nullptr){
    auto p=ImGui::GetCursorScreenPos();
    float width=ImGui::GetContentRegionAvail().x;
    float mid=p.y+px(height*.5f);
    auto d=ImGui::GetWindowDrawList();
    d->AddRectFilled({p.x,mid-px(14)},{p.x+px(28),mid+px(14)},mix(control,tint,.10f),px(8));
    icon(glyph,{p.x+px(5),mid-px(9)},18,tint);
    float left=p.x+px(37);
    float labelWidth=centeredText(title,left,mid,width-px(count.empty()?37:86),fontSize,tint);
    if(!count.empty()){
        float countLeft=left+labelWidth+px(10);
        d->AddRectFilled({countLeft,mid-px(10)},{countLeft+px(32),mid+px(10)},control,px(6));
        centeredText(count,countLeft+px(7),mid,px(25),13,muted);
    }
    ImGui::Dummy({std::min(width,px(37)+labelWidth+px(count.empty()?0:43)),px(height)});
    if(hint)ImGui::SetItemTooltip("%s",hint);
}
void place(float x,float y){ImGui::SetCursorPos(vec(x,y));}
bool startCard(const char* id,float h,float width=0){
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,vec(18,12));
    auto flags=ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding;
    if(h==0) flags|=ImGuiChildFlags_AutoResizeY|ImGuiChildFlags_AlwaysAutoResize;
    return ImGui::BeginChild(id,{px(width),px(h)},flags,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
}
void endCard(){ImGui::EndChild();ImGui::PopStyleVar();}
bool button(const char* s,bool enabled=true){
    ImGui::BeginDisabled(!enabled||busy());
    bool hit=ImGui::Button(s);
    ImGui::EndDisabled();return hit;
}
void beginJob(std::string status,bool change,std::function<Json()> fn){
    if(busy())return;
    auto& a=app();a.status=std::move(status);a.error=false;a.mutation=change;
    a.job=std::async(std::launch::async,[fn=std::move(fn)]{
        CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        struct Exit{~Exit(){CoUninitialize();}} exit;
        return fn();
    });
}
void refresh(){
    beginJob(tr("Чтение параметров Windows…"),false,[]{return Json{{"snapshot",invoke({{"action","snapshot"}})}};});
}
void ask(std::string title,std::string body,Json op){
    auto& a=app();a.confirmTitle=std::move(title);a.confirmBody=std::move(body);a.pending=std::move(op);a.openConfirm=true;
}
std::string bytes(uint64_t n){
    if(n>=1073741824)return tf("{:.2f} ГБ",n/1073741824.);
    return tf("{:.2f} МБ",n/1048576.);
}
std::string fileBytes(uint64_t n){
    if(n<1024)return tf("{} Б",n);
    if(n<1048576)return tf("{:.1f} КБ",n/1024.);
    return bytes(n);
}
void execute(const Json& request){
    beginJob(tr("Выполняется операция…"),true,[request] {
        Json result;
        if(request.at("action")=="clean") {
            auto ids=request.at("ids").get<std::set<std::string>>();
            auto report=clean(ids,true);uint64_t total=0,skip=0;std::string detail;
            for(const auto& [id,name]:categories())if(report.contains(id)){
                auto& v=report.at(id);total+=v.at("bytes").get<uint64_t>();skip+=v.at("skipped").get<uint64_t>();
                detail+=std::string(tr(name.c_str()))+" — "+bytes(v.at("bytes"))+tr("; пропущено ")+
                    std::to_string(v.at("skipped").get<uint64_t>())+" "+tr(v.value("note","").c_str())+"\n";
            }
            result["message"]=tr("Обработано ")+bytes(total)+tr(". Пропущено: ")+std::to_string(skip)+".";
            result["detail"]=detail;
            std::set<std::string> all;for(auto& [id,name]:categories())all.insert(id);
            result["sizes"]=clean(all,false);
        } else {
            try {auto response=invoke(request);result["message"]=response.value("message",tr("Готово."));}
            catch(const std::exception& e){result["error"]=e.what();}
            result["snapshot"]=invoke({{"action","snapshot"}});
        }
        return result;
    });
}
std::wstring profilePath(HWND w,bool save){
    wchar_t file[32768]{};if(save)wcscpy_s(file,L"pulse-profile.json");
    OPENFILENAMEW of{sizeof(of)};of.hwndOwner=w;
    of.lpstrFilter=englishUi()?L"Pulse profile (*.json)\0*.json\0\0":L"Профиль Pulse (*.json)\0*.json\0\0";
    of.lpstrFile=file;of.nMaxFile=std::size(file);of.lpstrDefExt=L"json";
    of.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    if(save?GetSaveFileNameW(&of):GetOpenFileNameW(&of))return file;
    if(CommDlgExtendedError())throw std::runtime_error(tr("Не удалось открыть диалог выбора файла."));
    return {};
}
void saveProfile(const std::wstring& path,const std::string& data){
    GUID id{};wchar_t suffix[40]{};
    if(FAILED(CoCreateGuid(&id))||!StringFromGUID2(id,suffix,40))throw std::runtime_error(tr("Не удалось создать временное имя профиля."));
    auto temp=std::filesystem::path(path).parent_path()/(std::wstring(suffix)+L".tmp");
    Handle output(CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
    if(output.get()==INVALID_HANDLE_VALUE)throw std::runtime_error(tr("Ошибка создания файла профиля."));
    DWORD written=0;
    bool ok=WriteFile(output.get(),data.data(),DWORD(data.size()),&written,nullptr)&&written==data.size()&&FlushFileBuffers(output.get());
    output.reset();
    if(!ok||!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
        DeleteFileW(temp.c_str());throw std::runtime_error(tr("Не удалось сохранить профиль. Проверьте права и свободное место."));
    }
}
void profile(HWND w,bool save){
    std::wstring path=profilePath(w,save);if(path.empty())return;
    auto& a=app();Json ids=Json::array(),allowed=Json::object();
    for(const auto& t:a.catalog){
        auto id=t.at("id").get<std::string>();allowed[id]=tweakText(t,"title");
        if(a.snapshot.at("settings").at(id).value("active",false))ids.push_back(id);
    }
    allowed["hags-off"]=tr("Выключить HAGS");
    if(a.snapshot.at("settings").at("hags").value("mode",0)==1)ids.push_back("hags-off");
    beginJob(save?tr("Экспорт профиля…"):tr("Чтение профиля…"),false,[=]{
        if(save){
            auto data=Json{{"version",1},{"enable",ids}}.dump();
            saveProfile(path,data);
            return Json{{"message",tr("Профиль экспортирован.")}};
        }
        std::ifstream in(std::filesystem::path(path),std::ios::binary|std::ios::ate);
        auto n=in.tellg();if(n<0||n>65536)throw std::runtime_error(tr("Профиль недоступен или превышает 64 КБ."));
        std::string data(static_cast<size_t>(n),0);in.seekg(0);
        if(!in.read(data.data(),data.size()))throw std::runtime_error(tr("Ошибка чтения профиля."));
        Json p=Json::parse(data);
        if(!p.is_object()||p.size()!=2||p.at("version")!=1||!p.at("enable").is_array()||p.at("enable").size()>allowed.size())
            throw std::runtime_error(tr("Ожидается профиль Pulse версии 1."));
        std::set<std::string> seen;std::string list;
        for(const auto& v:p.at("enable")){
            if(!v.is_string()||!allowed.contains(v.get<std::string>())||!seen.insert(v.get<std::string>()).second)
                throw std::runtime_error(tr("Повторяющийся или неизвестный параметр в профиле."));
            list+="• "+allowed.at(v.get<std::string>()).get<std::string>()+"\n";
        }
        if(seen.contains("hags")&&seen.contains("hags-off"))throw std::runtime_error(tr("Два режима HAGS в одном профиле."));
        if(seen.empty())return Json{{"message",tr("Профиль пуст.")}};
        return Json{{"import",p.at("enable")},{"list",list}};
    });
}
void tick(){
    auto& a=app();
    if(!a.started){a.started=true;refresh();}
    using namespace std::chrono_literals;
    if(a.job.valid()&&a.job.wait_for(0ms)==std::future_status::ready){
        try {
            auto result=a.job.get();
            if(result.contains("snapshot")){
                a.snapshot=std::move(result["snapshot"]);
                std::erase_if(a.selected,[&](const std::string& id){
                    const auto& state=a.snapshot.at("settings").at(id);
                    return !state.value("available",false)||state.value("active",false);
                });
            }
            if(result.contains("sizes"))a.sizes=std::move(result["sizes"]);
            if(result.contains("cleanupPreview")){
                a.cleanupPreview=std::move(result["cleanupPreview"]);a.previewScrollTop=true;
            }
            if(result.contains("cleanupError"))a.cleanupError=result["cleanupError"];
            a.error=result.contains("error");a.status=result.value("error",result.value("message",tr("Данные обновлены.")));
            a.detail=result.value("detail",a.status);
            if(result.contains("snapshot")&&!a.snapshot.value("warnings",Json::array()).empty()){
                for(const auto& v:a.snapshot["warnings"])a.detail+="\n"+v.get<std::string>();
                if(!a.error)a.status=tr("Часть данных недоступна. Откройте подробности.");
            }
            if(result.contains("import"))ask(tr("Применить профиль?"),result.at("list").get<std::string>()+
                tr("\nБудут включены перечисленные параметры. Другие настройки сохранят свои значения."),
                {{"action","preset"},{"ids",result.at("import")}});
        }catch(const std::exception& e){a.error=true;a.status=a.detail=e.what();if(a.mutation)a.snapshot=Json::object();}
        a.mutation=false;
    }
    if(a.localeRefresh&&!busy()){a.localeRefresh=false;refresh();}
    if(a.metricsJob.valid()&&a.metricsJob.wait_for(0ms)==std::future_status::ready){
        try {
            a.metrics=a.metricsJob.get();
            a.readings[0][a.readPos]=float(a.metrics.cpuLoad);
            a.readings[1][a.readPos]=float(a.metrics.memoryLoad);
            a.readings[2][a.readPos]=float(a.metrics.gpuLoad);
            a.readPos=(a.readPos+1)%a.readings[0].size();
            a.readSize=std::min(a.readSize+1,a.readings[0].size());
        }catch(const std::exception& e){a.metrics.os=e.what();}
    }
    if(GetTickCount64()>=a.nextMetric&&!a.metricsJob.valid()){
        a.nextMetric=GetTickCount64()+1000;a.metricsJob=std::async(std::launch::async,sample);
    }
}
void sidebar(HWND w,float height){
    auto& a=app();
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,panel);
    ImGui::BeginChild("Sidebar",vec(sidebarWidth,height),ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();
    auto origin=ImGui::GetWindowPos();
    auto d=ImGui::GetWindowDrawList();
    d->AddLine({origin.x+px(sidebarWidth-1),origin.y},{origin.x+px(sidebarWidth-1),origin.y+px(height)},line);
    const ImVec2 mark{origin.x+px(41),origin.y+px(40)};
    d->AddRectFilled({mark.x-px(21),mark.y-px(21)},{mark.x+px(21),mark.y+px(21)},mix(control,cyan,.13f),px(12));
    icon("pulse",{mark.x-px(20),mark.y-px(20)},40,cyan);
    centeredText("Pulse",origin.x+px(74),mark.y,px(145),33,fg);

    constexpr int order[]={0,6,2,3,5,1,4};
    const bool shortWindow=height<580;
    const float top=82, step=shortWindow?38.f:43.f, row=shortWindow?35.f:40.f;
    const float rowWidth=sidebarWidth-23;
    for(int position=0;position<int(std::size(order));position++){
        int i=order[position];
        ImGui::PushID(i);
        place(11,top+position*step);
        auto p=ImGui::GetCursorScreenPos();
        if(ImGui::InvisibleButton(tr("Раздел"),vec(rowWidth,row),ImGuiButtonFlags_EnableNav))a.tab=i;
        bool current=i==a.tab;
        const float activation=a.navActive[i].toward(current?1.f:0.f,175);
        if(current||activation>.01f){
            const auto background=mix(panel,mix(control,cyan,.13f),current?.55f+.45f*activation:activation*.50f);
            d->AddRectFilled(p,{p.x+px(rowWidth),p.y+px(row)},background,px(9));
        }
        if(current){
            const float length=px(12+12*activation);
            const float mid=p.y+px(row*.5f);
            d->AddRectFilled({p.x+px(1),mid-length*.5f},{p.x+px(4),mid+length*.5f},cyan,px(2));
        }
        float hover=a.navHover[i].toward(!current&&ImGui::IsItemHovered()?1.f:0.f,140);
        if(hover>.01f)d->AddRectFilled(p,{p.x+px(rowWidth),p.y+px(row)},mix(IM_COL32(29,46,68,0),control,hover*.86f),px(9));
        if(ImGui::IsItemFocused())d->AddRect(p,{p.x+px(rowWidth),p.y+px(row)},cyan,px(9));
        const float mid=p.y+px(row*.5f);
        icon(keys[i],{p.x+px(13),mid-px(10)},20,current?cyan:muted);
        centeredText(tr(nav[i]),p.x+px(45),mid,px(i==catalogPage?119:rowWidth-50),17,current?cyan:fg);
        if(i==catalogPage){
            float right=p.x+px(rowWidth-11);
            d->AddRectFilled({right-px(32),mid-px(11)},{right,mid+px(11)},control,px(7));
            centeredText(std::to_string(a.catalog.size()),right-px(24),mid,px(21),13,muted);
        }
        ImGui::PopID();
    }
    const float profileY=height-76;
    place(19,profileY-51);
    ImGui::SetNextItemWidth(px(sidebarWidth-38));
    if(ImGui::BeginCombo("##language",englishUi()?"Language · English":"Язык · Русский")){
        const bool current=englishUi();
        auto select=[&](bool english){
            if(!setUiLanguage(english)){
                a.status=a.detail=tr("Не удалось сохранить язык.");
                a.error=true;
            }else a.localeRefresh=true;
        };
        if(ImGui::Selectable("Русский",!current)&&current)select(false);
        if(ImGui::Selectable("English",current)&&!current)select(true);
        ImGui::EndCombo();
    }
    d->AddLine({origin.x+px(20),origin.y+px(profileY-16)},{origin.x+px(sidebarWidth-21),origin.y+px(profileY-16)},line);
    place(20,profileY-5);label(tr("Профили"),muted,15);
    place(19,profileY+20);if(button(tr("Импорт"),ready()))profile(w,false);
    ImGui::SameLine();if(button(tr("Экспорт"),ready()))profile(w,true);
    ImGui::EndChild();ImGui::PopStyleVar();
}
void tileText(const std::string& text,int maxLines,float size,ImU32 tint);
void hardwareCard(const char* name,const char* glyph,const std::string& value,double percent,ImU32 accent,int series){
    startCard(name,116);
    auto& a=app();auto p=ImGui::GetWindowPos();auto s=ImGui::GetWindowSize();auto d=ImGui::GetWindowDrawList();
    iconRow(glyph,name,muted,28,15);
    if(series>=0){
        const float displayed=a.graphLevel[series].toward(float(std::max(0.,percent)),300);
        label(percent>=0?std::format("{:.0f}%",displayed):"—",accent,28);
        float right=p.x+s.x-px(20),left=right-std::min(px(160),s.x*.38f);
        for(int i=0;i<3;i++){
            float y=p.y+px(42+i*12);
            d->AddLine({left,y},{right,y},line);
        }
        auto& history=a.readings[series];
        ImVec2 previous{};bool connected=false;
        size_t first=(a.readPos+history.size()-a.readSize)%history.size();
        for(size_t i=0;i<a.readSize;i++){
            float v=history[(first+i)%history.size()];
            if(i+1==a.readSize&&v>=0)v=displayed;
            if(v<0){connected=false;continue;}
            ImVec2 pos{right-(right-left)*float(a.readSize-1-i)/float(history.size()-1),p.y+px(66-24*std::clamp(v,0.f,100.f)/100)};
            if(connected)d->AddLine(previous,pos,accent,px(1.7f));
            previous=pos;connected=true;
        }
        if(connected)d->AddCircleFilled(previous,px(2.5),accent,10);
    }else gap(5);
    tileText(value.empty()?tr("Чтение…"):value,2,15,fg);endCard();
}
void dashboard(){
    auto& a=app();int active=0,available=0;
    if(ready())for(const auto& s:a.snapshot["settings"]){available+=s.value("available",false);active+=s.value("active",false);}
    startCard("Index",164);
    auto p=ImGui::GetWindowPos();auto s=ImGui::GetWindowSize();auto d=ImGui::GetWindowDrawList();
    const ImVec2 end{p.x+s.x-1,p.y+s.y-1};
    int vertices=d->VtxBuffer.Size;
    d->AddRectFilled({p.x+1,p.y+1},end,IM_COL32_WHITE,px(11));
    for(int i=vertices;i<d->VtxBuffer.Size;i++){
        auto& vertex=d->VtxBuffer[i];
        const float u=std::clamp((vertex.pos.x-p.x)/s.x,0.f,1.f);
        const float v=std::clamp((vertex.pos.y-p.y)/s.y,0.f,1.f);
        vertex.col=IM_COL32(int(17+u*(28-21*v)+2*(1-v)),
            int(26+(1-u)*(1-v)*29),int(38+u*(49-34*v)+10*(1-v)),vertex.col>>IM_COL32_A_SHIFT);
    }
    d->AddLine({p.x+px(20),p.y+1},{p.x+s.x*.46f,p.y+1},IM_COL32(0,229,255,140),px(1));
    if(s.x>=px(650)){
        ImVec2 radar{end.x-px(100),p.y+px(82)};
        for(float radius:{25.f,43.f,61.f,77.f})d->AddCircle(radar,px(radius),IM_COL32(151,115,255,55),64,px(1));
        const float orbit=easeOut(progressSince(a.pageEnteredAt,780));
        constexpr float turn=6.2831853f;
        const float angle=-1.24f+(orbit-1)*turn;
        for(int i=0;i<2;i++){
            float radius=px(i?61:77);
            float phase=i?angle+2.55f:angle;
            auto tint=i?violet:cyan;
            d->PathArcTo(radar,radius,phase-.75f,phase,24);d->PathStroke(mix(card,tint,.67f),0,px(2));
            const ImVec2 dot{radar.x+std::cos(phase)*radius,radar.y+std::sin(phase)*radius};
            d->AddCircleFilled(dot,px(6),mix(card,tint,.30f),12);
            d->AddCircleFilled(dot,px(2.5f),tint,12);
        }
        icon("pulse",{radar.x-px(37),radar.y-px(37)},74,IM_COL32(168,127,255,135));
    }
    ImVec2 center{p.x+px(87),p.y+px(82)};
    float fraction=a.indexRing.toward(available?float(active)/available:0,235);
    d->AddCircleFilled(center,px(58),IM_COL32(13,25,38,255),72);
    d->AddCircle(center,px(60),IM_COL32(47,73,91,255),96,px(5));
    if(fraction>0){
        d->PathArcTo(center,px(60),-1.5708f,-1.5708f+fraction*6.28318f,64);d->PathStroke(IM_COL32(0,229,255,35),0,px(14));
        d->PathArcTo(center,px(60),-1.5708f,-1.5708f+fraction*6.28318f,64);d->PathStroke(cyan,0,px(5));
    }
    auto score=available?std::format("{}%",std::lround(100*fraction)):"—";
    ImGui::PushFont(ImGui::GetIO().Fonts->Fonts[1],31);auto ts=ImGui::CalcTextSize(score.c_str());
    d->AddText({center.x-ts.x/2,center.y-ts.y/2},cyan,score.c_str());ImGui::PopFont();
    place(174,20);tileText(tr("Индекс оптимизации"),1,30,fg);
    place(174,61);tileText(available?tf("{} из {} доступных твиков включено",active,available):tr("Чтение системных параметров…"),1,17,muted);
    place(174,100);
    ImGui::PushStyleColor(ImGuiCol_Button,IM_COL32(0,205,225,255));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,cyan);
    ImGui::PushStyleColor(ImGuiCol_Text,bg);
    if(ImGui::Button(tr("Открыть каталог  →"),vec(184,40)))a.tab=catalogPage;
    ImGui::PopStyleColor(3);
    endCard();gap(2);
    label(tr("Мониторинг системы"),fg,22);
    auto& m=a.metrics;
    if(ImGui::BeginTable("Hardware",2,ImGuiTableFlags_SizingStretchSame)){
        ImGui::TableNextColumn();hardwareCard(tr("Процессор"),"cpu",m.cpu,m.cpuLoad,cyan,0);
        ImGui::TableNextColumn();hardwareCard(tr("Оперативная память"),"memory",m.totalGB?tf("{:.1f} из {:.1f} ГБ",m.usedGB,m.totalGB):"",m.memoryLoad,violet,1);
        ImGui::TableNextColumn();hardwareCard(tr("Видеокарта"),"gpu",tr(m.gpu.c_str()),m.gpuLoad,green,2);
        ImGui::TableNextColumn();hardwareCard("Windows","interface",m.os,-1,violet,-1);ImGui::EndTable();
    }
    gap(10);label(tr("Быстрые действия"),fg,24);gap(2);
    int columns=ImGui::GetContentRegionAvail().x>=px(710)?3:1;
    if(ImGui::BeginTable("Actions",columns,ImGuiTableFlags_SizingStretchSame)){
        const char* names[]={tr("Точка восстановления"),tr("Киберспорт / Макс. FPS"),tr("Сбросить изменения")};
        for(int i=0;i<3;i++){
            ImGui::TableNextColumn();ImGui::BeginDisabled(busy()||(i&&!ready()));
            ImGui::PushStyleColor(ImGuiCol_Text,i==1?cyan:fg);ImGui::PushStyleColor(ImGuiCol_Button,card);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,px(1));
            bool hit=ImGui::Button(names[i],{-1,px(50)});
            ImGui::PopStyleVar();ImGui::PopStyleColor(2);ImGui::EndDisabled();
            if(!hit)continue;
            if(i==0)ask(tr("Создать точку восстановления?"),tr("Windows сохранит точку «Pulse Optimizer». Защита системного диска должна быть включена."),{{"action","restorepoint"}});
            if(i==1)ask(tr("Применить игровой пресет?"),tr("Ultimate Performance, отключение игровой записи и приоритет MMCSS Games. Потребление энергии может вырасти."),{{"action","preset"},{"ids",{"power","dvr","games"}}});
            if(i==2)ask(tr("Восстановить исходные настройки?"),tr("Будут восстановлены сохранённые Pulse значения твиков, служб и автозагрузки этого пользователя. Удалённые файлы и приложения требуют отдельного восстановления."),{{"action","reset"}});
        }ImGui::EndTable();
    }
}
std::wstring fold(std::wstring text){
    if(!text.empty())CharLowerBuffW(text.data(),DWORD(text.size()));
    return text;
}
bool containsWords(const std::wstring& text,const std::wstring& query){
    std::wistringstream words(query);
    for(std::wstring word;words>>word;)if(text.find(word)==std::wstring::npos)return false;
    return true;
}
bool matchesCatalog(const Json& tweak,const Json& status,const std::wstring& query){
    auto& a=app();
    int category=tweak.at("tab");
    const int categories[]={0,2,3,5,1};
    if(a.category&&categories[a.category]!=category)return false;
    if(a.riskFilter&&a.riskFilter!=1+tweak.at("risk").get<int>())return false;
    const bool available=status.value("available",false),active=status.value("active",false);
    if(a.stateFilter==1&&(!available||!active))return false;
    if(a.stateFilter==2&&(!available||active))return false;
    if(a.stateFilter==3&&!status.value("saved",false))return false;
    if(a.stateFilter==4&&(!ready()||available))return false;
    if(query.empty())return true;
    auto searchable=tweak.at("id").get<std::string>()+" "+tweakText(tweak,"title")+" "+
        tweakText(tweak,"desc")+" "+tr(nav[category]);
    for(const auto& row:tweak.at("rows"))searchable+=" "+row.at("n").get<std::string>();
    return containsWords(fold(wide(searchable)),query);
}
void showPreset(const std::string& name,const std::set<std::string>& chosen){
    auto& a=app();
    Json ids=Json::array();
    std::string body;
    for(const auto& t:a.catalog){
        const auto& id=t.at("id").get_ref<const std::string&>();
        if(!chosen.contains(id))continue;
        const auto& state=a.snapshot.at("settings").at(id);
        if(!state.value("available",false)||state.value("active",false))continue;
        ids.push_back(id);
        body+="• "+tweakText(t,"title")+" · "+tr(riskLabels[t.at("risk").get<int>()])+"\n";
    }
    if(ids.empty()){
        a.status=tr("Все доступные настройки из этого набора уже включены.");
        return;
    }
    ask(name,body,{{"action","preset"},{"ids",ids}});
}
void batchControls(bool compact){
    auto& a=app();
    const auto applyText=compact?tf("Применить ({})",a.selected.size()):
        tf("Применить выбранное ({})",a.selected.size());
    if(button(applyText.c_str(),ready()&&!a.selected.empty()))
        showPreset(tr("Применить выбранные твики?"),a.selected);
    if(compact)ImGui::SetItemTooltip(tr("Применить выбранные твики"));
    if(!a.selected.empty()){
        ImGui::SameLine();
        if(button(tr("Снять выбор")))a.selected.clear();
    }
}
void catalogControls(){
    auto& a=app();
    const char* filters[]={tr("Все разделы"),tr("Производительность"),tr("Приватность"),tr("Интерфейс"),tr("Очистка и сеть")};
    const char* states[]={tr("Любое состояние"),tr("Включено"),tr("Выключено"),tr("Изменено в Pulse"),tr("Недоступно")};
    float width=ImGui::GetContentRegionAvail().x;
    const bool inlineFilters=width>=px(740);
    const float spacing=ImGui::GetStyle().ItemSpacing.x;
    if(a.focusSearch){ImGui::SetKeyboardFocusHere();a.focusSearch=false;}
    const float searchWidth=inlineFilters?width*.48f:width;
    ImGui::SetNextItemWidth(searchWidth);
    if(ImGui::InputTextWithHint("##catalogQuery",tr("Найти твик по названию или ключу реестра"),a.query.data(),a.query.size()))
        a.catalogScrollTop=true;
    if(inlineFilters)ImGui::SameLine();
    float filterWidth=inlineFilters?(width-searchWidth-2*spacing)/2:(width-spacing)/2;
    ImGui::SetNextItemWidth(filterWidth);
    if(ImGui::Combo("##section",&a.category,filters,std::size(filters)))a.catalogScrollTop=true;
    ImGui::SameLine();ImGui::SetNextItemWidth(filterWidth);
    if(ImGui::Combo("##state",&a.stateFilter,states,std::size(states)))a.catalogScrollTop=true;
    for(int i=0;i<4;i++){
        if(i)ImGui::SameLine();
        const auto tint=i?riskColors[i-1]:cyan;
        const bool current=a.riskFilter==i;
        auto base=color(tint);
        auto shade=[&](float amount){
            const auto background=color(card);
            return ImVec4{std::lerp(background.x,base.x,amount),std::lerp(background.y,base.y,amount),
                std::lerp(background.z,base.z,amount),1.f};
        };
        ImGui::PushStyleColor(ImGuiCol_Text,current||i?tint:muted);
        ImGui::PushStyleColor(ImGuiCol_Button,shade(current?.19f:.045f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,shade(.23f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,shade(.32f));
        ImGui::PushStyleColor(ImGuiCol_Border,current?tint:line);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,px(1));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,vec(9,7));
        ImGui::PushFont(nullptr,16);
        if(ImGui::Button(i?tr(riskLabels[i-1]):tr("Все уровни"))&&!current){
            a.riskFilter=i;a.catalogScrollTop=true;a.catalogRevealAt=frameTime;
        }
        ImGui::PopFont();ImGui::PopStyleVar(2);ImGui::PopStyleColor(5);
        if(i)ImGui::SetItemTooltip("%s",tr(riskHints[i-1]));
    }
    batchControls(!inlineFilters);
    ImGui::SameLine();
    ImGui::BeginDisabled(busy()||!ready());
    if(ImGui::BeginCombo("##profiles",tr("Готовые наборы"),ImGuiComboFlags_WidthFitPreview)){
        if(ImGui::Selectable(tr("Меньше рекомендаций")))
            showPreset(tr("Меньше рекомендаций"),{"advertising-id","tailored","welcome","search-highlight","start-sites","ads"});
        if(ImGui::Selectable(tr("Удобный Проводник")))
            showPreset(tr("Удобный Проводник"),{"file-ext","this-pc","item-checkbox","compact"});
        if(ImGui::Selectable(tr("Тихий рабочий стол")))
            showPreset(tr("Тихий рабочий стол"),{"startup-sound","taskbar-flash","taskbar-badges","lock-notifications"});
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}
struct TweakState {
    bool available, active, saved;
    int mode;
    std::string extra;
};
TweakState tweakState(const std::string& id,const Json& status){
    auto& a=app();
    TweakState s{status.value("available",false),status.value("active",false),status.value("saved",false),
        status.value("mode",0),status.value("error","")};
    if(id=="hags"&&a.metrics.hagsKnown){
        s.extra=a.metrics.hagsSupported?(a.metrics.hagsEnabled?tr("Драйвер — включено."):tr("Драйвер — выключено.")):
            tr("Драйвер не поддерживает HAGS.");
        if(!a.metrics.hagsSupported&&!s.saved)s.available=false;
    }
    return s;
}
void tweakStatus(const TweakState& s){
    auto text=s.available?(s.active?tr("Включено"):tr("Выключено")):(ready()?tr("Недоступно"):tr("Чтение…"));
    auto p=ImGui::GetCursorScreenPos();
    float mid=p.y+px(10);
    auto d=ImGui::GetWindowDrawList();
    const auto tint=s.active?green:muted;
    if(s.active)d->AddCircleFilled({p.x+px(5),mid},px(3),tint,12);
    else d->AddCircle({p.x+px(5),mid},px(3),tint,12);
    const float width=centeredText(text,p.x+px(15),mid,ImGui::GetContentRegionAvail().x-px(15),15,tint);
    ImGui::Dummy({px(15)+width,px(20)});
    if(!s.extra.empty())ImGui::SetItemTooltip("%s",s.extra.c_str());
}
void tweakActions(const Json& tweak,const std::string& id,const TweakState& s){
    bool revert=id=="hags"?s.active||(s.saved&&s.mode!=1):s.saved||s.active;
    const bool compactReset=id=="hags"&&revert&&!s.saved;
    const char* action=revert?(s.saved?tr("Откатить"):compactReset?tr("Сброс"):tr("По умолчанию")):tr("Включить");
    if(button(action,s.available&&(id!="rss"||!s.active||s.saved))){
        int risk=tweak.at("risk");
        auto body=tweakText(tweak,"desc")+tr("\n\nУровень риска — ")+tr(riskLabels[risk])+".";
        if(tweak.contains("notes")){body+="\n";body+=tr(tweak.at("notes").get_ref<const std::string&>().c_str());}
        if(revert)body+=s.saved?tr(" Восстановится сохранённая конфигурация."):tr(" Будет применено типовое значение Windows.");
        ask(tweakText(tweak,"title"),body,{{"action","tweak"},{"id",id},{"enable",!revert}});
    }
    if(compactReset)ImGui::SetItemTooltip(tr("Вернуть режим HAGS по умолчанию"));
    if(id=="hags"&&s.available&&s.mode!=1){
        ImGui::SameLine();
        if(button(tr("Выкл.")))ask(tr("Выключить HAGS?"),tr("Запросить программное планирование GPU. Изменение вступит в силу после перезагрузки."),{{"action","preset"},{"ids",{"hags-off"}}});
    }
    if(id=="hags"&&s.mode==1&&s.saved){
        ImGui::SameLine();
        if(button(tr("Откатить"),s.available))ask(tr("Восстановить HAGS?"),tr("Будет восстановлено исходное значение реестра."),{{"action","tweak"},{"id",id},{"enable",false}});
    }
}
const Json& catalogStatus(const std::string& id){
    static const Json empty=Json::object();
    if(!ready())return empty;
    const auto& settings=app().snapshot.at("settings");
    const auto found=settings.find(id);
    return found==settings.end()?empty:*found;
}
void tweaks(int tab){
    for(const auto& t:app().catalog){
        if(t.at("tab")!=tab)continue;
        const auto& id=t.at("id").get_ref<const std::string&>();
        int risk=t.at("risk");
        const auto s=tweakState(id,catalogStatus(id));
        const auto& desc=tweakText(t,"desc");
        const auto& title=tweakText(t,"title");
        ImGui::PushID(id.c_str());startCard("Tweak",0);
        auto location=ImGui::GetWindowPos();
        ImGui::GetWindowDrawList()->AddRectFilled({location.x,location.y+px(16)},
            {location.x+px(3),location.y+px(46)},riskColors[risk],px(1.5));
        bool table=ImGui::BeginTable("Layout",2,ImGuiTableFlags_SizingStretchProp);
        if(table){
            ImGui::TableSetupColumn(tr("Описание"),ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(tr("Состояние"),ImGuiTableColumnFlags_WidthFixed,px(203));
            ImGui::TableNextColumn();
        }
        wrap(title,fg,21);wrap(desc);
        if(!s.extra.empty())wrap(s.extra,muted,15);
        if(table)ImGui::TableNextColumn();
        iconRow(riskIcons[risk],tr(riskLabels[risk]),riskColors[risk],30,15,{},tr(riskHints[risk]));
        tweakStatus(s);
        tweakActions(t,id,s);
        if(table)ImGui::EndTable();
        endCard();ImGui::PopID();
    }
}
void tileText(const std::string& text,int maxLines,float size,ImU32 tint){
    ImGui::PushFont(size>=19?ImGui::GetIO().Fonts->Fonts[1]:nullptr,size);
    ImGui::PushStyleColor(ImGuiCol_Text,tint);
    auto font=ImGui::GetFont();
    float width=ImGui::GetContentRegionAvail().x;
    const char* cursor=text.data();
    const char* end=cursor+text.size();
    std::string preview;
    bool shortened=false;
    for(int row=0;row<maxLines&&cursor<end;row++){
        const char* next=font->CalcWordWrapPosition(ImGui::GetFontSize(),cursor,end,width);
        if(row)preview+='\n';
        if(row==maxLines-1&&next<end){
            float reserve=ImGui::CalcTextSize("…").x;
            preview.append(cursor,font->CalcWordWrapPosition(ImGui::GetFontSize(),cursor,next,width-reserve));
            preview+="…";
            shortened=true;
        }else{
            preview.append(cursor,next);
        }
        cursor=next;
        while(cursor<end&&(*cursor==' '||*cursor=='\t'))++cursor;
    }
    ImGui::TextUnformatted(preview.c_str());
    if(shortened&&ImGui::BeginItemTooltip()){
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+px(325));
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopTextWrapPos();ImGui::EndTooltip();
    }
    ImGui::PopStyleColor();
    ImGui::PopFont();
}
void catalogTile(const Json& tweak,float side,size_t position){
    auto& a=app();
    const auto& id=tweak.at("id").get_ref<const std::string&>();
    const int risk=tweak.at("risk");
    const bool selected=a.selected.contains(id);
    ImGui::PushID(id.c_str());
    ImGui::PushStyleColor(ImGuiCol_Border,selected?cyan:line);
    const bool visible=startCard("Tile",side,side);
    ImGui::PopStyleColor();
    if(visible){
        const auto s=tweakState(id,catalogStatus(id));
        auto p=ImGui::GetWindowPos();
        auto d=ImGui::GetWindowDrawList();
        const auto accent=riskColors[risk];
        float hover=a.tileHover[id].toward(ImGui::IsWindowHovered()?1.f:0.f,150);
        const auto delay=DWORD(std::min(position,size_t(7))*32);
        const float sweep=easeOut(progressSince(a.catalogRevealAt,480,delay));
        const auto bounds=ImGui::GetWindowSize();
        const ImVec2 end{p.x+bounds.x-1,p.y+bounds.y-1};
        const auto surface=mix(card,accent,.027f+.040f*hover+.025f*(1.f-sweep));
        d->AddRectFilled({p.x+1,p.y+1},end,surface,px(11));
        d->AddRect({p.x+.5f,p.y+.5f},end,selected?cyan:mix(line,accent,.27f*hover),px(11));
        d->AddRectFilled({p.x+px(17),p.y+px(1)},{p.x+px(side-17),p.y+px(3)},mix(surface,accent,.56f+.44f*hover),px(1));
        if(sweep>0&&sweep<1){
            const float length=side-34;
            const float point=17+sweep*length;
            const auto beam=mix(accent,fg,.47f*(1.f-sweep));
            d->AddLine({p.x+px(std::max(17.f,point-29)),p.y+px(2)},{p.x+px(point),p.y+px(2)},beam,px(2));
        }
        centeredText(tr(nav[tweak.at("tab").get<int>()]),p.x+px(18),p.y+px(23),px(side-70),15,muted);
        if(s.available&&!s.active){
            place(side-38,10);
            bool marked=selected;
            ImGui::BeginDisabled(busy());
            if(ImGui::Checkbox("##batch",&marked)){
                if(marked)a.selected.insert(id);else a.selected.erase(id);
            }
            if(!marked){
                auto min=ImGui::GetItemRectMin();
                auto max=ImGui::GetItemRectMax();
                ImVec2 center{(min.x+max.x)*.5f,(min.y+max.y)*.5f};
                auto tint=ImGui::IsItemHovered()?cyan:muted;
                d->AddLine({center.x-px(4),center.y},{center.x+px(4),center.y},tint,px(1.3));
                d->AddLine({center.x,center.y-px(4)},{center.x,center.y+px(4)},tint,px(1.3));
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("%s",selected?tr("Убрать из пакета"):tr("Добавить в пакет"));
        }
        place(18,48);
        tileText(tweakText(tweak,"title"),2,22,fg);
        const int lines=std::clamp(int((px(side-86)-ImGui::GetCursorPosY())/px(17)),1,5);
        tileText(tweakText(tweak,"desc"),lines,17,muted);
        place(18,side-72);
        d->AddLine({p.x+px(18),p.y+px(side-80)},{p.x+px(side-18),p.y+px(side-80)},line);
        tweakStatus(s);
        tweakActions(tweak,id,s);
    }
    endCard();
    ImGui::PopID();
}
std::array<std::vector<const Json*>,3> catalogGroups(int section=catalogPage){
    std::array<std::vector<const Json*>,3> groups;
    const bool entireCatalog=section==catalogPage;
    const auto query=entireCatalog?fold(wide(app().query.data())):std::wstring();
    for(const auto& tweak:app().catalog){
        if(entireCatalog){
            const auto& id=tweak.at("id").get_ref<const std::string&>();
            if(!matchesCatalog(tweak,catalogStatus(id),query))continue;
        }else if(tweak.at("tab")!=section)continue;
        groups[tweak.at("risk").get<int>()].push_back(&tweak);
    }
    return groups;
}
void catalogGrid(int section=catalogPage){
    auto& a=app();
    if(section==catalogPage){
        if(a.catalogScrollTop){ImGui::SetScrollY(0);a.catalogScrollTop=false;}
    }else{
        batchControls(ImGui::GetContentRegionAvail().x<px(740));
        gap(3);
    }
    const auto groups=catalogGroups(section);
    const float width=ImGui::GetContentRegionAvail().x/uiScale()-15.f;
    const float spacing=12.f;
    const int columns=std::clamp(int((width+spacing)/(224.f+spacing)),1,12);
    const float side=std::min(290.f,std::floor((width-spacing*(columns-1))/columns));
    bool any=false;
    for(int risk=0;risk<int(groups.size());risk++){
        const auto& group=groups[risk];
        if(group.empty())continue;
        if(any)gap(17);
        any=true;
        const auto accent=riskColors[risk];
        iconRow(riskIcons[risk],tr(riskLabels[risk]),accent,35,21,std::to_string(group.size()),tr(riskHints[risk]));
        for(size_t i=0;i<group.size();i++){
            if(i%columns)ImGui::SameLine(0,px(spacing));
            catalogTile(*group[i],side,i);
        }
    }
    if(!any){
        startCard("NoResults",100);
        label(tr("Твики не найдены"),fg,20);
        wrap(tr("Измените поисковый запрос или сбросьте один из фильтров."));
        endCard();
    }
}
void requestCleanupPreview(size_t offset){
    auto& a=app();
    const auto id=a.cleanupCategory;
    a.cleanupError.clear();
    beginJob(tr("Сканирование выбранной категории…"),false,[id,offset]{
        try {
            return Json{{"cleanupPreview",previewCleanup(id,offset)},{"message",tr("Подсчёт завершён.")}};
        }catch(const std::exception& e){return Json{{"cleanupError",e.what()},{"error",e.what()}};}
    });
}
void openCleanupCategory(const std::string& id){
    auto& a=app();
    a.cleanupCategory=id;a.cleanupPreview=nullptr;a.openCleanupPreview=true;
    requestCleanupPreview(0);
}
void cleaner(){
    auto& a=app();
    if(button(tr("Рассчитать объём")))beginJob(tr("Подсчёт объёма файлов…"),false,[]{
        std::set<std::string> all;for(auto& [k,v]:categories())all.insert(k);
        return Json{{"sizes",clean(all,false)},{"message",tr("Подсчёт завершён.")}};
    });
    ImGui::SameLine();
    if(button(tr("Очистить выбранное"),!a.files.empty()&&!a.sizes.empty())){
        std::string body;for(auto& [k,v]:categories())if(a.files.contains(k))body+=std::string(tr(v.c_str()))+" — "+bytes(a.sizes.at(k).at("bytes"))+"\n";
        ask(tr("Удалить выбранные файлы?"),body+tr("\nУдаление необратимо. Занятые файлы будут пропущены."),{{"action","clean"},{"ids",a.files}});
    }
    startCard("Files",0);
    if(ImGui::BeginTable("List",2,ImGuiTableFlags_SizingStretchProp)){
        ImGui::TableSetupColumn(tr("Категория"),ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Объём"),ImGuiTableColumnFlags_WidthFixed,px(168));
        for(auto& [k,v]:categories()){
            ImGui::TableNextColumn();bool selected=a.files.contains(k);
            ImGui::PushID(k.c_str());
            bool toggled=ImGui::Checkbox("##include",&selected);
            ImGui::SameLine();ImGui::AlignTextToFramePadding();
            ImGui::BeginDisabled(busy());
            if(ImGui::Selectable(tr(v.c_str()),false))openCleanupCategory(k);
            ImGui::SetItemTooltip(tr("Посмотреть файлы"));
            ImGui::EndDisabled();
            if(toggled){if(selected)a.files.insert(k);else a.files.erase(k);}
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if(a.sizes.contains(k)){
                auto& s=a.sizes.at(k);auto n=s.at("skipped").get<uint64_t>();
                label(bytes(s.at("bytes"))+(n?tr(" · пропуск ")+std::to_string(n):""),muted,14);
            }else label("—",muted,14);
        }ImGui::EndTable();
    }endCard();
    gap();label(tr("Сеть"),fg,22);
    if(button(tr("Сбросить DNS-кэш")))ask(tr("Сбросить DNS-кэш?"),tr("Будут удалены локальные записи кэша разрешения имён."),{{"action","dns"}});
    tweaks(1);
}
void cleanupPath(const std::string& text){
    auto preview=text.empty()?std::string("—"):fitLabel(text,ImGui::GetContentRegionAvail().x);
    ImGui::TextUnformatted(preview.c_str());
    if(preview!=text)ImGui::SetItemTooltip("%s",text.c_str());
}
void cleanupPreviewDialog(){
    auto& a=app();
    if(a.openCleanupPreview){ImGui::OpenPopup("###cleanupPreview");a.openCleanupPreview=false;a.modalOpenedAt=frameTime;}
    if(!ImGui::IsPopupOpen("###cleanupPreview"))return;
    auto size=ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize({std::min(px(940),size.x-px(36)),0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,px(14));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,vec(20,17));
    if(ImGui::BeginPopupModal("###cleanupPreview",nullptr,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoTitleBar)){
        const auto category=std::find_if(categories().begin(),categories().end(),
            [&](const auto& pair){return pair.first==a.cleanupCategory;});
        wrap(category==categories().end()?tr("Предпросмотр очистки"):tr(category->second.c_str()),fg,25);
        const auto& data=a.cleanupPreview;
        const auto entries=data.is_object()?data.at("entries").size():0;
        const auto offset=data.is_object()?data.at("offset").get<size_t>():0;
        const auto count=data.is_object()?data.at("files").get<size_t>():0;
        if(!a.cleanupError.empty())wrap(a.cleanupError,red);
        else if(data.is_object()){
            label(tf("Найдено: {} · Пропущено: {} · {}",count,data.at("skipped").get<uint64_t>(),
                bytes(data.at("bytes"))),muted,15);
        }
        ImGui::BeginChild("##preview-body",{0,std::min(px(435),size.y*.53f)});
        if(a.previewScrollTop){ImGui::SetScrollY(0);a.previewScrollTop=false;}
        if(busy())wrap(tr("Поиск файлов…"),cyan,15);
        if(data.is_object()){
            label(tr("Папки и файлы для проверки"),fg,17);
            for(const auto& location:data.at("locations")){
                auto path=std::string(tr(location.at("path").get_ref<const std::string&>().c_str()));
                auto suffix=location.at("suffix").get<std::string>();
                wrap(path+(suffix.empty()?"":"  (*"+suffix+")"),muted,15);
            }
            auto note=std::string(tr(data.value("note","").c_str()));
            if(!note.empty())wrap(note,amber,15);
            if(!entries&&!busy()&&note.empty())wrap(tr("Подходящих файлов не найдено."));
            ImGui::PushStyleColor(ImGuiCol_TableHeaderBg,control);
            ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt,mix(card,line,.40f));
            ImGui::PushStyleColor(ImGuiCol_TableBorderLight,line);
            if(entries&&ImGui::BeginTable("##preview-entries",3,
                ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_SizingStretchProp)){
                ImGui::TableSetupColumn(tr("Файл или папка"),ImGuiTableColumnFlags_WidthStretch,1.f);
                ImGui::TableSetupColumn(a.cleanupCategory=="recycle"?tr("Исходная папка"):tr("Расположение"),ImGuiTableColumnFlags_WidthStretch,1.3f);
                ImGui::TableSetupColumn(tr("Объём"),ImGuiTableColumnFlags_WidthFixed,px(87));
                ImGui::TableHeadersRow();
                ImGuiListClipper clipper;clipper.Begin(int(entries));
                while(clipper.Step())for(int index=clipper.DisplayStart;index<clipper.DisplayEnd;index++){
                    const auto& item=data.at("entries").at(size_t(index));
                    ImGui::TableNextRow();ImGui::TableNextColumn();cleanupPath(item.at("name"));
                    ImGui::TableNextColumn();
                    auto folder=item.at("folder").get<std::string>();
                    cleanupPath(folder.empty()?tr("Папка не указана"):folder);
                    ImGui::TableNextColumn();label(item.at("bytes").is_number()?fileBytes(item.at("bytes")):"—",muted,14);
                }
                ImGui::EndTable();
            }
            ImGui::PopStyleColor(3);
        }
        ImGui::EndChild();
        if(data.is_object())
            wrap(tr("Показаны найденные сейчас файлы. Содержимое папок и блокировки могут измениться к моменту очистки."),muted,14);
        if(ImGui::Button(tr("Закрыть"))||ImGui::IsKeyPressed(ImGuiKey_Escape))ImGui::CloseCurrentPopup();
        if(offset||count>cleanupPageSize){
            ImGui::SameLine();
            if(button(tr("Предыдущая страница"),offset>0))requestCleanupPreview(offset>=cleanupPageSize?offset-cleanupPageSize:0);
            ImGui::SameLine();
            if(button(tr("Следующая страница"),offset<count&&count-offset>cleanupPageSize))requestCleanupPreview(offset+cleanupPageSize);
            if(entries){ImGui::SameLine();ImGui::AlignTextToFramePadding();label(tf("{}–{} из {}",offset+1,offset+entries,count),muted,14);}
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
}
void privacy(){
    catalogGrid(3);gap();label(tr("Встроенные приложения"),fg,22);
    if(!ready())return;
    startCard("Packages",0);
    for(auto& item:app().snapshot.at("apps")){
        auto id=item.at("name").get<std::string>();bool on=app().apps.contains(id)&&item.at("installed").get<bool>();
        ImGui::BeginDisabled(!item.at("installed").get<bool>());
        if(ImGui::Checkbox(item.at("label").get_ref<const std::string&>().c_str(),&on)){if(on)app().apps.insert(id);else app().apps.erase(id);}
        ImGui::EndDisabled();ImGui::SameLine();label(item.at("installed").get<bool>()?tr("Установлено"):tr("Отсутствует"),muted,13);
        if(!item.at("installed").get<bool>())app().apps.erase(id);
    }
    if(button(tr("Удалить выбранные приложения"),!app().apps.empty())){
        std::string list;for(auto& id:app().apps)list+=id+"\n";
        ask(tr("Удалить приложения?"),list+tr("\nУдаление затронет текущего пользователя. Повторная установка — через Microsoft Store."),{{"action","remove"},{"ids",app().apps}});
    }endCard();
}
void serviceList(){
    wrap(tr("Изменения затрагивают тип запуска. Для отключения проверяются зависимые службы."));if(!ready())return;
    for(const auto& s:app().snapshot.at("services")){
        auto id=s.at("name").get<std::string>();ImGui::PushID(id.c_str());startCard("Service",0);
        label(id,fg,19);
        if(s.contains("error"))wrap(s.at("error"));
        else{
            int mode=s.at("mode");const char* modes[]={"Boot","System","Auto","Manual","Disabled"};
            label(std::string(mode>=0&&mode<5?modes[mode]:"?")+"  ·  "+s.at("running").get<std::string>(),muted,14);
            if(!s.at("deps").empty()){std::string deps=tr("Зависимые службы: ");for(auto& name:s.at("deps"))deps+=name.get<std::string>()+" ";wrap(deps,amber,14);}
            for(auto [word,key]:{std::pair{"Manual","manual"},{"Disabled","disabled"},{tr("Откатить"),"restore"}}){
                if(std::string(key)!="manual")ImGui::SameLine();
                bool allowed=std::string(key)=="restore"?s.value("saved",false):std::string(key)=="manual"?mode!=3:mode!=4&&s.at("deps").empty();
                if(button(word,allowed))ask(id,std::string(tr("Изменение типа запуска: "))+word+".",{{"action","service"},{"id",id},{"mode",key}});
            }
        }endCard();ImGui::PopID();
    }
}
void startup(){
    catalogGrid(5);gap();label(tr("Автозагрузка"),fg,22);if(!ready())return;
    if(app().snapshot.at("startup").empty())wrap(tr("Нет доступных записей Run."));
    for(const auto& s:app().snapshot.at("startup")){
        auto id=s.at("id").get<std::string>();ImGui::PushID(id.c_str());startCard("Startup",0);
        wrap(s.at("name"),fg,18);bool enabled=s.at("enabled");
        auto scope=s.at("scope").get<std::string>();
        label((scope=="LM32"?tr("HKLM (32 бит)"):"HK"+scope)+(enabled?tr("  ·  Включено"):tr("  ·  Выключено")),muted,14);
        if(button(enabled?tr("Отключить"):tr("Включить"),s.value("available",false)))ask(tr("Изменить автозагрузку?"),s.at("name"),{{"action","startup"},{"id",id},{"mode",enabled?"disable":"enable"}});
        if(s.value("saved",false)){ImGui::SameLine();if(button(tr("Откатить")))ask(tr("Восстановить запись?"),s.at("name"),{{"action","startup"},{"id",id},{"mode","restore"}});}
        endCard();ImGui::PopID();
    }
}
void dialogs(){
    auto& a=app();
    if(a.openConfirm){ImGui::OpenPopup("##confirm");a.openConfirm=false;a.modalOpenedAt=frameTime;}
    if(a.openDetail){ImGui::OpenPopup("##details");a.openDetail=false;a.modalOpenedAt=frameTime;}
    for(bool confirm:{true,false}){
        ImGui::SetNextWindowSize({std::min(px(570),ImGui::GetIO().DisplaySize.x-px(40)),0});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,px(14));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,px(1));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,vec(20,17));
        const auto dialogFlags=ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoTitleBar;
        if(ImGui::BeginPopupModal(confirm?"##confirm":"##details",nullptr,dialogFlags)){
            float reveal=easeOut(progressSince(a.modalOpenedAt,355));
            const auto corner=ImGui::GetWindowPos();
            const float edge=ImGui::GetWindowSize().x-px(40);
            ImGui::GetWindowDrawList()->AddLine({corner.x+px(20),corner.y+px(1)},
                {corner.x+px(20)+edge*(.40f+.34f*reveal),corner.y+px(1)},mix(line,cyan,.27f+.45f*reveal),px(2));
            if(confirm)wrap(a.confirmTitle,fg,24);
            else label(tr("Подробности"),fg,24);
            const auto& text=confirm?a.confirmBody:a.detail;
            ImGui::BeginChild(tr("Сообщение"),{0,std::min(px(320),std::max(px(64),ImGui::CalcTextSize(text.c_str(),nullptr,false,ImGui::GetContentRegionAvail().x-px(20)).y+px(18)))});
            wrap(text);ImGui::EndChild();
            if(ImGui::Button(confirm?tr("Отмена"):tr("Закрыть"))||ImGui::IsKeyPressed(ImGuiKey_Escape))ImGui::CloseCurrentPopup();
            ImGui::SetItemDefaultFocus();
            if(confirm){
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Button,mix(control,cyan,.14f));
                ImGui::PushStyleColor(ImGuiCol_Text,cyan);
                bool accepted=ImGui::Button(tr("Подтвердить"));
                ImGui::PopStyleColor(2);
                if(accepted){execute(a.pending);ImGui::CloseCurrentPopup();}
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(3);
    }
}
}
void configureUi(float scale){
    using namespace ui;
    ImGuiStyle s{};s.WindowRounding=0;s.ChildRounding=13;s.FrameRounding=8;s.PopupRounding=13;
    s.WindowPadding={16,14};s.FramePadding={12,7};s.ItemSpacing={9,8};s.CellPadding={5,4};s.WindowBorderSize=0;
    s.FontSizeBase=18;s.Colors[ImGuiCol_WindowBg]=color(bg);s.Colors[ImGuiCol_ChildBg]=color(card);
    s.Colors[ImGuiCol_Text]=color(fg);s.Colors[ImGuiCol_TextDisabled]=color(muted);s.Colors[ImGuiCol_Border]=color(line);
    s.Colors[ImGuiCol_Button]=color(control);s.Colors[ImGuiCol_ButtonHovered]=color(mix(control,cyan,.14f));
    s.Colors[ImGuiCol_ButtonActive]=color(mix(control,cyan,.23f));s.Colors[ImGuiCol_CheckMark]=color(cyan);
    s.Colors[ImGuiCol_FrameBg]=color(control);s.Colors[ImGuiCol_PopupBg]=color(card);s.Colors[ImGuiCol_NavCursor]=color(cyan);
    s.Colors[ImGuiCol_FrameBgHovered]=color(mix(control,cyan,.09f));s.Colors[ImGuiCol_Header]=color(mix(control,cyan,.15f));
    s.Colors[ImGuiCol_HeaderHovered]=color(IM_COL32(34,66,84,255));s.Colors[ImGuiCol_HeaderActive]=color(IM_COL32(34,74,96,255));
    s.Colors[ImGuiCol_ScrollbarBg]=color(bg);s.Colors[ImGuiCol_ScrollbarGrab]=color(line);
    s.Colors[ImGuiCol_ScrollbarGrabHovered]=color(mix(line,muted,.30f));s.Colors[ImGuiCol_Separator]=color(line);
    s.Colors[ImGuiCol_ModalWindowDimBg]=color(IM_COL32(4,8,15,184));
    s.ScaleAllSizes(scale);s.FontScaleDpi=scale;ImGui::GetStyle()=s;
}
bool workPending(){return ui::app().mutation;}
bool uiMotionPending(){return ui::frameMotion;}
#ifdef PULSE_DESKTOP_TEST
bool probePage(int page){
    auto& a=ui::app();
    static int lastPage=-1;
    if(page!=lastPage){
        lastPage=page;
        if(page==0)setUiLanguage(false,false);
        if(page==11){
            setUiLanguage(true,false);
            a.localeRefresh=true;
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape,true);
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape,false);
        }
        if(page==12)ui::openCleanupCategory("wtemp");
    }
    a.tab=page==9?2:page==11?0:page==12?1:std::min(page,ui::catalogPage);
    int risk=page==7?3:0;
    if(a.riskFilter!=risk){a.riskFilter=risk;a.catalogScrollTop=true;}
    static bool modalShown=false;
    if(page==10&&!modalShown){
        modalShown=true;
        ui::ask("Восстановить исходные настройки производительности и фоновых приложений Windows?",
            "Будут восстановлены сохранённые значения параметров для текущего пользователя.\n\n"
            "Перед применением можно просмотреть описание каждого выбранного изменения, его уровень риска "
            "и условия перезапуска Windows.",{{"action","reset"}});
    }
    return ui::ready() && !ui::busy();
}
std::string probeState(){return ui::app().status;}
void verifyLocalization(){
    auto& a=ui::app();
    setUiLanguage(true,false);
    if(std::string(tr("Очистка"))!="Cleanup"||ui::tf("{:.2f} МБ",1.)!="1.00 MB")
        throw std::runtime_error("English UI localization failed");
    for(const auto& item:a.catalog){
        if(tweakText(item,"title").empty()||tweakText(item,"desc")==item.at("desc").get_ref<const std::string&>())
            throw std::runtime_error("English catalog translation is missing");
    }
    if(!a.cleanupPreview.is_object()||a.cleanupPreview.at("locations").empty()||
        a.cleanupPreview.at("locations").at(0).at("path").get_ref<const std::string&>()!=utf8(windowsDir()+L"\\Temp"))
        throw std::runtime_error("Windows temporary files preview is missing its location");
    setUiLanguage(false,false);
    if(std::string(tr("Очистка"))!="Очистка")throw std::runtime_error("Russian UI localization failed");
}
void verifyVisualPrimitives(){
    auto& time=ui::frameTime;
    const auto previousTime=time;
    ui::Tween transition;
    time=100;
    if(transition.toward(0,180,true)!=0||transition.toward(1,180,true)!=0)
        throw std::runtime_error("Transition jumped on the first frame");
    time+=65;
    float middle=transition.toward(1,180,true);
    if(middle<=0||middle>=1||!uiMotionPending())throw std::runtime_error("Transition skipped its interpolation");
    if(transition.toward(0,180,false)!=0)throw std::runtime_error("Reduced-motion preference did not settle the transition");
    time=115;
    if(ui::progressSince(100,300,32,true)!=0)throw std::runtime_error("Catalog motion started before its delay");
    time=210;
    const float sweep=ui::progressSince(100,300,32,true);
    if(sweep<=0||sweep>=1||ui::progressSince(100,300,32,false)!=1)
        throw std::runtime_error("Invalid staged animation progress or reduced-motion fallback");
    time=432;
    if(ui::progressSince(100,300,32,true)!=1)throw std::runtime_error("Catalog animation did not settle");
    time=previousTime;
    auto* atlas=ImGui::GetIO().Fonts;
    if(atlas->Fonts.Size!=2)throw std::runtime_error("Unexpected font atlas layout");
    auto* normal=atlas->Fonts[0]->GetFontBaked(16);
    auto* bold=atlas->Fonts[1]->GetFontBaked(19);
    for(auto character:{L'Ё',L'Й',L'щ',L'я',L'…',L'→',L'%'}) {
        if(!normal->FindGlyphNoFallback(character)||!bold->FindGlyphNoFallback(character))
            throw std::runtime_error("Missing Cyrillic or interface glyph");
    }
}
void verifyCatalogSearch(){
    auto& a=ui::app();
    setUiLanguage(false,false);
    a.riskFilter=0;
    const auto& state=a.snapshot.at("settings");
    const auto extension=std::find_if(a.catalog.begin(),a.catalog.end(),[](const auto& t){
        return t.at("id")=="file-ext";
    });
    if(extension==a.catalog.end())throw std::runtime_error("File extension tweak is missing");
    const auto& actual=state.at("file-ext");
    if(!ui::matchesCatalog(*extension,actual,ui::fold(L"РАСШИРЕНИЯ файлов"))||
        !ui::matchesCatalog(*extension,actual,L"hidefileext")||
        ui::matchesCatalog(*extension,actual,L"несуществующий запрос"))
        throw std::runtime_error("Catalog text search is incorrect");
    a.category=1;
    if(ui::matchesCatalog(*extension,actual,L""))throw std::runtime_error("Catalog category filter is incorrect");
    a.category=0;
    a.riskFilter=3;
    if(ui::matchesCatalog(*extension,actual,L""))throw std::runtime_error("Catalog risk filter is incorrect");
    const auto experimental=ui::catalogGroups();
    if(!experimental[0].empty()||!experimental[1].empty()||experimental[2].empty())
        throw std::runtime_error("Experimental group contains the wrong results");
    for(int section:{2,3,5}){
        const auto sectionGroups=ui::catalogGroups(section);
        size_t visible=0;
        for(size_t risk=0;risk<sectionGroups.size();risk++){
            visible+=sectionGroups[risk].size();
            for(const auto* tile:sectionGroups[risk]){
                if(tile->at("tab")!=section||tile->at("risk")!=risk)
                    throw std::runtime_error("Tweak is in the wrong section grid");
            }
        }
        const auto expected=std::count_if(a.catalog.begin(),a.catalog.end(),[section](const auto& t){
            return t.at("tab")==section;
        });
        if(visible!=size_t(expected)||visible==0)
            throw std::runtime_error("The global filter hid tweaks in a section grid");
    }
    a.riskFilter=0;
    const auto groups=ui::catalogGroups();
    size_t count=0;
    for(size_t risk=0;risk<groups.size();risk++){
        count+=groups[risk].size();
        for(const auto* tile:groups[risk])if(tile->at("risk")!=risk)
            throw std::runtime_error("Tweak is in the wrong risk section");
    }
    if(count!=a.catalog.size())throw std::runtime_error("Catalog lost tweaks in the grid");
}
#endif
void drawApp(HWND w){
    using namespace ui;
    frameTime=GetTickCount64();frameMotion=false;
    tick();auto& a=app();auto display=ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
    ImGui::Begin("Pulse",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();
    if(ImGui::Shortcut(ImGuiMod_Ctrl|ImGuiKey_K,ImGuiInputFlags_RouteGlobal)){a.tab=catalogPage;a.focusSearch=true;}
    float h=display.y/uiScale();sidebar(w,h);
    const bool isCatalog=a.tab==catalogPage;
    const float contentWidth=display.x-px(contentLeft+contentMargin);
    auto d=ImGui::GetWindowDrawList();
    const auto heading=vec(contentLeft,22);
    d->AddRectFilled(heading,{heading.x+px(43),heading.y+px(43)},mix(control,cyan,.12f),px(12));
    icon(keys[a.tab],{heading.x+px(10),heading.y+px(10)},23,cyan);
    centeredText(a.tab==0?tr("Обзор системы"):tr(nav[a.tab]),heading.x+px(56),heading.y+px(21.5f),
        contentWidth-px(207),contentWidth>=px(665)?36:31,fg);
    if(a.animatedPage!=a.tab){
        a.animatedPage=a.tab;
        a.pageAccent={0,0,frameTime,true};
        a.pageEnteredAt=frameTime;
        a.catalogRevealAt=frameTime;
    }
    float reveal=a.pageAccent.toward(1,185);
    d->AddLine({heading.x,px(78)},{heading.x+contentWidth,px(78)},line);
    d->AddLine({heading.x,px(78)},{heading.x+px(43+72*reveal),px(78)},mix(line,cyan,.32f+.68f*reveal),px(1.25f));
    ImGui::SetCursorPos({display.x-px(contentMargin+138),px(26)});
    auto refreshOrigin=ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(busy());
    bool refreshPressed=ImGui::Button("##refresh",vec(138,36));
    ImGui::SetItemTooltip(tr("Обновить состояние Windows"));
    const auto refreshTint=busy()?muted:fg;
    float spin=easeOut(progressSince(a.refreshAt,625));
    icon("refresh",{refreshOrigin.x+px(10),refreshOrigin.y+px(10)},16,refreshTint,6.2831853f*spin);
    centeredText(tr("Обновить"),refreshOrigin.x+px(34),refreshOrigin.y+px(18),px(94),16,refreshTint);
    ImGui::EndDisabled();
    if(refreshPressed){a.refreshAt=frameTime;refresh();}
    const float controlsStart=111.f;
    const float controlsHeight=contentWidth>=px(740)?118.f:156.f;
    const float head=isCatalog?controlsStart+controlsHeight+8.f:99.f;
    if(isCatalog){
        place(contentLeft,86);label(tf("{} системных настроек · Ctrl+K для поиска",a.catalog.size()),muted,15);
        place(contentLeft,controlsStart);
        ImGui::PushStyleColor(ImGuiCol_ChildBg,bg);
        ImGui::BeginChild("CatalogControls",{contentWidth,px(controlsHeight)},ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleColor();
        catalogControls();
        ImGui::EndChild();
    }
    place(contentLeft,head);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,bg);
    ImGui::BeginChild("Content",{contentWidth,display.y-px(head+60)});ImGui::PopStyleColor();
    ImGui::PushID(a.tab);static int previous=-1;if(previous!=a.tab){ImGui::SetScrollY(0);previous=a.tab;}
    switch(a.tab){
        case 0:dashboard();break;
        case 1:cleaner();break;
        case 2:{catalogGrid(2);gap();startCard("VBS",0);label(tr("Изоляция ядра"),fg,20);
            wrap(ready()?a.snapshot.value("security",tr("Чтение…")):tr("Чтение…"));
            iconRow("danger",tr("Экспериментально"),red,28,14);
            if(button(tr("Открыть безопасность Windows"))){
                if((INT_PTR)ShellExecuteW(w,L"open",L"windowsdefender://coreisolation",nullptr,nullptr,SW_SHOW)<=32){
                    a.status=a.detail=tr("Windows не смогла открыть страницу изоляции ядра.");a.error=true;
                }
            }endCard();break;}
        case 3:privacy();break;
        case 4:serviceList();break;
        case 5:startup();break;
        case catalogPage:catalogGrid();break;
    }
    ImGui::PopID();ImGui::EndChild();
    const auto footerTop=display.y-px(47);
    d->AddLine({px(contentLeft),footerTop},{display.x-px(contentMargin),footerTop},line);
    place(contentLeft,h-36);
    const auto footer=ImGui::GetCursorScreenPos();
    const auto statusTint=a.error?red:busy()?cyan:muted;
    d->AddCircleFilled({footer.x+px(4),footer.y+px(10)},px(2.5f),a.error?red:busy()?cyan:green,12);
    ImGui::PushFont(nullptr,15);
    const auto statusText=std::string(tr(a.status.c_str()));
    const auto shortStatus=fitLabel(statusText,contentWidth-px(178));
    const auto statusSize=ImGui::CalcTextSize(shortStatus.c_str());
    d->AddText({footer.x+px(17),footer.y+px(10)-statusSize.y*.5f},statusTint,shortStatus.c_str());
    ImGui::PopFont();
    ImGui::Dummy({px(17)+statusSize.x,px(21)});
    if(shortStatus!=statusText)ImGui::SetItemTooltip("%s",statusText.c_str());
    ImGui::SetCursorPos({display.x-px(contentMargin+146),display.y-px(41)});
    if(ImGui::Button(tr("Подробности"),vec(146,33))){if(a.detail.empty())a.detail=a.status;a.openDetail=true;}
    dialogs();cleanupPreviewDialog();ImGui::End();
}
