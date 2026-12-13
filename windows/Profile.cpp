#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "Profile.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <windows.data.json.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>
#include <algorithm>
#include <sstream>

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HString;
using Microsoft::WRL::Wrappers::HStringReference;
using namespace ABI::Windows::Data::Json;

namespace Profile {
std::wstring path(const wchar_t *name) {
    wchar_t root[MAX_PATH];
    require(SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, root)),
            "Cannot locate the user profile.");
    return std::wstring(root) + L"\\NoPassthroughVirtualMonitor\\" + name;
}

std::string readFile(const std::wstring &file, DWORD limit) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    DWORD read = 0;
    std::string bytes;
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart <= limit) {
        bytes.resize(size.QuadPart);
        if (!ReadFile(h, bytes.data(), DWORD(bytes.size()), &read, nullptr) || read != bytes.size()) bytes.clear();
    }
    CloseHandle(h);
    return bytes;
}

namespace {
constexpr char badJson[] = "Missing or invalid JSON field in settings or display data.";
void checked(HRESULT result) { require(SUCCEEDED(result), badJson); }

ComPtr<IJsonValue> parse(const std::string &bytes) {
    std::wstring text(bytes.size(), 0);
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()),
                                     text.data(), int(text.size()));
    require(length > 0, badJson);
    text.resize(length);
    if (text.front() == 0xfeff) text.erase(0, 1);
    ComPtr<IJsonValueStatics> parser;
    ComPtr<IJsonValue> value;
    checked(RoGetActivationFactory(HStringReference(L"Windows.Data.Json.JsonValue").Get(), IID_PPV_ARGS(&parser)));
    checked(parser->Parse(HStringReference(text.c_str(), UINT(text.size())).Get(), &value));
    return value;
}

using Object = ComPtr<IJsonObject>;
Object member(const Object &parent, const wchar_t *key, bool nullable = false) {
    ComPtr<IJsonValue> value;
    checked(parent->GetNamedValue(HStringReference(key).Get(), &value));
    JsonValueType type;
    checked(value->get_ValueType(&type));
    if (type == JsonValueType_Null && nullable) return {};
    Object object;
    checked(value->GetObject(&object));
    return object;
}

std::wstring stringField(const Object &obj, const wchar_t *key) {
    HString s;
    checked(obj->GetNamedString(HStringReference(key).Get(), s.GetAddressOf()));
    UINT32 length;
    auto ptr = s.GetRawBuffer(&length);
    require(wcslen(ptr) == length, badJson);
    return ptr;
}

int number(const Object &obj, const wchar_t *key) {
    double n;
    checked(obj->GetNamedNumber(HStringReference(key).Get(), &n));
    require(n >= -1000000 && n <= 1000000 && n == int(n), badJson);
    return int(n);
}

std::wstring canonical(const std::wstring &id) {
    GUID guid{};
    wchar_t name[39];
    require(id.size() == 38 && id.front() == L'{' && SUCCEEDED(CLSIDFromString(id.c_str(), &guid)) &&
            guid != GUID_NULL && StringFromGUID2(guid, name, ARRAYSIZE(name)),
            "Set the virtual DisplayId in settings.json.");
    CharLowerBuffW(name, 38);
    return name;
}

struct Display {
    std::wstring id;
    std::string offset;
};

Display parseDisplays(const std::string &output) {
    constexpr char marker[] = "Currently available display devices:";
    auto start = output.find(marker);
    require(start != std::string::npos && output.find(marker, start + 1) == std::string::npos,
            "Expected one Sunshine display inventory.");
    start = output.find_first_not_of(" \t\r\n", start + sizeof(marker) - 1);
    auto end = output.find("\n]", start);
    require(end != std::string::npos && output[start] == '[', "Incomplete Sunshine display inventory.");
    ComPtr<IJsonArray> items;
    checked(parse(output.substr(start, end + 2 - start))->GetArray(&items));
    ComPtr<ABI::Windows::Foundation::Collections::IVector<IJsonValue *>> vector;
    checked(items.As(&vector));
    UINT32 count;
    checked(vector->get_Size(&count));
    int left = INT_MAX, top = INT_MAX, x = 0, y = 0;
    Display result;
    for (UINT32 i = 0; i < count; ++i) {
        Object device;
        checked(items->GetObjectAt(i, &device));
        auto info = member(device, L"info", true);
        if (!info) continue;
        auto origin = member(info, L"origin_point");
        int dx = number(origin, L"x"), dy = number(origin, L"y");
        left = std::min(left, dx);
        top = std::min(top, dy);
        auto edid = member(device, L"edid", true);
        if (!edid || stringField(edid, L"manufacturer_id") != L"PSC" ||
            stringField(edid, L"product_code") != L"CDD0") continue;
        auto resolution = member(info, L"resolution");
        boolean primary;
        checked(info->GetNamedBoolean(HStringReference(L"primary").Get(), &primary));
        require(!primary && result.id.empty() && number(resolution, L"width") == 3840 &&
                number(resolution, L"height") == 2160, "Expected one non-primary 4K Parsec display.");
        result.id = canonical(stringField(device, L"device_id"));
        x = dx;
        y = dy;
    }
    require(!result.id.empty(), "No active Parsec display in Sunshine.");
    // DXGI uses the upper-left corner of the entire desktop, including
    // displays left of or above the primary screen.
    result.offset = std::to_string(x - left) + "x" + std::to_string(y - top);
    return result;
}
}

Settings load() {
    auto bytes = readFile(path(L"settings.json"), 65536);
    require(!bytes.empty(), "Cannot read settings.json.");
    Object obj;
    checked(parse(bytes)->GetObject(&obj));
    Settings s;
    s.address = stringField(obj, L"ReceiverAddress");
    s.port = number(obj, L"ReceiverPort");
    s.audio = stringField(obj, L"AudioEndpoint");
    s.display = stringField(obj, L"DisplayId");
    s.firewall = stringField(obj, L"FirewallPrefix");
    auto dir = stringField(obj, L"HostDirectory");
    wchar_t expanded[MAX_PATH], full[MAX_PATH];
    DWORD n = ExpandEnvironmentStringsW(dir.c_str(), expanded, MAX_PATH);
    require(n && n <= MAX_PATH && !PathIsRelativeW(expanded) && !wcschr(expanded, L'"'),
            "Expected an absolute HostDirectory.");
    n = GetFullPathNameW(expanded, MAX_PATH, full, nullptr);
    require(n && n < MAX_PATH, "Invalid HostDirectory.");
    s.directory = full;
    while (!s.directory.empty() && s.directory.back() == L'\\') s.directory.pop_back();
    return s;
}

std::wstring displayId(const Settings &settings) { return canonical(settings.display); }

std::wstring discover() {
    // For initial setup only. Streaming never relies on this disk log.
    return parseDisplays(readFile(load().directory + L"\\config\\sunshine.log", 4 * 1024 * 1024)).id;
}

std::string verifyCapture(const std::string &output, const std::wstring &display, const std::wstring &audio) {
    auto target = parseDisplays(output);
    require(target.id == canonical(display), "The selected display is not the active Parsec display.");
    auto config = [&](const std::string &key, const std::wstring &value) {
        std::string prefix = "config: '" + key + "' = ";
        // The console can contain both the early and the initialized logger's
        // configuration dump. All occurrences must agree exactly.
        auto pos = output.find(prefix);
        require(pos != std::string::npos, "Missing Sunshine capture setting.");
        do {
            pos += prefix.size();
            require(output.substr(pos, output.find_first_of("\r\n", pos) - pos) == std::string(value.begin(), value.end()),
                    "Sunshine did not confirm its capture settings.");
            pos = output.find(prefix, pos);
        } while (pos != std::string::npos);
    };
    config("output_name", target.id);
    config("stream_audio", audio.empty() ? L"disabled" : L"enabled");
    if (!audio.empty()) {
        config("audio_sink", audio);
        config("virtual_sink", audio);
    }
    require(output.find("Found HEVC encoder: hevc_nvenc") != std::string::npos, "HEVC NVENC unavailable.");
    constexpr char failure[] = "Unverified or mismatched Sunshine capture region.";
    bool needsOffset = false, verified = false;
    std::istringstream stream(output);
    std::string line;
    while (std::getline(stream, line)) {
        auto start = line.find_first_not_of(" \t\r");
        if (start == std::string::npos) continue;
        auto sizeAt = line.find("Capture size");
        auto offsetAt = line.find("Offset");
        if (sizeAt == std::string::npos && offsetAt == std::string::npos && !needsOffset) continue;
        if (sizeAt == std::string::npos && !needsOffset && line.find(':', offsetAt) == std::string::npos) continue;
        require((needsOffset ? offsetAt : sizeAt) == start, failure);
        auto colon = line.find_first_not_of(" \t", start + (needsOffset ? 6 : 12));
        require(colon != std::string::npos && line[colon] == ':', failure);
        auto value = line.find_first_not_of(" \t", colon + 1);
        require(value != std::string::npos &&
                line.substr(value, line.find_last_not_of(" \r\t") - value + 1) ==
                    (needsOffset ? target.offset : "3840x2160"), failure);
        if (needsOffset) verified = true;
        needsOffset = !needsOffset;
    }
    require(verified && !needsOffset, failure);
    return target.offset;
}
}
