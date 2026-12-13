#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <netfw.h>
#include <shlobj.h>
#include <wrl/client.h>
#include "Firewall.h"

using Microsoft::WRL::ComPtr;
using Profile::require;
namespace {
struct String {
    BSTR value;
    explicit String(const std::wstring &s) : value(SysAllocString(s.c_str())) {
        require(value, "Could not allocate firewall property.");
    }
    String() : value(nullptr) {}
    ~String() { SysFreeString(value); }
    String(const String &) = delete;
    String &operator=(const String &) = delete;
};

// The previous installer used NetSecurity's stable rule ID. INetFwRules
// indexes by display name instead. Look up that one old ID read-only.
std::wstring legacyName(const std::wstring &id) {
    constexpr wchar_t key[] = L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\FirewallRules";
    wchar_t text[4096];
    DWORD size = sizeof(text);
    auto status = RegGetValueW(HKEY_LOCAL_MACHINE, key, id.c_str(), RRF_RT_REG_SZ, nullptr, text, &size);
    if (status == ERROR_FILE_NOT_FOUND) return {};
    require(!status, "Could not check existing firewall rules.");
    std::wstring line(text);
    auto start = line.find(L"|Name=");
    if (start == std::wstring::npos) return {};
    start += 6;
    auto name = line.substr(start, line.find(L'|', start) - start);
    return name.rfind(L"TV Monitor from ", 0) == 0 ? name : std::wstring{};
}

void removeOwned(INetFwRules *rules, const std::wstring &label, const std::wstring &exe, LONG protocol) {
    if (label.empty()) return;
    String name(label), program;
    ComPtr<INetFwRule> existing;
    auto hr = rules->Item(name.value, &existing);
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) return;
    LONG type;
    NET_FW_RULE_DIRECTION direction;
    require(SUCCEEDED(hr) && existing && SUCCEEDED(existing->get_ApplicationName(&program.value)) &&
            program.value && !_wcsicmp(program.value, exe.c_str()) &&
            SUCCEEDED(existing->get_Protocol(&type)) && type == protocol &&
            SUCCEEDED(existing->get_Direction(&direction)) && direction == NET_FW_RULE_DIR_IN,
            "Existing firewall rule belongs to another program or profile.");
    require(SUCCEEDED(rules->Remove(name.value)), "Could not remove the existing firewall rule.");
}
}

void Firewall::update(const Profile::Settings &s, bool remove) {
    require(IsUserAnAdmin(), "Run this firewall command as administrator under the same Windows account.");
    require(!s.firewall.empty() && s.firewall.find_first_not_of(
            L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-") == std::wstring::npos,
            "Invalid firewall rule prefix.");
    IN_ADDR peer{};
    require(InetPtonW(AF_INET, s.address.c_str(), &peer) == 1 &&
            peer.S_un.S_un_b.s_b1 && peer.S_un.S_un_b.s_b1 < 224 && peer.S_un.S_un_b.s_b1 != 127,
            "Invalid receiver IPv4 address.");
    auto exe = s.directory + L"\\sunshine.exe";
    require(remove || GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES, "Cannot find Sunshine.");
    ComPtr<INetFwPolicy2> policy;
    ComPtr<INetFwRules> rules;
    require(SUCCEEDED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&policy))) &&
            SUCCEEDED(policy->get_Rules(&rules)), "Cannot access Windows Defender Firewall.");
    for (auto proto : {NET_FW_IP_PROTOCOL_TCP, NET_FW_IP_PROTOCOL_UDP}) {
        bool tcp = proto == NET_FW_IP_PROTOCOL_TCP;
        auto id = s.firewall + (tcp ? L"-TCP" : L"-UDP");
        auto label = L"NP Virtual Monitor - " + id;
        removeOwned(rules.Get(), legacyName(id), exe, proto);
        removeOwned(rules.Get(), label, exe, proto);
        if (remove) continue;
        String name(label), program(exe), remote(s.address);
        String ports(tcp ? L"47984,47989,48010" : L"47998-48000,48002,48010");
        ComPtr<INetFwRule> rule;
        require(SUCCEEDED(CoCreateInstance(__uuidof(NetFwRule), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&rule))) &&
                SUCCEEDED(rule->put_Name(name.value)) && SUCCEEDED(rule->put_ApplicationName(program.value)) &&
                SUCCEEDED(rule->put_Protocol(proto)) && SUCCEEDED(rule->put_LocalPorts(ports.value)) &&
                SUCCEEDED(rule->put_RemoteAddresses(remote.value)) && SUCCEEDED(rule->put_Direction(NET_FW_RULE_DIR_IN)) &&
                SUCCEEDED(rule->put_Profiles(NET_FW_PROFILE2_ALL)) && SUCCEEDED(rule->put_Action(NET_FW_ACTION_ALLOW)) &&
                SUCCEEDED(rule->put_Enabled(VARIANT_TRUE)) && SUCCEEDED(rules->Add(rule.Get())),
                "Could not create the scoped firewall rule.");
    }
}
