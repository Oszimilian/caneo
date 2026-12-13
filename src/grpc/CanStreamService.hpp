#pragma once

#include "action/Action.hpp"
#include "config/Config.hpp"
#include "frame/CanFrame.hpp"
#include "socket/BusStatus.hpp"
#include "can_stream.grpc.pb.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <vector>

class LogController;

class CanStreamService final : public caneo::CanStream::Service {
public:
    // Called from asio thread on every received frame.
    void broadcast(const CanFrame& frame);
    // Bus state / error of one of this server's channels (bus::set_listener, any thread); other names are ignored.
    void broadcast_bus(const std::string& iface, const bus::Status& status, const std::string& what);

    // Signal all active Subscribe() calls to exit (called before server shutdown).
    void shutdown();

    // Optional: called when a client sends a frame via the Send RPC.
    void set_send_fn(SendFn fn) { send_fn_ = std::move(fn); }
    // Frames with the fd flag (XCP on CAN FD): sent as CAN FD frames even with <= 8 bytes, brs = the frame's
    // bit rate switch flag (old clients always set it). Unset = send_fn.
    using FdSendFn = std::function<void(const std::string& iface, uint64_t id, const std::vector<uint8_t>& data, bool brs)>;
    void set_fd_send_fn(FdSendFn fn) { fd_send_fn_ = std::move(fn); }

    // Attach the server-side log controller so remote clients can start/stop it.
    void set_log_controller(LogController* lc) { log_controller_ = lc; }

    // Channels reported by ListInterfaces (the local SocketCAN interfaces caneo opened).
    void set_interfaces(const std::vector<InterfaceConfig>& interfaces);

    grpc::Status Subscribe(grpc::ServerContext* ctx,
                           const caneo::SubscribeRequest* req,
                           grpc::ServerWriter<caneo::RawCanFrame>* writer) override;

    grpc::Status Send(grpc::ServerContext* ctx,
                      const caneo::RawCanFrame* req,
                      caneo::SendResult* result) override;

    grpc::Status StartLog(grpc::ServerContext* ctx,
                          const caneo::LogControlRequest* req,
                          caneo::LogStatus* status) override;

    grpc::Status StopLog(grpc::ServerContext* ctx,
                         const caneo::LogControlRequest* req,
                         caneo::LogStatus* status) override;

    grpc::Status GetLogStatus(grpc::ServerContext* ctx,
                              const caneo::LogControlRequest* req,
                              caneo::LogStatus* status) override;

    grpc::Status ListInterfaces(grpc::ServerContext* ctx,
                                const caneo::ListInterfacesRequest* req,
                                caneo::InterfaceList* list) override;

    // Bit timing of one of its SocketCAN channels (CAP_NET_ADMIN needed, no password prompt).
    grpc::Status ConfigureInterface(grpc::ServerContext* ctx, const caneo::ConfigureRequest* req,
                                    caneo::ConfigureResult* result) override;
    // Only channels from set_interfaces(); no password prompt on the server (needs root / CAP_NET_ADMIN there).
    grpc::Status ResetInterfaces(grpc::ServerContext* ctx,
                                 const caneo::ResetRequest* req,
                                 caneo::ResetResult* result) override;

private:
    struct Subscriber {
        std::string                    interface_filter;
        std::queue<caneo::RawCanFrame> queue;
        std::mutex                     mutex;
        std::condition_variable        cv;
        std::atomic<bool>              done{false};
    };

    std::vector<std::shared_ptr<Subscriber>> subscribers_;
    std::mutex                               subs_mutex_;
    SendFn                                   send_fn_;
    FdSendFn                                 fd_send_fn_;
    LogController*                           log_controller_ = nullptr;
    std::vector<InterfaceConfig>             interfaces_;
    std::mutex                               interfaces_mutex_;
};
