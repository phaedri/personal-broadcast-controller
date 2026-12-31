#pragma once
#ifdef PBC_STORE
#include <winrt/Windows.Storage.h>
#endif
#include <shlobj.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <filesystem>
#include <fstream>

struct Preferences {
    bool autoBroadcast=false;
    bool autoUpdate=false;
    bool launchWithWindows=false, startInTray=false;
    std::wstring holdingImage;
    std::wstring outputId, sourceKind, sourceId, sourceTitle;
    int cursorMode=0; // Focused windows / always / never
    int framing=0; // Fit / fill
    int hotkey=VK_F12;
    int x=CW_USEDEFAULT, y=CW_USEDEFAULT;
};
struct PreferenceStore {
    std::filesystem::path path;
    bool writable=true;
    std::wstring notice;
    static std::filesystem::path DefaultPath() {
#ifdef PBC_STORE
        auto folder=winrt::Windows::Storage::ApplicationData::Current().LocalFolder();
        return std::filesystem::path(folder.Path().c_str())/L"settings.json";
#else
        PWSTR folder{};
        winrt::check_hresult(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&folder));
        std::filesystem::path root(folder); CoTaskMemFree(folder);
        return root/L"PersonalBroadcastController"/L"settings.json";
#endif
    }
    Preferences Load() {
        using namespace winrt::Windows::Data::Json;
        Preferences result;
        try {
            if(!std::filesystem::exists(path)) return result;
            if(std::filesystem::file_size(path)>65536) throw std::runtime_error("Settings too large");
            std::ifstream file(path,std::ios::binary);
            std::string bytes((std::istreambuf_iterator<char>(file)),{});
            auto json=JsonObject::Parse(winrt::to_hstring(bytes));
            if(json.GetNamedNumber(L"version")!=1) {
                writable=false; notice=L"Settings use another version; defaults loaded, file preserved."; return result;
            }
            result.autoBroadcast=json.GetNamedBoolean(L"autoBroadcast",false);
            result.autoUpdate=json.GetNamedBoolean(L"autoUpdate",false);
            result.launchWithWindows=json.GetNamedBoolean(L"launchWithWindows",false);
            result.startInTray=json.GetNamedBoolean(L"startInTray",false);
            result.holdingImage=json.GetNamedString(L"holdingImage",L"");
            result.outputId=json.GetNamedString(L"outputId",L"");
            result.sourceKind=json.GetNamedString(L"sourceKind",L"");
            result.sourceId=json.GetNamedString(L"sourceId",L"");
            result.sourceTitle=json.GetNamedString(L"sourceTitle",L"");
            auto integer=[&](wchar_t const* key,int fallback,int low,int high) {
                double value=json.GetNamedNumber(key,fallback);
                if(!std::isfinite(value)||value<low||value>high||std::floor(value)!=value) return fallback;
                return static_cast<int>(value);
            };
            result.cursorMode=integer(L"cursorMode",0,0,2);
            result.framing=integer(L"framing",0,0,1);
            result.hotkey=integer(L"hotkey",VK_F12,VK_F10,VK_F12);
            result.x=integer(L"panelX",CW_USEDEFAULT,-100000,100000);
            result.y=integer(L"panelY",CW_USEDEFAULT,-100000,100000);
            return result;
        } catch(...) {
            notice=L"Unreadable settings; defaults loaded. Original saved as settings.json.bak.";
            std::error_code error;
            std::filesystem::copy_file(path,path.wstring()+L".bak",std::filesystem::copy_options::overwrite_existing,error);
            if(error) { writable=false; notice=L"Unreadable settings; defaults loaded, original file preserved."; }
            return {};
        }
    }
    bool Save(Preferences const& p) {
        using namespace winrt::Windows::Data::Json;
        if(!writable) return false;
        try {
            JsonObject json;
            auto number=[&](wchar_t const* key,int value) { json.Insert(key,JsonValue::CreateNumberValue(value)); };
            auto string=[&](wchar_t const* key,std::wstring const& value) { json.Insert(key,JsonValue::CreateStringValue(value)); };
            number(L"version",1); json.Insert(L"autoBroadcast",JsonValue::CreateBooleanValue(p.autoBroadcast));
            json.Insert(L"autoUpdate",JsonValue::CreateBooleanValue(p.autoUpdate));
            json.Insert(L"launchWithWindows",JsonValue::CreateBooleanValue(p.launchWithWindows));
            json.Insert(L"startInTray",JsonValue::CreateBooleanValue(p.startInTray));
            string(L"holdingImage",p.holdingImage);
            string(L"outputId",p.outputId); string(L"sourceKind",p.sourceKind);
            string(L"sourceId",p.sourceId); string(L"sourceTitle",p.sourceTitle);
            number(L"cursorMode",p.cursorMode); number(L"framing",p.framing); number(L"hotkey",p.hotkey);
            number(L"panelX",p.x); number(L"panelY",p.y);
            auto bytes=winrt::to_string(json.Stringify());
            std::filesystem::create_directories(path.parent_path());
            auto temporary=path.wstring()+L".tmp";
            HANDLE file=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(file==INVALID_HANDLE_VALUE) winrt::throw_last_error();
            DWORD written{};
            bool ok=WriteFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr) && written==bytes.size();
            if(ok) ok=FlushFileBuffers(file)!=0;
            CloseHandle(file);
            if(!ok) throw std::runtime_error("Write failed");
            if(!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) winrt::throw_last_error();
            notice.clear(); return true;
        } catch(...) { notice=L"Could not save preferences. Changes apply only to this session."; return false; }
    }
};
