#pragma once
#include "Profile.h"
#include <memory>

// One private NPVM/1 connection. Establish the route before starting the
// host, but only start the four-second request deadline after verification.
class Receiver {
    struct Connection;
    std::unique_ptr<Connection> link;
public:
    explicit Receiver(const Profile::Settings &settings, HANDLE stop = nullptr);
    ~Receiver();
    std::wstring source() const;
    void authenticate();
    void check();
    void pair(const std::string &pin);
    void open();
    int keep();
    bool close() noexcept;
};

bool enrollReceiver(HINSTANCE instance);
