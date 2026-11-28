#include "ProtoEditor.hpp"

#include "AppState.hpp"
#include "GuiStyle.hpp"
#include "eth/ProtoSchema.hpp"
#include "eth/ProtoText.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace pb = google::protobuf;
using FDP    = pb::FieldDescriptorProto;

namespace {

const ImVec4 COL_ERROR = ImVec4(0.85f, 0.20f, 0.10f, 1.0f);
const ImVec4 COL_OK    = ImVec4(0.15f, 0.60f, 0.20f, 1.0f);

constexpr const char* NEW_FILE = R"(syntax = "proto3";

package caneo;

message Example {
  double value = 1;
}
)";

std::string short_type(const std::string& type_name)
{
    const auto dot = type_name.rfind('.');
    return dot == std::string::npos ? type_name : type_name.substr(dot + 1);
}

void collect_types(const pb::DescriptorProto& m, const std::string& prefix, std::vector<std::string>& out)
{
    if (m.options().map_entry()) return;
    const std::string name = prefix.empty() ? m.name() : prefix + "." + m.name();
    out.push_back(name);
    for (const auto& e : m.enum_type()) out.push_back(name + "." + e.name());
    for (const auto& n : m.nested_type()) collect_types(n, name, out);
}

// The map entry type of a map field, nullptr otherwise.
const pb::DescriptorProto* map_entry(const pb::DescriptorProto& msg, const FDP& f)
{
    if ((f.has_type() && f.type() != FDP::TYPE_MESSAGE) || f.label() != FDP::LABEL_REPEATED) return nullptr;
    for (const auto& n : msg.nested_type())
        if (n.name() == short_type(f.type_name()) && n.options().map_entry()) return &n;
    return nullptr;
}

std::string type_label(const FDP& f)
{
    return f.has_type_name() ? f.type_name() : proto_text::scalar_name(f.type());
}

}   // namespace

ProtoEditor::ProtoEditor(AppState& state) : state_(state) {}
ProtoEditor::~ProtoEditor() = default;

std::ostream& operator<<(std::ostream& os, const ProtoEditor& ed)
{
    return os << "ProtoEditor(" << (ed.path_.empty() ? "new" : ed.path_) << (ed.dirty_ ? ", modified" : "") << ")";
}

// ─── document ───────────────────────────────────────────────────────────────

void ProtoEditor::remember(const std::string& path)
{
    auto& hist = state_.config().eth.proto_history;
    std::erase(hist, path);
    hist.insert(hist.begin(), path);
    if (hist.size() > 20) hist.resize(20);
}

void ProtoEditor::load(const std::string& path)
{
    std::ifstream in(expand_path(path));
    if (!in) {
        status_ = "Cannot open " + path;
        return;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    path_  = path;
    text_  = ss.str();
    dirty_ = false;
    sel_   = {};
    text_changed();
    dirty_ = false;
    check();
    remember(path);
    status_ = "Opened " + path;
}

void ProtoEditor::new_document()
{
    path_ = {};
    text_ = NEW_FILE;
    sel_  = {};
    text_changed();
    dirty_ = false;
    check();
    status_ = "New file - Save as... to give it a name";
}

void ProtoEditor::save_to(const std::string& path)
{
    std::ofstream out(expand_path(path));
    if (!out || !(out << text_)) {
        status_ = "Cannot write " + path;
        return;
    }
    out.close();
    path_  = path;
    dirty_ = false;
    remember(path);
    check();
    status_ = problems_.empty() ? "Saved " + path : std::format("Saved {} ({} problem(s))", path, problems_.size());
}

void ProtoEditor::open_path(const std::string& path)
{
    if (dirty_) {
        pending_open_ = path;
        pending_new_  = false;
        ask_discard_  = true;
        return;
    }
    load(path);
}

void ProtoEditor::structure_changed()
{
    text_      = proto_text::print(doc_);
    dirty_     = true;
    check_due_ = ImGui::GetTime() + 0.3;
}

void ProtoEditor::text_changed()
{
    std::vector<std::string> errs;
    pb::FileDescriptorProto  parsed;
    doc_ok_ = proto_text::parse(text_, parsed, errs);
    if (doc_ok_) {
        doc_         = std::move(parsed);
        unsupported_ = proto_text::unsupported(doc_);
        if (!sel_.msg.empty() && !message_at(sel_.msg)) sel_ = {};
        if (sel_.enum_idx >= 0 && !selected_enum()) sel_ = {};
    }
    dirty_     = true;
    check_due_ = ImGui::GetCurrentContext() ? ImGui::GetTime() + 0.3 : 0.0;
}

void ProtoEditor::check()
{
    namespace fs = std::filesystem;
    const fs::path p = path_.empty() ? fs::current_path() / "unnamed.proto" : expand_path(path_);
    schema_    = ProtoSchema::load_text(p, text_);
    problems_  = schema_->errors();
    check_due_ = -1.0;
}

pb::DescriptorProto* ProtoEditor::message_at(const std::vector<int>& path)
{
    pb::DescriptorProto* m = nullptr;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const int k = path[i];
        if (i == 0) {
            if (k < 0 || k >= doc_.message_type_size()) return nullptr;
            m = doc_.mutable_message_type(k);
        } else {
            if (k < 0 || k >= m->nested_type_size()) return nullptr;
            m = m->mutable_nested_type(k);
        }
    }
    return m;
}

pb::EnumDescriptorProto* ProtoEditor::selected_enum()
{
    if (sel_.enum_idx < 0) return nullptr;
    if (sel_.msg.empty())
        return sel_.enum_idx < doc_.enum_type_size() ? doc_.mutable_enum_type(sel_.enum_idx) : nullptr;
    auto* m = message_at(sel_.msg);
    return m && sel_.enum_idx < m->enum_type_size() ? m->mutable_enum_type(sel_.enum_idx) : nullptr;
}

std::vector<std::string> ProtoEditor::type_names() const
{
    std::vector<std::string> out;
    for (const auto& e : doc_.enum_type()) out.push_back(e.name());
    for (const auto& m : doc_.message_type()) collect_types(m, {}, out);
    // types of imported files (from the last compile)
    if (schema_ && schema_->file())
        for (int i = 0; i < schema_->file()->dependency_count(); ++i) {
            const auto* dep = schema_->file()->dependency(i);
            for (int k = 0; k < dep->message_type_count(); ++k) out.push_back(dep->message_type(k)->full_name());
            for (int k = 0; k < dep->enum_type_count(); ++k) out.push_back(dep->enum_type(k)->full_name());
        }
    return out;
}

std::string ProtoEditor::selected_type()
{
    std::string name;
    const pb::DescriptorProto* m = nullptr;
    for (const int i : sel_.msg) {
        const auto& list = m ? m->nested_type() : doc_.message_type();
        if (i < 0 || i >= list.size()) return {};
        m    = &list[i];
        name = name.empty() ? m->name() : name + "." + m->name();
    }
    if (sel_.enum_idx >= 0) {
        const auto& list = m ? m->enum_type() : doc_.enum_type();
        if (sel_.enum_idx >= list.size()) return {};
        name = name.empty() ? list[sel_.enum_idx].name() : name + "." + list[sel_.enum_idx].name();
    }
    return name;
}

namespace {

// type_name as written (relative "Vec", "Outer.Vec", "pkg.Vec" or absolute ".pkg.Vec") refers to `type` (dotted name
// inside the file); scope resolution is approximated by the name suffix
bool refers_to(std::string type_name, const std::string& type)
{
    if (type_name.starts_with('.')) type_name.erase(0, 1);
    if (type_name == type) return true;
    if (type_name.ends_with("." + type)) return true;
    const auto dot = type.rfind('.');   // nested type used by its short name from inside its parent
    return dot != std::string::npos && type_name == type.substr(dot + 1);
}

void collect_uses(const pb::DescriptorProto& m, const std::string& prefix, const std::string& type,
                  std::vector<std::string>& out)
{
    const std::string name = prefix.empty() ? m.name() : prefix + "." + m.name();
    if (name == type || name.starts_with(type + ".")) return;   // the type itself / its own children go with it
    for (const auto& f : m.field()) {
        if (!f.has_type_name() || !refers_to(f.type_name(), type)) continue;
        // a map field refers through its entry type: report the map field of the parent instead
        out.push_back(m.options().map_entry() ? prefix + " (map)" : name + "." + f.name());
    }
    for (const auto& n : m.nested_type()) collect_uses(n, name, type, out);
}

}   // namespace

std::vector<std::string> ProtoEditor::uses_of(const std::string& type) const
{
    std::vector<std::string> out;
    if (type.empty()) return out;
    for (const auto& m : doc_.message_type()) collect_uses(m, {}, type, out);
    for (const auto& s : doc_.service())
        for (const auto& r : s.method())
            if (refers_to(r.input_type(), type) || refers_to(r.output_type(), type))
                out.push_back(s.name() + "." + r.name() + " (rpc)");
    return out;
}

void ProtoEditor::delete_selected()
{
    if (sel_.enum_idx >= 0) {
        auto* owner_enums = sel_.msg.empty() ? doc_.mutable_enum_type() : message_at(sel_.msg)->mutable_enum_type();
        owner_enums->DeleteSubrange(sel_.enum_idx, 1);
    } else if (sel_.msg.size() == 1) {
        doc_.mutable_message_type()->DeleteSubrange(sel_.msg[0], 1);
    } else if (auto* parent = message_at({sel_.msg.begin(), sel_.msg.end() - 1})) {
        parent->mutable_nested_type()->DeleteSubrange(sel_.msg.back(), 1);
    }
    sel_ = {};
    structure_changed();
}

// ─── rendering ──────────────────────────────────────────────────────────────

void ProtoEditor::render_history_items()
{
    const auto& hist = state_.config().eth.proto_history;
    if (hist.empty()) ImGui::TextDisabled("(none)");
    for (const auto& h : hist)
        if (ImGui::MenuItem(h.c_str())) open_path(h);
}

void ProtoEditor::render_toolbar()
{
    if (ImGui::Button("New")) {
        if (dirty_) { pending_new_ = true; pending_open_.clear(); ask_discard_ = true; }
        else        new_document();
    }
    ImGui::SameLine();
    if (ImGui::Button("Open...")) request(Browse::Open);
    ImGui::SameLine();
    ImGui::BeginDisabled(!dirty_ && !path_.empty());
    if (ImGui::Button("Save")) {
        if (path_.empty()) request(Browse::SaveAs);
        else               save_to(path_);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Save as...")) request(Browse::SaveAs);
    ImGui::SameLine();
    if (ImGui::Button("History")) ImGui::OpenPopup("##proto_hist");
    if (ImGui::BeginPopup("##proto_hist")) {
        render_history_items();
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(path_.empty() ? "(new file)" : path_.c_str());
    if (dirty_) {
        ImGui::SameLine(0, 0);
        ImGui::TextUnformatted(" *");
    }
    if (!status_.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("- %s", status_.c_str());
    }
}

void ProtoEditor::render_tree_message(pb::DescriptorProto& m, std::vector<int> path)
{
    if (m.options().map_entry()) return;
    const bool selected = sel_.msg == path && sel_.enum_idx < 0;
    const bool leaf     = m.nested_type_size() == 0 && m.enum_type_size() == 0;
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (selected) flags |= ImGuiTreeNodeFlags_Selected;
    if (leaf) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    ImGui::PushID(m.name().c_str());
    const bool open = ImGui::TreeNodeEx("##m", flags, "message %s", m.name().c_str());
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
        sel_       = {path, -1};
        sel_field_ = -1;
    }
    if (open && !leaf) {
        for (int i = 0; i < m.nested_type_size(); ++i) {
            auto p = path;
            p.push_back(i);
            render_tree_message(*m.mutable_nested_type(i), p);
        }
        for (int i = 0; i < m.enum_type_size(); ++i) {
            const bool es = sel_.msg == path && sel_.enum_idx == i;
            ImGui::TreeNodeEx(std::format("##e{}", i).c_str(),
                              ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                                  (es ? ImGuiTreeNodeFlags_Selected : 0),
                              "enum %s", m.enum_type(i).name().c_str());
            if (ImGui::IsItemClicked()) sel_ = {path, i};
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void ProtoEditor::render_tree()
{
    const bool structure = doc_ok_ && unsupported_.empty();
    ImGui::BeginDisabled(!structure);
    if (ImGui::Button("+ Message")) {
        auto* m = doc_.add_message_type();
        m->set_name(std::format("Message{}", doc_.message_type_size()));
        sel_ = {{doc_.message_type_size() - 1}, -1};
        structure_changed();
    }
    ImGui::SameLine();
    if (ImGui::Button("+ Enum")) {
        auto* e = doc_.add_enum_type();
        e->set_name(std::format("Enum{}", doc_.enum_type_size()));
        auto* v = e->add_value();
        v->set_name(std::format("ENUM{}_UNSPECIFIED", doc_.enum_type_size()));
        v->set_number(0);
        sel_ = {{}, doc_.enum_type_size() - 1};
        structure_changed();
    }
    ImGui::SameLine();
    const bool can_delete = !sel_.msg.empty() || sel_.enum_idx >= 0;
    ImGui::BeginDisabled(!can_delete);
    if (ImGui::Button("Delete")) {
        delete_uses_ = uses_of(selected_type());
        if (delete_uses_.empty()) delete_selected();
        else                      ask_delete_ = true;
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    ImGui::BeginChild("##tree", ImVec2(0, 0), ImGuiChildFlags_Border);
    if (ImGui::Selectable(std::format("file{}", doc_.package().empty() ? "" : " (" + doc_.package() + ")").c_str(),
                          sel_.msg.empty() && sel_.enum_idx < 0))
        sel_ = {};
    for (int i = 0; i < doc_.enum_type_size(); ++i)
        if (ImGui::Selectable(std::format("enum {}##fe{}", doc_.enum_type(i).name(), i).c_str(), sel_.msg.empty() && sel_.enum_idx == i))
            sel_ = {{}, i};
    for (int i = 0; i < doc_.message_type_size(); ++i) render_tree_message(*doc_.mutable_message_type(i), {i});
    for (const auto& s : doc_.service()) ImGui::TextDisabled("service %s", s.name().c_str());
    ImGui::EndChild();
}

void ProtoEditor::render_file()
{
    const float em = ImGui::GetFontSize();
    int syntax = doc_.syntax() == "proto3" ? 1 : 0;
    const char* syntaxes[] = {"proto2", "proto3"};
    ImGui::SetNextItemWidth(em * 8);
    if (ImGui::Combo("syntax", &syntax, syntaxes, 2)) {
        doc_.set_syntax(syntaxes[syntax]);
        structure_changed();
    }
    std::string pkg = doc_.package();
    ImGui::SetNextItemWidth(em * 16);
    if (ImGui::InputText("package", &pkg, ImGuiInputTextFlags_CharsNoBlank)) {
        doc_.set_package(pkg);
        structure_changed();
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Imports (edit in the Text tab):");
    if (doc_.dependency_size() == 0) ImGui::TextDisabled("  none");
    for (const auto& d : doc_.dependency()) ImGui::BulletText("%s", d.c_str());
    ImGui::Spacing();
    ImGui::TextDisabled("%d message(s), %d enum(s), %d service(s) at file level", doc_.message_type_size(), doc_.enum_type_size(),
                        doc_.service_size());
    ImGui::Spacing();
    ImGui::TextWrapped("Select a message or enum on the left to edit it. Structure edits rewrite the file: comments "
                       "are dropped (edit in the Text tab to keep them).");
}

void ProtoEditor::render_enum(pb::EnumDescriptorProto& e)
{
    const float em = ImGui::GetFontSize();
    std::string name = e.name();
    ImGui::SetNextItemWidth(em * 16);
    if (ImGui::InputText("enum name", &name, ImGuiInputTextFlags_CharsNoBlank)) {
        e.set_name(name);
        structure_changed();
    }
    if (ImGui::BeginTable("##values", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Number", ImGuiTableColumnFlags_WidthFixed, em * 6);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, em * 2);
        ImGui::TableHeadersRow();
        int remove = -1;
        for (int i = 0; i < e.value_size(); ++i) {
            auto& v = *e.mutable_value(i);
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            std::string vn = v.name();
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputText("##n", &vn, ImGuiInputTextFlags_CharsNoBlank)) { v.set_name(vn); structure_changed(); }
            ImGui::TableNextColumn();
            int num = v.number();
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputInt("##num", &num, 0)) { v.set_number(num); structure_changed(); }
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("x")) remove = i;
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (remove >= 0) {
            e.mutable_value()->DeleteSubrange(remove, 1);
            structure_changed();
        }
    }
    if (ImGui::Button("+ Value")) {
        int next = 0;
        for (const auto& v : e.value()) next = std::max(next, v.number() + 1);
        auto* v = e.add_value();
        v->set_name(std::format("{}_{}", e.name(), next));
        v->set_number(next);
        structure_changed();
    }
}

void ProtoEditor::render_message(pb::DescriptorProto& m)
{
    const float em     = ImGui::GetFontSize();
    const bool  proto3 = doc_.syntax() == "proto3";
    std::string name   = m.name();
    ImGui::SetNextItemWidth(em * 16);
    if (ImGui::InputText("message name", &name, ImGuiInputTextFlags_CharsNoBlank)) {
        m.set_name(name);
        structure_changed();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fields that use this type are not renamed automatically");

    const auto types = type_names();
    if (ImGui::BeginTable("##fields", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed, em * 6.5f);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, em * 12);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Number", ImGuiTableColumnFlags_WidthFixed, em * 5);
        ImGui::TableSetupColumn("Oneof", ImGuiTableColumnFlags_WidthFixed, em * 5);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, em * 4.5f);
        ImGui::TableHeadersRow();
        int remove = -1, move_up = -1, move_down = -1;
        for (int i = 0; i < m.field_size(); ++i) {
            auto& f = *m.mutable_field(i);
            ImGui::PushID(i);
            ImGui::TableNextRow();
            const auto* entry    = map_entry(m, f);
            const bool  in_oneof = f.has_oneof_index() && !f.proto3_optional();

            // label
            ImGui::TableNextColumn();
            if (entry || in_oneof) {
                ImGui::TextDisabled(entry ? "map" : "oneof");
            } else {
                std::string label = f.label() == FDP::LABEL_REPEATED ? "repeated"
                                  : f.label() == FDP::LABEL_REQUIRED ? "required"
                                  : (f.proto3_optional() || !proto3) ? "optional" : "";
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##label", label.empty() ? "-" : label.c_str())) {
                    const std::vector<std::string> labels = proto3 ? std::vector<std::string>{"", "optional", "repeated"}
                                                                   : std::vector<std::string>{"optional", "required", "repeated"};
                    for (const auto& l : labels)
                        if (ImGui::Selectable(l.empty() ? "-" : l.c_str(), l == label) && l != label) {
                            f.set_label(l == "repeated" ? FDP::LABEL_REPEATED : l == "required" ? FDP::LABEL_REQUIRED : FDP::LABEL_OPTIONAL);
                            // proto3 optional: a synthetic oneof "_<name>" is made by the parser when the text is read back
                            if (proto3 && l == "optional") {
                                f.set_proto3_optional(true);
                                auto* od = m.add_oneof_decl();
                                od->set_name("_" + f.name());
                                f.set_oneof_index(m.oneof_decl_size() - 1);
                            } else if (f.proto3_optional()) {
                                f.clear_proto3_optional();
                                f.clear_oneof_index();
                            }
                            structure_changed();
                        }
                    ImGui::EndCombo();
                }
            }

            // type
            ImGui::TableNextColumn();
            if (entry) {
                ImGui::TextDisabled("<%s, %s>", type_label(entry->field(0)).c_str(), type_label(entry->field(1)).c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("map field - edit the key / value types in the Text tab");
            } else {
                const std::string cur = type_label(f);
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##type", cur.c_str(), ImGuiComboFlags_HeightLarge)) {
                    for (const auto& s : proto_text::scalar_names())
                        if (ImGui::Selectable(s.c_str(), s == cur) && s != cur) {
                            FDP::Type t{};
                            proto_text::scalar_type(s, t);
                            f.clear_type_name();
                            f.set_type(t);
                            structure_changed();
                        }
                    if (!types.empty()) ImGui::Separator();
                    for (const auto& s : types)
                        if (ImGui::Selectable(s.c_str(), s == cur) && s != cur) {
                            f.clear_type();   // message or enum: resolved by the compiler
                            f.set_type_name(s);
                            structure_changed();
                        }
                    ImGui::EndCombo();
                }
            }

            // name / number
            ImGui::TableNextColumn();
            std::string fname = f.name();
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputText("##name", &fname, ImGuiInputTextFlags_CharsNoBlank)) {
                f.set_name(fname);
                structure_changed();
            }
            ImGui::TableNextColumn();
            int num = f.number();
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputInt("##num", &num, 0)) {
                f.set_number(std::max(1, num));
                structure_changed();
            }
            ImGui::TableNextColumn();
            if (in_oneof) ImGui::TextDisabled("%s", m.oneof_decl(f.oneof_index()).name().c_str());

            // actions
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(i == 0);
            if (ImGui::ArrowButton("##up", ImGuiDir_Up)) move_up = i;
            ImGui::EndDisabled();
            ImGui::SameLine(0, 2);
            ImGui::BeginDisabled(i + 1 == m.field_size());
            if (ImGui::ArrowButton("##down", ImGuiDir_Down)) move_down = i;
            ImGui::EndDisabled();
            ImGui::SameLine(0, 2);
            if (ImGui::SmallButton("x")) remove = i;
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (move_up > 0) {
            m.mutable_field()->SwapElements(move_up, move_up - 1);
            structure_changed();
        } else if (move_down >= 0) {
            m.mutable_field()->SwapElements(move_down, move_down + 1);
            structure_changed();
        } else if (remove >= 0) {
            // a map field takes its entry type along
            if (const auto* entry = map_entry(m, m.field(remove))) {
                const std::string en = entry->name();
                for (int k = 0; k < m.nested_type_size(); ++k)
                    if (m.nested_type(k).name() == en) { m.mutable_nested_type()->DeleteSubrange(k, 1); break; }
            }
            m.mutable_field()->DeleteSubrange(remove, 1);
            structure_changed();
        }
    }

    if (ImGui::Button("+ Field")) {
        int next = 1;
        for (const auto& f : m.field()) next = std::max(next, f.number() + 1);
        auto* f = m.add_field();
        f->set_name(std::format("field{}", next));
        f->set_number(next);
        f->set_type(FDP::TYPE_DOUBLE);
        f->set_label(FDP::LABEL_OPTIONAL);
        structure_changed();
    }
    ImGui::SameLine();
    if (ImGui::Button("+ Nested message")) {
        auto* n = m.add_nested_type();
        n->set_name(std::format("Inner{}", m.nested_type_size()));
        structure_changed();
    }
    ImGui::SameLine();
    if (ImGui::Button("+ Nested enum")) {
        auto* e = m.add_enum_type();
        e->set_name(std::format("Kind{}", m.enum_type_size()));
        auto* v = e->add_value();
        v->set_name(std::format("KIND{}_UNSPECIFIED", m.enum_type_size()));
        v->set_number(0);
        structure_changed();
    }
    ImGui::TextDisabled("oneof groups, maps, options, reserved: Text tab");
}

void ProtoEditor::render_problems()
{
    if (problems_.empty()) {
        ImGui::TextColored(COL_OK, "%s", check_due_ >= 0.0 ? "checking ..." : "no problems");
        if (schema_ && schema_->ok()) {
            ImGui::SameLine();
            ImGui::TextDisabled("- %zu message type(s)", schema_->message_names().size());
        }
        return;
    }
    ImGui::TextColored(COL_ERROR, "%zu problem(s):", problems_.size());
    for (const auto& p : problems_) ImGui::TextColored(COL_ERROR, "  %s", p.c_str());
}

void ProtoEditor::render_dialogs()
{
    if (open_browser_) {
        open_browser_ = false;
        namespace fs  = std::filesystem;
        const fs::path start = path_.empty() ? fs::path{} : expand_path(path_);
        if (browse_ == Browse::Open)        browser_.open("Open .proto", FileBrowser::Mode::Open, {".proto"}, start);
        else if (browse_ == Browse::SaveAs) browser_.open("Save .proto", FileBrowser::Mode::Save, {".proto"}, start);
    }
    if (const auto chosen = browser_.render()) {
        if (browse_ == Browse::Open)        open_path(chosen->string());
        else if (browse_ == Browse::SaveAs) save_to(chosen->string());
        browse_ = Browse::None;
    }

    if (ask_delete_) {
        ask_delete_ = false;
        ImGui::OpenPopup("Type still in use");
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Type still in use", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s is used by:", selected_type().c_str());
        for (const auto& u : delete_uses_) ImGui::BulletText("%s", u.c_str());
        ImGui::TextWrapped("Deleting it leaves these fields with an undefined type (\"... is not defined\").");
        const float em = ImGui::GetFontSize();
        if (ImGui::Button("Delete anyway", ImVec2(em * 8, 0))) {
            delete_selected();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(em * 6, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (ask_discard_) {
        ask_discard_ = false;
        ImGui::OpenPopup("Unsaved .proto changes");
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Unsaved .proto changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s has unsaved changes.", path_.empty() ? "The new file" : path_.c_str());
        const float em = ImGui::GetFontSize();
        if (ImGui::Button("Discard", ImVec2(em * 6, 0))) {
            dirty_ = false;
            if (pending_new_) new_document();
            else if (!pending_open_.empty()) load(pending_open_);
            pending_open_.clear();
            pending_new_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(em * 6, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            pending_open_.clear();
            pending_new_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void ProtoEditor::render()
{
    if (text_.empty() && path_.empty()) {
        const auto& hist = state_.config().eth.proto_history;
        if (!hist.empty() && std::filesystem::exists(expand_path(hist.front()))) load(hist.front());
        else new_document();
    }
    if (check_due_ >= 0.0 && ImGui::GetTime() >= check_due_) check();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoDocking;
    if (!ImGui::Begin("PROTO##full", nullptr, flags)) {
        ImGui::End();
        return;
    }
    const float em = ImGui::GetFontSize();
    render_toolbar();
    ImGui::Separator();

    const float problems_h = em * 1.4f * static_cast<float>(std::clamp<std::size_t>(problems_.size() + 1, 1, 6)) + em * 0.6f;
    const float body_h     = ImGui::GetContentRegionAvail().y - problems_h;

    ImGui::BeginChild("##left", ImVec2(em * 18, body_h));
    render_tree();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##right", ImVec2(0, body_h));
    if (ImGui::BeginTabBar("##proto_tabs")) {
        if (ImGui::BeginTabItem("Structure")) {
            text_tab_ = false;
            ImGui::BeginChild("##structure", ImVec2(0, 0));
            if (!doc_ok_) {
                ImGui::TextColored(COL_ERROR, "The text does not parse - fix it in the Text tab (see the problems below).");
            } else if (!unsupported_.empty()) {
                ImGui::TextWrapped("This file uses %s, which the structure view cannot write back. Edit it in the Text tab.",
                                   unsupported_.c_str());
            } else if (auto* e = selected_enum()) {
                render_enum(*e);
            } else if (auto* m = sel_.msg.empty() ? nullptr : message_at(sel_.msg)) {
                render_message(*m);
            } else {
                render_file();
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Text")) {
            text_tab_ = true;
            ImGui::PushFont(gui_style::mono_font());
            if (ImGui::InputTextMultiline("##text", &text_, ImVec2(-1, -1), ImGuiInputTextFlags_AllowTabInput))
                text_changed();
            ImGui::PopFont();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();

    ImGui::Separator();
    ImGui::BeginChild("##problems", ImVec2(0, 0));
    render_problems();
    ImGui::EndChild();

    render_dialogs();
    ImGui::End();
}
