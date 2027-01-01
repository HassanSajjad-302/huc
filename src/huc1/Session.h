#pragma once
#include "huc1/Environment.h"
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
std::string value_word(const Binding &);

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
    bool literal = false;   // One literal without a suffix.
    syntax::ExprId untyped; // A numeric expression awaiting a parameter type.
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
    bool supplied = false; // The family came in as an argument.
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
    uint64_t sequence = 0;
    // A prepared body can serve the next call too, unless it used a
    // compile-time variable. That can have another value by then.
    uint64_t variable_uses = 0;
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
    Tokens program_tokens, compiler_tokens;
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
        const std::string *key = nullptr;
        bool printed = false; // A retained call asked for the program's own version.
    };
    std::string program_name(const Pending &) const;
    std::string program_function(front::SymbolId, const Token &site, std::string reason);
    Tokens described(View) const;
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
    struct Prepared {
        const mir::Body *body;
        uint64_t steps;
        unsigned nested_calls;
    };
    std::map<front::SymbolId, Prepared> pure;
    // A prepared body serves many calls. These are the requests that led
    // to its preparation, and so belong only to the first call.
    std::set<OriginId> first_requests;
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
    void locate(Tokens &, OriginId request, bool compiler);
    std::map<std::string, std::string> &display_names = state.display_names;
    std::map<front::SymbolId, Bound> compiler_storage;
    std::map<front::SymbolId, std::pair<ModuleId, std::vector<Bound>>> cleanups;
    void cleanup(ModuleId, std::span<const Bound>);
    void cleanup_modules();
    void in_definition(ModuleId, const std::function<void()> &);
    void cleanup_state(Module &);
    Heap heap;
    uint64_t next_allocation = 0, allocated = 0;
    uint64_t inherited = 0; // Up to this number, another state can hold the allocation.
    uint64_t next_object = 0;
    std::map<uint64_t, std::weak_ptr<Binding>> roots;
    void merge(const Bindings &, const Heap &);
    void discard(std::span<const std::shared_ptr<interp::Object>> replaced);
    void check_heap(Span, const interp::Value *held = nullptr, bool complete = false);
    std::map<front::SymbolId, interp::Intrinsic> operations;
    std::map<std::string, std::string> intrinsic_names;
    std::string builtin(ModuleId, const Token &, std::vector<std::string>, std::string,
                        interp::Intrinsic);
    size_t operation(View, Context &, Tokens &);
    std::optional<std::string> view_bytes(const interp::Value &, Span, Diagnostics &) const;
    foreign::Record units;
    interp::Execution execution;
    Session(const Huc1ExpandRequest &, State &);
    ~Session();
    void run();
    void stop(StageStop::Kind, Span, OriginId = {});
    bool step(Span);
    void enter(CompilerFrame::Kind, std::string, Span, Span definition = {}, OriginId origin = {},
               const std::vector<Bound> &bindings = {});
    std::vector<Bound> visible_values(const Context &) const;
    void explain_origin(Diagnostic &, OriginId) const;
    void unclosed(std::string construct, Span site, View, size_t open);
    void leave(Span);
    StageSymbolId declare(StageSymbol::Kind, const Token &, std::string type = {});
    Bound find(Context &, View, size_t &count);
    Diagnostic &unsupported(const Token &, std::string feature = {});
    Diagnostic &expected(Span, std::string what, std::string token = "end of input");
    Diagnostic &expected(View, size_t, std::string);

    Tokens attributes(View, size_t open, Context &);
    void prepare(View, Context &, Tokens &);
    void item(View, Context &, Tokens &);
    void initializer(View, size_t head, Context, Tokens &);
    void procedure(View, Context &, Tokens &, size_t);
    void for_loop(View, Context &, Tokens &);
    bool bind_name(Context &, const Token &, bool compiler);
    void block(View, Context &, Tokens &, bool outer = false);
    void record(View, Context &, Tokens &, size_t);
    void rewrite(View, Context &, Tokens &);
    void name_values(Binding &);
    Binding evaluate(View, Context &, std::string type = {}, bool statement = false,
                     bool retain = false, View pattern = {});
    Tokens infer_pattern(View pattern, View words, Context &);
    void binding(View, Context &);
    void control(View, Context &, Tokens &);
    void index(Module &);
    bool define(View, Context &, size_t head, Tokens &);
    void specialize_item(View, Context &, Tokens &);
    void settle_pattern(Definition &, const Definition &primary, const Context &);
    bool owns(const Definition &) const;
    Reference reference(const Context &, View) const;
    bool visible(const Definition &, const Context &, const Token &name);
    bool opens_angles(View, size_t, const Context &) const;
    bool array_suffix(View, size_t, const Context &) const;
    bool ends_type(View, const Context &) const;
    Token integer_argument(View, Context &, std::string attribute = {});
    std::vector<View> expressions(View, const Context &) const;
    size_t end_unary(View, const Context &) const;
    size_t resolve(View, Context &, Tokens &, Binding *fragment = nullptr,
                   const Reference *member = nullptr, BuilderCall *nested = nullptr);
    size_t method(View, Context &, Tokens &);
    front::TypeId local_type(Context &, const std::string &, Span);
    front::TypeId infer(View, Context &, bool *writable = nullptr);
    front::TypeId probe(View, Context &, bool *writable, syntax::ExprId *contextual = nullptr);
    std::string type(View, Context &);
    Binding argument(View, Context &, std::string expected = {});
    std::string binder_type(const Parameter &, Context &);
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
    interp::Result execute(front::SymbolId, const std::map<front::SymbolId, Bound> &,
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
