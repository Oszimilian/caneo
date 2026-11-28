#pragma once

#include "FileBrowser.hpp"

#include <google/protobuf/descriptor.pb.h>

#include <format>
#include <memory>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

class AppState;
class ProtoSchema;

// Full-screen .proto editor (ETH > PROTO), the counterpart of the DBC editor: create / open / save .proto files.
//   Structure: messages (nested), enums, fields (label, type, name, number), enum values - edits rewrite the text
//   Text:      the file as text (comments are kept as long as only the text is edited)
// Every change is checked with the real protobuf compiler (imports from the file's directory); errors are listed below.
class ProtoEditor {
public:
    explicit ProtoEditor(AppState& state);
    ~ProtoEditor();

    void render();   // every frame in PROTO mode

    void open_file_dialog() { request(Browse::Open); }
    void open_path(const std::string& path);   // asks first when there are unsaved changes
    void render_history_items();

    friend std::ostream& operator<<(std::ostream& os, const ProtoEditor& ed);

private:
    enum class Browse { None, Open, SaveAs };

    // Selected element: a message (path of nested indices) or an enum (of the message at msg, or of the file).
    struct Sel {
        std::vector<int> msg;          // empty + enum_idx < 0: nothing / the file
        int              enum_idx = -1;
        bool operator==(const Sel&) const = default;
    };

    void request(Browse b) { browse_ = b; open_browser_ = true; }
    void render_toolbar();
    void render_tree();
    void render_tree_message(google::protobuf::DescriptorProto& m, std::vector<int> path);
    void render_file();
    void render_message(google::protobuf::DescriptorProto& m);
    void render_enum(google::protobuf::EnumDescriptorProto& e);
    void render_problems();
    void render_dialogs();

    google::protobuf::DescriptorProto*     message_at(const std::vector<int>& path);
    google::protobuf::EnumDescriptorProto* selected_enum();
    std::vector<std::string>               type_names() const;   // messages + enums of the file, for the type combo
    std::string                            selected_type();      // dotted name of the selected message / enum ("" = none)
    std::vector<std::string>               uses_of(const std::string& type) const;   // "Msg.field" that use the type
    void                                   delete_selected();

    void load(const std::string& path);
    void new_document();
    void save_to(const std::string& path);
    void remember(const std::string& path);
    void structure_changed();   // doc_ edited -> text_
    void text_changed();        // text_ edited -> doc_ (if it parses)
    void check();               // full compile (imports, types) -> problems_

    AppState&                             state_;
    std::string                           path_;     // empty = new file
    std::string                           text_;
    google::protobuf::FileDescriptorProto doc_;
    bool                                  doc_ok_ = true;      // doc_ matches text_
    std::string                           unsupported_;        // structure view disabled (text only)
    bool                                  dirty_ = false;
    std::vector<std::string>              problems_;
    std::shared_ptr<const ProtoSchema>    schema_;
    double                                check_due_ = -1.0;   // ImGui time of the pending check
    std::string                           status_;

    Sel  sel_;
    bool text_tab_ = false;
    int  sel_field_ = -1;

    FileBrowser browser_;
    Browse      browse_ = Browse::None;
    bool        open_browser_ = false;
    std::string pending_open_;        // waits for the "discard changes" answer
    bool        ask_discard_ = false;
    bool        pending_new_ = false;
    bool                     ask_delete_ = false;   // the selected type is still used: confirm first
    std::vector<std::string> delete_uses_;
};

template <>
struct std::formatter<ProtoEditor> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const ProtoEditor& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
