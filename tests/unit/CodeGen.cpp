#include "support/Fixture.h"
#include "support/Programs.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/Support/SourceMgr.h"
#include <algorithm>

namespace {
using namespace huc;

// Inspect the actual attributes and operands. LLVM can add facts at a call
// site or change their printed order without changing the result convention.
struct CompiledIR {
    llvm::LLVMContext context;
    std::unique_ptr<llvm::Module> module;

    explicit CompiledIR(const Huc0CompileResult &result) {
        llvm::SMDiagnostic error;
        module = llvm::parseIRFile(result.find(ArtifactKind::IR)->string(), error, context);
        if (!module)
            throw std::runtime_error(error.getMessage().str());
    }

    const llvm::Function &get(llvm::StringRef name) const {
        auto *fn = module->getFunction(name);
        if (!fn)
            throw std::runtime_error("missing function " + name.str());
        return *fn;
    }
};

const llvm::CallInst &call_to(const llvm::Function &fn, llvm::StringRef name = {}) {
    for (auto &op : llvm::instructions(fn))
        if (auto *call = llvm::dyn_cast<llvm::CallInst>(&op)) {
            auto *target = call->getCalledFunction();
            if (name.empty() ? call->isIndirectCall() : target && target->getName() == name)
                return *call;
        }
    throw std::runtime_error("missing call to " + name.str() + " in " + fn.getName().str());
}

void native_result(llvm::AttributeList attrs, unsigned align, uint64_t size, bool relocatable) {
    using A = llvm::Attribute;
    CHECK(attrs.getParamAlignment(0) == llvm::Align(align));
    CHECK(!attrs.hasParamAttr(0, A::StructRet));
    CHECK(attrs.hasParamAttr(0, A::NoAlias) == relocatable);
    CHECK(attrs.hasParamAttr(0, A::NonNull) == relocatable);
    CHECK(attrs.hasParamAttr(0, A::Writable) == relocatable);
    CHECK(attrs.hasParamAttr(0, A::DeadOnUnwind) == relocatable);
    CHECK(attrs.getParamDereferenceableBytes(0) == (relocatable ? size : 0));
}

// Zero denotes a parameter without the native relocatable slot guarantee.
void argument_storage(llvm::AttributeList attrs, unsigned index, uint64_t bytes) {
    CHECK(attrs.hasParamAttr(index, llvm::Attribute::NoAlias) == (bytes != 0));
    CHECK(attrs.getParamDereferenceableBytes(index) == bytes);
    CHECK(!attrs.hasParamAttr(index, llvm::Attribute::Writable));
}

std::string_view function(std::string_view ir, std::string_view name) {
    auto from = ir.find("::" + std::string(name) + "\"(");
    CHECK(from != ir.npos);
    auto begin = ir.rfind("define ", from);
    auto end = ir.find("\n}", from);
    CHECK(begin != ir.npos && end != ir.npos);
    return ir.substr(begin, end - begin);
}
TEST(scalar_intermediates) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program app(level);
        app.source(R"(module values;
extern "C" {
    _Bool flip(_Bool bit){return !bit;}
    int source(void){return 41;}
    #pragma weak alias=source
}
fn [noinline] add(x:i32, y:i32)->i32{return x*2+y;}
fn bump(p:mut i32*)->i32{*p+=4;return *p;}
fn main()->i32{
    let mut n:i32=1;
    let before:i32=n+bump(&n)+n;
    let flag:bool=c::flip(false);
    if(before!=11 || n!=5 || !flag){return 1;}
    // The first argument is evaluated before either arm of the second.
    if(add(n,flag?bump(&n):0)!=19){return 2;}
    if(c::alias!=c::source){return 3;}
    return c::alias()+1-42;
}
)");
        auto result = app.compile();
        if (level == OptimizationLevel::O0) {
            CompiledIR ir(result);
            auto &fn = ir.get("__huc.values::add");
            unsigned allocations = 0;
            for (auto &op : llvm::instructions(fn))
                allocations += llvm::isa<llvm::AllocaInst>(op);
            // Only the two named parameters and return slot need storage.
            CHECK(allocations <= 3);
        }
        CHECK(app.run().empty());
    }
}

TEST(fieldwise_init_calls) {
    // Inspect the calls before the optimizer can inline the remaining work.
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/execute/fieldwise-init.huc0";
    auto result = p.compile();
    auto mir = result.analysis.mir_dump();
    CompiledIR ir(result);
    auto called = [&](std::string_view name) {
        auto init = "native.fieldwise_init::" + std::string(name);
        CHECK(mir.find("call " + init + " ") != mir.npos);
        auto *fn = ir.module->getFunction("__huc." + init);
        return fn && !fn->use_empty();
    };
    CHECK(!called("Level::init.0")); // Both fields supplied.
    CHECK(!called("Owner::init.0")); // Only a [noinit] field left.
    CHECK(called("Level::init.1"));  // The other overload supplies a default.
    CHECK(called("Zero::init.0"));
    CHECK(called("Child::init.0"));
    CHECK(called("Parent::init.0"));
    CHECK(called("Shape::init.0"));
    CHECK(called("Ordinary::init.0"));
}

TEST(init_at_basic_copy_no_array_temporary) {
    test::Program p(OptimizationLevel::O0);
    p.request.require_entry = false;
    p.source(R"(module snapshots;
pub fn [callconv(c), export] replace(p:mut u8[1048576]*, src:u8[1048576]*) -> void {
    init_at(p, *src);
})");
    auto result = p.compile();
    auto ir = test::read(*result.find(ArtifactKind::IR));
    CHECK(ir.find("alloca [1048576 x i8]") == ir.npos);
    auto copy = ir.find("call void @llvm.memmove");
    CHECK(copy != ir.npos);
    CHECK(ir.find("call void @llvm.memmove", copy + 1) == ir.npos);
}
TEST(native_abi) {
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/execute/aggregate-abi.huc0";
    auto result = p.compile();
    auto ir = test::read(*result.find(ArtifactKind::IR));
    CHECK(function(ir, "word").starts_with("define internal i32 "));
    CHECK(function(ir, "handle").starts_with("define internal i64 "));
    CHECK(function(ir, "pair").starts_with("define internal { i64, i64 } "));
    CHECK(function(ir, "array").starts_with("define internal { i64, i64 } "));
    CompiledIR module(result);
    auto &big = module.get("__huc.native.aggregate::big");
    auto &stable = module.get("__huc.native.aggregate::stable");
    native_result(big.getAttributes(), 4, 4100, true);
    native_result(stable.getAttributes(), 4, 4, false);
    for (auto *fn : {&big, &stable}) {
        CHECK(fn->getReturnType()->isVoidTy());
        CHECK(fn->arg_size() == 2);
        CHECK(fn->getArg(1)->getType()->isPointerTy());
        CHECK(fn->getParamAlign(1) == llvm::Align(4));
        CHECK(!fn->hasParamAttribute(1, llvm::Attribute::ByVal));
        argument_storage(fn->getAttributes(), 1, fn == &big ? 4100 : 0);
    }
    auto chain = function(ir, "chain");
    CHECK(chain.find("alloca [4100 x i8]") == chain.npos);
    CHECK(chain.find("llvm.memcpy") == chain.npos);
    auto &forward = module.get("__huc.native.aggregate::chain");
    auto &wrap = call_to(forward, "__huc.native.aggregate::wrap");
    native_result(wrap.getAttributes(), 4, 4100, true);
    CHECK(wrap.getArgOperand(0) == forward.getArg(0));
    CHECK(ir.find("sret(") == ir.npos);
}
TEST(c_abi_indirect_result) {
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/abi/boundary.huc0";
    CompiledIR ir(p.compile());
    // This is a C record even on the native calls. Only the call to
    // exchange and its declaration use the platform's sret and byval.
    auto &reverse = ir.get("__huc.abi.boundary::reverse");
    auto &apply = ir.get("__huc.abi.boundary::apply");
    auto &main = ir.get("__huc.abi.boundary::main");
    auto check_c = [](llvm::AttributeList attrs) {
        CHECK(attrs.hasParamAttr(0, llvm::Attribute::StructRet));
        CHECK(attrs.hasParamAttr(1, llvm::Attribute::ByVal));
        argument_storage(attrs, 1, 0);
        CHECK(attrs.getParamDereferenceableBytes(0) == 0);
    };
    check_c(ir.get("exchange").getAttributes());
    check_c(call_to(reverse, "exchange").getAttributes());
    check_c(call_to(main, "exchange").getAttributes());
    native_result(reverse.getAttributes(), 8, 24, true);
    native_result(apply.getAttributes(), 8, 24, true);
    native_result(call_to(main, apply.getName()).getAttributes(), 8, 24, true);
    auto &indirect = call_to(apply);
    native_result(indirect.getAttributes(), 8, 24, true);
    CHECK(indirect.getArgOperand(0) == apply.getArg(0));
    CHECK(!indirect.paramHasAttr(1, llvm::Attribute::ByVal));
    CHECK(!reverse.hasParamAttribute(1, llvm::Attribute::ByVal));
    CHECK(reverse.getParamAlign(1) == llvm::Align(8));
    argument_storage(reverse.getAttributes(), 1, 24);
    argument_storage(apply.getAttributes(), 1, 0);
    argument_storage(apply.getAttributes(), 2, 24);
    argument_storage(call_to(main, apply.getName()).getAttributes(), 2, 24);
    argument_storage(indirect.getAttributes(), 1, 24);
}
TEST(native_abi_argument_storage) {
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/abi/arguments.huc0";
    CompiledIR ir(p.compile());
    auto &main = ir.get("__huc.abi.arguments::main");
    auto &loop = ir.get("__huc.costs.arguments::apply");
    auto &above = ir.get("__huc.costs.arguments::above");
    auto &pinned = ir.get("__huc.abi.arguments::check");
    for (auto attrs : {loop.getAttributes(), call_to(main, loop.getName()).getAttributes()}) {
        argument_storage(attrs, 0, 64);
        argument_storage(attrs, 1, 0);
        argument_storage(attrs, 2, 0);
    }
    argument_storage(above.getAttributes(), 0, 20);
    argument_storage(call_to(main, above.getName()).getAttributes(), 0, 20);
    argument_storage(pinned.getAttributes(), 0, 0);
    argument_storage(call_to(main, pinned.getName()).getAttributes(), 0, 0);
    auto &method = ir.get("__huc.abi.arguments::Source::read");
    auto &dispatch = ir.get("__huc.abi.arguments::dispatch");
    for (auto attrs : {method.getAttributes(), call_to(dispatch).getAttributes()}) {
        argument_storage(attrs, 0, 0);
        argument_storage(attrs, 1, 24);
    }
    CHECK(p.run().empty());
}
TEST(native_argument_promotion) {
    for (auto level : {OptimizationLevel::O1, OptimizationLevel::O2, OptimizationLevel::O3}) {
        test::Program p(level);
        p.request.root = HUC_TEST_ROOT "/tests/abi/arguments.huc0";
        CompiledIR ir(p.compile());
        auto &entry = ir.get("consume_length");
        auto &consumer = ir.get("__huc.abi.arguments::consume");
        auto &call = call_to(entry, consumer.getName());
        CHECK(entry.arg_size() == 2);
        CHECK(entry.getReturnType()->isIntegerTy(64));
        CHECK(consumer.arg_size() == 1);
        if (level == OptimizationLevel::O1) {
            CHECK(consumer.getReturnType()->isIntegerTy(64));
        } else {
            // The original argument slot is gone. The pointer stored in it
            // reaches the caller's counter, so it must not inherit noalias.
            CHECK(consumer.getReturnType()->isVoidTy());
            CHECK(call.getArgOperand(0) == entry.getArg(0));
            argument_storage(consumer.getAttributes(), 0, 0);
        }
        // Unlike consume, above keeps its by-value argument. The conditional
        // load of step must not prevent vectorizing the input loop.
        auto &above = ir.get("__huc.costs.arguments::above");
        bool vector_load =
            std::any_of(llvm::inst_begin(above), llvm::inst_end(above), [](auto &op) {
                return llvm::isa<llvm::LoadInst>(op) && op.getType()->isVectorTy();
            });
        CHECK(vector_load == (level >= OptimizationLevel::O2));
        CHECK(p.run().empty());
    }
}
TEST(native_abi_empty) {
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/execute/empty-abi.huc0";
    p.request.debug_info = true;
    CompiledIR ir(p.compile());
    auto &pass = ir.get("__huc.native.empty_abi::pass");
    CHECK(pass.arg_empty());
    CHECK(pass.getReturnType()->isVoidTy());
    for (auto name : {"combine", "skip", "inherited"}) {
        auto &fn = ir.get(std::string("__huc.native.empty_abi::") + name);
        CHECK(fn.arg_size() == 1);
        CHECK(fn.getArg(0)->getType()->isIntegerTy(32));
    }
    auto &via = ir.get("__huc.native.empty_abi::via");
    CHECK(call_to(via, pass.getName()).arg_empty());
    CHECK(call_to(via).arg_size() == 1);
    CHECK(ir.get("__huc.native.empty_abi::fixed").arg_size() == 2);
    CHECK(ir.get("__huc.native.empty_abi::dynamic_value").getArg(0)->getType()->isPointerTy());
}
TEST(native_abi_virtual_result) {
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/abi/results.huc0";
    CompiledIR results(p.compile());
    auto &slot = results.get("__huc.abi.results::through_slot");
    auto &load = call_to(slot);
    native_result(slot.getAttributes(), 1, 4096, true);
    native_result(load.getAttributes(), 1, 4096, true);
    CHECK(load.arg_size() == 2);
    CHECK(load.getArgOperand(0) == slot.getArg(0));
    CHECK(!load.paramHasAttr(1, llvm::Attribute::NoAlias));

    p.request.root = HUC_TEST_ROOT "/tests/execute/stable-result.huc0";
    CompiledIR stable(p.compile());
    auto &dispatch = stable.get("__huc.native.stable_result::build");
    auto &build = call_to(dispatch);
    native_result(dispatch.getAttributes(), 8, 16, false);
    native_result(build.getAttributes(), 8, 16, false);
    CHECK(build.getArgOperand(0) == dispatch.getArg(0));
}
TEST(union_empty_storage) {
    test::Program p(OptimizationLevel::O0);
    p.request.require_entry = false;
    p.source(R"(module empty;
struct [norelocate] Stable {
    let data:i64;
    fn drop(&mut self)->void{}
}
enum Nonzero:u8 { one=1 }
union U {let mut first:Stable;let mut second:Nonzero;}
union V {let mut second:Nonzero;let mut first:Stable;}
let mut table:U[4];
fn unused()->void { let mut u:U; let mut v:V[16]; }
fn use()->U* { return &table[0]; }
)");
    CompiledIR ir(p.compile());
    for (auto &ins : llvm::instructions(ir.get("__huc.empty::unused"))) {
        CHECK(!ins.mayWriteToMemory());
        CHECK(!llvm::isa<llvm::CallInst>(ins));
    }
    auto *table = ir.module->getNamedGlobal("__huc.empty::table");
    CHECK(table && llvm::isa<llvm::UndefValue>(table->getInitializer()));
    CHECK(!ir.module->getFunction("__huc.startup"));
    CHECK(!ir.module->getFunction("__huc.shutdown"));
}
TEST(union_and_enum_abi) {
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/execute/unions.huc0";
    CompiledIR ir(p.compile());
    auto &f = ir.get("__huc.native.unions::floats");
    auto &m = ir.get("__huc.native.unions::mixed");
    CHECK(f.getFunctionType() == ir.get("__huc.native.unions::c_floats").getFunctionType());
    CHECK(m.getFunctionType() == ir.get("__huc.native.unions::c_mixed").getFunctionType());
    CHECK(f.getReturnType()->isDoubleTy() && m.getReturnType()->isIntegerTy(64));
    p.request.root = HUC_TEST_ROOT "/tests/execute/enums.huc0";
    CompiledIR enums(p.compile());
    CHECK(enums.get("__huc.native.enums::code").getArg(0)->getType()->isIntegerTy(8));
    auto &decode = enums.get("__huc.native.enums::Kind::decode");
    CHECK(decode.getReturnType()->isIntegerTy(8));
    for (auto &i : llvm::instructions(decode))
        CHECK((!llvm::isa<llvm::ICmpInst, llvm::SwitchInst>(i)));
}
TEST(switch_dispatch_weights) {
    test::Program p(OptimizationLevel::O0);
    p.request.require_entry = false;
    p.source(R"(module choice;
fn hints(n:i32)->void {
    switch (n) {
        case [likely] 0, 2, 5 {}
        case [likely] 1 {}
        else [unlikely] {}
    }
}
fn full(n:bool)->i32 {
    switch (n) { case [likely] true {return 0;} case false {return 1;} }
})");
    CompiledIR ir(p.compile());
    auto inspect = [&](const char *name, bool exhaustive) {
        const llvm::SwitchInst *dispatch = nullptr;
        for (auto &op : llvm::instructions(ir.get(name)))
            if (auto *s = llvm::dyn_cast<llvm::SwitchInst>(&op)) {
                CHECK(!dispatch);
                dispatch = s;
            }
        CHECK(dispatch);
        auto *metadata = dispatch->getMetadata(llvm::LLVMContext::MD_prof);
        CHECK(metadata && metadata->getNumOperands() == dispatch->getNumCases() + 2);
        auto weight = [&](unsigned n) {
            return llvm::mdconst::extract<llvm::ConstantInt>(metadata->getOperand(n + 1))
                ->getZExtValue();
        };
        if (exhaustive) {
            CHECK(weight(0) == 0 && weight(1) > weight(2));
            CHECK(llvm::isa<llvm::UnreachableInst>(dispatch->getDefaultDest()->getTerminator()));
        } else {
            CHECK(weight(0) > 0 && weight(0) < weight(4));
            CHECK(weight(1) + weight(2) + weight(3) == weight(4));
            CHECK(dispatch->getSuccessor(1) == dispatch->getSuccessor(3));
            CHECK(dispatch->getSuccessor(1) != dispatch->getSuccessor(4));
        }
    };
    inspect("__huc.choice::hints", false);
    inspect("__huc.choice::full", true);
}
TEST(native_abi_cleanup) {
    test::Program p(OptimizationLevel::O2);
    p.request.require_entry = false;
    p.request.root = HUC_TEST_ROOT "/tests/abi/costs/handles.huc0";
    auto handles = test::read(*p.compile().find(ArtifactKind::IR));
    p.request.root = HUC_TEST_ROOT "/tests/abi/costs/buffers.huc0";
    auto buffers = test::read(*p.compile().find(ArtifactKind::IR));
    // In H4 and T2, cleanup belongs to the callee even when the caller
    // initially owned a named local.
    auto check_cleanup = [](std::string_view ir, std::string_view caller, std::string_view callee,
                            std::string_view cleanup) {
        CHECK(function(ir, caller).find(cleanup) == ir.npos);
        auto body = function(ir, callee);
        auto first = body.find(cleanup);
        CHECK(first != body.npos);
        CHECK(body.find(cleanup, first + 1) == body.npos);
    };
    check_cleanup(handles, "pass_box", "use_box", "@int_free(");
    check_cleanup(buffers, "existing", "consume", "@buffer_free(");
}
TEST(weak_c_references) {
    // The C units may disagree in either order. Only the app refers to
    // the data from HUC. The side unit also reads it in a C body.
    auto declarations = [](bool weak) {
        const std::string attr = weak ? " __attribute__((weak))" : "";
        return "int hook(void)" + attr + "; extern int value" + attr + ";";
    };
    for (bool app_weak : {false, true})
        for (bool side_weak : {false, true}) {
            test::Program p(OptimizationLevel::O0);
            p.source("module app; import side; extern \"C\" {" + declarations(app_weak) +
                     "} fn main() -> i32 { return c::hook != null && &c::value != null ? "
                     "c::value + side::call() : 0; }");
            p.request.overlays[p.tmp.path / "side.huc0"] =
                "module side; extern \"C\" {" + declarations(side_weak) +
                "int read_value(void) { return value; } } pub fn call() -> i32 { return c::hook(); "
                "}";
            CompiledIR module(p.compile());
            bool optional = app_weak && side_weak;
            CHECK(module.get("hook").hasExternalWeakLinkage() == optional);
            auto *value = module.module->getNamedGlobal("value");
            CHECK(value && value->hasExternalWeakLinkage() == optional);
            if (optional)
                CHECK(p.run().empty());
        }
}
TEST(native_abi_result_placement) {
    test::Program p(OptimizationLevel::O2);
    p.request.require_entry = false;
    p.request.root = HUC_TEST_ROOT "/tests/abi/costs/buffers.huc0";
    auto result = p.compile();
    auto ir = test::read(*result.find(ArtifactKind::IR));
    auto build = function(ir, "build");
    CHECK(build.find("sret(") == build.npos);
    CHECK(build.find("alloca") == build.npos);
    CHECK(build.find("llvm.memcpy") == build.npos);
    CompiledIR module(result);
    auto &fn = module.get("__huc.buffers::build");
    CHECK(call_to(fn, "text_init").getArgOperand(0) == fn.getArg(0));
    auto &fill = call_to(fn, "fill");
    CHECK(fill.getArgOperand(0) == fn.getArg(0));
    CHECK(fill.isTailCall());
}
TEST(native_abi_block_forwarding) {
    test::Program p(OptimizationLevel::O2);
    p.request.require_entry = false;
    p.request.root = HUC_TEST_ROOT "/tests/abi/costs/results.huc0";
    CompiledIR ir(p.compile());
    for (auto name :
         {"__huc.costs.results::make_block", "__huc.costs.results::make_block_unmarked"}) {
        auto &fn = ir.get(name);
        auto &prepare = call_to(fn, "block_prepare");
        CHECK(prepare.getArgOperand(0) == fn.getArg(0));
        CHECK(prepare.isTailCall());
        for (auto &op : llvm::instructions(fn))
            CHECK(!llvm::isa<llvm::AllocaInst>(op));
    }
}

TEST(index_address_bounds) {
    // Inspect lowering before optimization can infer additional facts.
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/execute/index-bounds.huc0";
    CompiledIR ir(p.compile());
    auto check = [&](std::string_view name, unsigned expected) {
        auto &fn = ir.get("__huc.native.index_bounds::" + std::string(name));
        unsigned count = 0;
        for (auto &op : llvm::instructions(fn)) {
            if (auto *gep = llvm::dyn_cast<llvm::GetElementPtrInst>(&op)) {
                CHECK(gep->isInBounds());
                CHECK(!gep->hasNoUnsignedWrap());
                ++count;
            }
        }
        CHECK(count == expected);
    };
    for (auto name : {"element", "address", "advance", "offset", "retreat"})
        check(name, 1);
    check("adjust", 2);
    check("distance", 0);
    check("add_bytes", 0);
}

unsigned packed_multiplies(const llvm::Function &fn) {
    unsigned packed = 0;
    for (auto &op : llvm::instructions(fn)) {
        if (op.getOpcode() != llvm::Instruction::FMul)
            continue;
        CHECK(!op.getFastMathFlags().any());
        if (auto *v = llvm::dyn_cast<llvm::FixedVectorType>(op.getType())) {
            CHECK(v->getElementType()->isFloatTy());
            packed += v->getNumElements();
        }
    }
    return packed;
}

TEST(optimized_vectorization) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O1, OptimizationLevel::O2,
                       OptimizationLevel::O3}) {
        test::Program p(level);
        const bool vectorize = level >= OptimizationLevel::O2;
        p.request.require_entry = false;
        p.request.root = HUC_TEST_ROOT "/tests/abi/costs/results.huc0";
        CompiledIR results(p.compile());
        for (auto name : {"__huc.costs.results::scale", "__huc.costs.results::scale_unmarked"}) {
            auto &fn = results.get(name);
            CHECK(packed_multiplies(fn) == (vectorize ? 16u : 0u));
            if (!vectorize)
                CHECK(std::count_if(llvm::inst_begin(fn), llvm::inst_end(fn), [](auto &op) {
                          return op.getOpcode() == llvm::Instruction::FMul;
                      }) == 1);
        }

        p.request.require_entry = true;
        p.request.root = HUC_TEST_ROOT "/tests/execute/vectorization.huc0";
        CompiledIR loop(p.compile());
        auto &fn = loop.get("__huc.native.vectorization::scale_many");
        CHECK((packed_multiplies(fn) > 0) == vectorize);
        if (!vectorize)
            CHECK(std::count_if(llvm::inst_begin(fn), llvm::inst_end(fn), [](auto &op) {
                      return op.getOpcode() == llvm::Instruction::FMul;
                  }) == 1);
    }
}
TEST(mixed_sign_vector_loops) {
    test::Program program(OptimizationLevel::O2);
    program.request.target.cpu = "haswell";
    program.request.root = HUC_TEST_ROOT "/tests/execute/mixed-sign.huc0";
    CompiledIR ir(program.compile());
    for (std::string name : {"count_less", "count_reverse", "count_narrow"}) {
        auto &fn = ir.get(name);
        for (auto &op : llvm::instructions(fn))
            if (auto *cmp = llvm::dyn_cast<llvm::ICmpInst>(&op))
                CHECK(!cmp->getOperand(0)->getType()->getScalarType()->isIntegerTy(65));
        // Vector IR alone is insufficient. An i65 comparison scalarizes
        // on AVX2 even when the loop reduction remains vectorized.
        auto obj = driver::execute(
            {HUC_OBJDUMP, "-d", "--disassemble-symbols=" + name, program.options.object.string()});
        test::success(obj);
        CHECK(obj.message.find("vpcmpgtq") != std::string::npos);
    }
#if defined(__x86_64__)
    if (__builtin_cpu_supports("avx2"))
        CHECK(program.run().empty());
#endif
}
TEST(optimized_handover) {
    test::Program p(OptimizationLevel::O2);
    p.request.root = HUC_TEST_ROOT "/tests/execute/aggregate-abi.huc0";
    auto result = p.compile();
    auto ir = test::read(*result.find(ArtifactKind::IR));
    auto direct = function(ir, "chain");
    CHECK(direct.find("::wrap\"") != direct.npos);
    CHECK(direct.find("llvm.memcpy") == direct.npos);
    CHECK(direct.find("alloca") == direct.npos);
    auto assembly =
        driver::execute({HUC_OBJDUMP, "-dr", "--no-show-raw-insn", p.options.object.string()});
    test::success(assembly);
    auto &listing = assembly.message;
    auto start = listing.find("::chain>:");
    CHECK(start != listing.npos);
    auto body = listing.substr(start, listing.find("\n\n", start) - start);
    CHECK(body.find("::wrap>") != body.npos);
    CHECK(body.find("memcpy") == body.npos);
    CHECK(body.find("memmove") == body.npos);
}
TEST(native_slot_dispatch) {
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/execute/slots.huc0";
    auto result = p.compile();
    auto ir = test::read(*result.find(ArtifactKind::IR));
    auto indirect = function(ir, "apply");
    CHECK(indirect.find("call i32 %") != indirect.npos);
    CHECK(indirect.find("br i1") == indirect.npos);
    CHECK(indirect.find("icmp") == indirect.npos);
    CHECK(indirect.find("getelementptr i8") != indirect.npos);
}
TEST(volatile_access) {
    test::Program p(OptimizationLevel::O2);
    p.request.root = HUC_TEST_ROOT "/tests/execute/c-places.huc0";
    auto result = p.compile();
    auto ir = test::read(*result.find(ArtifactKind::IR));
    CHECK(ir.find("store volatile i32 8,") != ir.npos);
    CHECK(ir.find("store volatile i32 9,") != ir.npos);
    CHECK(ir.find("load volatile i32,") != ir.npos);
}
TEST(string_address_identity) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program p(level);
        p.request.require_entry = false;
        p.source(R"(module literals;
let saved: c8* = "a" "bc";
fn [export, callconv(c)] from_global() -> c8* { return saved; }
fn [export, callconv(c)] from_literal() -> c8* { return "abc"; }
)");
        CompiledIR ir(p.compile());
        unsigned copies = 0;
        for (auto &g : ir.module->globals()) {
            if (!g.hasInitializer())
                continue;
            auto *data = llvm::dyn_cast<llvm::ConstantDataArray>(g.getInitializer());
            if (!data || !data->isCString() || data->getAsCString() != "abc")
                continue;
            CHECK(g.isConstant());
            CHECK(!g.hasGlobalUnnamedAddr());
            ++copies;
        }
        CHECK(copies == 1);
    }
}
TEST(no_runtime_globals) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program p(level);
        p.request.root = HUC_TEST_ROOT "/tests/execute/constant-table.huc0";
        auto result = p.compile();
        auto ir = test::read(*result.find(ArtifactKind::IR));
        CHECK(ir.find("__huc.startup") == ir.npos);
        CHECK(ir.find("__huc.shutdown") == ir.npos);
        CHECK(ir.find("@llvm.global_ctors") == ir.npos);
    }
    test::Fixture("let [noinit] mut g:i32;").valid();
    test::Fixture("let a:i32=1; let b:i32=*(&a);").expect(D::err_global_startup);
    test::Fixture("struct R {fn init(&mut self){}} let a:R=R();").expect(D::err_global_startup);
    test::Fixture("struct R {fn init(&mut self){}} struct S { let mut r:R; fn [fieldwise] "
                  "init(&mut self); } let mut s:S;")
        .expect(D::err_global_startup);
    test::Fixture("struct [nocopy] R {fn [fieldwise] init(&mut self);} let [noinit] mut a:R;")
        .expect(D::err_global_startup);
}

TEST(global_module_order) {
    std::string common = R"(
extern "C" {int putchar(int);}
pub struct Guard {
    let value:i32;
    fn init(&mut self, value:i32):value=value{c::putchar(value);}
    fn drop(&mut self)->void{c::putchar(self.value+32);}
}
pub fn note(n:i32)->void{c::putchar(n);}
let a:Guard=Guard(65);
)";
    std::string left = "let b:common::Guard=common::Guard(66);";
    std::string right = "let c:common::Guard=common::Guard(67);";
    std::string app = R"(
let d:common::Guard=common::Guard(68);
fn main()->i32{common::note(77);return 0;}
)";
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program p(level);
        p.source("module app; import left; import right; " + app);
        p.request.overlays[p.tmp.path / "left.huc0"] = "module left; pub import common; " + left;
        p.request.overlays[p.tmp.path / "right.huc0"] = "module right; import common; " + right;
        p.request.overlays[p.tmp.path / "common.huc0"] = "module common; " + common;
        p.compile();
        CHECK(p.run() == "ABCDMdcba");
        p.source("module app; module common; " + common + " module left; " + left +
                 " module right; " + right + " module app; " + app);
        p.compile();
        CHECK(p.run() == "ABCDMdcba");
    }
}
} // namespace

TEST(abstract_fatal_error) {
    for (auto level : {huc::OptimizationLevel::O0, huc::OptimizationLevel::O2}) {
        test::Program p(level);
        for (bool dropping : {false, true}) {
            std::string source = R"(module startup;
fn panic() -> i32 { return 7; }
struct [virtual] Base {
    fn [abstract] show(&self) -> void;
    fn dispatch(&self) -> void { self.show(); }
    fn init(&mut self) { self.dispatch(); }
}
struct Item : Base {
    fn [override] show(&self) -> void {}
    fn [fieldwise] init(&mut self);
}
fn main()->i32 { let item:Item=Item(); return 0; }
)";
            if (dropping)
                source.replace(source.find("fn init(&mut self)"),
                               std::string("fn init(&mut self)").size(),
                               "fn [fieldwise] init(&mut self); fn drop(&mut self)->void");
            p.source(std::move(source));
            p.compile();
            test::success(huc::driver::link(p.options));
            auto result = huc::driver::execute({"timeout", "10s", p.options.output.string()});
            CHECK(result.status == 1);
            CHECK(result.message ==
                  "HUC0 fatal runtime error: abstract method startup::Base::show\n");
        }
    }
    test::Fixture("fn test()->never{panic();}").expect(huc::D::err_unknown_name);
    test::Fixture("fn test()->void{panic(\"missing\");} fn panic(s:c8*)->void{}")
        .expect(huc::D::err_unknown_name);
    test::Fixture("fn test()->void{let f:fn()->void=panic;}").expect(huc::D::err_unknown_name);
    test::Fixture("fn panic()->void{} fn test()->never{panic();}").expect(huc::D::err_fallthrough);
    test::Fixture("fn panic(n:i32)->void{} fn test()->void{panic();}")
        .expect(huc::D::err_call_arity);
    test::Fixture("fn panic(n:i32)->void{} fn test()->void{panic(false);}")
        .expect(huc::D::err_type_mismatch);
    test::Fixture("fn panic()->never{for(;;){}} fn test()->never{panic();}").valid();
}
