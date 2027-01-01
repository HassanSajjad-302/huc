#pragma once
#include "huc/front/Mir.h"
#include "huc/huc0/InstructionMap.h"
#include "huc0/Debug.h"
#include "huc0/Target.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/NoFolder.h"
#include <set>

namespace huc::backend {
using foreign::Pass;
using foreign::Passing;
using front::Kind;
using front::Program;
using front::SymbolId;
using front::TypeId;
using llvm::Constant;
using llvm::Function;
using llvm::Value;
using mir::Instruction;
using mir::PlaceId;

struct Output {
    std::string ir, bitcode, object, map;
    std::vector<InstructionRange> ranges;
};
struct Options {
    TargetConfig target;
    OptimizationLevel level = OptimizationLevel::O0;
    bool bitcode = false, object = false, debug = false, source_maps = true;
};
Output generate(Program &, const mir::Unit &, foreign::Session &, const Sources &, Diagnostics &,
                Options);

struct Signature {
    llvm::FunctionType *ir = nullptr;
    llvm::AttributeList attrs;
    Passing result;
    std::vector<Passing> arguments;
    std::vector<TypeId> parameters;
    TypeId return_type;
};

class CodeGen {
  public:
    Program &p;
    front::Types &types;
    foreign::Session &c;
    const Sources &sources;
    Diagnostics &d;
    Options options;
    foreign::Bridge bridge;
    llvm::LLVMContext &ctx;
    llvm::Module module;
    Target target;
    std::unique_ptr<DebugInfo> debug;
    std::map<SymbolId, Function *> functions;
    std::map<SymbolId, Signature> signatures;
    std::set<SymbolId> empty_fieldwise_inits;
    std::map<SymbolId, llvm::GlobalVariable *> globals;
    std::map<TypeId, Function *> destructors;
    std::map<TypeId, llvm::GlobalVariable *> tables;
    std::map<std::string, Constant *> strings;
    Function *startup = nullptr, *shutdown = nullptr;
    std::vector<std::pair<SymbolId, Span>> required_inlines;
    void require_inline(llvm::CallInst *, SymbolId, Span);
    void verify_inlining();

    CodeGen(Program &, foreign::Session &, const Sources &, Diagnostics &, Options);
    Output run(const mir::Unit &);
    void mark(llvm::Instruction *, Span);
    void write_ir(Output &);
    llvm::Type *scalar(TypeId id) const;
    llvm::Type *memory(TypeId id) const;
    foreign::TypeId representation(TypeId id);
    bool fieldwise_init(SymbolId id) const;
    Signature classify(TypeId sig, SymbolId sym = {}, std::span<const TypeId> extra = {});
    Function *function(SymbolId sym);
    llvm::GlobalVariable *global(SymbolId sym);
    void declare(const mir::Unit &unit);
    void make_tables();
    void make_globals();
    void entry_point();
    void emit(const mir::Body &);
    std::string mangle(SymbolId) const;
    Constant *string(std::string_view);
    Constant *number(TypeId, uint64_t) const;
    Constant *initializer(const front::InitialData &);
    Constant *record_initializer(const front::InitialData &);
};

class Emitter {
    CodeGen &cg;
    const mir::Body &body;
    Span origin;
    llvm::IRBuilder<llvm::NoFolder, llvm::IRBuilderCallbackInserter> ir;
    Function *fn;
    Signature abi;
    struct Location {
        // Direct values use the scalar representation (including i1).
        // Otherwise the operand is the address of the MIR place.
        Value *operand = nullptr;
        Value *flag = nullptr;
        bool direct = false;
    };
    std::vector<Location> locations;
    std::vector<llvm::BasicBlock *> blocks;
    const front::Type &info(TypeId id) const { return cg.types[id]; }
    const mir::Place &slot(PlaceId id) const { return body.places[id]; }
    TypeId type(PlaceId id) const { return slot(id).type; }
    void reserve(PlaceId id);
    void select_values();
    Value *ptr(PlaceId id);
    Value *allocate(llvm::Type *, unsigned align, llvm::Twine name);
    Value *load(PlaceId);
    void store(PlaceId, Value *);
    void transfer(PlaceId, PlaceId, bool move);
    void set_flag(PlaceId, bool);
    void begin();
    void instruction(const Instruction &);
    void terminate(const mir::Terminator &);
    void drop(PlaceId, int slot);
    void call(const Instruction &);
    void bind_arguments();
    Value *virtual_method(Value *pointer, Value *offset);
    Value *unpack(PlaceId, const Passing &);
    void pack(PlaceId, const Passing &, Value *);
    Value *truth(Value *);
    Value *convert(Value *, TypeId, TypeId);
    Value *element_address(TypeId element, Value *base, Value *index, TypeId index_type,
                           bool subtract = false);
    Value *binary(std::string_view, Value *, TypeId, Value *, TypeId, TypeId);

  public:
    Emitter(CodeGen &cg, const mir::Body &body, Function *fn, Signature signature);
    void run();
};
} // namespace huc::backend
