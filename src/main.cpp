#include <windows.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/base.h>
#include <string>
#include <vector>
#include <fstream>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <thread>
#include <uxtheme.h>
#include <wincodec.h>
#include <commdlg.h>
#include <commctrl.h>
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#include "settings.h"
#ifdef PBC_STORE
#include <winrt/Windows.ApplicationModel.h>
#else
#include "startup.h"
#include "updates.h"
bool updateEligible=false;
#endif

using namespace winrt;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;
using namespace winrt::Windows::Graphics::DirectX::Direct3D11;
struct Monitor { HMONITOR handle; RECT rect; std::wstring name; bool primary; std::wstring id; };
struct Source { HWND window{}; HMONITOR monitor{}; std::wstring name, id, title; };
HWND panel{}, output{}, sourcesBox{}, outputsBox{}, statusLabel{};
HWND updateBox{}, preferenceLabel{}, autoBox{}, cursorBox{}, framingBox{}, hotkeyBox{};
HWND launchBox{}, trayBox{}, imageLabel{};
HICON appIcon{}, activeIcon{}, warningIcon{}, holdingIcon{}, inactiveIcon{};
bool trayAdded=false, outputIssue=false, holdingImageFailed=false, saveFlash=false;
UINT taskbarCreated=RegisterWindowMessageW(L"TaskbarCreated");
unsigned saveSequence=0;
HFONT uiFont{}, titleFont{}, headingFont{}, hintFont{};
HBRUSH background=CreateSolidBrush(RGB(245,247,251));
Preferences preferences;
PreferenceStore preferenceStore;
bool isolated=false, uiReady=false;
HTHUMBNAIL preview{};
std::vector<Monitor> monitors;
std::vector<Source> sources;
com_ptr<ID3D11Device> graphicsDevice;
com_ptr<ID3D11DeviceContext> context;
com_ptr<IDXGISwapChain1> swapchain;
com_ptr<ID3D11RenderTargetView> target;
com_ptr<ID3D11VertexShader> vertexShader;
com_ptr<ID3D11PixelShader> pixelShader;
com_ptr<ID3D11SamplerState> sampler;
com_ptr<ID3D11Texture2D> texture;
com_ptr<ID3D11ShaderResourceView> textureView;
com_ptr<ID3D11Texture2D> holdingTexture;
com_ptr<ID3D11ShaderResourceView> holdingView;
UINT holdingWidth{},holdingHeight{};
IDirect3DDevice captureDevice{nullptr};
GraphicsCaptureItem captureItem{nullptr};
Direct3D11CaptureFramePool pool{nullptr};
GraphicsCaptureSession session{nullptr};
winrt::Windows::Graphics::SizeInt32 captureSize{};
Source selected;
HMONITOR activeOutput{};
UINT outputWidth{}, outputHeight{};
bool holding=true;
bool hasResumeSource=false;
DWORD selectedProcessId{};
bool sourceMinimized=false;
bool receivedSourceFrame=false;
ULONGLONG lastFrame{};
unsigned renderedFrames{};
constexpr UINT TrayMessage=WM_APP+1;

// TaskDialog can reposition itself after TDN_CREATED. Center after layout,
// then allow the user to move it. Hidden panels use the primary work area.
bool dialogsCentered=true;
int measuredDialogs=0;
POINT DialogCenter(HWND window) {
    MONITORINFO monitor{}; monitor.cbSize=sizeof(monitor);
    auto owner=IsWindowVisible(panel) && !IsIconic(panel) ? panel : nullptr;
    GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTOPRIMARY),&monitor);
    RECT rect{}; GetWindowRect(window,&rect);
    auto area=monitor.rcWork;
    return {(area.left+area.right-(rect.right-rect.left))/2,
            (area.top+area.bottom-(rect.bottom-rect.top))/2};
}
LRESULT CALLBACK PositionDialog(HWND window,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR choice) {
    if(msg==WM_APP+42) {
        auto point=DialogCenter(window);
        SetWindowPos(window,nullptr,point.x,point.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        if(choice) SetTimer(window,id,100,nullptr);
        return 0;
    }
    if(msg==WM_TIMER && wp==id && choice) {
        KillTimer(window,id);
        RECT actual{}; GetWindowRect(window,&actual);
        auto expected=DialogCenter(window);
        dialogsCentered &= IsWindowVisible(window) && actual.left==expected.x && actual.top==expected.y;
        ++measuredDialogs;
        PostMessageW(window,TDM_CLICK_BUTTON,choice,0);
        return 0;
    }
    if(msg==WM_NCDESTROY) RemoveWindowSubclass(window,PositionDialog,id);
    return DefSubclassProc(window,msg,wp,lp);
}
HRESULT CALLBACK DialogReady(HWND window,UINT notification,WPARAM,LPARAM,LONG_PTR choice) {
    if(notification==TDN_CREATED) {
        if(SetWindowSubclass(window,PositionDialog,0x504243,choice))
            PostMessageW(window,WM_APP+42,0,0);
        else if(choice) PostMessageW(window,TDM_CLICK_BUTTON,choice,0);
    }
    return S_OK;
}
#ifndef PBC_STORE
void UpdateNotice(const wchar_t* text,bool error=false) {
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize=sizeof(dialog); dialog.hwndParent=panel;
    dialog.pszWindowTitle=L"PBC updates"; dialog.pszContent=text;
    dialog.pszMainIcon=error ? TD_WARNING_ICON : TD_INFORMATION_ICON;
    dialog.dwCommonButtons=TDCBF_OK_BUTTON;
    dialog.pfCallback=DialogReady;
    dialog.lpCallbackData=isolated ? IDOK : 0;
    TaskDialogIndirect(&dialog,nullptr,nullptr,nullptr);
}
#endif

// Used only by isolated UI tests to exercise the real modal dialog.
int exitTestChoice=0;
bool exitDialogOpen=false;
bool ConfirmExit(std::wstring version={}) {
    if(exitDialogOpen) return false;
    exitDialogOpen=true;
    bool install=!version.empty();
    const TASKDIALOG_BUTTON buttons[]={{IDCANCEL,L"Cancel"},{IDYES,L"Exit"}};
    const TASKDIALOG_BUTTON updateButtons[]={{IDYES,L"Install update now"},{IDCANCEL,L"I'll update later"}};
    auto title=L"PBC "+version+L" is available.";
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize=sizeof(dialog); dialog.hwndParent=panel;
    dialog.dwFlags=TDF_ALLOW_DIALOG_CANCELLATION;
    dialog.pszWindowTitle=L"Personal Broadcast Controller";
    dialog.pszMainInstruction=install ? title.c_str() : L"Exit PBC and stop broadcasting?";
    if(install) dialog.pszContent=L"After the download is verified, PBC will stop broadcasting, install the update and restart.";
    dialog.cButtons=2; dialog.pButtons=install ? updateButtons : buttons;
    dialog.nDefaultButton=install ? IDYES : IDCANCEL;
    dialog.lpCallbackData=isolated ? exitTestChoice : 0;
    dialog.pfCallback=DialogReady;
    int choice=IDCANCEL;
    HRESULT result=TaskDialogIndirect(&dialog,&choice,nullptr,nullptr);
    exitDialogOpen=false;
    return SUCCEEDED(result) && choice==IDYES;
}

ULONGLONG startupDeadline{};
bool startupLive=false, startupWarning=false;
std::wstring startupReason;
void EndStartup() {
    startupDeadline=0; startupLive=false; startupWarning=false;
    KillTimer(panel,3);
}
// Paint just the monitor face, retaining the original pixel-art case and LED.
HICON DisplayIcon(bool warning) {
    int w=GetSystemMetrics(SM_CXSMICON), h=GetSystemMetrics(SM_CYSMICON);
    BITMAPINFO info{}; auto& header=info.bmiHeader;
    header.biSize=sizeof(header); header.biWidth=w; header.biHeight=-h;
    header.biPlanes=1; header.biBitCount=32;
    void* pixels=nullptr;
    auto dc=CreateCompatibleDC(nullptr);
    auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    HICON icon=nullptr;
    if(bitmap && dc) {
        auto old=SelectObject(dc,bitmap);
        DrawIconEx(dc,0,0,inactiveIcon,w,h,0,nullptr,DI_NORMAL);
        GdiFlush();
        for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
            int u=(2*x+1)*14/w, v=(2*y+1)*14/h;
            if(u<4 || u>=24 || v<4 || v>=20) continue;
            bool mark=warning && u>=12 && u<16 && ((v>=5 && v<13) || (v>=15 && v<18));
            static_cast<DWORD*>(pixels)[y*w+x]=mark ? 0xff200909 : warning ? 0xffff4646 : 0xffffd335;
        }
        SelectObject(dc,old);
        ICONINFO data{}; data.fIcon=TRUE; data.hbmColor=bitmap; data.hbmMask=CreateBitmap(w,h,1,1,nullptr);
        icon=CreateIconIndirect(&data);
        DeleteObject(data.hbmMask);
    }
    DeleteObject(bitmap); DeleteDC(dc);
    return icon ? icon : inactiveIcon;
}
HICON CurrentTrayIcon() {
    if(startupWarning && startupDeadline) return swapchain ? holdingIcon : inactiveIcon;
    if(startupWarning || outputIssue || (swapchain && (holding ? holdingImageFailed : sourceMinimized))) return warningIcon;
    return !swapchain ? inactiveIcon : holding ? holdingIcon : activeIcon;
}
RECT statusFrame{24,57,1006,110};
constexpr RECT previewRect{24,270,624,608};
void UpdateTray(bool add=false,bool notify=false) {
    if(!panel) return;
    NOTIFYICONDATAW tray{}; tray.cbSize=sizeof(tray); tray.hWnd=panel; tray.uID=1;
    tray.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP; tray.uCallbackMessage=TrayMessage;
    tray.hIcon=CurrentTrayIcon();
    std::wstring tip=L"PBC · "; tip+=!swapchain ? L"Output inactive" : (CurrentTrayIcon()==warningIcon ? L"Output active · attention needed" : (holding ? L"Holding" : L"Sharing"));
    if(outputIssue && !swapchain) tip=L"PBC · Attention needed";
    if(startupWarning) tip=startupDeadline ? L"PBC · Auto-broadcast waiting · open for details" : L"PBC · Auto-broadcast stopped · open for details";
#ifndef PBC_STORE
    if(!updates::available.tag.empty()) {
        tip+=L" · Update "+updates::available.tag+L" available";
        if(notify) {
            tray.uFlags|=NIF_INFO; tray.dwInfoFlags=NIIF_INFO;
            wcscpy_s(tray.szInfoTitle,L"PBC update available");
            wcscpy_s(tray.szInfo,(L"Version "+updates::available.tag+L" is available. Right-click PBC in the tray to update when convenient.").c_str());
        }
    }
#else
    (void)notify;
#endif
    wcscpy_s(tray.szTip,tip.c_str());
    if(add || trayAdded) trayAdded=Shell_NotifyIconW(add ? NIM_ADD : NIM_MODIFY,&tray)!=FALSE;
}
bool statusAttention=false;
void Status(std::wstring const& text,bool attention=false) {
    statusAttention=attention;
    auto oldFrame=statusFrame;
    RECT bounds{0,0,956,0};
    auto dc=GetDC(panel);
    auto previous=SelectObject(dc,uiFont);
    DrawTextW(dc,text.c_str(),-1,&bounds,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
    SelectObject(dc,previous); ReleaseDC(panel,dc);
    auto height=std::clamp<LONG>(bounds.bottom,20,42);
    statusFrame.top=83-(height+12)/2;
    statusFrame.bottom=statusFrame.top+height+12;
    MoveWindow(statusLabel,37,statusFrame.top+6,956,height,TRUE);
    SetWindowTextW(statusLabel,text.c_str());
    InvalidateRect(panel,&oldFrame,TRUE);
    InvalidateRect(panel,&statusFrame,FALSE);
    SetWindowTextW(GetDlgItem(panel,101),swapchain ? L"Stop output" : L"Start output");
    EnableWindow(GetDlgItem(panel,103),swapchain && !holding);
    EnableWindow(outputsBox,!swapchain);
    UpdateTray();
}
bool SavePreferences() {
    bool saved=isolated || preferenceStore.Save(preferences);
    SYSTEMTIME now{}; GetLocalTime(&now); wchar_t label[180]{};
    swprintf_s(label,L"%s · %02u:%02u:%02u · change %u",isolated ? L"Preview only — not saved" : L"Preferences saved",now.wHour,now.wMinute,now.wSecond,++saveSequence);
    SetWindowTextW(preferenceLabel,saved ? label : preferenceStore.notice.c_str());
    saveFlash=saved; InvalidateRect(preferenceLabel,nullptr,TRUE);
    SetTimer(panel,2,1800,nullptr);
    return saved;
}
std::wstring WindowText(HWND hwnd) {
    int length=GetWindowTextLengthW(hwnd);
    std::wstring text(static_cast<size_t>(length)+1,L'\0'); GetWindowTextW(hwnd,text.data(),length+1); text.resize(length); return text;
}
std::wstring ProcessPath(HWND hwnd) {
    DWORD pid{}; GetWindowThreadProcessId(hwnd,&pid);
    HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!process) return {};
    wchar_t path[32768]; DWORD size=32768;
    bool success=QueryFullProcessImageNameW(process,0,path,&size)!=0; CloseHandle(process);
    return success ? std::wstring(path,size) : L"";
}
bool MatchesSaved(Source const& source) {
    return !preferences.sourceId.empty() && source.id==preferences.sourceId &&
        ((source.monitor && preferences.sourceKind==L"screen") ||
        (source.window && preferences.sourceKind==L"window" && source.title==preferences.sourceTitle));
}
int UniqueSavedSource() {
    int found=-1;
    for(size_t i=0;i<sources.size();++i) if(MatchesSaved(sources[i])) { if(found!=-1) return -1; found=static_cast<int>(i); }
    return found;
}
bool filtering=false;
int SourceIndex() {
    if(SendMessageW(sourcesBox,CB_GETCOUNT,0,0)<=0) return -1;
    auto row=SendMessageW(sourcesBox,CB_GETCURSEL,0,0);
    if(row<0) {
        if(SendMessageW(sourcesBox,CB_GETCOUNT,0,0)!=1 || WindowText(sourcesBox).empty()) return -1;
        row=0;
    }
    auto index=SendMessageW(sourcesBox,CB_GETITEMDATA,row,0);
    return index==CB_ERR ? static_cast<int>(row) : static_cast<int>(index);
}
void FilterSources(bool typing=false) {
    if(filtering) return;
    filtering=true;
    auto typed=typing ? WindowText(sourcesBox) : std::wstring{};
    auto caret=SendMessageW(sourcesBox,CB_GETEDITSEL,0,0);
    auto query=typed;
    std::transform(query.begin(),query.end(),query.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
    auto previous=SourceIndex();
    SendMessageW(sourcesBox,CB_RESETCONTENT,0,0);
    int chosen=-1;
    for(size_t i=0;i<sources.size();++i) {
        auto name=sources[i].name;
        std::transform(name.begin(),name.end(),name.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
        if(name.find(query)==std::wstring::npos) continue;
        auto row=SendMessageW(sourcesBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(sources[i].name.c_str()));
        SendMessageW(sourcesBox,CB_SETITEMDATA,row,i);
        if(static_cast<int>(i)==previous) chosen=static_cast<int>(row);
    }
    if(typing) {
        bool show=SendMessageW(sourcesBox,CB_GETCOUNT,0,0)>0;
        if(show!=bool(SendMessageW(sourcesBox,CB_GETDROPPEDSTATE,0,0)))
            SendMessageW(sourcesBox,CB_SHOWDROPDOWN,show,0);
        SetWindowTextW(sourcesBox,typed.c_str());
        SendMessageW(sourcesBox,CB_SETEDITSEL,0,caret);
    } else SendMessageW(sourcesBox,CB_SETCURSEL,chosen>=0 ? chosen : 0,0);
    filtering=false;
}
void ReportError(hresult_error const& e) { outputIssue=true; Status(L"Error: " + std::wstring(e.message())); }
void StopCapture() {
    // Windows can wait for the captured window's UI thread while closing a
    // session. Retire it off our UI thread so source close/restore never wedges
    // the controller (including when capturing a window on this same thread).
    auto retiredSession=std::exchange(session,nullptr);
    auto retiredPool=std::exchange(pool,nullptr);
    captureItem=nullptr;
    textureView=nullptr; texture=nullptr;
    if(retiredSession || retiredPool) {
        std::thread([retiredSession,retiredPool]() mutable {
            init_apartment(apartment_type::multi_threaded);
            try { if(retiredSession) retiredSession.Close(); } catch(hresult_error const&) {}
            try { if(retiredPool) retiredPool.Close(); } catch(hresult_error const&) {}
            retiredSession=nullptr; retiredPool=nullptr;
            uninit_apartment();
        }).detach();
    }
}
void DrawImage(ID3D11ShaderResourceView* view,UINT width,UINT height,bool fill) {
    float scale=fill ? std::max(float(outputWidth)/width,float(outputHeight)/height) : std::min(float(outputWidth)/width,float(outputHeight)/height);
    float w=width*scale,h=height*scale;
    D3D11_VIEWPORT viewport{(outputWidth-w)/2,(outputHeight-h)/2,w,h,0,1};
    context->RSSetViewports(1,&viewport); auto rtv=target.get(); context->OMSetRenderTargets(1,&rtv,nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vertexShader.get(),nullptr,0); context->PSSetShader(pixelShader.get(),nullptr,0);
    context->PSSetShaderResources(0,1,&view); auto samp=sampler.get(); context->PSSetSamplers(0,1,&samp); context->Draw(3,0);
    view=nullptr; context->PSSetShaderResources(0,1,&view);
}
void LoadHoldingImage(std::wstring const& path) {
    if(path.empty()) { holdingTexture=nullptr; holdingView=nullptr; holdingImageFailed=false; return; }
    auto factory=create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    com_ptr<IWICBitmapDecoder> decoder;
    check_hresult(factory->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,decoder.put()));
    com_ptr<IWICBitmapFrameDecode> frame; check_hresult(decoder->GetFrame(0,frame.put()));
    UINT width{},height{}; check_hresult(frame->GetSize(&width,&height));
    if(!width || !height || width>8192 || height>8192 || uint64_t(width)*height>32000000) throw hresult_error(E_INVALIDARG,L"Choose an image up to 8192 pixels per side and 32 megapixels.");
    com_ptr<IWICFormatConverter> converter; check_hresult(factory->CreateFormatConverter(converter.put()));
    check_hresult(converter->Initialize(frame.get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    std::vector<BYTE> pixels(static_cast<size_t>(width)*height*4);
    check_hresult(converter->CopyPixels(nullptr,width*4,static_cast<UINT>(pixels.size()),pixels.data()));
    for(size_t i=0;i<pixels.size();i+=4) {
        unsigned inverse=255-pixels[i+3];
        pixels[i]=static_cast<BYTE>(pixels[i]+14*inverse/255); pixels[i+1]=static_cast<BYTE>(pixels[i+1]+9*inverse/255); pixels[i+2]=static_cast<BYTE>(pixels[i+2]+6*inverse/255); pixels[i+3]=255;
    }
    D3D11_TEXTURE2D_DESC desc{}; desc.Width=width; desc.Height=height; desc.MipLevels=1; desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count=1; desc.Usage=D3D11_USAGE_IMMUTABLE; desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{pixels.data(),width*4,0};
    com_ptr<ID3D11Texture2D> nextTexture; com_ptr<ID3D11ShaderResourceView> nextView;
    check_hresult(graphicsDevice->CreateTexture2D(&desc,&data,nextTexture.put()));
    check_hresult(graphicsDevice->CreateShaderResourceView(nextTexture.get(),nullptr,nextView.put()));
    holdingTexture=std::move(nextTexture); holdingView=std::move(nextView); holdingWidth=width; holdingHeight=height; holdingImageFailed=false;
}
void PresentHolding() {
    if(!swapchain || !target) return;
    float color[]{0.025f,0.035f,0.055f,1};
    context->ClearRenderTargetView(target.get(),color);
    if(holdingView) DrawImage(holdingView.get(),holdingWidth,holdingHeight,false);
    check_hresult(swapchain->Present(1,0));
}
void Hold() {
    holding=true;
    outputIssue=false;
    StopCapture();
    PresentHolding();
    Status(holdingImageFailed ? L"Holding image unavailable — showing the default background." : L"Holding screen — capture paused; audio off.");
}
void InitGraphics() {
    check_hresult(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,graphicsDevice.put(),nullptr,context.put()));
    auto dxgi=graphicsDevice.as<IDXGIDevice>();
    com_ptr<IInspectable> inspectable;
    check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(),inspectable.put()));
    captureDevice=inspectable.as<IDirect3DDevice>();
    const char* shader=R"(
struct V { float4 position:SV_POSITION; float2 uv:TEXCOORD0; };
V vs(uint id:SV_VertexID) {
    V v; v.uv=float2((id<<1)&2,id&2);
    v.position=float4(v.uv*float2(2,-2)+float2(-1,1),0,1); return v;
}
Texture2D image:register(t0); SamplerState sampling:register(s0);
float4 ps(V v):SV_TARGET { return float4(image.Sample(sampling,v.uv).rgb,1); }
)";
    com_ptr<ID3DBlob> vs,ps,errors;
    check_hresult(D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,vs.put(),errors.put()));
    errors=nullptr;
    check_hresult(D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,ps.put(),errors.put()));
    check_hresult(graphicsDevice->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,vertexShader.put()));
    check_hresult(graphicsDevice->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,pixelShader.put()));
    D3D11_SAMPLER_DESC desc{};
    desc.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    desc.AddressU=desc.AddressV=desc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.MaxLOD=D3D11_FLOAT32_MAX;
    check_hresult(graphicsDevice->CreateSamplerState(&desc,sampler.put()));
}
BOOL CALLBACK EnumMonitor(HMONITOR handle,HDC,LPRECT,LPARAM) {
    MONITORINFOEXW info{}; info.cbSize=sizeof(info); GetMonitorInfoW(handle,&info);
    DISPLAY_DEVICEW display{}; display.cb=sizeof(display);
    EnumDisplayDevicesW(info.szDevice,0,&display,EDD_GET_DEVICE_INTERFACE_NAME);
    std::wstring name=display.DeviceString;
    UINT32 pathCount{},modeCount{};
    if(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&pathCount,&modeCount)==ERROR_SUCCESS) {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        if(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&pathCount,paths.data(),&modeCount,modes.data(),nullptr)==ERROR_SUCCESS) {
            for(UINT32 i=0;i<pathCount;++i) {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
                source.header={DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,sizeof(source),paths[i].sourceInfo.adapterId,paths[i].sourceInfo.id};
                DISPLAYCONFIG_TARGET_DEVICE_NAME targetName{};
                targetName.header={DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,sizeof(targetName),paths[i].targetInfo.adapterId,paths[i].targetInfo.id};
                if(DisplayConfigGetDeviceInfo(&source.header)==ERROR_SUCCESS && wcscmp(source.viewGdiDeviceName,info.szDevice)==0 &&
                    DisplayConfigGetDeviceInfo(&targetName.header)==ERROR_SUCCESS && *targetName.monitorFriendlyDeviceName) name=targetName.monitorFriendlyDeviceName;
            }
        }
    }
    name+=L" ("+std::to_wstring(info.rcMonitor.right-info.rcMonitor.left)+L"×"+
        std::to_wstring(info.rcMonitor.bottom-info.rcMonitor.top)+L")";
    monitors.push_back({handle,info.rcMonitor,name,(info.dwFlags&MONITORINFOF_PRIMARY)!=0,display.DeviceID});
    return TRUE;
}
BOOL CALLBACK EnumSource(HWND hwnd,LPARAM) {
    if(hwnd==panel || hwnd==output || !IsWindowVisible(hwnd) || GetWindow(hwnd,GW_OWNER)) return TRUE;
    wchar_t title[512]{}; GetWindowTextW(hwnd,title,512);
    if(*title) sources.push_back({hwnd,nullptr,L"Window: "+std::wstring(title),ProcessPath(hwnd),title});
    return TRUE;
}
void Refresh() {
    monitors.clear(); sources.clear();
    SendMessageW(sourcesBox,CB_RESETCONTENT,0,0); SendMessageW(outputsBox,CB_RESETCONTENT,0,0);
    EnumDisplayMonitors(nullptr,nullptr,EnumMonitor,0);
    int preferred=-1;
    for(size_t i=0;i<monitors.size();++i) {
        auto const& m=monitors[i];
        SendMessageW(outputsBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(m.name.c_str()));
        if(!m.primary && preferred<0) preferred=static_cast<int>(i);
        if(m.handle!=activeOutput) sources.push_back({nullptr,m.handle,L"Screen: "+m.name,m.id,L""});
    }
    EnumWindows(EnumSource,0);
    for(auto const& s:sources) SendMessageW(sourcesBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s.name.c_str()));
    for(size_t i=0;i<monitors.size();++i) if(!preferences.outputId.empty() && monitors[i].id==preferences.outputId) preferred=static_cast<int>(i);
    SendMessageW(outputsBox,CB_SETCURSEL,preferred,0);
    auto remembered=UniqueSavedSource();
    SendMessageW(sourcesBox,CB_SETCURSEL,remembered>=0 ? remembered : 0,0);
    // Attach source indexes before applying the search filter.
    for(size_t i=0;i<sources.size();++i) SendMessageW(sourcesBox,CB_SETITEMDATA,i,i);
}
void StartOutput() {
    auto index=SendMessageW(outputsBox,CB_GETCURSEL,0,0);
    if(index<0 || static_cast<size_t>(index)>=monitors.size()) { Status(L"Connect an extended secondary display, then rescan for sources.",true); return; }
    auto m=monitors[index];
    if(m.primary) { Status(L"Choose a secondary display for HDMI output.",true); return; }
    Hold();
    hasResumeSource=false;
    context->OMSetRenderTargets(0,nullptr,nullptr);
    target=nullptr; swapchain=nullptr;
    activeOutput=m.handle;
    outputWidth=m.rect.right-m.rect.left; outputHeight=m.rect.bottom-m.rect.top;
    SetWindowPos(output,HWND_TOPMOST,m.rect.left,m.rect.top,outputWidth,outputHeight,SWP_NOACTIVATE);
    auto dxgi=graphicsDevice.as<IDXGIDevice>(); com_ptr<IDXGIAdapter> adapter; check_hresult(dxgi->GetAdapter(adapter.put()));
    com_ptr<IDXGIFactory2> factory; check_hresult(adapter->GetParent(__uuidof(IDXGIFactory2),factory.put_void()));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width=outputWidth; desc.Height=outputHeight; desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count=1; desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount=2;
    desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    check_hresult(factory->CreateSwapChainForHwnd(graphicsDevice.get(),output,&desc,nullptr,nullptr,swapchain.put()));
    factory->MakeWindowAssociation(output,DXGI_MWA_NO_ALT_ENTER);
    com_ptr<ID3D11Texture2D> back; check_hresult(swapchain->GetBuffer(0,__uuidof(ID3D11Texture2D),back.put_void()));
    check_hresult(graphicsDevice->CreateRenderTargetView(back.get(),nullptr,target.put()));
    PresentHolding(); ShowWindow(output,SW_SHOWNOACTIVATE);
    if(preview) {
        double scale=std::min(600.0/outputWidth,338.0/outputHeight);
        LONG width=static_cast<LONG>(outputWidth*scale),height=static_cast<LONG>(outputHeight*scale);
        DWM_THUMBNAIL_PROPERTIES props{};
        props.dwFlags=DWM_TNP_VISIBLE|DWM_TNP_RECTDESTINATION; props.fVisible=TRUE;
        props.rcDestination={24+(600-width)/2,previewRect.top+(338-height)/2,24+(600+width)/2,previewRect.top+(338+height)/2};
        DwmUpdateThumbnailProperties(preview,&props);
    }
    preferences.outputId=m.id; SavePreferences();
    int picked=SourceIndex();
    Source prior=picked>=0 && static_cast<size_t>(picked)<sources.size() ? sources[picked] : Source{};
    Refresh();
    if(!startupDeadline && (prior.window || prior.monitor)) {
        int match=-1;
        for(size_t i=0;i<sources.size();++i)
            if(sources[i].window==prior.window && sources[i].monitor==prior.monitor && sources[i].id==prior.id)
                match=static_cast<int>(i);
        SendMessageW(sourcesBox,CB_SETCURSEL,match,0);
    }
    Status(L"Output ready. Choose a source and click Share selected. Display mode is unchanged.");
}
bool CursorPolicy(int mode,bool windowCapture,bool focused,bool minimized) {
    return mode!=2 && (mode==1 || !windowCapture || (focused && !minimized));
}
void UpdateCursorCapture() {
    if(!session) return;
    // Only the selected window itself counts as focused, not other windows from
    // the same process. Monitor capture keeps its normal cursor behavior.
    bool enabled=CursorPolicy(preferences.cursorMode,selected.window!=nullptr,
        GetForegroundWindow()==selected.window,selected.window && IsIconic(selected.window));
    if(session.IsCursorCaptureEnabled()!=enabled) session.IsCursorCaptureEnabled(enabled);
}
void StartSelectedCapture() {
    // A fresh session on restore also recovers capture implementations that stall
    // through minimization. The HDMI swap chain and its last picture stay intact.
    StopCapture();
    receivedSourceFrame=false;
    auto interop=get_activation_factory<GraphicsCaptureItem,IGraphicsCaptureItemInterop>();
    if(selected.window) check_hresult(interop->CreateForWindow(selected.window,guid_of<GraphicsCaptureItem>(),put_abi(captureItem)));
    else check_hresult(interop->CreateForMonitor(selected.monitor,guid_of<GraphicsCaptureItem>(),put_abi(captureItem)));
    captureSize=captureItem.Size();
    captureSize.Width=std::max(1,captureSize.Width);
    captureSize.Height=std::max(1,captureSize.Height);
    pool=Direct3D11CaptureFramePool::CreateFreeThreaded(captureDevice,DirectXPixelFormat::B8G8R8A8UIntNormalized,2,captureSize);
    session=pool.CreateCaptureSession(captureItem);
    UpdateCursorCapture();
    session.StartCapture(); lastFrame=GetTickCount64();
}
void SharingStatus() {
    Status(sourceMinimized
        ? L"Source minimized — capturing available frames; otherwise keeping the last picture. Restoring resumes automatically."
        : L"Sharing: "+selected.name+L" — audio off.");
}
void Share() {
    if(!swapchain) { Status(L"Start the HDMI output first."); return; }
    auto index=SourceIndex();
    if(index<0 || static_cast<size_t>(index)>=sources.size()) { Status(L"Select a matching source to share."); return; }
    auto next=sources[index];
    if(next.monitor==activeOutput || (next.window && !IsWindow(next.window))) {
        Status(L"That source is unavailable. Rescan for sources and select another.",true); return;
    }
    // Keep the previous picture on the output while the replacement starts.
    StopCapture(); holding=true;
    selected=next; sourceMinimized=selected.window && IsIconic(selected.window);
    // Selecting an already minimized window may fail to create a capture item.
    // Keep the selection armed and retry once restored, without showing another source.
    if(sourceMinimized) PresentHolding();
    try { StartSelectedCapture(); }
    catch(hresult_error const&) { if(!sourceMinimized) throw; StopCapture(); }
    holding=false; outputIssue=false;
    hasResumeSource=true;
    selectedProcessId=0;
    if(selected.window) GetWindowThreadProcessId(selected.window,&selectedProcessId);
    preferences.sourceKind=selected.window ? L"window" : L"screen";
    preferences.sourceId=selected.id; preferences.sourceTitle=selected.title; SavePreferences();
    SharingStatus();
}
void ToggleHolding() {
    if(!swapchain) return;
    if(!holding) { Hold(); return; }
    if(!hasResumeSource) { Status(L"Choose a source and click Share selected before resuming."); return; }
    DWORD currentProcessId{};
    MONITORINFO monitor{sizeof(MONITORINFO)};
    bool valid=selected.window ? (IsWindow(selected.window) && GetWindowThreadProcessId(selected.window,&currentProcessId) && currentProcessId==selectedProcessId)
        : (selected.monitor && selected.monitor!=activeOutput && GetMonitorInfoW(selected.monitor,&monitor));
    if(!valid) {
        hasResumeSource=false; outputIssue=true;
        Status(L"The paused source is no longer available. Holding continues; choose a source and click Share selected."); return;
    }
    // Resume the actual paused source, never the current source-picker row.
    sourceMinimized=selected.window && IsIconic(selected.window);
    try { StartSelectedCapture(); }
    catch(hresult_error const&) { if(!sourceMinimized) throw; StopCapture(); }
    holding=false; outputIssue=false; SharingStatus();
}
HMENU CreateTrayMenu() {
    auto menu=CreatePopupMenu();
    UINT flags=MF_STRING|(swapchain && holding ? MF_CHECKED : 0);
    if(!swapchain || (holding && !hasResumeSource)) flags|=MF_GRAYED;
    AppendMenuW(menu,flags,118,swapchain && holding && !hasResumeSource ? L"Holding screen (no source to resume)" : L"Holding screen");
    AppendMenuW(menu,MF_STRING,101,swapchain ? L"Stop output" : L"Start output");
#ifndef PBC_STORE
    if(updateEligible) {
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(menu,MF_STRING|(preferences.autoUpdate ? MF_CHECKED : 0),120,L"Check automatically for updates");
        if(!updates::available.tag.empty()) {
            auto label=updates::operation==updates::Action::download ? std::wstring(L"Downloading update…") :
                L"Update available! Install "+updates::available.tag+L"…";
            AppendMenuW(menu,MF_STRING|(updates::operation ? MF_GRAYED : 0),122,label.c_str());
        }
        AppendMenuW(menu,MF_STRING|(updates::operation ? MF_GRAYED : 0),121,
            updates::operation && updates::operation!=updates::Action::download ? L"Checking for updates…" : L"Check for updates");
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    }
#endif
    AppendMenuW(menu,MF_STRING,105,L"Exit");
    return menu;
}
void RenderCurrentFrame() {
    if(!texture || !swapchain) return;
    auto size=captureSize;
    float black[]{0,0,0,1}; context->ClearRenderTargetView(target.get(),black);
    float scale=preferences.framing==1 ? std::max(float(outputWidth)/size.Width,float(outputHeight)/size.Height)
        : std::min(float(outputWidth)/size.Width,float(outputHeight)/size.Height);
    float width=size.Width*scale,height=size.Height*scale;
    D3D11_VIEWPORT viewport{(outputWidth-width)/2,(outputHeight-height)/2,width,height,0,1};
    context->RSSetViewports(1,&viewport);
    auto rtv=target.get(); context->OMSetRenderTargets(1,&rtv,nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vertexShader.get(),nullptr,0); context->PSSetShader(pixelShader.get(),nullptr,0);
    auto srv=textureView.get(); context->PSSetShaderResources(0,1,&srv);
    auto samp=sampler.get(); context->PSSetSamplers(0,1,&samp);
    context->Draw(3,0);
    srv=nullptr; context->PSSetShaderResources(0,1,&srv);
    check_hresult(swapchain->Present(1,0));
    ++renderedFrames;
}
void Tick() {
    if(holding) return;
    if(selected.window && !IsWindow(selected.window)) { if(startupLive) EndStartup(); Hold(); outputIssue=true; Status(L"Source closed — showing the holding screen."); return; }
    bool minimized=selected.window && IsIconic(selected.window);
    if(minimized!=sourceMinimized) {
        bool restored=sourceMinimized && !minimized;
        sourceMinimized=minimized;
        if(restored) StartSelectedCapture();
        SharingStatus();
    }
    if(!pool) return;
    UpdateCursorCapture();
    auto frame=pool.TryGetNextFrame();
    if(!frame) { if(!sourceMinimized && !receivedSourceFrame && GetTickCount64()-lastFrame>3000) { Hold(); outputIssue=true; Status(L"No frames received — showing the holding screen."); } return; }
    lastFrame=GetTickCount64();
    auto size=frame.ContentSize();
    if(size.Width<=0 || size.Height<=0) { frame.Close(); return; }
    if(size.Width!=captureSize.Width || size.Height!=captureSize.Height) {
        frame.Close(); captureSize=size; texture=nullptr; textureView=nullptr;
        pool.Recreate(captureDevice,DirectXPixelFormat::B8G8R8A8UIntNormalized,2,size); return;
    }
    auto access=frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
    com_ptr<ID3D11Texture2D> surface;
    check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D),surface.put_void()));
    if(!texture) {
        D3D11_TEXTURE2D_DESC desc{}; surface->GetDesc(&desc);
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE; desc.MiscFlags=0; desc.Usage=D3D11_USAGE_DEFAULT; desc.CPUAccessFlags=0;
        check_hresult(graphicsDevice->CreateTexture2D(&desc,nullptr,texture.put()));
        check_hresult(graphicsDevice->CreateShaderResourceView(texture.get(),nullptr,textureView.put()));
    }
    context->CopyResource(texture.get(),surface.get()); frame.Close();
    RenderCurrentFrame();
    receivedSourceFrame=true;
    if(startupDeadline && !startupLive) {
        startupLive=true; startupWarning=false; SharingStatus();
    }
}

HWND Control(const wchar_t* type,const wchar_t* title,DWORD style,int x,int y,int w,int h,int id) {
    bool interactive=wcscmp(type,L"STATIC")!=0;
    auto hwnd=CreateWindowW(type,title,WS_CHILD|WS_VISIBLE|style|(interactive ? WS_TABSTOP : 0),x,y,w,h,panel,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),nullptr,nullptr);
    SendMessageW(hwnd,WM_SETFONT,reinterpret_cast<WPARAM>(uiFont),TRUE);
    SetWindowTheme(hwnd,L"Explorer",nullptr); return hwnd;
}
int StartupOutput() {
    if(!preferences.autoBroadcast) return -1;
    int match=-1, count=0;
    for(size_t i=0;i<monitors.size();++i) if(!preferences.outputId.empty() && monitors[i].id==preferences.outputId) { match=static_cast<int>(i); ++count; }
    int source=UniqueSavedSource();
    if(count!=1 || monitors[match].primary || source<0 || sources[source].monitor==monitors[match].handle) {
        return -1;
    }
    return match;
}
void WaitForStartup(std::wstring reason) {
    startupReason=reason; startupWarning=true;
    Status(L"Auto-broadcast waiting for "+reason+L". Retrying for up to 90 seconds.");
}
void BeginStartup() {
    if(!preferences.autoBroadcast) return;
    if(preferences.outputId.empty() || preferences.sourceId.empty()) {
        startupWarning=true;
        Status(L"Auto-broadcast needs a saved output and source. Start output and share once.");
        return;
    }
    startupDeadline=GetTickCount64()+90000;
    WaitForStartup(L"Windows displays to settle");
    SetTimer(panel,3,2000,nullptr);
}
void TryAutoBroadcast() {
    int match=StartupOutput();
    if(match<0) {
        int count=0;
        for(auto const& m:monitors) if(m.id==preferences.outputId && !m.primary) ++count;
        if(count!=1) WaitForStartup(L"a unique saved secondary display");
        else WaitForStartup(preferences.sourceKind==L"window" ? L"one saved app window with its exact title" : L"a separate saved source screen");
        return;
    }
    if(!swapchain) {
        SendMessageW(outputsBox,CB_SETCURSEL,match,0); StartOutput();
    }
    // StartOutput refreshes both lists. Revalidate before sharing.
    match=StartupOutput();
    if(!swapchain || match<0 || monitors[match].handle!=activeOutput) {
        WaitForStartup(L"the saved display and source to stabilize"); return;
    }
    int source=UniqueSavedSource();
    for(int row=0;row<SendMessageW(sourcesBox,CB_GETCOUNT,0,0);++row)
        if(SendMessageW(sourcesBox,CB_GETITEMDATA,row,0)==source) {
            SendMessageW(sourcesBox,CB_SETCURSEL,row,0);
            if(SourceIndex()!=source) break;
            Share(); WaitForStartup(L"the first captured frame"); return;
        }
    WaitForStartup(L"the saved source");
}
void StartupTick() {
    if(!startupDeadline) return;
    if(GetTickCount64()>=startupDeadline) {
        bool failed=!startupLive && holding;
        EndStartup();
        if(failed) {
            startupWarning=true;
            Status(L"Auto-broadcast timed out waiting for "+startupReason+L". Check selections and share manually.");
        } else if(!holding) SharingStatus();
        return;
    }
    if(startupLive || !holding || exitDialogOpen) return;
    Refresh(); TryAutoBroadcast();
}
void StopOutput() {
    holding=true; hasResumeSource=false; outputIssue=false; StopCapture(); ShowWindow(output,SW_HIDE);
    context->OMSetRenderTargets(0,nullptr,nullptr); target=nullptr; swapchain=nullptr; activeOutput=nullptr;
    if(preview) { DWM_THUMBNAIL_PROPERTIES props{}; props.dwFlags=DWM_TNP_VISIBLE; props.fVisible=FALSE; DwmUpdateThumbnailProperties(preview,&props); }
    Refresh(); InvalidateRect(panel,nullptr,TRUE); Status(L"Output stopped. The extended desktop is visible on HDMI.");
}
void ChooseHoldingImage(bool clear=false) {
    wchar_t file[32768]{};
    if(!clear) {
        OPENFILENAMEW dialog{}; dialog.lStructSize=sizeof(dialog); dialog.hwndOwner=panel;
        dialog.lpstrFilter=L"Images (PNG, JPEG, BMP)\0*.png;*.jpg;*.jpeg;*.bmp\0\0";
        dialog.lpstrFile=file; dialog.nMaxFile=32768; dialog.lpstrTitle=L"Choose a holding-screen image";
        dialog.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
        if(!GetOpenFileNameW(&dialog)) return;
    }
    try { LoadHoldingImage(file); }
    catch(hresult_error const& error) { Status(L"Image not changed: "+std::wstring(error.message()),true); return; }
    preferences.holdingImage=file;
    auto label=preferences.holdingImage.empty() ? L"Default background" : std::filesystem::path(preferences.holdingImage).filename().wstring();
    SetWindowTextW(imageLabel,label.c_str());
    if(holding && swapchain) PresentHolding();
    SavePreferences(); Status(file[0] ? L"Holding screen image updated." : L"Default holding screen restored.");
}
#ifdef PBC_STORE
bool startupBusy=false;
// Called on the panel STA. WinRT resumes here after each asynchronous operation.
fire_and_forget StoreStartup(int request=-1) {
    using namespace winrt::Windows::ApplicationModel;
    if(startupBusy || isolated || !uiReady) co_return;
    startupBusy=true;
    EnableWindow(launchBox,FALSE);
    try {
        auto task=co_await StartupTask::GetAsync(L"PbcStartup");
        if(!IsWindow(panel)) co_return;
        auto state=task.State();
        if(request==1 && state==StartupTaskState::Disabled)
            state=co_await task.RequestEnableAsync();
        else if(request==0 && state==StartupTaskState::Enabled) {
            task.Disable(); state=task.State();
        }
        if(!IsWindow(panel)) co_return;
        bool enabled=state==StartupTaskState::Enabled || state==StartupTaskState::EnabledByPolicy;
        bool canChange=state==StartupTaskState::Enabled || state==StartupTaskState::Disabled;
        preferences.launchWithWindows=enabled;
        SendMessageW(launchBox,BM_SETCHECK,enabled ? BST_CHECKED : BST_UNCHECKED,0);
        SetWindowTextW(launchBox,canChange ? L"Launch with Windows" :
            state==StartupTaskState::DisabledByUser ? L"Disabled in Windows Settings > Startup" : L"Windows startup managed by policy");
        EnableWindow(launchBox,canChange);
        if(request>=0) {
            if(enabled==(request==1)) SavePreferences();
            else SetWindowTextW(preferenceLabel,L"Startup unchanged. Check Windows Settings > Apps > Startup.");
        }
    } catch(...) {
        if(IsWindow(panel)) {
            SendMessageW(launchBox,BM_SETCHECK,BST_UNCHECKED,0);
            SetWindowTextW(launchBox,L"Windows startup unavailable");
        }
    }
    startupBusy=false;
}
#endif
void ChangePreference(int id) {
    if(!uiReady) return;
    if(id==110) preferences.autoBroadcast=SendMessageW(autoBox,BM_GETCHECK,0,0)==BST_CHECKED;
    if(id==114) {
        bool enabled=SendMessageW(launchBox,BM_GETCHECK,0,0)==BST_CHECKED;
#ifdef PBC_STORE
        StoreStartup(enabled ? 1 : 0);
#else
        auto previous=RegisteredStartup(); bool old=preferences.launchWithWindows;
        try {
            if(!isolated) SetStartupRegistration(enabled ? StartupCommand(ExecutablePath()) : L"");
            preferences.launchWithWindows=enabled;
            if(!SavePreferences()) {
                if(!isolated) SetStartupRegistration(previous);
                preferences.launchWithWindows=old; SendMessageW(launchBox,BM_SETCHECK,old ? BST_CHECKED : BST_UNCHECKED,0);
            }
        } catch(hresult_error const& error) {
            preferences.launchWithWindows=old; SendMessageW(launchBox,BM_SETCHECK,old ? BST_CHECKED : BST_UNCHECKED,0);
            SetWindowTextW(preferenceLabel,(L"Startup preference not saved: "+std::wstring(error.message())).c_str());
        }
#endif
        return;
    }
    if(id==115) preferences.startInTray=SendMessageW(trayBox,BM_GETCHECK,0,0)==BST_CHECKED;
    if(id==111) { preferences.cursorMode=static_cast<int>(SendMessageW(cursorBox,CB_GETCURSEL,0,0)); UpdateCursorCapture(); }
    if(id==112) { preferences.framing=static_cast<int>(SendMessageW(framingBox,CB_GETCURSEL,0,0)); RenderCurrentFrame(); }
    if(id==113) {
        int previous=preferences.hotkey;
        int proposed=VK_F12-static_cast<int>(SendMessageW(hotkeyBox,CB_GETCURSEL,0,0));
        UnregisterHotKey(panel,1);
        if(!RegisterHotKey(panel,1,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,proposed)) {
            RegisterHotKey(panel,1,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,previous);
            SendMessageW(hotkeyBox,CB_SETCURSEL,VK_F12-previous,0);
            Status(L"That holding hotkey is in use. Your previous choice was retained.",true); return;
        }
        preferences.hotkey=proposed;
        Status(L"Holding screen shortcut updated.");
    }
    SavePreferences();
}
LRESULT CALLBACK Procedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    try {
        if(hwnd==panel && msg==taskbarCreated) { UpdateTray(true); if(!trayAdded) ShowWindow(panel,SW_SHOW); return 0; }
        if(hwnd==output) {
            if(msg==WM_CLOSE) { EndStartup(); Hold(); return 0; }
            if(msg==WM_ERASEBKGND) return 1;
            if(msg==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        }
        if(hwnd==panel) switch(msg) {
#ifdef PBC_STORE
        case WM_ACTIVATE: if(LOWORD(wp)!=WA_INACTIVE) StoreStartup(); break;
#endif
        case WM_CTLCOLORSTATIC: {
            auto dc=reinterpret_cast<HDC>(wp); SetBkMode(dc,TRANSPARENT);
            SetTextColor(dc,reinterpret_cast<HWND>(lp)==preferenceLabel && saveFlash ? RGB(0,125,85) :
                RGB(39,51,68));
            return reinterpret_cast<LRESULT>(background);
        }
        case WM_PAINT: {
            PAINTSTRUCT paint; auto dc=BeginPaint(panel,&paint);
            auto icon=CurrentTrayIcon();
            auto border=CreateSolidBrush(statusAttention || icon==warningIcon ? RGB(204,45,49) : icon==holdingIcon ? RGB(226,170,0) :
                icon==activeIcon ? RGB(0,148,95) : RGB(162,176,194));
            auto frame=statusFrame;
            FrameRect(dc,&frame,border); InflateRect(&frame,-1,-1); FrameRect(dc,&frame,border);
            DeleteObject(border);
            RECT box=previewRect; auto brush=CreateSolidBrush(RGB(16,25,41));
            FillRect(dc,&box,brush); DeleteObject(brush);
            SetBkMode(dc,TRANSPARENT); SetTextColor(dc,RGB(184,199,218)); SelectObject(dc,uiFont);
            DrawTextW(dc,L"Your output preview appears here",-1,&box,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
            EndPaint(panel,&paint); return 0;
        }
        case WM_DRAWITEM: {
            auto draw=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            COLORREF color=draw->CtlID==103 ? RGB(157,76,24) : RGB(0,110,96);
            if(draw->itemState&ODS_SELECTED) color=RGB(39,51,68);
            if(draw->itemState&ODS_DISABLED) color=RGB(163,172,182);
            auto brush=CreateSolidBrush(color); FillRect(draw->hDC,&draw->rcItem,brush); DeleteObject(brush);
            SetTextColor(draw->hDC,RGB(255,255,255)); SetBkMode(draw->hDC,TRANSPARENT); SelectObject(draw->hDC,uiFont);
            auto label=WindowText(draw->hwndItem); auto rect=draw->rcItem;
            DrawTextW(draw->hDC,label.c_str(),-1,&rect,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
            if(draw->itemState&ODS_FOCUS) { InflateRect(&rect,-4,-4); DrawFocusRect(draw->hDC,&rect); }
            return TRUE;
        }
        case WM_APP+31:
            if(SendMessageW(sourcesBox,CB_GETCURSEL,0,0)>=0) FilterSources();
            return 0;
        case WM_COMMAND:
            if((LOWORD(wp)>=101 && LOWORD(wp)<=104) || LOWORD(wp)==118 || LOWORD(wp)==110 ||
               (LOWORD(wp)==109 && HIWORD(wp)==EN_CHANGE) ||
               ((reinterpret_cast<HWND>(lp)==sourcesBox || reinterpret_cast<HWND>(lp)==outputsBox) &&
                (HIWORD(wp)==CBN_EDITCHANGE || HIWORD(wp)==CBN_DROPDOWN || HIWORD(wp)==CBN_SELCHANGE))) {
                bool waiting=startupWarning;
                EndStartup();
                if(waiting) Status(L"Automatic retries canceled. Choose an output and source to share manually.");
            }
            if(reinterpret_cast<HWND>(lp)==sourcesBox && !filtering) {
                if(HIWORD(wp)==CBN_EDITCHANGE) { FilterSources(true); return 0; }
                if(HIWORD(wp)==CBN_SELENDOK) PostMessageW(panel,WM_APP+31,0,0);
            }
            if(((LOWORD(wp)==110 || LOWORD(wp)==114 || LOWORD(wp)==115) && HIWORD(wp)==BN_CLICKED) ||
               (LOWORD(wp)>=111 && LOWORD(wp)<=113 && HIWORD(wp)==CBN_SELCHANGE)) { ChangePreference(LOWORD(wp)); return 0; }
            switch(LOWORD(wp)) {
            case 101: if(swapchain) StopOutput(); else StartOutput(); break;
            case 102: Share(); break;
            case 103: Hold(); break;
            case 104: Refresh(); break;
            case 105: if(ConfirmExit()) DestroyWindow(panel); break;
#ifndef PBC_STORE
            case 120:
                if(updateEligible) {
                    preferences.autoUpdate=!preferences.autoUpdate;
                    if(!SavePreferences()) preferences.autoUpdate=!preferences.autoUpdate;
                    SendMessageW(updateBox,BM_SETCHECK,preferences.autoUpdate ? BST_CHECKED : BST_UNCHECKED,0);
                    if(preferences.autoUpdate && !isolated) updates::start(panel,updates::Action::automatic);
                }
                break;
            case 121: if(updateEligible) updates::start(panel,updates::Action::manual); break;
            case 122:
                if(updateEligible && !updates::operation && !updates::available.tag.empty() && ConfirmExit(updates::available.tag))
                    updates::start(panel,updates::Action::download);
                break;
#endif
            case 116: ChooseHoldingImage(); break;
            case 117: ChooseHoldingImage(true); break;
            case 118: ToggleHolding(); break;
            case 119: ShowWindow(panel,trayAdded ? SW_HIDE : SW_MINIMIZE); break;
            } return 0;
#ifndef PBC_STORE
        case updates::message: {
            auto result=updates::takeResult();
            if(!result) return 0;
            const bool automatic=result->action==updates::Action::automatic;
            if(automatic && !preferences.autoUpdate) return 0;
            if(!result->success) {
                if(!automatic) UpdateNotice(L"Could not download or verify the update. Please try again later.",true);
                return 0;
            }
            if(result->action==updates::Action::download) {
                updates::requestedInstall=result->release;
                DestroyWindow(panel);
                return 0;
            }
            bool newer=updates::newer(result->release);
            bool announce=newer && updates::available.tag!=result->release.tag;
            updates::available=newer ? result->release : updates::Release{};
            UpdateTray(false,automatic && announce && !isolated);
            if(!automatic) {
                if(newer) SendMessageW(panel,WM_COMMAND,122,0);
                else UpdateNotice(L"You have the latest version.");
            }
            return 0;
        }
#endif
        case WM_TIMER:
#ifndef PBC_STORE
            if(wp==4) { if(updateEligible && preferences.autoUpdate) updates::start(panel,updates::Action::automatic); return 0; }
#endif
            if(wp==3) { StartupTick(); return 0; }
            if(wp==2) { saveFlash=false; KillTimer(panel,2); InvalidateRect(preferenceLabel,nullptr,TRUE); }
            else Tick(); return 0;
        case WM_HOTKEY:
            if(wp==1) {
                bool waiting=startupWarning;
                EndStartup();
                if(swapchain) ToggleHolding();
                else if(waiting) Status(L"Automatic retries canceled. Output inactive.");
            }
            return 0;
        case WM_DISPLAYCHANGE:
            hasResumeSource=false;
            holding=true; StopCapture(); ShowWindow(output,SW_HIDE); activeOutput=nullptr;
            if(preview) { DWM_THUMBNAIL_PROPERTIES props{}; props.dwFlags=DWM_TNP_VISIBLE; props.fVisible=FALSE; DwmUpdateThumbnailProperties(preview,&props); }
            context->OMSetRenderTargets(0,nullptr,nullptr); target=nullptr; swapchain=nullptr;
            Refresh();
            if(startupDeadline && GetTickCount64()<startupDeadline) {
                startupLive=false;
                WaitForStartup(L"Windows displays to settle");
                SetTimer(panel,3,2000,nullptr);
            } else { EndStartup(); Status(L"Displays changed. Start the output again.",true); }
            return 0;
        case WM_CLOSE: ShowWindow(panel,SW_HIDE); return 0;
        case WM_SIZE: if(wp==SIZE_MINIMIZED && trayAdded) ShowWindow(panel,SW_HIDE); return 0;
        case TrayMessage:
            if(lp==WM_LBUTTONUP || lp==WM_LBUTTONDBLCLK) { ShowWindow(panel,SW_RESTORE); SetForegroundWindow(panel); }
            if(lp==WM_RBUTTONUP) {
                auto menu=CreateTrayMenu();
                POINT point; GetCursorPos(&point); SetForegroundWindow(panel);
                TrackPopupMenu(menu,TPM_RIGHTBUTTON,point.x,point.y,0,panel,nullptr); DestroyMenu(menu);
            } return 0;
        case WM_DESTROY: {
            if(uiReady && !IsIconic(panel)) {
                RECT rect{}; GetWindowRect(panel,&rect); preferences.x=rect.left; preferences.y=rect.top; SavePreferences();
            }
            KillTimer(panel,1); UnregisterHotKey(panel,1); StopCapture();
            if(preview) { DwmUnregisterThumbnail(preview); preview=nullptr; }
            NOTIFYICONDATAW tray{}; tray.cbSize=sizeof(tray); tray.hWnd=panel; tray.uID=1; Shell_NotifyIconW(NIM_DELETE,&tray);
            DestroyWindow(output); PostQuitMessage(0); return 0;
        }
        }
    } catch(hresult_error const& e) {
        holding=true; StopCapture();
        try { PresentHolding(); } catch(...) {}
        if(startupDeadline && !startupLive) {
            if(!target) { swapchain=nullptr; activeOutput=nullptr; }
            WaitForStartup(L"capture to become available");
        } else ReportError(e);
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
void PumpFor(ULONGLONG milliseconds) {
    auto end=GetTickCount64()+milliseconds;
    while(GetTickCount64()<end) {
        MSG message;
        for(int n=0;n<32 && PeekMessageW(&message,nullptr,0,0,PM_REMOVE);++n) { TranslateMessage(&message); DispatchMessageW(&message); }
        Tick(); Sleep(8);
    }
}
void Require(bool condition,wchar_t const* message) { std::ofstream("test-progress.txt",std::ios::app) << (condition ? "PASS check: " : "FAIL check: ") << to_string(message) << std::endl; if(!condition) throw hresult_error(E_FAIL,message); }
void SettingsTest() {
    Require(CursorPolicy(0,true,true,false) && !CursorPolicy(0,true,false,false) &&
        !CursorPolicy(0,true,true,true) && CursorPolicy(0,false,false,false) &&
        CursorPolicy(1,true,false,false) && !CursorPolicy(2,false,true,false),L"Cursor policies are incorrect.");
    PreferenceStore store; store.path=std::filesystem::current_path()/L"build"/L"preferences-tests"/L"settings.json";
    Preferences expected;
    expected.launchWithWindows=true; expected.startInTray=true; expected.holdingImage=L"C:\\Images\\Holding 日本語.png";
    expected.autoBroadcast=true; expected.outputId=L"display-device-interface";
    expected.sourceKind=L"window"; expected.sourceId=L"C:\\Apps\\Example.exe";
    expected.sourceTitle=L"A quoted \"window\" — 日本語"; expected.cursorMode=2;
    expected.framing=1; expected.hotkey=VK_F11; expected.x=-300; expected.y=40;
    Require(store.Save(expected),L"Settings save failed.");
    auto actual=store.Load();
    Require(actual.launchWithWindows && actual.startInTray && actual.holdingImage==expected.holdingImage && actual.autoBroadcast && actual.outputId==expected.outputId && actual.sourceId==expected.sourceId &&
        actual.sourceTitle==expected.sourceTitle && actual.cursorMode==2 && actual.framing==1 &&
        actual.hotkey==VK_F11 && actual.x==-300 && actual.y==40,L"Settings round-trip failed.");
    expected.autoBroadcast=false; Require(store.Save(expected) && !store.Load().autoBroadcast,L"Atomic replacement failed.");
    std::ofstream(store.path)<<"{broken";
    Require(!store.Load().autoBroadcast && std::filesystem::exists(store.path.wstring()+L".bak"),L"Corrupt settings did not fall back safely.");
    std::ofstream(store.path)<<"{\"version\":999,\"autoBroadcast\":true}";
    Require(!store.Load().autoBroadcast && !store.writable && !store.Save(expected),L"Future settings version was not preserved.");
    store.writable=true; std::ofstream(store.path)<<"{\"version\":1,\"cursorMode\":99,\"hotkey\":-1,\"framing\":0.5}";
    actual=store.Load(); Require(actual.cursorMode==0 && actual.hotkey==VK_F12 && actual.framing==0,L"Invalid choices were not defaulted.");
    Require(!actual.launchWithWindows && !actual.startInTray && actual.holdingImage.empty(),L"Older settings did not use safe defaults for new options.");
#ifndef PBC_STORE
    Require(StartupCommand(L"C:\\My Apps\\PBC.exe")==L"\"C:\\My Apps\\PBC.exe\" --windows-startup",L"Startup command was not quoted correctly.");
#endif
    preferences=expected; preferences.autoBroadcast=true;
    auto monitor=reinterpret_cast<HMONITOR>(static_cast<INT_PTR>(1));
    auto window=reinterpret_cast<HWND>(static_cast<INT_PTR>(2));
    monitors={{monitor,{},L"Test output",false,expected.outputId}};
    sources={{window,nullptr,L"Test window",expected.sourceId,expected.sourceTitle}};
    Require(StartupOutput()==0,L"Unique startup match was rejected.");
    preferences.autoBroadcast=false; Require(StartupOutput()==-1,L"Disabled startup was not respected.");
    preferences.autoBroadcast=true; sources.push_back(sources[0]);
    Require(StartupOutput()==-1,L"Ambiguous window match was accepted."); sources.pop_back();
    sources[0].title=L"Changed document"; Require(StartupOutput()==-1,L"Changed window title was accepted.");
    sources[0].title=expected.sourceTitle; monitors.push_back(monitors[0]);
    Require(StartupOutput()==-1,L"Ambiguous output was accepted."); monitors.pop_back();
    monitors[0].id=L"Missing display"; Require(StartupOutput()==-1,L"Missing output was accepted.");
    monitors[0].id=expected.outputId; monitors[0].primary=true;
    Require(StartupOutput()==-1,L"Primary output was accepted."); monitors[0].primary=false;
    preferences.sourceKind=L"screen"; preferences.sourceId=expected.outputId;
    sources={{nullptr,monitor,L"Same display",expected.outputId,L""}};
    Require(StartupOutput()==-1,L"Self-capture was accepted.");
    Require(store.Save(Preferences{}),L"Could not reset test fixture.");
    std::ofstream("settings-test.txt")<<"PASS: JSON round-trip, atomic replacement, Unicode, corrupt backup, future-version preservation, value validation, startup opt-in and unique matching, missing/ambiguous/primary/self-output rejection.\n";
}
#ifndef PBC_STORE
void StartupRegistrationTest() {
    auto key=L"Software\\PersonalBroadcastController\\TestStartup-"+std::to_wstring(GetCurrentProcessId());
    try {
        auto command=StartupCommand(ExecutablePath());
        SetStartupRegistration(command,key.c_str());
        Require(RegisteredStartup(key.c_str())==command,L"Startup registration did not round-trip.");
        SetStartupRegistration(L"",key.c_str());
        Require(RegisteredStartup(key.c_str()).empty(),L"Disabling startup did not remove the app value.");
        SetStartupRegistration(L"",key.c_str());
        Require(RegDeleteKeyW(HKEY_CURRENT_USER,key.c_str())==ERROR_SUCCESS,L"Could not remove the isolated startup test key.");
        std::ofstream("startup-test.txt")<<"PASS: quoted startup registration and removal using an isolated non-startup registry key; no real Run entry changed.\n";
    } catch(...) { RegDeleteKeyW(HKEY_CURRENT_USER,key.c_str()); throw; }
}
#endif
void SmokeTest(HINSTANCE instance) {
    std::ofstream("test-progress.txt") << "Starting capture checks\n";
    KillTimer(panel,1);
    Require(appIcon && activeIcon && warningIcon && inactiveIcon,L"An embedded icon failed to load.");
    Require(CurrentTrayIcon()==inactiveIcon,L"Inactive tray state is incorrect.");
    // Only capture our own synthetic window; never select the user's desktop.
    auto sample=CreateWindowW(L"STATIC",L"Broadcast capture test: ABC 123",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
        800,100,420,260,nullptr,nullptr,instance,nullptr);
    Require(sample!=nullptr,L"Could not create synthetic source.");
    monitors={{MonitorFromWindow(panel,MONITOR_DEFAULTTOPRIMARY),{40,40,360,280},L"Synthetic output",false}};
    SendMessageW(outputsBox,CB_RESETCONTENT,0,0); SendMessageW(outputsBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Synthetic output"));
    SendMessageW(outputsBox,CB_SETCURSEL,0,0); StartOutput();
    Require(WindowText(GetDlgItem(panel,101))==L"Stop output" && !IsWindowEnabled(GetDlgItem(panel,103)),L"Active holding output controls are incorrect.");
    Require(CurrentTrayIcon()==holdingIcon && holdingIcon!=inactiveIcon,L"Active tray state is incorrect.");
    LoadHoldingImage((std::filesystem::current_path()/L"img"/L"PBC_app_28.png").wstring());
    Require(holdingWidth==28 && holdingHeight==28 && holdingView,L"Holding image did not decode into a texture.");
    PresentHolding();
    auto goodImage=holdingView.get();
    bool imageRejected=false;
    try { LoadHoldingImage(L"Z:\\nonexistent-pbc-test-image.png"); }
    catch(hresult_error const&) { imageRejected=true; }
    Require(imageRejected && holdingView.get()==goodImage,L"Invalid image replaced the previous holding image.");
    LoadHoldingImage(L""); Require(!holdingView,L"Clearing the holding image did not restore the default.");
    sources={{sample,nullptr,L"Synthetic test window"}};
    SendMessageW(sourcesBox,CB_RESETCONTENT,0,0); SendMessageW(sourcesBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Synthetic test window"));
    SendMessageW(sourcesBox,CB_SETCURSEL,0,0); Share(); PumpFor(700);
    Require(renderedFrames>0 && !holding,L"No captured frames reached the output.");
    bool focusVerified=true;
    auto checkFocus=[&](HWND window,bool expected) {
        SetForegroundWindow(window); PumpFor(150);
        if(GetForegroundWindow()!=window) { focusVerified=false; return; }
        Require(session.IsCursorCaptureEnabled()==expected,L"Cursor setting did not follow actual foreground focus.");
    };
    checkFocus(sample,true); checkFocus(panel,false); checkFocus(sample,true);
    auto originalSource=selected;
    selected.window=nullptr; UpdateCursorCapture();
    Require(session.IsCursorCaptureEnabled(),L"Monitor cursor policy was incorrectly disabled.");
    selected=originalSource; UpdateCursorCapture();
    // Read back the captured texture once to verify that frames contain real pixels.
    D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    com_ptr<ID3D11Texture2D> staging; check_hresult(graphicsDevice->CreateTexture2D(&desc,nullptr,staging.put()));
    context->CopyResource(staging.get(),texture.get());
    D3D11_MAPPED_SUBRESOURCE mapped{}; check_hresult(context->Map(staging.get(),0,D3D11_MAP_READ,0,&mapped));
    unsigned bright=0;
    for(UINT y=0;y<desc.Height;++y) for(UINT x=0;x<desc.Width;++x) {
        auto pixel=static_cast<unsigned char*>(mapped.pData)+y*mapped.RowPitch+x*4;
        if(pixel[0]>100 && pixel[1]>100 && pixel[2]>100) ++bright;
    }
    context->Unmap(staging.get(),0); Require(bright>100,L"Captured image was unexpectedly blank.");
    preferences.framing=1; RenderCurrentFrame();
    UINT viewportCount=1; D3D11_VIEWPORT viewport{}; context->RSGetViewports(&viewportCount,&viewport);
    Require(viewport.Width>=outputWidth && viewport.Height>=outputHeight,L"Fill framing did not cover the output.");
    preferences.framing=0; RenderCurrentFrame();
    context->RSGetViewports(&viewportCount,&viewport);
    Require(viewport.Width<=outputWidth && viewport.Height<=outputHeight,L"Fit framing exceeded the output.");
    auto chain=swapchain.get(); auto before=renderedFrames;
    auto second=CreateWindowW(L"STATIC",L"Second independent source",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
        850,130,420,260,nullptr,nullptr,instance,nullptr);
    sources[0].window=second; Share(); PumpFor(500);
    Require(swapchain.get()==chain && renderedFrames>before,L"Source switching did not retain the output.");
    sources[0].window=sample; Share(); PumpFor(300);
    SendMessageW(panel,WM_COMMAND,119,0);
    exitTestChoice=IDCANCEL;
    SendMessageW(panel,WM_COMMAND,105,0);
    exitTestChoice=0;
    before=renderedFrames;
    SetWindowTextW(sample,L"Broadcast continues after canceling Exit");
    InvalidateRect(sample,nullptr,TRUE); UpdateWindow(sample); PumpFor(700);
    Require(IsWindow(panel) && !holding && pool && selected.window==sample && swapchain.get()==chain && renderedFrames>before,L"Minimize or canceled exit interrupted broadcasting.");
    ShowWindow(panel,SW_SHOW);
    auto menu=CreateTrayMenu();
    Require((GetMenuState(menu,118,MF_BYCOMMAND)&(MF_CHECKED|MF_GRAYED))==0,L"Sharing tray toggle was not enabled and unchecked."); DestroyMenu(menu);
    SendMessageW(panel,WM_COMMAND,118,0);
    menu=CreateTrayMenu();
    Require(holding && !pool && (GetMenuState(menu,118,MF_BYCOMMAND)&MF_CHECKED) && !(GetMenuState(menu,118,MF_BYCOMMAND)&MF_GRAYED),L"Holding tray toggle was not checked and enabled."); DestroyMenu(menu);
    // Change the picker while paused, including after filtering it to another row.
    sources.push_back({second,nullptr,L"Window: Alternate while holding"});
    SetWindowTextW(sourcesBox,L"Alternate while holding"); FilterSources(true);
    Require(SourceIndex()==1,L"Test picker did not select the alternate source.");
    before=renderedFrames;
    SendMessageW(panel,WM_COMMAND,118,0); PumpFor(700);
    Require(!holding && selected.window==sample && renderedFrames>before && swapchain.get()==chain,L"Tray resume did not restore the original source independently of the picker.");
    SendMessageW(panel,WM_HOTKEY,1,0);
    Require(holding && !pool && hasResumeSource,L"Shortcut did not pause sharing.");
    SetWindowTextW(sourcesBox,L""); FilterSources();
    SendMessageW(sourcesBox,CB_SETCURSEL,1,0);
    before=renderedFrames;
    SendMessageW(panel,WM_HOTKEY,1,0); PumpFor(700);
    Require(!holding && selected.window==sample && renderedFrames>before && swapchain.get()==chain,L"Shortcut did not resume the paused source.");
    // An explicit Share does change the active source; a closed paused source
    // must never be replaced with whatever happens to be in the picker.
    Share(); PumpFor(300); ToggleHolding(); DestroyWindow(second);
    SetWindowTextW(sourcesBox,L""); FilterSources(); SendMessageW(sourcesBox,CB_SETCURSEL,0,0);
    SendMessageW(panel,WM_HOTKEY,1,0);
    Require(holding && !hasResumeSource && !pool,L"A closed paused source incorrectly resumed or fell back to another source.");
    Share(); PumpFor(400);
    sources.resize(1);
    auto sourceList=sources;
    sources={{sample,nullptr,L"Window: Alpha"},{sample,nullptr,L"Window: Beta"}};
    FilterSources();
    COMBOBOXINFO picker{}; picker.cbSize=sizeof(picker);
    Require(GetComboBoxInfo(sourcesBox,&picker),L"Missing picker edit control.");
    auto typeQuery=[&](std::wstring const& query) {
        SetFocus(picker.hwndItem);
        SendMessageW(picker.hwndItem,EM_SETSEL,0,-1);
        for(auto ch:query) SendMessageW(picker.hwndItem,WM_CHAR,ch,0);
        Require(WindowText(picker.hwndItem)==query,L"Source picker lost typed text.");
    };
    typeQuery(L"bEtA");
    Require(SendMessageW(sourcesBox,CB_GETCOUNT,0,0)==1 && SourceIndex()==1,L"Source search did not preserve the correct source index.");
    typeQuery(L"no matching source");
    Require(SourceIndex()==-1,L"Empty search incorrectly selected a source.");
    sources=sourceList; SetWindowTextW(sourcesBox,L""); FilterSources();
    SetWindowPos(sample,nullptr,0,0,520,320,SWP_NOMOVE|SWP_NOZORDER); PumpFor(700);
    Require(captureSize.Width>420 && !holding,L"Capture did not adapt to source resizing.");
    PumpFor(3300); Require(!holding,L"Static content incorrectly triggered holding.");
    ShowWindow(sample,SW_MINIMIZE); PumpFor(3300);
    Require(!holding && pool && sourceMinimized,L"Minimizing did not preserve the capture session.");
    Require(CurrentTrayIcon()==warningIcon,L"Minimized source did not use the warning tray icon.");
    before=renderedFrames;
    ShowWindow(sample,SW_RESTORE); PumpFor(700);
    Require(!holding && !sourceMinimized && renderedFrames>before && swapchain.get()==chain,
        L"Restoring did not automatically resume frames on the same output.");
    ShowWindow(sample,SW_MINIMIZE); PumpFor(100); Hold();
    before=renderedFrames; ShowWindow(sample,SW_RESTORE); PumpFor(400);
    Require(holding && !pool && renderedFrames==before,L"Explicit hold incorrectly resumed on restore.");
    ShowWindow(sample,SW_MINIMIZE); Share(); PumpFor(3300);
    Require(!holding && sourceMinimized,L"Selecting a minimized window did not remain armed.");
    before=renderedFrames; ShowWindow(sample,SW_RESTORE); PumpFor(700);
    Require(!holding && renderedFrames>before,L"Initially minimized source did not resume on restore.");
    Hold();
    preferences.autoBroadcast=true;
    preferences.outputId=L"test-output"; preferences.sourceId=L"test-window";
    preferences.sourceKind=L"window"; preferences.sourceTitle=WindowText(sample);
    // Keep the synthetic swap chain while simulating delayed discovery.
    monitors={{activeOutput,{},L"Test",false,preferences.outputId}};
    sources.clear(); FilterSources(); BeginStartup(); TryAutoBroadcast();
    Require(startupWarning && CurrentTrayIcon()!=warningIcon && holding && !pool,L"Missing source did not wait.");
    sources={{sample,nullptr,L"Test",preferences.sourceId,preferences.sourceTitle}}; FilterSources();
    before=renderedFrames; TryAutoBroadcast(); PumpFor(700);
    Require(startupLive && !startupWarning && !holding && renderedFrames>before,L"Delayed source did not start sharing.");
    SendMessageW(panel,WM_HOTKEY,1,0);
    Require(!startupDeadline && holding,L"Manual hold did not cancel startup recovery.");
    BeginStartup(); startupDeadline=GetTickCount64(); StartupTick();
    Require(startupWarning && CurrentTrayIcon()==warningIcon && !startupDeadline && holding,L"Startup timeout did not stop retries.");
    EndStartup(); preferences.autoBroadcast=false; Share(); PumpFor(300);
    DestroyWindow(sample); PumpFor(100); Require(holding && !pool,L"Closing did not stop capture.");
    Require(CurrentTrayIcon()==warningIcon && !IsWindowEnabled(GetDlgItem(panel,103)),L"Source-loss holding state is incorrect.");
    StopOutput(); Require(!swapchain && CurrentTrayIcon()==inactiveIcon && WindowText(GetDlgItem(panel,101))==L"Start output",L"Stopping output did not reset controls and tray state.");
    Require(!hasResumeSource,L"Stopping output retained a resumable source.");
    preferences.autoBroadcast=true; BeginStartup(); startupLive=true;
    SendMessageW(panel,WM_DISPLAYCHANGE,0,0);
    Require(startupDeadline && !startupLive && startupWarning && !swapchain,L"Startup display change did not rearm discovery.");
    SendMessageW(panel,WM_COMMAND,104,0);
    Require(!startupDeadline,L"Manual refresh did not cancel recovery.");
    std::ofstream report("smoke-test.txt");
    report<<"Delayed auto-share, startup display change, manual override and timeout passed.\n";
    report<<"Shortcut toggle, picker-independent resume and closed-source fallback passed.\n";
    report<<"PASS: synthetic window capture, nonblank GPU texture, presentation ("<<renderedFrames
        <<" frames), focus-dependent cursor capture, source switching, resize, static content, minimized session retention, automatic restore, explicit hold precedence, initially minimized selection, and close fallback.\n";
    report<<"Search mapping, fit/fill viewports, checked tray holding toggle, picker-independent resume, and unavailable-source fallback checks passed.\n";
    report<<(focusVerified ? "Live foreground transitions verified.\n" : "Some foreground transitions could not be forced by Windows; those live transition assertions were skipped. Cursor policy is covered by --settings-test.\n");
    DestroyWindow(panel);
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR command,int) {
    init_apartment(apartment_type::single_threaded);
#ifndef PBC_STORE
    if(std::wstring(command)==L"--update-test" || std::wstring(command)==L"--feed-test") {
        try {
            bool online=std::wstring(command)==L"--feed-test";
            auto fetch=[&](std::wstring name,size_t limit) {
                if(online) return updates::get(name,limit);
                std::ifstream f(std::filesystem::path(L"dist")/name,std::ios::binary);
                return updates::Bytes(std::istreambuf_iterator<char>(f),{});
            };
            auto raw=fetch(L"latest.json",8192); auto release=updates::verify(raw);
            updates::require(release.tag==PBC_VERSION_TEXT && !updates::newer(release) && updates::version(L"0.1.10")>updates::version(L"0.1.9"));
            auto setup=fetch(L"PersonalBroadcastController-"+release.tag+L"-Setup-x64.exe",32*1024*1024);
            updates::checkHash(setup,release);
            setup[0]^=1;
            bool rejected=false;
            try { updates::checkHash(setup,release); } catch(...) { rejected=true; }
            updates::require(rejected);
            auto pos=std::search(raw.begin(),raw.end(),release.hash.begin(),release.hash.end());
            updates::require(pos!=raw.end()); *pos=*pos=='a'?'b':'a';
            try { updates::verify(raw); } catch(...) { return 0; }
            return 2;
        } catch(...) { return 1; }
    }
#endif
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    isolated=std::wstring(command)==L"--smoke-test" || std::wstring(command)==L"--self-test" || std::wstring(command)==L"--settings-test" || std::wstring(command)==L"--startup-test" || std::wstring(command)==L"--tray-test" || std::wstring(command)==L"--inspect-ui";
    winrt::handle instanceLock;
    if(!isolated) {
        instanceLock.attach(CreateMutexW(nullptr,FALSE,L"Local\\PersonalBroadcastController.Preferences"));
        if(!instanceLock) return 1;
        if(GetLastError()==ERROR_ALREADY_EXISTS) {
            MessageBoxW(nullptr,L"The controller is already running. Open it from the system tray.",L"Personal Broadcast Controller",MB_OK); return 0;
        }
    }
    try {
#ifndef PBC_STORE
        if(std::wstring(command)==L"--startup-test") { StartupRegistrationTest(); return 0; }
#endif
        if(std::wstring(command)==L"--settings-test") { SettingsTest(); return 0; }
        if(!isolated) {
            preferenceStore.path=PreferenceStore::DefaultPath(); preferences=preferenceStore.Load();
#ifndef PBC_STORE
            preferences.launchWithWindows=!RegisteredStartup().empty();
#endif
        }
        if(std::wstring(command)==L"--tray-test") preferences.startInTray=true;
        if(!GraphicsCaptureSession::IsSupported()) throw hresult_error(E_FAIL,L"Windows Graphics Capture is unavailable.");
        InitGraphics();
        if(std::wstring(command)==L"--self-test") {
            std::ofstream report("self-test.txt");
            report<<"PASS: Windows Graphics Capture supported; D3D11 hardware graphicsDevice, capture interop, shaders and sampler created.\n";
            return 0;
        }
        try { LoadHoldingImage(preferences.holdingImage); } catch(hresult_error const&) { holdingImageFailed=true; }
        appIcon=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(101),IMAGE_ICON,32,32,LR_DEFAULTCOLOR));
        activeIcon=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(102),IMAGE_ICON,GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_DEFAULTCOLOR));
        inactiveIcon=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(104),IMAGE_ICON,GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_DEFAULTCOLOR));
        warningIcon=DisplayIcon(true); holdingIcon=DisplayIcon(false);
        WNDCLASSW wc{}; wc.hIcon=appIcon; wc.hInstance=instance; wc.lpfnWndProc=Procedure; wc.lpszClassName=L"PersonalBroadcastController";
        wc.hCursor=LoadCursor(nullptr,IDC_ARROW); wc.hbrBackground=background; RegisterClassW(&wc);
        panel=CreateWindowW(wc.lpszClassName,L"Personal Broadcast Controller  v" PBC_VERSION_TEXT,WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,
            CW_USEDEFAULT,CW_USEDEFAULT,1060,810,nullptr,nullptr,instance,nullptr);
        output=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,wc.lpszClassName,L"Broadcast output",WS_POPUP,0,0,640,360,nullptr,nullptr,instance,nullptr);
        if(std::wstring(command)!=L"--inspect-ui") SetWindowDisplayAffinity(panel,WDA_EXCLUDEFROMCAPTURE);
        uiFont=CreateFontW(-16,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        auto font=[](int size,int weight,bool italic,const wchar_t* family=L"Segoe UI") {
            return CreateFontW(-size,0,0,0,weight,italic,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,family);
        };
        titleFont=font(30,FW_BOLD,false,L"Georgia");
        headingFont=font(17,FW_BOLD,false);
        hintFont=font(15,FW_NORMAL,true);
        auto caption=[](const wchar_t* text,int x,int y,int width,HFONT face) {
            auto item=Control(L"STATIC",text,SS_NOPREFIX,x,y,width,face==titleFont ? 39 : 23,0);
            SendMessageW(item,WM_SETFONT,reinterpret_cast<WPARAM>(face),TRUE);
        };
        caption(L"Personal Broadcast Controller",24,12,970,titleFont);
        statusLabel=Control(L"STATIC",L"Choose your HDMI output and a source to begin. Audio stays with your existing setup.",SS_NOPREFIX,37,63,956,42,0);

        caption(L"What to share:",24,121,600,headingFont);
        caption(L"Choose from screens or application windows",24,145,600,hintFont);
        sourcesBox=Control(L"COMBOBOX",L"",CBS_DROPDOWN|CBS_AUTOHSCROLL|WS_VSCROLL,24,170,428,320,109);
        Control(L"BUTTON",L"Rescan for sources",0,462,168,162,30,104);
        caption(L"Where to display it:",656,121,350,headingFont);
        caption(L"Choose the device that should receive your signal",656,145,350,hintFont);
        outputsBox=Control(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL,656,170,350,280,0);
        Control(L"BUTTON",L"Share selected",BS_OWNERDRAW,24,210,294,44,102);
        Control(L"BUTTON",L"Holding screen",BS_OWNERDRAW,330,210,294,44,103);
        Control(L"BUTTON",L"Start output",BS_OWNERDRAW,656,210,350,44,101);

        auto note=Control(L"STATIC",L"Note: Some application windows might not keep sharing while minimized or in the background.",
            SS_NOPREFIX,24,previewRect.bottom+12,600,50,0);
        SendMessageW(note,WM_SETFONT,reinterpret_cast<WPARAM>(hintFont),TRUE);
        caption(L"Holding screen setup:",656,267,350,headingFont);
        caption(L"Choose a holding screen image:",656,294,350,uiFont);
        auto imageName=preferences.holdingImage.empty() ? L"Default background" : std::filesystem::path(preferences.holdingImage).filename().wstring();
        imageLabel=Control(L"STATIC",imageName.c_str(),SS_PATHELLIPSIS|SS_NOPREFIX,656,317,350,22,0);
        Control(L"BUTTON",L"Choose image…",0,656,344,218,32,116);
        Control(L"BUTTON",L"Clear",0,886,344,120,32,117);
        caption(L"Shortcut",656,390,80,uiFont);
        hotkeyBox=Control(L"COMBOBOX",L"",CBS_DROPDOWNLIST,736,387,270,160,113);
        for(auto item:{L"Ctrl + Alt + F12",L"Ctrl + Alt + F11",L"Ctrl + Alt + F10"}) SendMessageW(hotkeyBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(item));
        SendMessageW(hotkeyBox,CB_SETCURSEL,VK_F12-preferences.hotkey,0);

        caption(L"Preferences:",656,429,350,headingFont);
        caption(L"Cursor",656,463,80,uiFont);
        cursorBox=Control(L"COMBOBOX",L"",CBS_DROPDOWNLIST,736,460,270,160,111);
        for(auto item:{L"When shared window is focused",L"Always show cursor",L"Never show cursor"}) SendMessageW(cursorBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(item));
        SendMessageW(cursorBox,CB_SETCURSEL,preferences.cursorMode,0);
        caption(L"Framing",656,497,80,uiFont);
        framingBox=Control(L"COMBOBOX",L"",CBS_DROPDOWNLIST,736,494,270,160,112);
        for(auto item:{L"Fit · show everything",L"Fill · crop to the output"}) SendMessageW(framingBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(item));
        SendMessageW(framingBox,CB_SETCURSEL,preferences.framing,0);
        auto checkbox=[](const wchar_t* text,int y,int id,bool checked) {
            auto box=Control(L"BUTTON",text,BS_AUTOCHECKBOX,656,y,350,26,id);
            SendMessageW(box,BM_SETCHECK,checked ? BST_CHECKED : BST_UNCHECKED,0);
            return box;
        };
        autoBox=checkbox(L"Broadcast automatically when app opens",528,110,preferences.autoBroadcast);
        launchBox=checkbox(L"Launch with Windows",557,114,preferences.launchWithWindows);
        trayBox=checkbox(L"Start minimized to system tray",586,115,preferences.startInTray);
#ifndef PBC_STORE
        updateBox=checkbox(L"Automatically check for updates",615,120,preferences.autoUpdate);
#endif
        preferenceLabel=Control(L"STATIC",isolated ? L"Preview mode — preferences are not saved" : (preferenceStore.notice.empty() ? L"Preferences save automatically on this PC" : preferenceStore.notice.c_str()),SS_NOPREFIX,656,651,350,52,0);
        Control(L"BUTTON",L"Exit",0,24,714,120,38,105);
        Control(L"BUTTON",L"Minimize to System Tray",0,778,714,228,38,119);
        if(SUCCEEDED(DwmRegisterThumbnail(panel,output,&preview))) {
            DWM_THUMBNAIL_PROPERTIES props{};
            props.dwFlags=DWM_TNP_RECTDESTINATION|DWM_TNP_VISIBLE|DWM_TNP_OPACITY|DWM_TNP_SOURCECLIENTAREAONLY;
            props.rcDestination=previewRect; props.fVisible=FALSE; props.opacity=255; props.fSourceClientAreaOnly=TRUE;
            DwmUpdateThumbnailProperties(preview,&props);
        }
        if(preferences.x!=CW_USEDEFAULT && preferences.y!=CW_USEDEFAULT) {
            RECT rect{preferences.x,preferences.y,preferences.x+1060,preferences.y+810};
            MONITORINFO monitor{sizeof(MONITORINFO)};
            GetMonitorInfoW(MonitorFromRect(&rect,MONITOR_DEFAULTTONEAREST),&monitor);
            int x=std::clamp(preferences.x,static_cast<int>(monitor.rcWork.left),std::max(static_cast<int>(monitor.rcWork.left),static_cast<int>(monitor.rcWork.right)-1060));
            int y=std::clamp(preferences.y,static_cast<int>(monitor.rcWork.top),std::max(static_cast<int>(monitor.rcWork.top),static_cast<int>(monitor.rcWork.bottom)-810));
            SetWindowPos(panel,nullptr,x,y,0,0,SWP_NOSIZE|SWP_NOZORDER);
        }
        uiReady=true;
        UpdateTray(true);
        Status(holdingImageFailed ? L"Saved holding image unavailable. Choose another image or clear it." : L"Choose an output and source to begin. Audio stays with your existing setup.",holdingImageFailed);
        bool hotkey=RegisterHotKey(panel,1,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,preferences.hotkey)!=0;
        Refresh(); SetTimer(panel,1,16,nullptr); if(!preferences.startInTray || !trayAdded) ShowWindow(panel,SW_SHOW);
        if(!hotkey) Status(L"Your holding hotkey is unavailable. Choose another shortcut or use the Holding screen button.",true);
        if(std::wstring(command)==L"--smoke-test") { SmokeTest(instance); return 0; }
        if(std::wstring(command)==L"--tray-test") {
            Require(WindowText(panel)==L"Personal Broadcast Controller  v" PBC_VERSION_TEXT,L"Incorrect version in title bar.");
            Require(trayAdded && !IsWindowVisible(panel),L"Start-in-tray did not start hidden with a tray icon.");
            SendMessageW(panel,TrayMessage,0,WM_LBUTTONUP);
            Require(IsWindowVisible(panel) && !IsIconic(panel),L"Tray click did not restore the panel.");
            ShowWindow(panel,SW_MINIMIZE);
            Require(!IsWindowVisible(panel),L"Minimizing did not hide the panel to tray.");
            SendMessageW(panel,TrayMessage,0,WM_LBUTTONUP);
            Require(IsWindowVisible(panel) && !IsIconic(panel),L"Tray click did not restore a minimized panel.");
            SendMessageW(panel,WM_COMMAND,119,0);
            Require(!IsWindowVisible(panel),L"Minimize button did not hide the panel.");
            Status(L"Short status.");
            auto shortHeight=statusFrame.bottom-statusFrame.top;
            Status(L"Two lines\nSecond line");
            Require(statusFrame.bottom-statusFrame.top>shortHeight,L"Status border did not fit wrapped text.");
            exitTestChoice=IDCANCEL;
#ifndef PBC_STORE
            UpdateNotice(L"Checking dialog position.");
            updateEligible=true; preferences.autoUpdate=false;
            SendMessageW(updateBox,BM_CLICK,0,0);
            Require(preferences.autoUpdate && SendMessageW(updateBox,BM_GETCHECK,0,0)==BST_CHECKED,L"Automatic checks checkbox failed.");
            SendMessageW(panel,WM_COMMAND,120,0);
            Require(!preferences.autoUpdate && SendMessageW(updateBox,BM_GETCHECK,0,0)==BST_UNCHECKED,L"Tray setting did not sync.");
            SendMessageW(updateBox,BM_CLICK,0,0);
            updates::mailbox->completed=updates::Result{updates::Action::automatic,{L"99.0.0",L""},true};
            SendMessageW(panel,updates::message,0,0);
            auto menu=CreateTrayMenu();
            wchar_t label[128]{};
            GetMenuStringW(menu,122,label,128,MF_BYCOMMAND); DestroyMenu(menu);
            Require(wcsstr(label,L"99.0.0") && !updates::requestedInstall,L"Available update not shown safely.");
            updates::mailbox->completed=updates::Result{updates::Action::manual,updates::available,true};
            SendMessageW(panel,updates::message,0,0);
            Require(IsWindow(panel) && !updates::operation && !updates::requestedInstall && !updates::available.tag.empty(),L"Deferral lost or installed the update.");
            exitTestChoice=IDYES;
            Require(ConfirmExit(updates::available.tag),L"Primary update button did not accept.");
            exitTestChoice=IDCANCEL;
#endif
            SendMessageW(panel,WM_COMMAND,105,0);
            Require(IsWindow(panel),L"Cancel from tray exit destroyed the panel.");
            SendMessageW(panel,TrayMessage,0,WM_LBUTTONUP);
            SendMessageW(panel,WM_COMMAND,105,0);
            Require(IsWindow(panel) && IsWindowVisible(panel),L"Cancel from panel exit did not preserve the panel.");
            exitTestChoice=IDYES;
            SendMessageW(panel,WM_COMMAND,105,0);
            Require(dialogsCentered && measuredDialogs>=3,L"Dialog was not centered after layout.");
            Require(!IsWindow(panel),L"Confirmed exit did not destroy the panel.");
#ifndef PBC_STORE
            Require(!updates::requestedInstall,L"Ordinary exit queued an update.");
#endif
            std::ofstream("tray-test.txt")<<"PASS: hidden startup, tray restore, minimize button, minimize-to-tray, Cancel from hidden and visible panel, and confirmed Exit; no saved preferences changed.\n";
            return 0;
        }
        if(!isolated) {
            BeginStartup();
#ifdef PBC_STORE
            StoreStartup();
#else
            updateEligible=updates::installed();
            ShowWindow(updateBox,updateEligible ? SW_SHOW : SW_HIDE);
            if(updateEligible) {
                if(std::wstring(command)==L"--updated") {
                    NOTIFYICONDATAW info{}; info.cbSize=sizeof(info); info.hWnd=panel; info.uID=1;
                    info.uFlags=NIF_INFO; info.dwInfoFlags=NIIF_INFO;
                    wcscpy_s(info.szInfoTitle,L"PBC updated successfully");
                    wcscpy_s(info.szInfo,L"Personal Broadcast Controller " PBC_VERSION_TEXT L" is running.");
                    Shell_NotifyIconW(NIM_MODIFY,&info);
                }
                SetTimer(panel,4,6*60*60*1000,nullptr);
                if(preferences.autoUpdate) updates::start(panel,updates::Action::automatic);
            }
#endif
        }
        MSG msg; while(GetMessageW(&msg,nullptr,0,0)>0) { if(!IsDialogMessageW(panel,&msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); } }
#ifndef PBC_STORE
        if(updateEligible && updates::requestedInstall) {
            instanceLock.close();
            if(!updates::launch(*updates::requestedInstall))
                MessageBoxW(nullptr,L"Update could not start. Reopen PBC and try again.",L"PBC updates",MB_OK|MB_ICONERROR);
        }
#endif
        return 0;
    } catch(hresult_error const& e) {
        if(std::wstring(command)==L"--tray-test") { std::ofstream("tray-test.txt")<<"FAIL: "<<to_string(e.message()); if(IsWindow(panel)) DestroyWindow(panel); return 1; }
        if(std::wstring(command)==L"--startup-test") { std::ofstream("startup-test.txt")<<"FAIL: "<<to_string(e.message()); return 1; }
        if(std::wstring(command)==L"--settings-test") { std::ofstream("settings-test.txt")<<"FAIL: "<<to_string(e.message()); return 1; }
        if(std::wstring(command)==L"--smoke-test") { std::ofstream("smoke-test.txt")<<"FAIL: "<<to_string(e.message()); if(IsWindow(panel)) DestroyWindow(panel); return 1; }
        if(std::wstring(command)==L"--self-test") { std::ofstream("self-test.txt")<<"FAIL: "<<to_string(e.message()); return 1; }
        MessageBoxW(nullptr,e.message().c_str(),L"Broadcast controller error",MB_ICONERROR); return 1;
    }
}


