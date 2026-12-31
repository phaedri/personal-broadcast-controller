#pragma once
#include <string>

inline std::wstring ExecutablePath() {
    wchar_t path[32768]{};
    DWORD length=GetModuleFileNameW(nullptr,path,32768);
    if(!length || length>=32768) winrt::throw_last_error();
    return std::wstring(path,length);
}
inline std::wstring StartupCommand(std::wstring const& executable) {
    return L"\""+executable+L"\" --windows-startup";
}
inline std::wstring RegisteredStartup(wchar_t const* keyPath=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run") {
    wchar_t value[32768]{}; DWORD size=sizeof(value);
    auto result=RegGetValueW(HKEY_CURRENT_USER,keyPath,
        L"PersonalBroadcastController",RRF_RT_REG_SZ,nullptr,value,&size);
    return result==ERROR_SUCCESS ? value : L"";
}
inline void SetStartupRegistration(std::wstring const& command,wchar_t const* keyPath=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run") {
    HKEY key{};
    auto result=RegCreateKeyExW(HKEY_CURRENT_USER,keyPath,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr);
    if(result!=ERROR_SUCCESS) winrt::check_hresult(HRESULT_FROM_WIN32(result));
    result=command.empty() ? RegDeleteValueW(key,L"PersonalBroadcastController") :
        RegSetValueExW(key,L"PersonalBroadcastController",0,REG_SZ,reinterpret_cast<BYTE const*>(command.c_str()),static_cast<DWORD>((command.size()+1)*sizeof(wchar_t)));
    RegCloseKey(key);
    if(result!=ERROR_SUCCESS && result!=ERROR_FILE_NOT_FOUND) winrt::check_hresult(HRESULT_FROM_WIN32(result));
}
