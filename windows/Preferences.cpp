// User preferences belong to the tray, independently of the media worker.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>
#include <string>
#include "Preferences.h"
#include "Profile.h"

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HString;
using Microsoft::WRL::Wrappers::HStringReference;

namespace {
std::wstring folder(int which) {
    wchar_t path[MAX_PATH];
    return SUCCEEDED(SHGetFolderPathW(nullptr, which, nullptr, SHGFP_TYPE_CURRENT, path)) ? path : L"";
}

struct SignInLink {
    std::wstring path = folder(CSIDL_STARTUP);
    wchar_t exe[MAX_PATH]{};
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;

    Preferences::Startup read() {
        using Preferences::Startup;
        DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (!n || n >= MAX_PATH || path.empty() ||
            FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
            FAILED(link.As(&file))) return Startup::unavailable;
        path += L"\\NP Virtual Monitor.lnk";
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
            return GetLastError() == ERROR_FILE_NOT_FOUND ? Startup::off : Startup::unavailable;
        wchar_t target[MAX_PATH]{}, args[MAX_PATH]{};
        if (FAILED(file->Load(path.c_str(), STGM_READ)) ||
            FAILED(link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH)) ||
            FAILED(link->GetArguments(args, MAX_PATH)) ||
            _wcsicmp(target, exe) || wcscmp(args, L"--tray")) return Startup::unavailable;
        return Startup::on;
    }
};

}

// IPolicyConfig's endpoint visibility is the Windows Sound panel's
// Enable/Disable operation. Do not change a driver, capture device or default.
// Keep external linkage: the implementation is supplied by a COM server, not
// this translation unit. GCC otherwise devirtualizes this to a pure virtual call.
struct VisibilityPolicy : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(LPCWSTR, BOOL) = 0;
};

// Windows.Media.Internal.AudioPolicyConfig, 21H2+ layout. The two methods
// following the 19 unused slots operate on the specified process only.
struct AppPolicy : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE AddVolumeChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveVolumeChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE AddRingerVibrateChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveRingerVibrateChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetGroupGain() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGroupGain() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetActiveGroup() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGroups() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetVolumeContext() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetGroupMute() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGroupMute() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetRingerVibrate() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRingerVibrate() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPreferredChat() = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetPreferredChat() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPreferredChat() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChatApps() = 0;
    virtual HRESULT STDMETHODCALLTYPE AddChatChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveChatChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPersistedDefaultAudioEndpoint(DWORD, EDataFlow, ERole, HSTRING) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPersistedDefaultAudioEndpoint(DWORD, EDataFlow, ERole, HSTRING *) = 0;
};

namespace {
constexpr wchar_t preferences[] = L"Software\\NoPassthroughVirtualMonitor";
constexpr wchar_t audioKey[] = L"ManagedPlaybackEndpoint";

std::wstring managedId() {
    wchar_t id[256]{};
    DWORD bytes = sizeof(id);
    if (RegGetValueW(HKEY_CURRENT_USER, preferences, audioKey, RRF_RT_REG_SZ, nullptr, id, &bytes)) return {};
    return id;
}

bool setVisible(const std::wstring &id, bool visible) {
    constexpr GUID clsid{0x870af99c,0x171d,0x4f9e,{0xaf,0x0d,0xe6,0x3d,0xf4,0x0c,0x2b,0xc9}};
    constexpr GUID iid{0xf8679f50,0x850a,0x41cf,{0x9c,0x72,0x43,0x0f,0x29,0x02,0x90,0xc8}};
    ComPtr<VisibilityPolicy> policy;
    return SUCCEEDED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, iid,
                                     reinterpret_cast<void **>(policy.GetAddressOf()))) &&
           SUCCEEDED(policy->SetEndpointVisibility(id.c_str(), visible));
}

std::wstring endpointId(IMMDevice *device) {
    LPWSTR id = nullptr;
    if (FAILED(device->GetId(&id))) return {};
    std::wstring result(id);
    CoTaskMemFree(id);
    return result;
}

ComPtr<IMMDeviceEnumerator> devices() {
    ComPtr<IMMDeviceEnumerator> result;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&result));
    return result;
}

// Bind the opt-in to one *active* endpoint. Never claim a manually disabled
// device or silently transfer the preference to a replacement with the same name.
std::wstring configuredId(IMMDeviceEnumerator *all, const std::wstring &name, DWORD states = DEVICE_STATE_ACTIVE) {
    ComPtr<IMMDeviceCollection> items;
    UINT count = 0;
    if (!all || name.empty() || FAILED(all->EnumAudioEndpoints(eRender, states, &items)) ||
        FAILED(items->GetCount(&count))) return {};
    std::wstring found;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        ComPtr<IPropertyStore> props;
        PROPVARIANT prop{};
        if (FAILED(items->Item(i, &device)) || FAILED(device->OpenPropertyStore(STGM_READ, &props)) ||
            FAILED(props->GetValue(PKEY_Device_FriendlyName, &prop))) return {};
        bool match = prop.vt == VT_LPWSTR && !_wcsicmp(prop.pwszVal, name.c_str());
        PropVariantClear(&prop);
        if (match) {
            if (!found.empty()) return {};
            found = endpointId(device.Get());
            if (found.empty()) return {};
        }
    }
    return found;
}

bool hide(bool bind) {
    auto id = managedId();
    if (!bind && id.empty()) return true;
    auto all = devices();
    if (!all) return false;
    if (!bind) {
        ComPtr<IMMDevice> device;
        DWORD state;
        if (FAILED(all->GetDevice(id.c_str(), &device)) || FAILED(device->GetState(&state))) return false;
        if (state == DEVICE_STATE_DISABLED) return true;
    }
    std::wstring active;
    try { active = configuredId(all.Get(), Profile::load().audio); }
    catch (const Profile::Error &) { return false; }
    if (active.empty() || (!bind && _wcsicmp(id.c_str(), active.c_str()))) return false;
    for (auto role : {eConsole, eMultimedia, eCommunications}) {
        ComPtr<IMMDevice> current;
        if (FAILED(all->GetDefaultAudioEndpoint(eRender, role, &current))) return false;
        auto def = endpointId(current.Get());
        if (def.empty() || !_wcsicmp(def.c_str(), active.c_str())) return false;
    }
    if (bind && RegSetKeyValueW(HKEY_CURRENT_USER, preferences, audioKey, REG_SZ, active.c_str(),
                                DWORD((active.size() + 1) * sizeof(wchar_t)))) return false;
    if (setVisible(active, false)) return true;
    if (bind) RegDeleteKeyValueW(HKEY_CURRENT_USER, preferences, audioKey);
    return false;
}
}

namespace Preferences {
Startup startup() { return SignInLink{}.read(); }

bool toggleStartup() {
    SignInLink shortcut;
    auto state = shortcut.read();
    if (state == Startup::unavailable) return false;
    if (state == Startup::on) return DeleteFileW(shortcut.path.c_str());
    std::wstring dir(shortcut.exe);
    dir.resize(dir.find_last_of(L'\\'));
    return SUCCEEDED(shortcut.link->SetPath(shortcut.exe)) &&
           SUCCEEDED(shortcut.link->SetArguments(L"--tray")) &&
           SUCCEEDED(shortcut.link->SetWorkingDirectory(dir.c_str())) &&
           SUCCEEDED(shortcut.link->SetDescription(L"Start NP Virtual Monitor disconnected")) &&
           SUCCEEDED(shortcut.file->Save(shortcut.path.c_str(), TRUE));
}

bool managesAudio() { return !managedId().empty(); }

std::wstring playbackId(const std::wstring &name) {
    // A hidden endpoint stays in Core Audio's disabled list. Resolve it
    // without enabling it and never substitute a different device by name.
    auto bound = managedId();
    auto all = devices();
    auto id = configuredId(all.Get(), name, DEVICE_STATE_ACTIVE | (bound.empty() ? 0 : DEVICE_STATE_DISABLED));
    if (id.empty() || (!bound.empty() && _wcsicmp(bound.c_str(), id.c_str()))) return {};
    CharLowerBuffW(id.data(), DWORD(id.size()));
    return id;
}

bool showAudio() {
    auto id = managedId();
    if (id.empty()) return true;
    auto all = devices();
    ComPtr<IMMDevice> device;
    ComPtr<IMMEndpoint> endpoint;
    EDataFlow flow;
    DWORD state;
    if (!all || FAILED(all->GetDevice(id.c_str(), &device)) || FAILED(device.As(&endpoint)) ||
        FAILED(endpoint->GetDataFlow(&flow)) || flow != eRender || FAILED(device->GetState(&state))) return false;
    return state == DEVICE_STATE_ACTIVE || (state == DEVICE_STATE_DISABLED && setVisible(id, true));
}

bool hideAudio() { return hide(false); }

bool routeAudio(DWORD pid, const std::wstring &id, const std::wstring &name, HANDLE stop) {
    if (playbackId(name) != id || !showAudio()) return false;
    auto all = devices();
    for (int i = 0; ; ++i) {
        auto active = configuredId(all.Get(), name);
        if (!_wcsicmp(active.c_str(), id.c_str())) break;
        if (i == 25 || WaitForSingleObject(stop, 40) != WAIT_TIMEOUT) return false;
    }
    constexpr GUID iid{0xab3d4648,0xe242,0x459f,{0xb0,0x2f,0x54,0x1c,0x70,0x30,0x63,0x24}};
    ComPtr<AppPolicy> policy;
    if (FAILED(RoGetActivationFactory(HStringReference(L"Windows.Media.Internal.AudioPolicyConfig").Get(), iid,
                                      reinterpret_cast<void **>(policy.GetAddressOf())))) return false;
    auto path = L"\\\\?\\SWD#MMDEVAPI#" + id + L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
    HStringReference endpoint(path.c_str());
    for (auto role : {eConsole, eMultimedia}) {
        HString actual;
        if (FAILED(policy->SetPersistedDefaultAudioEndpoint(pid, eRender, role, endpoint.Get())) ||
            FAILED(policy->GetPersistedDefaultAudioEndpoint(pid, eRender, role, actual.GetAddressOf())) ||
            _wcsicmp(path.c_str(), actual.GetRawBuffer(nullptr))) return false;
    }
    return true;
}

bool toggleAudio() {
    if (!managesAudio()) return hide(true);
    return showAudio() && !RegDeleteKeyValueW(HKEY_CURRENT_USER, preferences, audioKey);
}
}
