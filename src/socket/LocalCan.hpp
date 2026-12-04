#pragma once

#include "LocalCanSocket.hpp"
#include "config/Config.hpp"

#include <boost/asio.hpp>
#include <memory>

// PCAN-Basic channel: config `pcan:`, or a pcan_* name on a build without SocketCAN.
bool uses_pcan(const InterfaceConfig& cfg);
// Vector XL channel: config `vector:`, or a Vector channel name (vn1630_<serial>_ch1 ...) on a build without SocketCAN.
bool uses_vector(const InterfaceConfig& cfg);

// Opens the local channel of `cfg`: PCAN-Basic, Vector XL or SocketCAN. Throws std::runtime_error.
std::unique_ptr<LocalCanSocket> open_local_can(boost::asio::io_context& io, const InterfaceConfig& cfg);
