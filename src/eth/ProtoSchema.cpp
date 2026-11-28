#include "ProtoSchema.hpp"

#include "config/Config.hpp"   // expand_path

#include <google/protobuf/io/zero_copy_stream_impl_lite.h>

#include <algorithm>
#include <format>

namespace pb = google::protobuf;

// Disk source tree whose main file may be replaced by an in-memory text (unsaved editor buffer).
struct ProtoSchema::Tree : pb::compiler::SourceTree {
    pb::compiler::DiskSourceTree disk;
    std::string                  name;   // virtual name of the main file
    std::string                  text;
    bool                         has_text = false;

    pb::io::ZeroCopyInputStream* Open(const std::string& filename) override
    {
        if (has_text && filename == name)
            return new pb::io::ArrayInputStream(text.data(), static_cast<int>(text.size()));
        return disk.Open(filename);
    }
    std::string GetLastErrorMessage() override { return disk.GetLastErrorMessage(); }
};

struct ProtoSchema::Errors : pb::compiler::MultiFileErrorCollector {
    std::string               main;
    std::vector<std::string>* out = nullptr;

    void AddError(const std::string& filename, int line, int column, const std::string& message) override
    {
        const std::string where = line < 0 ? std::string{} : std::format("{}:{}: ", line + 1, column + 1);
        out->push_back(filename == main ? where + message : std::format("{}: {}{}", filename, where, message));
    }
    void AddWarning(const std::string&, int, int, const std::string&) override {}
};

ProtoSchema::~ProtoSchema() = default;

std::shared_ptr<const ProtoSchema> ProtoSchema::load(const std::filesystem::path& path)
{
    std::shared_ptr<ProtoSchema> s(new ProtoSchema);
    s->parse(path, nullptr);
    return s;
}

std::shared_ptr<const ProtoSchema> ProtoSchema::load_text(const std::filesystem::path& path, const std::string& text)
{
    std::shared_ptr<ProtoSchema> s(new ProtoSchema);
    s->parse(path, &text);
    return s;
}

void ProtoSchema::parse(const std::filesystem::path& path, const std::string* text)
{
    namespace fs = std::filesystem;
    path_ = path;
    tree_ = std::make_unique<Tree>();
    collector_ = std::make_unique<Errors>();
    collector_->out = &errors_;

    const fs::path abs = fs::absolute(path);
    const std::string name = abs.filename().string().empty() ? "unnamed.proto" : abs.filename().string();
    tree_->disk.MapPath("", abs.parent_path().string());
    for (const char* inc : {"/usr/include", "/usr/local/include"})
        if (fs::exists(fs::path(inc) / "google/protobuf/descriptor.proto")) tree_->disk.MapPath("", inc);
    tree_->name = name;
    if (text) {
        tree_->text     = *text;
        tree_->has_text = true;
    }
    collector_->main = name;

    importer_ = std::make_unique<pb::compiler::Importer>(tree_.get(), collector_.get());
    file_     = importer_->Import(name);
    if (!file_ && errors_.empty())
        errors_.push_back(text || fs::exists(abs) ? "cannot parse " + name : "file not found: " + abs.string());
    factory_ = std::make_unique<pb::DynamicMessageFactory>(importer_->pool());
}

namespace {
void collect(const pb::Descriptor* d, std::vector<std::string>& out)
{
    if (d->options().map_entry()) return;
    out.push_back(d->full_name());
    for (int i = 0; i < d->nested_type_count(); ++i) collect(d->nested_type(i), out);
}
}   // namespace

std::vector<std::string> ProtoSchema::message_names() const
{
    std::vector<std::string> out;
    if (!file_) return out;
    for (int i = 0; i < file_->message_type_count(); ++i) collect(file_->message_type(i), out);
    return out;
}

const pb::Descriptor* ProtoSchema::find_message(const std::string& name) const
{
    if (!file_ || name.empty()) return nullptr;
    if (const auto* d = importer_->pool()->FindMessageTypeByName(name)) return d;
    const std::string pkg = file_->package();
    if (!pkg.empty())
        if (const auto* d = importer_->pool()->FindMessageTypeByName(pkg + "." + name)) return d;
    // short name ("Inner") if it is unique in the file
    const pb::Descriptor* found = nullptr;
    for (const auto& full : message_names()) {
        if (full == name || full.ends_with("." + name)) {
            if (found) return nullptr;
            found = importer_->pool()->FindMessageTypeByName(full);
        }
    }
    return found;
}

std::unique_ptr<pb::Message> ProtoSchema::make(const pb::Descriptor* d) const
{
    if (!d || !factory_) return nullptr;
    const pb::Message* proto = factory_->GetPrototype(d);
    return proto ? std::unique_ptr<pb::Message>(proto->New()) : nullptr;
}

std::ostream& operator<<(std::ostream& os, const ProtoSchema& s)
{
    os << "ProtoSchema(" << s.path_.string();
    if (s.ok()) os << ", " << s.message_names().size() << " messages";
    else        os << ", " << s.errors_.size() << " errors";
    return os << ")";
}

// ─── ProtoCache ─────────────────────────────────────────────────────────────

std::shared_ptr<const ProtoSchema> ProtoCache::get(const std::string& path)
{
    namespace fs = std::filesystem;
    if (path.empty()) return nullptr;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    auto& e = entries_[path];
    if (e.schema && now - e.checked < 1.0) return e.schema;   // stat() at most once a second
    e.checked = now;
    const fs::path  p = expand_path(path);
    std::error_code ec;
    const auto      mtime = fs::last_write_time(p, ec);
    if (!e.schema || ec || mtime != e.mtime) {
        e.mtime  = mtime;
        e.schema = ProtoSchema::load(p);
    }
    return e.schema;
}

std::ostream& operator<<(std::ostream& os, const ProtoCache& c)
{
    return os << "ProtoCache(" << c.entries_.size() << " files)";
}
