#include "pulse.hpp"
#include <atomic>

namespace {
constexpr wchar_t preferencesKey[]=L"Software\\PulseOptimizer";
constexpr wchar_t languageValue[]=L"English";
std::atomic<bool>& language(){
    static std::atomic<bool> english=[]{
        DWORD value=0,size=sizeof(value);
        RegGetValueW(HKEY_CURRENT_USER,preferencesKey,languageValue,RRF_RT_REG_DWORD,nullptr,&value,&size);
        return value==1;
    }();
    return english;
}
}

bool englishUi(){return language().load();}

bool setUiLanguage(bool english,bool persist){
    language().store(english);
    if(!persist)return true;
    HKEY key{};
    if(RegCreateKeyExW(HKEY_CURRENT_USER,preferencesKey,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)!=ERROR_SUCCESS)
        return false;
    DWORD value=english?1:0;
    auto status=RegSetValueExW(key,languageValue,0,REG_DWORD,reinterpret_cast<const BYTE*>(&value),sizeof(value));
    RegCloseKey(key);
    return status==ERROR_SUCCESS;
}

const char* tr(const char* original){
    if(!englishUi())return original;
    static const Json dictionary=Json::parse(resource(110));
    auto match=dictionary.find(original);
    return match==dictionary.end()?original:match->get_ref<const std::string&>().c_str();
}

const std::string& tweakText(const Json& tweak,const char* field){
    if(englishUi()){
        static const Json dictionary=Json::parse(resource(111));
        auto translated=dictionary.find(tweak.at("id").get_ref<const std::string&>());
        if(translated!=dictionary.end()){
            auto match=translated->find(field);
            if(match!=translated->end())return match->get_ref<const std::string&>();
        }
    }
    return tweak.at(field).get_ref<const std::string&>();
}
