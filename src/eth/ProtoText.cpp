#include "ProtoText.hpp"

#include <google/protobuf/compiler/parser.h>
#include <google/protobuf/io/tokenizer.h>
#include <google/protobuf/io/zero_copy_stream_impl_lite.h>

#include <algorithm>
#include <format>
#include <map>
#include <sstream>

namespace pb = google::protobuf;
using FDP    = pb::FieldDescriptorProto;

namespace proto_text {

namespace {

struct Collector : pb::io::ErrorCollector {
    std::vector<std::string>* out = nullptr;
    void AddError(int line, int column, const std::string& message) override
    {
        out->push_back(std::format("{}:{}: {}", line + 1, column + 1, message));
    }
    void AddWarning(int, int, const std::string&) override {}
};

const std::pair<FDP::Type, const char*> SCALARS[] = {
    {FDP::TYPE_DOUBLE, "double"},     {FDP::TYPE_FLOAT, "float"},       {FDP::TYPE_INT32, "int32"},
    {FDP::TYPE_INT64, "int64"},       {FDP::TYPE_UINT32, "uint32"},     {FDP::TYPE_UINT64, "uint64"},
    {FDP::TYPE_SINT32, "sint32"},     {FDP::TYPE_SINT64, "sint64"},     {FDP::TYPE_FIXED32, "fixed32"},
    {FDP::TYPE_FIXED64, "fixed64"},   {FDP::TYPE_SFIXED32, "sfixed32"}, {FDP::TYPE_SFIXED64, "sfixed64"},
    {FDP::TYPE_BOOL, "bool"},         {FDP::TYPE_STRING, "string"},     {FDP::TYPE_BYTES, "bytes"},
};

std::string quote(const std::string& s)
{
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        if (c == '\n') { out += "\\n"; continue; }
        out += c;
    }
    return out + "\"";
}

std::string uninterpreted(const pb::UninterpretedOption& o)
{
    std::string name;
    for (const auto& part : o.name()) {
        if (!name.empty()) name += ".";
        name += part.is_extension() ? "(" + part.name_part() + ")" : part.name_part();
    }
    std::string value;
    if (o.has_identifier_value())       value = o.identifier_value();
    else if (o.has_positive_int_value()) value = std::to_string(o.positive_int_value());
    else if (o.has_negative_int_value()) value = std::to_string(o.negative_int_value());
    else if (o.has_double_value())       value = std::format("{}", o.double_value());
    else if (o.has_string_value())       value = quote(o.string_value());
    else if (o.has_aggregate_value())    value = "{ " + o.aggregate_value() + " }";
    return name + " = " + value;
}

// "name = value" of every option set in an *Options message (built-in ones by reflection, custom ones as parsed).
std::vector<std::string> options(const pb::Message& opts, const std::vector<std::string>& skip = {})
{
    std::vector<std::string> out;
    const auto* r = opts.GetReflection();
    std::vector<const pb::FieldDescriptor*> fields;
    r->ListFields(opts, &fields);
    for (const auto* f : fields) {
        if (f->name() == "uninterpreted_option" || std::ranges::contains(skip, f->name()) || f->is_repeated()) continue;
        std::string v;
        switch (f->cpp_type()) {
        case pb::FieldDescriptor::CPPTYPE_BOOL:   v = r->GetBool(opts, f) ? "true" : "false"; break;
        case pb::FieldDescriptor::CPPTYPE_INT32:  v = std::to_string(r->GetInt32(opts, f)); break;
        case pb::FieldDescriptor::CPPTYPE_INT64:  v = std::to_string(r->GetInt64(opts, f)); break;
        case pb::FieldDescriptor::CPPTYPE_UINT32: v = std::to_string(r->GetUInt32(opts, f)); break;
        case pb::FieldDescriptor::CPPTYPE_UINT64: v = std::to_string(r->GetUInt64(opts, f)); break;
        case pb::FieldDescriptor::CPPTYPE_DOUBLE: v = std::format("{}", r->GetDouble(opts, f)); break;
        case pb::FieldDescriptor::CPPTYPE_FLOAT:  v = std::format("{}", r->GetFloat(opts, f)); break;
        case pb::FieldDescriptor::CPPTYPE_STRING: v = quote(r->GetString(opts, f)); break;
        case pb::FieldDescriptor::CPPTYPE_ENUM:   v = r->GetEnum(opts, f)->name(); break;
        default: continue;
        }
        out.push_back(f->name() + " = " + v);
    }
    if (const auto* uf = opts.GetDescriptor()->FindFieldByName("uninterpreted_option"))
        for (int i = 0; i < r->FieldSize(opts, uf); ++i)
            out.push_back(uninterpreted(static_cast<const pb::UninterpretedOption&>(r->GetRepeatedMessage(opts, uf, i))));
    return out;
}

void option_lines(std::ostringstream& os, const pb::Message& opts, const std::string& ind)
{
    for (const auto& o : options(opts)) os << ind << "option " << o << ";\n";
}

std::string reserved(const auto& ranges, const auto& names, bool enum_ranges)
{
    std::string out;
    std::string list;
    for (const auto& r : ranges) {
        const int end = enum_ranges ? r.end() : r.end() - 1;   // message ranges are exclusive, enum ranges inclusive
        if (!list.empty()) list += ", ";
        list += r.start() == end ? std::to_string(r.start())
                                 : std::format("{} to {}", r.start(), end == 536870911 || end == 2147483647 ? std::string("max") : std::to_string(end));
    }
    if (!list.empty()) out += "reserved " + list + ";\n";
    std::string nl;
    for (const auto& n : names) nl += (nl.empty() ? "" : ", ") + quote(n);
    if (!nl.empty()) out += "reserved " + nl + ";\n";
    return out;
}

const pb::DescriptorProto* map_entry(const pb::DescriptorProto& msg, const FDP& f)
{
    // the parser leaves `type` unset for named types
    if ((f.has_type() && f.type() != FDP::TYPE_MESSAGE) || f.label() != FDP::LABEL_REPEATED) return nullptr;
    const std::string tn = f.type_name().substr(f.type_name().rfind('.') == std::string::npos ? 0 : f.type_name().rfind('.') + 1);
    for (const auto& n : msg.nested_type())
        if (n.name() == tn && n.options().map_entry()) return &n;
    return nullptr;
}

std::string type_of(const FDP& f)
{
    if (f.has_type_name()) return f.type_name();
    return scalar_name(f.type());
}

void print_enum(std::ostringstream& os, const pb::EnumDescriptorProto& e, const std::string& ind)
{
    os << ind << "enum " << e.name() << " {\n";
    option_lines(os, e.options(), ind + "  ");
    for (const auto& v : e.value()) {
        os << ind << "  " << v.name() << " = " << v.number();
        if (const auto o = options(v.options()); !o.empty()) {
            os << " [";
            for (std::size_t i = 0; i < o.size(); ++i) os << (i ? ", " : "") << o[i];
            os << "]";
        }
        os << ";\n";
    }
    if (const auto r = reserved(e.reserved_range(), e.reserved_name(), true); !r.empty()) {
        std::istringstream lines(r);
        for (std::string l; std::getline(lines, l);) os << ind << "  " << l << "\n";
    }
    os << ind << "}\n";
}

void print_field(std::ostringstream& os, const pb::DescriptorProto& msg, const FDP& f, const std::string& ind, bool proto3,
                 bool in_oneof)
{
    os << ind;
    if (const auto* entry = map_entry(msg, f)) {
        os << "map<" << type_of(entry->field(0)) << ", " << type_of(entry->field(1)) << "> ";
    } else {
        if (!in_oneof) {
            if (f.label() == FDP::LABEL_REPEATED) os << "repeated ";
            else if (f.label() == FDP::LABEL_REQUIRED) os << "required ";
            else if (f.proto3_optional() || (!proto3 && f.label() == FDP::LABEL_OPTIONAL)) os << "optional ";
        }
        os << type_of(f) << " ";
    }
    os << f.name() << " = " << f.number();
    std::vector<std::string> opts;
    if (f.has_default_value())
        opts.push_back("default = " + (f.type() == FDP::TYPE_STRING || f.type() == FDP::TYPE_BYTES ? quote(f.default_value()) : f.default_value()));
    if (f.has_json_name()) opts.push_back("json_name = " + quote(f.json_name()));
    for (auto& o : options(f.options())) opts.push_back(std::move(o));
    if (!opts.empty()) {
        os << " [";
        for (std::size_t i = 0; i < opts.size(); ++i) os << (i ? ", " : "") << opts[i];
        os << "]";
    }
    os << ";\n";
}

void print_message(std::ostringstream& os, const pb::DescriptorProto& m, const std::string& ind, bool proto3)
{
    os << ind << "message " << m.name() << " {\n";
    const std::string in = ind + "  ";
    option_lines(os, m.options(), in);
    for (const auto& n : m.nested_type())
        if (!n.options().map_entry()) print_message(os, n, in, proto3);
    for (const auto& e : m.enum_type()) print_enum(os, e, in);

    // oneofs that only exist for proto3 "optional" fields are not printed
    std::vector<bool> synthetic(static_cast<std::size_t>(m.oneof_decl_size()), true);
    for (const auto& f : m.field())
        if (f.has_oneof_index() && !f.proto3_optional()) synthetic[static_cast<std::size_t>(f.oneof_index())] = false;
    std::vector<bool> printed(synthetic.size(), false);
    for (const auto& f : m.field()) {
        if (f.has_oneof_index() && !synthetic[static_cast<std::size_t>(f.oneof_index())]) {
            const auto oi = static_cast<std::size_t>(f.oneof_index());
            if (printed[oi]) continue;
            printed[oi] = true;
            const auto& od = m.oneof_decl(static_cast<int>(oi));
            os << in << "oneof " << od.name() << " {\n";
            option_lines(os, od.options(), in + "  ");
            for (const auto& g : m.field())
                if (g.has_oneof_index() && static_cast<std::size_t>(g.oneof_index()) == oi) print_field(os, m, g, in + "  ", proto3, true);
            os << in << "}\n";
            continue;
        }
        print_field(os, m, f, in, proto3, false);
    }
    if (const auto r = reserved(m.reserved_range(), m.reserved_name(), false); !r.empty()) {
        std::istringstream lines(r);
        for (std::string l; std::getline(lines, l);) os << in << l << "\n";
    }
    os << ind << "}\n";
}

std::string unsupported_in(const pb::DescriptorProto& m)
{
    if (m.extension_size()) return "extend inside message " + m.name();
    if (m.extension_range_size()) return "extensions range in message " + m.name();
    for (const auto& f : m.field())
        if (f.type() == FDP::TYPE_GROUP) return "group in message " + m.name();
    for (const auto& n : m.nested_type())
        if (auto u = unsupported_in(n); !u.empty()) return u;
    return {};
}

}   // namespace

const char* scalar_name(FDP::Type t)
{
    for (const auto& [type, name] : SCALARS)
        if (type == t) return name;
    return "";
}

const std::vector<std::string>& scalar_names()
{
    static const std::vector<std::string> names = [] {
        std::vector<std::string> v;
        for (const auto& [t, n] : SCALARS) v.emplace_back(n);
        return v;
    }();
    return names;
}

bool scalar_type(const std::string& name, FDP::Type& out)
{
    for (const auto& [t, n] : SCALARS)
        if (name == n) { out = t; return true; }
    return false;
}

bool parse(const std::string& text, pb::FileDescriptorProto& out, std::vector<std::string>& errors)
{
    Collector collector;
    collector.out = &errors;
    pb::io::ArrayInputStream in(text.data(), static_cast<int>(text.size()));
    pb::io::Tokenizer        tok(&in, &collector);
    pb::compiler::Parser     parser;
    parser.RecordErrorsTo(&collector);
    out.Clear();
    const bool ok = parser.Parse(&tok, &out);
    out.clear_source_code_info();   // positions in the text: not part of the content
    return ok && errors.empty();
}

std::string print(const pb::FileDescriptorProto& f)
{
    std::ostringstream os;
    const bool proto3 = f.syntax() == "proto3";
    os << "syntax = \"" << (f.syntax().empty() ? "proto2" : f.syntax()) << "\";\n";
    if (!f.package().empty()) os << "\npackage " << f.package() << ";\n";
    if (f.dependency_size()) os << "\n";
    for (int i = 0; i < f.dependency_size(); ++i) {
        const bool pub  = std::ranges::contains(f.public_dependency(), i);
        const bool weak = std::ranges::contains(f.weak_dependency(), i);
        os << "import " << (pub ? "public " : weak ? "weak " : "") << quote(f.dependency(i)) << ";\n";
    }
    if (const auto o = options(f.options()); !o.empty()) {
        os << "\n";
        for (const auto& l : o) os << "option " << l << ";\n";
    }
    for (const auto& e : f.enum_type()) {
        os << "\n";
        print_enum(os, e, "");
    }
    for (const auto& m : f.message_type()) {
        os << "\n";
        print_message(os, m, "", proto3);
    }
    for (const auto& s : f.service()) {
        os << "\nservice " << s.name() << " {\n";
        option_lines(os, s.options(), "  ");
        for (const auto& m : s.method()) {
            os << "  rpc " << m.name() << "(" << (m.client_streaming() ? "stream " : "") << m.input_type() << ") returns ("
               << (m.server_streaming() ? "stream " : "") << m.output_type() << ")";
            if (const auto o = options(m.options()); !o.empty()) {
                os << " {\n";
                for (const auto& l : o) os << "    option " << l << ";\n";
                os << "  }\n";
            } else {
                os << ";\n";
            }
        }
        os << "}\n";
    }
    return os.str();
}

std::string unsupported(const pb::FileDescriptorProto& f)
{
    if (f.extension_size()) return "extend";
    for (const auto& m : f.message_type())
        if (auto u = unsupported_in(m); !u.empty()) return u;
    return {};
}

}   // namespace proto_text
