#pragma once

#include <google/protobuf/compiler/importer.h>
#include <google/protobuf/descriptor.h>
#include <google/protobuf/dynamic_message.h>
#include <google/protobuf/message.h>

#include <chrono>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

// A .proto file parsed at runtime (no protoc / generated code): compiler::Importer over the file's directory
// (imports are resolved relative to it, plus /usr/include and /usr/local/include for google/protobuf/*.proto).
// Messages are created with a DynamicMessageFactory. Immutable after loading, so it may be shared between threads.
class ProtoSchema {
public:
    // Parses the file on disk.
    static std::shared_ptr<const ProtoSchema> load(const std::filesystem::path& path);
    // Parses `text` as the content of `path` (the editor's unsaved buffer); imports still come from disk.
    static std::shared_ptr<const ProtoSchema> load_text(const std::filesystem::path& path, const std::string& text);

    ~ProtoSchema();
    ProtoSchema(const ProtoSchema&)            = delete;
    ProtoSchema& operator=(const ProtoSchema&) = delete;

    bool ok() const { return file_ != nullptr && errors_.empty(); }
    // "line:col: message" (line 1-based); errors of imported files carry their file name.
    const std::vector<std::string>& errors() const { return errors_; }
    const std::filesystem::path&    path() const { return path_; }

    const google::protobuf::FileDescriptor* file() const { return file_; }
    // Full names of all messages of the file, nested ones included, map entries excluded.
    std::vector<std::string> message_names() const;
    // By full name ("pkg.Outer.Inner"), or by name without the package ("Outer.Inner" / "Inner") if unique.
    const google::protobuf::Descriptor* find_message(const std::string& name) const;
    std::unique_ptr<google::protobuf::Message> make(const google::protobuf::Descriptor* d) const;

    friend std::ostream& operator<<(std::ostream& os, const ProtoSchema& s);

private:
    ProtoSchema() = default;
    void parse(const std::filesystem::path& path, const std::string* text);

    struct Tree;
    struct Errors;
    std::filesystem::path                                      path_;
    std::unique_ptr<Tree>                                      tree_;
    std::unique_ptr<Errors>                                    collector_;
    std::unique_ptr<google::protobuf::compiler::Importer>      importer_;
    std::unique_ptr<google::protobuf::DynamicMessageFactory>   factory_;
    const google::protobuf::FileDescriptor*                    file_ = nullptr;
    std::vector<std::string>                                   errors_;
};

template <>
struct std::formatter<ProtoSchema> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const ProtoSchema& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};

// Path -> schema, reloaded when the file's modification time changes. Not thread-safe (one per thread).
class ProtoCache {
public:
    // nullptr for an empty path; a schema with errors() if the file cannot be parsed.
    std::shared_ptr<const ProtoSchema> get(const std::string& path);

    friend std::ostream& operator<<(std::ostream& os, const ProtoCache& c);

private:
    struct Entry {
        std::filesystem::file_time_type    mtime;
        std::shared_ptr<const ProtoSchema> schema;
        double                             checked = -1.0;   // steady seconds of the last stat()
    };
    std::map<std::string, Entry> entries_;
};

template <>
struct std::formatter<ProtoCache> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const ProtoCache& obj, std::format_context& ctx) const {
        std::ostringstream ss;
        ss << obj;
        return std::format_to(ctx.out(), "{}", ss.str());
    }
};
