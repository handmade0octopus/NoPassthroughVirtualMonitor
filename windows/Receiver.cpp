// NPVM/1 over Schannel. The user pins the exact leaf, never a machine-wide CA.
#define WIN32_LEAN_AND_MEAN
#define SECURITY_WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <array>
#include <chrono>
#include <algorithm>
#include "Receiver.h"
#include "resource.h"

using Profile::require;
namespace {
constexpr char badCode[] = "Cannot read this user's enrollment. Check receiver.dpapi.";
constexpr wchar_t hex[] = L"0123456789abcdef";
constexpr char lost[] = "Receiver closed the control connection.";
constexpr char tlsError[] = "Could not establish the receiver TLS session.";

bool validCode(const wchar_t *code) {
    if (wcslen(code) != 129) return false;
    for (int i = 0; i < 129; ++i)
        if (i == 64 ? code[i] != L':' : !wcschr(hex, code[i])) return false;
    return true;
}

// Keep compatibility with Windows PowerShell's ConvertFrom-SecureString:
// current-user DPAPI protects UTF-16LE without a trailing NUL, saved as hex.
bool saveCode(wchar_t *code) {
    if (!validCode(code)) return false;
    DATA_BLOB plain{129 * sizeof(wchar_t), reinterpret_cast<BYTE *>(code)}, cipher{};
    if (!CryptProtectData(&plain, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &cipher)) return false;
    std::string bytes;
    for (DWORD i = 0; i < cipher.cbData; ++i) {
        bytes += char(hex[cipher.pbData[i] >> 4]);
        bytes += char(hex[cipher.pbData[i] & 15]);
    }
    LocalFree(cipher.pbData);
    auto file = Profile::path(L"receiver.dpapi"), temp = file + L".new";
    HANDLE out = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return false;
    DWORD n;
    bool ok = WriteFile(out, bytes.data(), DWORD(bytes.size()), &n, nullptr) && n == bytes.size();
    CloseHandle(out);
    if (ok && MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temp.c_str());
    return false;
}

INT_PTR CALLBACK enrollProc(HWND dialog, UINT msg, WPARAM wp, LPARAM) {
    if (msg == WM_INITDIALOG) {
        SendDlgItemMessageW(dialog, IDC_CODE, EM_SETLIMITTEXT, 130, 0);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        wchar_t code[131]{};
        GetDlgItemTextW(dialog, IDC_CODE, code, ARRAYSIZE(code));
        SetDlgItemTextW(dialog, IDC_CODE, L"");
        bool ok = false;
        try { ok = saveCode(code); } catch (const Profile::Error &) {}
        SecureZeroMemory(code, sizeof(code));
        if (ok) EndDialog(dialog, IDOK);
        else MessageBoxW(dialog, L"Check the setup code and that the profile is writable.",
                         L"NP Virtual Monitor", MB_ICONERROR);
        return TRUE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

struct Secret {
    wchar_t code[130]{};
    Secret() {
        auto text = Profile::readFile(Profile::path(L"receiver.dpapi"), 16384);
        text.resize(text.find_last_not_of("\r\n \t") + 1);
        require(!text.empty() && text.size() % 2 == 0, badCode);
        DATA_BLOB cipher{DWORD(text.size() / 2), reinterpret_cast<BYTE *>(text.data())}, plain{};
        require(CryptStringToBinaryA(text.c_str(), DWORD(text.size()), CRYPT_STRING_HEXRAW, cipher.pbData,
                                    &cipher.cbData, nullptr, nullptr) &&
                CryptUnprotectData(&cipher, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain), badCode);
        if (plain.cbData == 129 * sizeof(wchar_t)) memcpy(code, plain.pbData, plain.cbData);
        SecureZeroMemory(plain.pbData, plain.cbData);
        LocalFree(plain.pbData);
        if (!validCode(code)) {
            SecureZeroMemory(code, sizeof(code));
            throw Profile::Error{badCode};
        }
    }
    ~Secret() { SecureZeroMemory(code, sizeof(code)); }
};

struct Sockets {
    Sockets() {
        WSADATA data;
        require(!WSAStartup(MAKEWORD(2, 2), &data), "Cannot initialize networking.");
    }
    ~Sockets() { WSACleanup(); }
};
struct Socket {
    SOCKET value = INVALID_SOCKET;
    ~Socket() { if (value != INVALID_SOCKET) closesocket(value); }
};
}

bool enrollReceiver(HINSTANCE instance) {
    return DialogBoxW(instance, MAKEINTRESOURCEW(IDD_ENROLL), nullptr, enrollProc) == IDOK;
}

struct Receiver::Connection {
    Sockets sockets;
    Socket tcp;
    Secret secret;
    sockaddr_in local{}, peer{};
    HANDLE stop;
    CredHandle credential{};
    CtxtHandle context{};
    bool acquired = false, initialized = false, usable = false, streaming = false;
    SecPkgContext_StreamSizes sizes{};
    std::array<char, 65536> input{};
    DWORD used = 0;
    ULONGLONG deadline = 0;

    Connection(const Profile::Settings &settings, HANDLE cancel) : stop(cancel) {
        peer.sin_family = AF_INET;
        peer.sin_port = htons(u_short(settings.port));
        require(settings.port > 0 && settings.port <= 65535 &&
                InetPtonW(AF_INET, settings.address.c_str(), &peer.sin_addr) == 1,
                "Expected an IPv4 receiver address and TCP port.");
        // A connected UDP socket selects a local IPv4 route without sending a packet.
        Socket probe{socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)};
        int len = sizeof(local);
        require(!connect(probe.value, reinterpret_cast<sockaddr *>(&peer), sizeof(peer)) &&
                !getsockname(probe.value, reinterpret_cast<sockaddr *>(&local), &len), "No route to receiver.");
        local.sin_port = 0;
    }
    ~Connection() {
        if (initialized) DeleteSecurityContext(&context);
        if (acquired) FreeCredentialsHandle(&credential);
    }

    void wait(bool write) {
        for (;;) {
            auto now = GetTickCount64();
            require(now < deadline, "Receiver control timed out.");
            if (!streaming && stop) require(WaitForSingleObject(stop, 0) == WAIT_TIMEOUT, "Cancelled.");
            WSAPOLLFD fd{tcp.value, short(write ? POLLWRNORM : POLLRDNORM), 0};
            int n = WSAPoll(&fd, 1, int(std::min<ULONGLONG>(100, deadline - now)));
            require(n >= 0, lost);
            if (n) return;
        }
    }
    void sendAll(const char *data, int length) {
        while (length) {
            wait(true);
            int n = send(tcp.value, data, length, 0);
            if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) continue;
            require(n > 0, lost);
            data += n;
            length -= n;
        }
    }
    void readMore() {
        require(used < input.size(), tlsError);
        for (;;) {
            wait(false);
            int n = recv(tcp.value, input.data() + used, int(input.size() - used), 0);
            if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) continue;
            require(n > 0, lost);
            used += n;
            return;
        }
    }
    void retainExtra(const SecBufferDesc &desc) {
        DWORD extra = 0;
        for (ULONG i = 0; i < desc.cBuffers; ++i)
            if (desc.pBuffers[i].BufferType == SECBUFFER_EXTRA) extra = desc.pBuffers[i].cbBuffer;
        require(extra <= used, tlsError);
        if (extra) memmove(input.data(), input.data() + used - extra, extra);
        used = extra;
    }
    void handshake() {
        tcp.value = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        u_long nonblocking = 1;
        int yes = 1;
        require(!ioctlsocket(tcp.value, FIONBIO, &nonblocking) &&
                !setsockopt(tcp.value, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char *>(&yes), sizeof(yes)) &&
                !bind(tcp.value, reinterpret_cast<sockaddr *>(&local), sizeof(local)), "Cannot bind sender address.");
        deadline = GetTickCount64() + 4000;
        if (connect(tcp.value, reinterpret_cast<sockaddr *>(&peer), sizeof(peer))) {
            require(WSAGetLastError() == WSAEWOULDBLOCK, lost);
            wait(true);
            int error, length = sizeof(error);
            require(!getsockopt(tcp.value, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &length) &&
                    !error, "Receiver is unreachable.");
        }
        SCHANNEL_CRED options{};
        options.dwVersion = SCHANNEL_CRED_VERSION;
        options.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
        options.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS |
                          SCH_CRED_DISABLE_RECONNECTS | SCH_USE_STRONG_CRYPTO;
        wchar_t package[] = UNISP_NAME_W;
        require(AcquireCredentialsHandleW(nullptr, package, SECPKG_CRED_OUTBOUND, nullptr, &options,
                                          nullptr, nullptr, &credential, nullptr) == SEC_E_OK, tlsError);
        acquired = true;
        deadline = GetTickCount64() + 5000;
        constexpr ULONG flags = ISC_REQ_CONFIDENTIALITY | ISC_REQ_REPLAY_DETECT | ISC_REQ_SEQUENCE_DETECT |
                                ISC_REQ_STREAM | ISC_REQ_MANUAL_CRED_VALIDATION;
        wchar_t target[] = L"npvm-receiver";
        std::array<char, 65536> output;
        for (;;) {
            SecBuffer in[2]{{used, SECBUFFER_TOKEN, input.data()}, {}};
            SecBuffer out{ULONG(output.size()), SECBUFFER_TOKEN, output.data()};
            SecBufferDesc request{SECBUFFER_VERSION, 2, in}, reply{SECBUFFER_VERSION, 1, &out};
            ULONG attributes = 0;
            auto status = InitializeSecurityContextW(&credential, initialized ? &context : nullptr, target, flags, 0,
                SECURITY_NATIVE_DREP, initialized ? &request : nullptr, 0, &context, &reply, &attributes, nullptr);
            if (status == SEC_E_INCOMPLETE_MESSAGE) { readMore(); continue; }
            require(status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED, tlsError);
            initialized = true;
            if (out.cbBuffer) sendAll(output.data(), out.cbBuffer);
            retainExtra(request);
            if (status == SEC_E_OK) break;
            if (!used) readMore();
        }
        PCCERT_CONTEXT cert = nullptr;
        require(QueryContextAttributesW(&context, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &cert) == SEC_E_OK &&
                cert, tlsError);
        BYTE sha[32];
        DWORD size = sizeof(sha);
        bool valid = CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr, cert->pbCertEncoded,
                                           cert->cbCertEncoded, sha, &size) && size == sizeof(sha);
        CertFreeCertificateContext(cert);
        for (size_t i = 0; valid && i < sizeof(sha); ++i)
            valid = secret.code[2*i] == hex[sha[i] >> 4] && secret.code[2*i+1] == hex[sha[i] & 15];
        require(valid, "Receiver certificate does not match the enrolled fingerprint.");
        require(QueryContextAttributesW(&context, SECPKG_ATTR_STREAM_SIZES, &sizes) == SEC_E_OK, tlsError);
        usable = true;
    }

    void exchange(const char *command, DWORD timeout, bool initial = false) {
        require(usable, lost);
        usable = false; // No STOP after a failed exchange: the next OK could be a late reply.
        deadline = GetTickCount64() + timeout;
        std::array<char, 1024> record{};
        require(sizes.cbHeader + sizes.cbTrailer + 96 <= record.size() && sizes.cbMaximumMessage >= 96 &&
                strlen(command) < 16, tlsError);
        char *body = record.data() + sizes.cbHeader;
        ULONG n = 0;
        if (initial) {
            memcpy(body, "NPVM/1 ", 7);
            n = 7;
            for (int i = 65; i < 129; ++i) body[n++] = char(secret.code[i]);
            SecureZeroMemory(secret.code, sizeof(secret.code));
            body[n++] = ' ';
        }
        while (*command) body[n++] = *command++;
        body[n++] = '\n';
        SecBuffer out[4]{{sizes.cbHeader, SECBUFFER_STREAM_HEADER, record.data()}, {n, SECBUFFER_DATA, body},
                         {sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, body + n}, {}};
        SecBufferDesc message{SECBUFFER_VERSION, 4, out};
        auto status = EncryptMessage(&context, 0, &message, 0);
        if (status != SEC_E_OK) SecureZeroMemory(record.data(), record.size());
        require(status == SEC_E_OK, tlsError);
        sendAll(record.data(), out[0].cbBuffer + out[1].cbBuffer + out[2].cbBuffer);
        size_t received = 0;
        while (received < 3) {
            if (!used) readMore();
            SecBuffer in[4]{{used, SECBUFFER_DATA, input.data()}, {}, {}, {}};
            SecBufferDesc response{SECBUFFER_VERSION, 4, in};
            status = DecryptMessage(&context, &response, 0, nullptr);
            if (status == SEC_E_INCOMPLETE_MESSAGE) { readMore(); continue; }
            require(status == SEC_E_OK, lost);
            for (const auto &buf : in) if (buf.BufferType == SECBUFFER_DATA && buf.cbBuffer) {
                require(buf.cbBuffer <= 3 - received && !memcmp(buf.pvBuffer, "OK\n" + received, buf.cbBuffer),
                        "Unexpected receiver reply.");
                received += buf.cbBuffer;
            }
            retainExtra(response);
        }
        usable = true;
    }
};

Receiver::Receiver(const Profile::Settings &s, HANDLE stop) : link(std::make_unique<Connection>(s, stop)) {}
Receiver::~Receiver() { close(); }
std::wstring Receiver::source() const {
    wchar_t address[INET_ADDRSTRLEN];
    require(InetNtopW(AF_INET, &link->local.sin_addr, address, ARRAYSIZE(address)), "Invalid sender address.");
    return address;
}
void Receiver::authenticate() { link->handshake(); }
void Receiver::check() { link->exchange("CHECK", 8000, true); }
void Receiver::pair(const std::string &pin) { link->exchange(("PAIR " + pin).c_str(), 60000, true); }
void Receiver::open() {
    link->exchange("OPEN", 8000, true);
    link->streaming = true;
}
int Receiver::keep() {
    using namespace std::chrono;
    auto start = steady_clock::now();
    link->exchange("KEEP", 4000);
    return int(duration_cast<microseconds>(steady_clock::now() - start).count());
}
bool Receiver::close() noexcept {
    bool ok = true;
    if (link && link->streaming && link->usable) {
        try { link->exchange("STOP", 6500); }
        catch (const Profile::Error &) { ok = false; }
    }
    link.reset();
    return ok;
}
