#pragma once
#include "huc/interp/Interpreter.h"
#include "huc1/Snapshot.h"
#include <set>
#include <variant>

namespace huc::stage {
using Path = std::filesystem::path;
using Kind = syntax::TokenKind;

struct Import {
    ModuleId module;
    std::string alias;
    Span site;
    bool exported = false;
    bool compiler_only = false;
};

struct Binding {
    enum class Form { Value, Type, Family, Parameter, Capture, Name, Code, Block, List };
    Form form = Form::Value;
    StageSymbolId id;
    std::string name, type;
    bool binder = false;
    Span site;
    bool writable = false;
    interp::Value value;
    std::shared_ptr<interp::Object> storage;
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

using Heap = std::map<uint64_t, std::shared_ptr<interp::Object>>;
struct Module {
    ModuleId id;
    std::string name;
    FileId file;
    bool loading = true;
    bool runtime = false;
    bool standard = false;
    Tokens header;
    Tokens items;
    std::vector<Import> imports;
    std::map<std::string, ModuleId, std::less<>> aliases;
    std::map<std::string, bool, std::less<>> visible;
    Bindings saved;
    std::map<std::string, Span> compiler_names;
    Heap allocations;
    std::map<std::string, bool, std::less<>> declarations;
    std::set<std::string> overloaded;
};
struct Inputs {
    ModuleId root;
    Table<ModuleId, Module> modules;
    std::map<std::string, ModuleId, std::less<>> names;
    std::vector<ModuleId> order;
};
Inputs load(const Huc1ExpandRequest &, Huc1ExpandResult::State &);
std::string qualifier(std::string_view module);
std::string spelling(View);
Span span(View);
Token generated(const Token &, std::string, Kind = Kind::Punctuation);
void append(Tokens &, View);
size_t matching(View, size_t open);
size_t next_item(View);
std::vector<View> split(View, bool angles = false, std::string_view separator = ",");
bool access(View, size_t);
bool family_pattern(View);
bool at(View, size_t, std::string_view);
using TypeNames = std::map<front::TypeId, std::string>;
std::string type_name(const front::Program &, front::TypeId, const TypeNames *aliases = nullptr);
void complete_structure(front::Program &, syntax::DeclId, front::TypeId);

std::string literal(const Binding &);
std::string value_text(const Binding &);

// A parameter may precede the record layout, so resolving its authored
// type can be deferred. Once resolved, every consumer uses the same ID.
struct LocalType {
    std::string written;
    front::TypeId identity;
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
    std::map<std::string, Span, std::less<>> mutable_names;
    std::map<std::string, Span, std::less<>> local_sites;
    std::set<std::string> current_scope;
    std::string destination;
    std::map<std::string, bool, std::less<>> permissions;
    bool concrete = false;
    bool defer_methods = false;
    bool after_layout = false;
    bool saved_body = false;
    bool selecting_variable = false;
    bool type_query = false;
    std::string integer_context;
    std::set<StageSymbolId> forbidden_captures;
    bool capturing = false;
    bool capture_values = false;
    bool allow_modules = true;
    std::map<std::string, std::string> variable_families;
    Bindings locals;
    std::vector<Bound> owned;
    std::shared_ptr<std::vector<Bound>> on_return;
    std::map<std::string, LocalType, std::less<>> runtime;
    OriginId origin;
    unsigned depth = 0;
};

struct Parameter {
    Token name;
    Tokens type, prefix;
};
struct Definition {
    ModuleId module;
    ModuleId author;
    StageSymbolId id;
    Token name;
    std::string kind, owner, concrete;
    bool published = false, generic = false, pattern = false, forward = false;
    Tokens prefix, angles, body, result;
    std::vector<Parameter> binders, parameters;
    Bindings enclosing;
    foreign::Position position;
    std::shared_ptr<Tokens> local_output;
    const Definition *target = nullptr;
    size_t order = 0;
};
bool narrower(const Definition &, const Definition &);
struct Group {
    struct Selection {
        std::vector<Binding> arguments;
        const Definition *winner;
        Span request;
    };
    std::vector<Selection> selections;
    std::deque<Definition> definitions;
    std::vector<Definition> implementations;
};
struct Operand {
    Tokens words;
    std::string type;
    bool literal = false;
    Bound supplied;
    front::TypeId identity;
    bool code_input = false;
};
struct BuilderCall {
    const Definition *target = nullptr;
    Context scope;
    std::vector<Operand> operands;
    Token site;
};
struct Instance {
    std::string name, result;
    std::vector<std::string> parameters;
    std::vector<Binding> arguments;
    std::string family;
    bool variable = false;
    std::string signature() const;
};
struct Reference {
    ModuleId module;
    size_t offset = 0;
    std::string key;
    bool writable = false;
};
std::string compact(View);
std::string canonical(std::string);
std::string signature(const std::vector<std::string> &, const std::string &);
std::vector<std::string> components(std::string_view);
std::string pointee(std::string_view);

class Workspace;
struct ValueLayout;
class Session {
  public:
    using State = Huc1ExpandResult::State;
    std::unique_ptr<Workspace> workspace;
    const Huc1ExpandRequest &request;
    State &state;
    Sources &sources;
    Diagnostics &diag;
    Inputs inputs;
    // Each module works on its own imported snapshot. A compiler call
    // inherits its caller's active state, independent of lexical lookup.
    Bindings globals;
    struct BorrowedState {
        Bindings bindings;
        Heap heap;
    };
    std::map<ModuleId, BorrowedState> borrowed;
    Bound fallback(Module &, const Token &);
    std::vector<CompilerFrame> frames;
    uint32_t next_frame = 0;
    uint64_t sequence = 0, evaluations = 0;
    ModuleId state_owner;
    std::map<front::TypeId, std::shared_ptr<const ValueLayout>> layouts;
    std::shared_ptr<const ValueLayout> layout(front::TypeId);
    CompilerVariable inspect(const Binding &, std::string name = {});
    CompilerVariable inspect(front::SymbolId, const interp::Value &);
    std::map<std::tuple<Span, StageSymbol::Kind, std::string, std::string>, StageSymbolId>
        declarations;
    std::map<front::SymbolId, StageSymbolId> execution_symbols;
    std::map<Span, Span> capture_spelling;
    std::map<front::SymbolId, std::vector<Bound>> arguments_of;
    Tokens program;
    Tokens compiler_functions;
    ModuleId current;
    std::map<std::string, Group> groups;
    std::map<const Definition *, Span> layouts_started;
    std::vector<std::string> selecting;
    bool valid_header(const Definition &);
    void complete_forward(Definition &, Definition);
    void implementation(Definition, Group &);
    std::set<std::string> method_names;
    std::map<std::string, std::pair<bool, Span>> method_kinds;
    std::map<std::string, uint32_t> member_forwards;
    std::map<std::string, Instance> instances;
    std::map<std::string, std::string> instance_keys;
    std::map<std::string, std::string> aliases;
    std::map<front::TypeId, std::shared_ptr<std::map<uint64_t, std::string>>> enum_names;
    std::map<std::string, std::vector<View>> library;
    std::set<std::string> supplied;
    bool library_emitted = false;
    void index_library(Module &);
    void library_unit(Module &);
    void demand(const Reference &, Context &, Span);
    size_t order = 0;
    unsigned expanding = 0;
    unsigned evaluating = 0;
    struct Evaluation {
        Session &s;
        explicit Evaluation(Session &s) : s(s) {
            if (!s.evaluating++)
                s.execution.steps = 0;
        }
        ~Evaluation() { --s.evaluating; }
    };
    std::set<std::string> concrete_names;
    struct Pending {
        const Definition *source;
        Tokens header;
        Context context;
        Token request;
    };
    Tokens function_header(const Definition &, const Instance &, Context &, View receiver);
    void rebind(Pending &, const Definition &, const Definition &);
    struct SelectedRecord {
        const Definition *source;
        Context context;
        std::vector<Bound> binders;
    };
    std::map<front::TypeId, SelectedRecord> selected_records;
    void select_record(const Definition &, const Instance &, const Context &);
    void prepare_record(front::TypeId, Span);
    struct Method {
        Tokens source;
        Context context;
        size_t head;
        bool requested = false;
        bool after_layout = false;
        bool inline_body = false;
    };
    std::deque<Method> methods;
    std::vector<uint32_t> after_layout;
    std::map<front::SymbolId, uint32_t> method_of;
    Token owner_token(ModuleId, const std::string &, const Token &) const;
    void request_method(front::SymbolId);
    void prepare_method(uint32_t);
    std::deque<std::variant<Pending, uint32_t>> queue;
    std::map<front::SymbolId, Pending> deferred;
    std::map<front::SymbolId, const mir::Body *> pure;
    const mir::Body *prepare_call(front::SymbolId, Span);
    unsigned compiler_depth = 0;
    unsigned activation = 0;
    struct Publication {
        ModuleId module;
        Tokens items;
        OriginId origin;
    };
    struct Shared {
        ModuleId source;
        std::string name;
        Tokens words;
        std::vector<Span> sites;
        size_t first_order = 0;
        bool reads_line = false, reads_file = false;
    };
    std::map<std::string, Shared> generated_items;
    std::map<OriginId, Shared *> generated_origins;
    bool shared(View, const Context &);
    void check_position(const Token &);
    void check_position(const Shared &);
    bool pending_name(View, const Context &);
    std::deque<Publication> after;
    bool publishing = false;
    void publish_after();
    void drain();
    std::map<std::string, std::string> &display_names = state.display_names;
    std::map<front::SymbolId, Bound> compiler_storage;
    std::map<front::SymbolId, std::pair<ModuleId, std::vector<Bound>>> cleanups;
    void cleanup(ModuleId, std::vector<Bound> &, size_t from = 0);
    void cleanup_modules();
    void in_definition(ModuleId, const std::function<void()> &);
    void cleanup_state(Module &);
    Heap heap;
    uint64_t next_allocation = 0, allocated = 0;
    uint64_t next_object = 0;
    std::map<uint64_t, std::weak_ptr<Binding>> roots;
    void merge(const Bindings &, const Heap &);
    void check_heap(Span, const interp::Value *held = nullptr, bool complete = false);
    std::map<front::SymbolId, interp::Intrinsic> operations;
    std::map<std::string, std::string> intrinsic_names;
    std::string builtin(ModuleId, const Token &, std::vector<std::string>, std::string,
                        interp::Intrinsic);
    size_t operation(View, Context &, Tokens &);
    std::optional<std::string> view_bytes(const interp::Value &, Span, Diagnostics &) const;
    foreign::Record units;
    interp::Execution execution;
    Path output_path;
    Session(const Huc1ExpandRequest &, State &);
    ~Session();
    void run();
    void stop(StageStop::Kind, Span, OriginId = {});
    bool step(Span);
    void enter(CompilerFrame::Kind, std::string, Span, Span definition = {}, OriginId origin = {},
               const std::vector<Bound> &bindings = {});
    std::vector<Bound> visible_values(const Context &) const;
    void leave(Span);
    StageSymbolId declare(StageSymbol::Kind, const Token &, std::string type = {});
    Bound find(Context &, View, size_t &count);
    Diagnostic &unsupported(const Token &, std::string feature = {});
    Diagnostic &expected(Span, std::string what, std::string token = "end of input");
    Diagnostic &expected(View, size_t, std::string);
    void absorb(const Text &, const Diagnostics &);
    AnalysisRequest analysis_request(const Text &, bool complete) const;

    Tokens attributes(View, size_t open, Context &);
    void prepare(View, Context &, Tokens &);
    void item(View, Context &, Tokens &);
    void procedure(View, Context &, Tokens &, size_t);
    void for_loop(View, Context &, Tokens &);
    bool bind_name(Context &, const Token &, bool compiler);
    void block(View, Context &, Tokens &, bool outer = false);
    void record(View, Context &, Tokens &, size_t);
    void rewrite(View, Context &, Tokens &);
    Binding evaluate(View, Context &, std::string type = {}, bool statement = false,
                     bool retain = false, View pattern = {});
    Tokens infer_pattern(View pattern, View words, Context &);
    void binding(View, Context &);
    void control(View, Context &, Tokens &);
    void finish();
    void index(Module &);
    bool define(View, Context &, size_t head, Tokens &);
    void specialize_item(View, Context &, Tokens &);
    bool owns(const Definition &);
    Reference reference(const Context &, View) const;
    bool opens_angles(View, size_t, const Context &) const;
    bool array_suffix(View, size_t, const Context &) const;
    Token integer_argument(View, Context &, std::string attribute = {});
    std::vector<View> expressions(View, const Context &) const;
    size_t end_unary(View, const Context &) const;
    size_t resolve(View, Context &, Tokens &, Binding *fragment = nullptr,
                   const Reference *member = nullptr, BuilderCall *nested = nullptr);
    size_t method(View, Context &, Tokens &);
    front::TypeId local_type(Context &, const std::string &, Span);
    front::TypeId infer(View, Context &);
    front::TypeId probe(View, Context &);
    std::string type(View, Context &);
    Binding argument(View, Context &, std::string expected = {});
    std::vector<Operand> operands(View, Context &, const Definition *builder, bool delayed);
    Tokens nested_call(View, Context &);
    std::vector<Binding> arguments(View, Context &, const Definition &);
    std::string describe_arguments(ModuleId, const std::vector<Binding> &);
    bool value_argument(Binding &, const std::string &, Span);
    std::string display_type(ModuleId, std::string) const;
    Binding select(const Binding &, View index, Context &);
    bool deduce(const Definition &, std::vector<Binding> &, std::vector<Operand> &, bool call,
                Context &, Span);
    void check_patterns(ModuleId);
    void check_late(const Group &, const Definition &);
    const Definition *specialize(Group &, const std::vector<Binding> &, Context &, Span);
    const Definition *overload(const Group &, const std::vector<Operand> &, const Context &, bool,
                               Span, bool member);
    void instantiate(const Definition &, Context &, const std::vector<Binding> &,
                     std::vector<Operand> &, bool call, Tokens &, const Token &);
    void variable(const Definition &, Context &, const Instance &, const Token &);
    std::string materialize(const Binding &, Context &, const Token &);
    size_t expand_binding(View, Context &, Tokens &, Bound, size_t);
    size_t permission(View, Context &, Tokens &);
    void emit(View, ModuleId, bool compiler_only = false);
    void build_fragment(const Definition &, Context &, std::vector<Operand> &, Binding &,
                        const Token &);
    Binding substitute(View, Context &);
    Binding fragment(View, Context &);
    Binding compiler_value(View, Context &, std::string);
    interp::Result execute(front::SymbolId, Context &, const std::map<front::SymbolId, Bound> &,
                           front::SymbolId capture = {}, bool retain = false, bool builder = false);
    std::vector<std::shared_ptr<const Binding>> handles;
    Table<SubstitutionId, Binding> substitutions;
    interp::Value save_handle(Binding);
    Binding read_handle(const interp::Value &, Binding::Form, Span);
    Tokens flatten(const Binding &);
    void string_type(std::string, Span);
    void string_expression(const Token &, std::string bytes, bool owned, Context &, Tokens &);
    size_t builder_expression(View, Context &, Tokens &);
    void constructor(const Token &, View, Context &, Tokens &);
    Binding expression_text(View, Context &);
    void name_local(View, Context &, Tokens &, size_t);
    void expand_fragment(const Binding &, View, Context &, Tokens &, const Token &);
    void insertion(View, Context &, Tokens &);
    void remember(View, Context &);
};
} // namespace huc::stage
