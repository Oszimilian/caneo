#include "ProtoValue.hpp"

#include <sol/sol.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>

namespace pb = google::protobuf;
using FD = pb::FieldDescriptor;

namespace proto_value {

namespace {

constexpr int MAX_DEPTH = 12;

// Number of one (repeated: element i) scalar field; false for strings / bytes / messages.
bool number(const pb::Message& m, const FD* f, int i, double& v)
{
    const auto* r = m.GetReflection();
    const bool  rep = f->is_repeated();
    switch (f->cpp_type()) {
    case FD::CPPTYPE_INT32:  v = rep ? r->GetRepeatedInt32(m, f, i)  : r->GetInt32(m, f); return true;
    case FD::CPPTYPE_INT64:  v = static_cast<double>(rep ? r->GetRepeatedInt64(m, f, i) : r->GetInt64(m, f)); return true;
    case FD::CPPTYPE_UINT32: v = rep ? r->GetRepeatedUInt32(m, f, i) : r->GetUInt32(m, f); return true;
    case FD::CPPTYPE_UINT64: v = static_cast<double>(rep ? r->GetRepeatedUInt64(m, f, i) : r->GetUInt64(m, f)); return true;
    case FD::CPPTYPE_DOUBLE: v = rep ? r->GetRepeatedDouble(m, f, i) : r->GetDouble(m, f); return true;
    case FD::CPPTYPE_FLOAT:  v = rep ? r->GetRepeatedFloat(m, f, i)  : r->GetFloat(m, f); return true;
    case FD::CPPTYPE_BOOL:   v = (rep ? r->GetRepeatedBool(m, f, i)  : r->GetBool(m, f)) ? 1.0 : 0.0; return true;
    case FD::CPPTYPE_ENUM:   v = rep ? r->GetRepeatedEnumValue(m, f, i) : r->GetEnumValue(m, f); return true;
    default: return false;
    }
}

// Key of a map entry as text ("[kp]", "[3]").
std::string map_key(const pb::Message& entry)
{
    const auto* kf = entry.GetDescriptor()->map_key();
    const auto* r  = entry.GetReflection();
    if (kf->cpp_type() == FD::CPPTYPE_STRING) return r->GetString(entry, kf);
    double v = 0;
    number(entry, kf, 0, v);
    return std::format("{}", v);
}

void flatten_into(const pb::Message& m, std::vector<DecodedSignal>& out, const std::string& prefix, int max_rep, int depth)
{
    if (depth > MAX_DEPTH) return;
    const auto* d = m.GetDescriptor();
    const auto* r = m.GetReflection();
    for (int fi = 0; fi < d->field_count(); ++fi) {
        const FD*         f    = d->field(fi);
        const std::string name = prefix.empty() ? f->name() : prefix + "." + f->name();
        if (f->is_map()) {
            const int n = std::min(r->FieldSize(m, f), max_rep);
            for (int i = 0; i < n; ++i) {
                const auto& e  = r->GetRepeatedMessage(m, f, i);
                const auto* vf = e.GetDescriptor()->map_value();
                const std::string key = name + "[" + map_key(e) + "]";
                double v = 0;
                if (vf->cpp_type() == FD::CPPTYPE_MESSAGE)
                    flatten_into(e.GetReflection()->GetMessage(e, vf), out, key, max_rep, depth + 1);
                else if (number(e, vf, 0, v))
                    out.push_back({key, v, {}});
            }
        } else if (f->is_repeated()) {
            const int n = std::min(r->FieldSize(m, f), max_rep);
            for (int i = 0; i < n; ++i) {
                const std::string el = std::format("{}[{}]", name, i);
                double v = 0;
                if (f->cpp_type() == FD::CPPTYPE_MESSAGE)
                    flatten_into(r->GetRepeatedMessage(m, f, i), out, el, max_rep, depth + 1);
                else if (number(m, f, i, v))
                    out.push_back({el, v, {}});
            }
        } else if (f->cpp_type() == FD::CPPTYPE_MESSAGE) {
            // unset sub-messages too (their defaults), so a series does not appear and disappear
            if (r->HasField(m, f) || depth < 3)
                flatten_into(r->GetMessage(m, f), out, name, max_rep, depth + 1);
        } else {
            double v = 0;
            if (number(m, f, 0, v)) out.push_back({name, v, {}});
        }
    }
}

void paths_into(const pb::Descriptor* d, std::vector<std::string>& out, const std::string& prefix, int shown,
                std::vector<const pb::Descriptor*>& stack)
{
    if (std::ranges::find(stack, d) != stack.end() || static_cast<int>(stack.size()) > MAX_DEPTH) return;
    stack.push_back(d);
    for (int fi = 0; fi < d->field_count(); ++fi) {
        const FD*         f    = d->field(fi);
        const std::string name = prefix.empty() ? f->name() : prefix + "." + f->name();
        const bool        msg  = f->cpp_type() == FD::CPPTYPE_MESSAGE;
        const bool        text = f->cpp_type() == FD::CPPTYPE_STRING;
        if (f->is_map()) {
            const auto* vf = f->message_type()->map_value();
            if (vf->cpp_type() == FD::CPPTYPE_MESSAGE) paths_into(vf->message_type(), out, name + "[<key>]", shown, stack);
            else if (vf->cpp_type() != FD::CPPTYPE_STRING) out.push_back(name + "[<key>]");
        } else if (f->is_repeated()) {
            for (int i = 0; i < shown; ++i) {
                const std::string el = std::format("{}[{}]", name, i);
                if (msg) paths_into(f->message_type(), out, el, shown, stack);
                else if (!text) out.push_back(el);
            }
        } else if (msg) {
            paths_into(f->message_type(), out, name, shown, stack);
        } else if (!text) {
            out.push_back(name);
        }
    }
    stack.pop_back();
}

sol::object scalar_to_lua(sol::state_view lua, const pb::Message& m, const FD* f, int i)
{
    const auto* r   = m.GetReflection();
    const bool  rep = i >= 0;
    switch (f->cpp_type()) {
    case FD::CPPTYPE_INT32:  return sol::make_object(lua, rep ? r->GetRepeatedInt32(m, f, i)  : r->GetInt32(m, f));
    case FD::CPPTYPE_INT64:  return sol::make_object(lua, static_cast<lua_Integer>(rep ? r->GetRepeatedInt64(m, f, i) : r->GetInt64(m, f)));
    case FD::CPPTYPE_UINT32: return sol::make_object(lua, static_cast<lua_Integer>(rep ? r->GetRepeatedUInt32(m, f, i) : r->GetUInt32(m, f)));
    case FD::CPPTYPE_UINT64: return sol::make_object(lua, static_cast<lua_Integer>(rep ? r->GetRepeatedUInt64(m, f, i) : r->GetUInt64(m, f)));
    case FD::CPPTYPE_DOUBLE: return sol::make_object(lua, rep ? r->GetRepeatedDouble(m, f, i) : r->GetDouble(m, f));
    case FD::CPPTYPE_FLOAT:  return sol::make_object(lua, static_cast<double>(rep ? r->GetRepeatedFloat(m, f, i) : r->GetFloat(m, f)));
    case FD::CPPTYPE_BOOL:   return sol::make_object(lua, rep ? r->GetRepeatedBool(m, f, i) : r->GetBool(m, f));
    case FD::CPPTYPE_ENUM:   return sol::make_object(lua, rep ? r->GetRepeatedEnumValue(m, f, i) : r->GetEnumValue(m, f));
    case FD::CPPTYPE_STRING: return sol::make_object(lua, rep ? r->GetRepeatedString(m, f, i) : r->GetString(m, f));
    case FD::CPPTYPE_MESSAGE: return to_lua(lua, rep ? r->GetRepeatedMessage(m, f, i) : r->GetMessage(m, f));
    }
    return sol::lua_nil;
}

// Sets (repeated: adds) one scalar / message value. Returns an error text.
std::string set_value(pb::Message& m, const FD* f, const sol::object& v, const std::string& where)
{
    const auto* r   = m.GetReflection();
    const bool  rep = f->is_repeated();
    const auto  num = [&](double& out) -> bool {
        if (v.get_type() == sol::type::number)  { out = v.as<double>(); return true; }
        if (v.get_type() == sol::type::boolean) { out = v.as<bool>() ? 1.0 : 0.0; return true; }
        return false;
    };
    double x = 0;
    switch (f->cpp_type()) {
    case FD::CPPTYPE_MESSAGE: {
        pb::Message* sub = rep ? r->AddMessage(&m, f) : r->MutableMessage(&m, f);
        return from_lua(v, *sub);
    }
    case FD::CPPTYPE_STRING: {
        if (v.get_type() != sol::type::string && v.get_type() != sol::type::number)
            return where + ": string expected";
        const std::string s = v.as<std::string>();
        rep ? r->AddString(&m, f, s) : r->SetString(&m, f, s);
        return {};
    }
    case FD::CPPTYPE_ENUM: {
        int value = 0;
        if (v.get_type() == sol::type::string) {
            const auto* ev = f->enum_type()->FindValueByName(v.as<std::string>());
            if (!ev) return std::format("{}: no enum value '{}' in {}", where, v.as<std::string>(), f->enum_type()->name());
            value = ev->number();
        } else if (num(x)) {
            value = static_cast<int>(std::lround(x));
        } else {
            return where + ": enum name or number expected";
        }
        rep ? r->AddEnumValue(&m, f, value) : r->SetEnumValue(&m, f, value);
        return {};
    }
    default: break;
    }
    if (!num(x)) return where + ": number expected";
    switch (f->cpp_type()) {
    case FD::CPPTYPE_INT32:  { const auto y = static_cast<int32_t>(std::llround(x));  rep ? r->AddInt32(&m, f, y)  : r->SetInt32(&m, f, y);  break; }
    case FD::CPPTYPE_INT64:  { const auto y = static_cast<int64_t>(std::llround(x));  rep ? r->AddInt64(&m, f, y)  : r->SetInt64(&m, f, y);  break; }
    case FD::CPPTYPE_UINT32: { const auto y = static_cast<uint32_t>(std::llround(x)); rep ? r->AddUInt32(&m, f, y) : r->SetUInt32(&m, f, y); break; }
    case FD::CPPTYPE_UINT64: { const auto y = static_cast<uint64_t>(std::llround(x)); rep ? r->AddUInt64(&m, f, y) : r->SetUInt64(&m, f, y); break; }
    case FD::CPPTYPE_DOUBLE: rep ? r->AddDouble(&m, f, x) : r->SetDouble(&m, f, x); break;
    case FD::CPPTYPE_FLOAT:  rep ? r->AddFloat(&m, f, static_cast<float>(x)) : r->SetFloat(&m, f, static_cast<float>(x)); break;
    case FD::CPPTYPE_BOOL:   rep ? r->AddBool(&m, f, x != 0.0) : r->SetBool(&m, f, x != 0.0); break;
    default: break;
    }
    return {};
}

// Writes a number into a singular field or a repeated element (index >= 0).
std::string set_number(pb::Message& m, const FD* f, int index, double x)
{
    const auto* r   = m.GetReflection();
    const bool  rep = index >= 0;
    if (rep) {   // grow the list with defaults up to index
        while (r->FieldSize(m, f) <= index) {
            switch (f->cpp_type()) {
            case FD::CPPTYPE_INT32:  r->AddInt32(&m, f, 0); break;
            case FD::CPPTYPE_INT64:  r->AddInt64(&m, f, 0); break;
            case FD::CPPTYPE_UINT32: r->AddUInt32(&m, f, 0); break;
            case FD::CPPTYPE_UINT64: r->AddUInt64(&m, f, 0); break;
            case FD::CPPTYPE_DOUBLE: r->AddDouble(&m, f, 0); break;
            case FD::CPPTYPE_FLOAT:  r->AddFloat(&m, f, 0); break;
            case FD::CPPTYPE_BOOL:   r->AddBool(&m, f, false); break;
            case FD::CPPTYPE_ENUM:   r->AddEnumValue(&m, f, 0); break;
            default: return f->name() + ": not a number field";
            }
        }
    }
    switch (f->cpp_type()) {
    case FD::CPPTYPE_INT32:  { const auto y = static_cast<int32_t>(std::llround(x));  rep ? r->SetRepeatedInt32(&m, f, index, y)  : r->SetInt32(&m, f, y);  break; }
    case FD::CPPTYPE_INT64:  { const auto y = static_cast<int64_t>(std::llround(x));  rep ? r->SetRepeatedInt64(&m, f, index, y)  : r->SetInt64(&m, f, y);  break; }
    case FD::CPPTYPE_UINT32: { const auto y = static_cast<uint32_t>(std::llround(x)); rep ? r->SetRepeatedUInt32(&m, f, index, y) : r->SetUInt32(&m, f, y); break; }
    case FD::CPPTYPE_UINT64: { const auto y = static_cast<uint64_t>(std::llround(x)); rep ? r->SetRepeatedUInt64(&m, f, index, y) : r->SetUInt64(&m, f, y); break; }
    case FD::CPPTYPE_DOUBLE: rep ? r->SetRepeatedDouble(&m, f, index, x) : r->SetDouble(&m, f, x); break;
    case FD::CPPTYPE_FLOAT:  rep ? r->SetRepeatedFloat(&m, f, index, static_cast<float>(x)) : r->SetFloat(&m, f, static_cast<float>(x)); break;
    case FD::CPPTYPE_BOOL:   rep ? r->SetRepeatedBool(&m, f, index, x != 0.0) : r->SetBool(&m, f, x != 0.0); break;
    case FD::CPPTYPE_ENUM: {
        const int y = static_cast<int>(std::lround(x));
        rep ? r->SetRepeatedEnumValue(&m, f, index, y) : r->SetEnumValue(&m, f, y);
        break;
    }
    default: return f->name() + ": not a number field";
    }
    return {};
}

}   // namespace

std::string set_path(pb::Message& m, const std::string& path, double value)
{
    // first segment: name, optional [index / key]
    const auto dot     = path.find('.');
    const auto bracket = path.find('[');
    const bool has_idx = bracket != std::string::npos && (dot == std::string::npos || bracket < dot);
    const std::string name = path.substr(0, has_idx ? bracket : dot);
    std::string       key;
    std::size_t       next = dot;   // start of the rest after '.'
    if (has_idx) {
        const auto close = path.find(']', bracket);
        if (close == std::string::npos) return path + ": missing ]";
        key  = path.substr(bracket + 1, close - bracket - 1);
        next = close + 1 < path.size() && path[close + 1] == '.' ? close + 1 : std::string::npos;
        if (close + 1 < path.size() && path[close + 1] != '.') return path + ": unexpected text after ]";
    }
    const std::string rest = next == std::string::npos ? std::string{} : path.substr(next + 1);

    const auto* d = m.GetDescriptor();
    const FD*   f = d->FindFieldByName(name);
    if (!f) return std::format("{}: no field '{}'", d->name(), name);
    const auto* r = m.GetReflection();

    if (f->is_map()) {
        if (!has_idx) return name + ": map needs [key]";
        const auto* kf = f->message_type()->map_key();
        const auto* vf = f->message_type()->map_value();
        pb::Message* entry = nullptr;
        for (int i = 0; i < r->FieldSize(m, f) && !entry; ++i) {
            auto* e = r->MutableRepeatedMessage(&m, f, i);
            if (map_key(*e) == key) entry = e;
        }
        if (!entry) {
            entry = r->AddMessage(&m, f);
            const auto* er = entry->GetReflection();
            if (kf->cpp_type() == FD::CPPTYPE_STRING) er->SetString(entry, kf, key);
            else if (auto err = set_number(*entry, kf, -1, std::strtod(key.c_str(), nullptr)); !err.empty()) return err;
        }
        if (vf->cpp_type() == FD::CPPTYPE_MESSAGE)
            return rest.empty() ? name + ": map of messages needs a field" : set_path(*entry->GetReflection()->MutableMessage(entry, vf), rest, value);
        return set_number(*entry, vf, -1, value);
    }

    int index = -1;
    if (has_idx) {
        if (!f->is_repeated()) return name + ": not a repeated field";
        char* end = nullptr;
        index     = static_cast<int>(std::strtol(key.c_str(), &end, 10));
        if (end == key.c_str() || index < 0 || index > 100000) return std::format("{}: bad index [{}]", name, key);
    } else if (f->is_repeated()) {
        index = 0;   // "list" = element 0
    }
    if (f->cpp_type() == FD::CPPTYPE_MESSAGE) {
        if (rest.empty()) return name + ": is a message, a field is needed";
        pb::Message* sub = nullptr;
        if (index >= 0) {
            while (r->FieldSize(m, f) <= index) r->AddMessage(&m, f);
            sub = r->MutableRepeatedMessage(&m, f, index);
        } else {
            sub = r->MutableMessage(&m, f);
        }
        return set_path(*sub, rest, value);
    }
    if (!rest.empty()) return name + ": is not a message";
    return set_number(m, f, index, value);
}

void flatten(const pb::Message& m, std::vector<DecodedSignal>& out, int max_repeated)
{
    flatten_into(m, out, {}, max_repeated, 0);
}

std::vector<std::string> field_paths(const pb::Descriptor* d, int shown)
{
    std::vector<std::string>            out;
    std::vector<const pb::Descriptor*> stack;
    if (d) paths_into(d, out, {}, shown, stack);
    return out;
}

sol::table to_lua(sol::state_view lua, const pb::Message& m)
{
    sol::table  t = lua.create_table();
    const auto* d = m.GetDescriptor();
    const auto* r = m.GetReflection();
    for (int fi = 0; fi < d->field_count(); ++fi) {
        const FD* f = d->field(fi);
        if (f->is_map()) {
            sol::table map = lua.create_table();
            for (int i = 0; i < r->FieldSize(m, f); ++i) {
                const auto& e = r->GetRepeatedMessage(m, f, i);
                map[scalar_to_lua(lua, e, e.GetDescriptor()->map_key(), -1)] =
                    scalar_to_lua(lua, e, e.GetDescriptor()->map_value(), -1);
            }
            t[f->name()] = map;
        } else if (f->is_repeated()) {
            sol::table arr = lua.create_table();
            for (int i = 0; i < r->FieldSize(m, f); ++i) arr[i + 1] = scalar_to_lua(lua, m, f, i);
            t[f->name()] = arr;
        } else if (f->cpp_type() == FD::CPPTYPE_MESSAGE && !r->HasField(m, f)) {
            continue;
        } else {
            t[f->name()] = scalar_to_lua(lua, m, f, -1);
        }
    }
    return t;
}

std::string from_lua(const sol::object& value, pb::Message& m)
{
    const auto* d = m.GetDescriptor();
    if (value.get_type() != sol::type::table) return d->name() + ": table expected";
    const auto* r = m.GetReflection();
    for (const auto& [k, v] : value.as<sol::table>()) {
        if (k.get_type() != sol::type::string) return d->name() + ": field names must be strings";
        const std::string key = k.as<std::string>();
        const FD*         f   = d->FindFieldByName(key);
        if (!f) return std::format("{}: no field '{}'", d->name(), key);
        const std::string where = d->name() + "." + key;
        if (f->is_map()) {
            if (v.get_type() != sol::type::table) return where + ": table expected (map)";
            r->ClearField(&m, f);
            for (const auto& [mk, mv] : v.as<sol::table>()) {
                pb::Message* e  = r->AddMessage(&m, f);
                const auto*  ed = e->GetDescriptor();
                if (auto err = set_value(*e, ed->map_key(), mk, where + " key"); !err.empty()) return err;
                if (auto err = set_value(*e, ed->map_value(), mv, where + " value"); !err.empty()) return err;
            }
        } else if (f->is_repeated()) {
            if (v.get_type() != sol::type::table) return where + ": table expected (repeated)";
            r->ClearField(&m, f);
            const sol::table arr = v.as<sol::table>();
            for (std::size_t i = 1; i <= arr.size(); ++i)
                if (auto err = set_value(m, f, arr[i], std::format("{}[{}]", where, i)); !err.empty()) return err;
        } else {
            if (auto err = set_value(m, f, v, where); !err.empty()) return err;
        }
    }
    return {};
}

}   // namespace proto_value
