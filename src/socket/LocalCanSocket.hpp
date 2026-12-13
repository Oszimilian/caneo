#pragma once

#include "Socket.hpp"

#include <cstdint>
#include <vector>

// A CAN channel on this machine that can also transmit: SocketCAN (Linux) or PCAN-Basic (Windows).
class LocalCanSocket : public Socket {
public:
    // Frames with more than 8 bytes (or fd = true) go out as CAN FD frames, if the channel runs CAN FD;
    // brs = bit rate switch for them (false: the whole FD frame at the nominal bit rate).
    virtual void send(uint64_t id, const std::vector<uint8_t>& data, bool fd = false, bool brs = true) = 0;
};
