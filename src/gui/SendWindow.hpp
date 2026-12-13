#pragma once

#include "AppState.hpp"
#include "Window.hpp"
#include "config/Config.hpp"
#include "send/SendModel.hpp"

#include <optional>
#include <string>
#include <vector>

class SendWindow : public Window {
public:
    // Raw frame editor of one channel (no DBC needed).
    struct RawFrame {
        std::string              id   = "100";
        bool                     ext  = false;            // 29-bit identifier
        int                      type = 0;                // 0 = CAN 2.0, 1 = CAN FD, 2 = CAN FD + BRS
        std::string              data = "00 00 00 00 00 00 00 00";
        std::vector<std::string> history;                 // sent frames, newest first ("id#data" + type)
    };
    struct IfaceData {
        std::string              name;
        std::optional<SendModel> model;                   // empty: no DBC -> raw frames only
        bool                     fd = false;              // channel runs CAN FD
        RawFrame                 raw;
        // what the tab shows: the list, or (instead of it) the raw editor / one message
        bool                     open_raw = false;
        int                      open_msg = -1;
        std::vector<double>      values;                  // signal values of open_msg
    };

    SendWindow(const std::vector<InterfaceConfig>& iface_configs, AppState& state);

    const char* title() const override { return "Send"; }
    void render() override;

private:
    void open_message(IfaceData& iface, int msg_idx);
    void render_raw(IfaceData& iface);
    void render_list(int i, IfaceData& iface);       // "Raw frame" + the DBC messages; click = open
    void render_message(IfaceData& iface);           // signal values, Send once, Periodic as flow
    bool render_header(const std::string& title);    // title + home button (top right); true = home

    AppState&              state_;
    std::string            error_;
    std::vector<IfaceData> ifaces_;

    char                period_buf_[16]   = "100";
    std::string         info_;
};
