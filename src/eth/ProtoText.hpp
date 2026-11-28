#pragma once

#include <google/protobuf/descriptor.pb.h>

#include <string>
#include <vector>

// .proto text <-> FileDescriptorProto, for the PROTO editor.
namespace proto_text {

// Syntax-only parse (compiler::Parser, imports are not resolved). Errors as "line:col: message".
bool parse(const std::string& text, google::protobuf::FileDescriptorProto& out, std::vector<std::string>& errors);

// Writes the file as .proto text: syntax, package, imports, options (also custom ones), messages (nested types,
// enums, oneofs, maps, proto3 optional, reserved), enums, services. Comments are not kept.
std::string print(const google::protobuf::FileDescriptorProto& file);

// Things print() cannot write back (extensions / extension ranges / groups); empty = the structure can be edited.
std::string unsupported(const google::protobuf::FileDescriptorProto& file);

// "double", "int32", ... for the scalar types; empty for TYPE_MESSAGE / TYPE_ENUM / TYPE_GROUP.
const char* scalar_name(google::protobuf::FieldDescriptorProto::Type t);
// The scalar type names in the order offered by the editor.
const std::vector<std::string>& scalar_names();
// "int32" -> TYPE_INT32; false if not a scalar name.
bool scalar_type(const std::string& name, google::protobuf::FieldDescriptorProto::Type& out);

}   // namespace proto_text
