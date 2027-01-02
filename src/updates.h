#pragma once
#include <winhttp.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Security.Cryptography.Core.h>
#include <winrt/Windows.Storage.Streams.h>
#include <array>
#include <mutex>
#include <memory>
#include <optional>
#include "update-key.h"
#pragma comment(lib,"winhttp.lib")

namespace updates {
using namespace winrt;
using namespace winrt::Windows::Security::Cryptography;
using namespace winrt::Windows::Security::Cryptography::Core;
using Bytes=std::vector<uint8_t>;
constexpr UINT message=WM_APP+20;

struct Internet {
    HINTERNET handle;
    explicit Internet(HINTERNET h):handle(h){ if(!h) throw_last_error(); }
    ~Internet(){ WinHttpCloseHandle(handle); }
    Internet(const Internet&)=delete;
};
inline void require(bool ok){ if(!ok) throw hresult_invalid_argument(); }
inline Bytes get(std::wstring name,size_t limit) {
    Internet session(WinHttpOpen(L"PBC updater",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0));
    WinHttpSetTimeouts(session.handle,5000,5000,10000,15000);
    Internet host(WinHttpConnect(session.handle,L"www.churchofdivineapathy.com",443,0));
    Internet request(WinHttpOpenRequest(host.handle,L"GET",(L"/opt/updates/pbc/"+name).c_str(),nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE|WINHTTP_FLAG_REFRESH));
    DWORD disable=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
    require(WinHttpSetOption(request.handle,WINHTTP_OPTION_DISABLE_FEATURE,&disable,sizeof(disable)) &&
        WinHttpSendRequest(request.handle,nullptr,0,nullptr,0,0,0) && WinHttpReceiveResponse(request.handle,nullptr));
    DWORD status{},size=sizeof(status);
    require(WinHttpQueryHeaders(request.handle,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&size,nullptr) && status==200);
    Bytes data; uint8_t block[16384]; DWORD n{};
    do {
        require(WinHttpReadData(request.handle,block,sizeof(block),&n) && data.size()+n<=limit);
        data.insert(data.end(),block,block+n);
    } while(n);
    require(!data.empty()); return data;
}
inline std::array<unsigned,3> version(std::wstring value) {
    std::array<unsigned,3> result{}; size_t pos=0;
    for(auto& part:result) {
        auto start=pos;
        while(pos<value.size() && value[pos]>=L'0' && value[pos]<=L'9') {
            part=part*10+(value[pos++]-L'0'); require(part<=65535);
        }
        require(pos>start && (pos-start==1 || value[start]!=L'0'));
        if(&part!=&result.back()) require(pos<value.size() && value[pos++]==L'.');
    }
    require(pos==value.size()); return result;
}
struct Release { std::wstring tag,hash; };
inline Release verify(Bytes const& raw) {
    auto json=winrt::Windows::Data::Json::JsonObject::Parse(to_hstring(std::string(raw.begin(),raw.end())));
    Release r{json.GetNamedString(L"version").c_str(),json.GetNamedString(L"sha256").c_str()};
    version(r.tag);
    require(r.hash.size()==64 && r.hash.find_first_not_of(L"0123456789abcdef")==std::wstring::npos);
    auto alg=AsymmetricKeyAlgorithmProvider::OpenAlgorithm(AsymmetricAlgorithmNames::EcdsaP256Sha256());
    auto key=alg.ImportPublicKey(CryptographicBuffer::DecodeFromBase64String(UpdatePublicKey),CryptographicPublicKeyBlobType::BCryptPublicKey);
    auto payload=CryptographicBuffer::ConvertStringToBinary(L"PBC-x64|"+r.tag+L"|"+r.hash,BinaryStringEncoding::Utf8);
    require(CryptographicEngine::VerifySignature(key,payload,CryptographicBuffer::DecodeFromBase64String(json.GetNamedString(L"signature"))));
    return r;
}
inline void checkHash(Bytes const& data,Release const& r) {
    auto alg=HashAlgorithmProvider::OpenAlgorithm(HashAlgorithmNames::Sha256());
    require(CryptographicBuffer::Compare(alg.HashData(CryptographicBuffer::CreateFromByteArray(data)),CryptographicBuffer::DecodeFromHexString(r.hash)));
}
inline std::filesystem::path folder(){return PreferenceStore::DefaultPath().parent_path()/L"updates";}
inline bool installed(){
    auto exe=std::filesystem::path(ExecutablePath());
    return std::filesystem::exists(exe.parent_path()/L"unins000.exe");
}
inline void save(std::filesystem::path path,Bytes const& data) {
    auto temp=path; temp+=L".tmp";
    std::ofstream f(temp,std::ios::binary); f.write(reinterpret_cast<const char*>(data.data()),data.size()); f.close();
    require(f.good() && MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH));
}
inline bool newer(Release const& r){return version(r.tag)>version(PBC_VERSION_TEXT);}
enum class Action { automatic, manual, download };
struct Result {
    Action action;
    Release release;
    bool success=false;
};
inline Release available;
inline std::optional<Action> operation;
inline std::optional<Release> requestedInstall;
struct Mailbox {
    std::mutex mutex;
    std::optional<Result> completed;
};
// A network request can outlive the tray window during shutdown.
inline auto mailbox=std::make_shared<Mailbox>();
inline void start(HWND owner, Action action) {
    if(operation || (action==Action::download && available.tag.empty())) return;
    operation=action;
    try {
        std::thread([owner,box=mailbox,result=Result{action,available}]() mutable {
            try {
                init_apartment(apartment_type::multi_threaded);
                if(result.action==Action::download) {
                    auto& r=result.release;
                    auto data=get(L"PersonalBroadcastController-"+r.tag+L"-Setup-x64.exe",32*1024*1024);
                    checkHash(data,r);
                    auto dir=folder(); std::filesystem::create_directories(dir);
                    save(dir/L"setup.exe",data);
                } else {
                    result.release=verify(get(L"latest.json",8192));
                }
                result.success=true;
            } catch(...) {}
            std::lock_guard guard(box->mutex);
            box->completed=std::move(result);
            PostMessageW(owner,message,0,0);
        }).detach();
    } catch(...) {
        operation.reset();
        if(action!=Action::automatic) MessageBoxW(owner,L"Unable to start the update check.",L"PBC updates",MB_OK|MB_ICONWARNING);
    }
}
inline std::optional<Result> takeResult() {
    std::lock_guard guard(mailbox->mutex);
    if(mailbox->completed) operation.reset();
    return std::exchange(mailbox->completed,std::nullopt);
}
// Only reached after the user confirms this specific verified release.
inline bool launch(Release const& r) noexcept {
    try {
        require(newer(r));
        auto dir=folder();
        auto file=dir/L"setup.exe";
        handle lock(CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
        require(bool(lock) && std::filesystem::file_size(file)<=32*1024*1024);
        std::ifstream f(file,std::ios::binary);
        checkHash(Bytes(std::istreambuf_iterator<char>(f),{}),r);
        std::wstring cmd=L"\""+file.wstring()+L"\" /VERYSILENT /NORESTART /PBCUPDATE=1 /DIR=\""+std::filesystem::path(ExecutablePath()).parent_path().wstring()+L"\"";
        STARTUPINFOW si{}; si.cb=sizeof(si); PROCESS_INFORMATION pi{};
        if(!CreateProcessW(file.c_str(),cmd.data(),nullptr,nullptr,FALSE,0,nullptr,dir.c_str(),&si,&pi)) return false;
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        return true;
    } catch(...) { return false; }
}
}

