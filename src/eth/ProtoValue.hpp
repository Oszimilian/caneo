#pragma once

#include "frame/DataFrame.hpp"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>

#include <sol/forward.hpp>

#include <string>
#include <vector>

// Conversions between dynamic protobuf messages and caneo's signal / Lua world.
namespace proto_value {

// Numeric view of a message for graphs / flows / the SignalStore: every number, bool and enum (its number)
// becomes one DecodedSignal named by its path: "pose.x", "wheels[2].speed", "gains[kp]" (map), at most
// `max_repeated` elements per repeated field. Strings / bytes are skipped.
void flatten(const google::protobuf::Message& m, std::vector<DecodedSignal>& out, int max_repeated = 64);

// The paths flatten() would produce for a message of this type (repeated fields: [0] .. [shown-1]); for
// signal pickers before any message has been received.
std::vector<std::string> field_paths(const google::protobuf::Descriptor* d, int shown = 4);

// Sets one number field by its flatten() path ("pose.x", "wheels[2].speed", "gains[kp]"); missing repeated elements / map
// entries / sub-messages are created. Enums take the number, bools != 0. Returns an error text, empty on success.
std::string set_path(google::protobuf::Message& m, const std::string& path, double value);

// Lua table with the message's fields (nested messages = tables, repeated = arrays (1-based), maps = tables by key,
// enums = number). Unset message fields are left out, unset scalars carry their default.
sol::table to_lua(sol::state_view lua, const google::protobuf::Message& m);

// Fills m from a Lua table (same layout as to_lua; enums also by name). Returns an error text, empty on success.
std::string from_lua(const sol::object& value, google::protobuf::Message& m);

}   // namespace proto_value
