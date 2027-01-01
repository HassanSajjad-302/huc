#pragma once
#include "huc/interp/Interpreter.h"
#include "huc1/Output.h"
#include <set>
#include <variant>

namespace huc::stage {
struct Binding {
    enum class Form { Value, Type, Family, Parameter, Capture, Name, Code, Block, List };
    Form form = Form::Value;
    StageSymbolId id;
    std::string name, type;
    bool binder = false;
    Span site;
    bool writable = false;
    // A fixed snapshot or one live compiler object. Aliases always
    // observe that object's current value.
    using Storage = std::shared_ptr<interp::Object>;
    std::variant<interp::Value, Storage> data;
    const interp::Value &read() const;
    Storage storage() const;
    Storage ensure_storage();
    void freeze();
    Tokens tokens;
    std::vector<Binding> entries;
    bool needs_block = false;
    bool parameter = false;
    bool temporary = false;
    uint64_t object = 0;
    std::optional<std::string> bytes;
    front::TypeId identity;
    std::shared_ptr<const std::map<uint64_t, std::string>> enumerators;
    std::string value_key;
};
using Bound = std::shared_ptr<Binding>;
using Bindings = std::map<std::string, Bound, std::less<>>;

// A parameter may precede the record layout. The type identity is
// resolved once, on the first use that needs it.
struct Local {
    std::string written;
    mutable front::TypeId identity;
    Span site;
    bool writable = false;
    bool parameter = false;
};

// A saved method retains the declaration environment at its definition.
// Nested scopes share outer declarations. A compiler binding itself still
// denotes the same object, so a write through an alias remains visible.
class LocalScope {
  public:
    enum class Kind { Block, CompilerLoop };

  private:
    struct Entry {
        std::variant<Bound, Local, std::string> declaration;
        std::optional<bool> permission;
    };
    struct Layer {
        Kind kind = Kind::Block;
        std::shared_ptr<const Layer> outer;
        std::map<std::string, Entry, std::less<>> names;
        std::vector<Bound> owned;
    };
    std::shared_ptr<Layer> current;
    Layer &edit();
    const Entry *find(std::string_view name) const;

  public:
    LocalScope() = default;
    explicit LocalScope(const Bindings &);
    void enter(Kind = Kind::Block);
    void publish_runtime(LocalScope &outer) &&;
    bool declared_here(std::string_view name, bool compiler) const;
    Bound binding(std::string_view name) const;
    const Local *runtime(std::string_view name) const;
    const std::string *family(std::string_view name) const;
    std::optional<bool> permission(std::string_view name) const;
    void bind(const std::string &name, Bound);
    void declare(const std::string &name, Local);
    void parameter(const std::string &name, std::string type, Span site, bool mut);
    void family(const std::string &name, std::string key);
    void permission(const std::string &name, bool writable);
    void own(const Bound &owner) { edit().owned.push_back(owner); }
    std::span<const Bound> owned() const;
    Bindings bindings() const;
    std::map<std::string, bool, std::less<>> permissions() const;
};

struct Context {
    ModuleId module;
    ModuleId author;
    ModuleId source() const { return author ? author : module; }
    enum class Scope { Module, Structure, Impl, Block };
    Scope scope = Scope::Module;
    bool evaluating = false;
    bool compiler_body = false;
    bool builder = false;
    std::string builder_name;
    bool plain_function = false;
    size_t visibility = SIZE_MAX;
    foreign::Position definition, request;
    OriginId enclosing_request;
    std::shared_ptr<std::set<size_t>> additions;
    unsigned request_depth = 0;
    bool temporary = false;
    std::map<std::string, Bound> *ports = nullptr;
    std::string owner;
    LocalScope names;
    std::string destination;
    bool concrete = false;
    bool defer_methods = false;
    bool after_layout = false;
    bool saved_body = false;
    bool selecting_variable = false;
    bool type_query = false;
    bool arms = false; // Directly inside a switch.
    std::string integer_context;
    std::set<StageSymbolId> forbidden_captures;
    bool capturing = false;
    bool capture_values = false;
    bool operand = false; // Of a builder. The receiving body decides who runs it.
    bool allow_modules = true;
    std::shared_ptr<std::vector<Bound>> on_return;
    OriginId origin;
    unsigned depth = 0;

    // In front of :: stands a module or a type, also beside a local with
    // the same name.
    const Local *local_at(View v, size_t i = 0) const {
        bool path = i + 1 < v.size() && v[i + 1] == "::";
        return path ? nullptr : names.runtime(v[i].text);
    }
};

} // namespace huc::stage
