#include "huc0/Target.h"
#include "support/Test.h"
#include "clang/Backend.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include <stdexcept>

using namespace huc;
namespace c = huc::foreign;

struct Probe {
    Sources sources;
    Diagnostics diags;
    c::Session session;
    explicit Probe(OptimizationLevel level) : session(sources, diags, {.optimization = level}) {}
    c::UnitId parse(std::string name, std::vector<std::string> blocks,
                    std::vector<c::Import> imports = {}) {
        c::Unit u{name, std::filesystem::current_path(), {}, std::move(imports)};
        for (auto &text : blocks) {
            auto id = sources.add(name + std::to_string(u.blocks.size()) + ".huc0", text);
            u.blocks.push_back({id, 0, static_cast<uint32_t>(text.size())});
        }
        return session.parse(std::move(u));
    }
    void require_valid() {
        if (diags.failed()) {
            std::string log;
            for (auto &d : diags.all())
                log += render(d, sources);
            throw std::runtime_error(log);
        }
    }
};
void exercise(OptimizationLevel level) {
    Probe p(level);
    auto lib =
        p.parse("library",
                {"#include <stddef.h>\nstruct N; int changed[]; int tentative[]; int global = 7;\n"
                 "int external(void) { return 13; }\n"
                 "extern inline int increment(int x) { return x+1; }\n"
                 "inline int twice(int x) { return x*2; } extern int twice(int);\n"
                 "static inline int helper(int x) { return x+2; }",
                 "int changed[4]; struct N { int n; }; struct Big { long a,b,c; };"
                 "void parts(signed char c, int i, struct Big b);"});
    p.require_valid();
    auto &s = p.session;
    auto early = s.lookup({lib, 1}, "struct_N", {});
    auto late = s.lookup({lib, 2}, "struct_N", {});
    CHECK(early && late);
    CHECK(!s.complete(s.decl(early).type, {lib, 1}));
    CHECK(s.complete(s.decl(late).type, {lib, 2}));
    CHECK(s.type(s.decl(s.lookup({lib, 1}, "changed", {})).type).count == 0);
    CHECK(s.type(s.decl(s.lookup({lib, 2}, "changed", {})).type).count == 4);
    CHECK(s.type(s.decl(s.lookup({lib, 2}, "tentative", {})).type).count == 0);
    auto other =
        p.parse("other", {"#include <stddef.h>\nint other(void) {return sizeof(size_t);}"});
    p.require_valid();
    auto app =
        p.parse("app", {"int from_c(void){ return global+external()+increment(3)+twice(3); }"},
                {{lib}, {other}});
    p.require_valid();
    CHECK(s.type(s.decl(s.lookup({app, 0}, "tentative", {})).type).count == 1);
    c::Bridge cb(s);
    auto abi = cb.classify(s.decl(s.lookup({lib, 2}, "parts", {})).type);
    CHECK(abi.result.kind == c::Pass::Ignore && abi.args.size() == 3);
    CHECK(abi.args[0].kind == c::Pass::Extend && abi.args[0].sign);
    CHECK(abi.args[1].kind == c::Pass::Direct);
    CHECK(abi.args[2].kind == c::Pass::Indirect && abi.args[2].byval);
    auto &ctx = cb.context();
    backend::Target machine(cb, p.diags, {}, level);
    llvm::Module module("test", ctx);
    module.setTargetTriple(llvm::Triple(cb.triple()));
    module.setDataLayout(cb.layout());
    llvm::IRBuilder<> b(ctx);
    auto *main = llvm::Function::Create(llvm::FunctionType::get(b.getInt32Ty(), false),
                                        llvm::GlobalValue::ExternalLinkage, "main", module);
    cb.defaults(*main);
    b.SetInsertPoint(llvm::BasicBlock::Create(ctx, "entry", main));
    auto import = [&](c::UnitId unit, const char *name) {
        auto *fn = llvm::cast<llvm::Function>(cb.reference(s.lookup({unit, 2}, name, {}), module));
        return module.getOrInsertFunction(fn->getName(), fn->getFunctionType());
    };
    auto helper = import(lib, "helper");
    auto *sum = b.CreateCall(helper, {b.CreateCall(import(app, "from_c"))});
    b.CreateRet(b.CreateSub(sum, b.getInt32(32)));
    auto linked = cb.link(module);
    p.require_valid();
    CHECK(linked);
    CHECK(!llvm::verifyModule(module, &llvm::errs()));
    for (auto name : {"increment", "external", "twice", "tentative", "global"})
        CHECK(module.getNamedValue(name) && !module.getNamedValue(name)->isDeclaration());
    CHECK(machine.optimize(module));
    if (level == OptimizationLevel::O2)
        CHECK(!module.getNamedValue("__huc.foreign.HUC_0.helper"));
    CHECK(!machine.object(module).empty());
    p.require_valid();
}
TEST(clang_unoptimized) {
    exercise(OptimizationLevel::O0);
}
TEST(clang_optimized) {
    exercise(OptimizationLevel::O2);
}
TEST(clang_split_declaration) {
    Probe bad(OptimizationLevel::O0);
    bad.parse("split", {"int x", "= 3;"});
    CHECK(bad.diags.failed());
}
TEST(clang_backend_location) {
    Probe p(OptimizationLevel::O0);
    p.parse("bad_asm", {"int before;", R"(
        void f(int x) { __asm__ volatile ("bad %0" :: "i"(x)); }
    )"});
    p.require_valid();
    c::Bridge bridge(p.session);
    backend::Target machine(bridge, p.diags, {}, OptimizationLevel::O0);
    llvm::Module module("test", bridge.context());
    module.setTargetTriple(llvm::Triple(bridge.triple()));
    module.setDataLayout(bridge.layout());
    CHECK(bridge.link(module));
    CHECK(machine.optimize(module));
    CHECK(machine.object(module).empty());
    CHECK(p.diags.failed());
    CHECK(p.diags.all().front().span.file == FileId{1});
}

TEST(clang_layout_only_record) {
    Probe p(OptimizationLevel::O0);
    auto unit = p.parse("layout", {"#pragma pack(push,1)\nstruct R {char a; unsigned b:3; unsigned "
                                   "c:7; long d;};\n#pragma pack(pop)"});
    p.require_valid();
    auto &s = p.session;
    auto c_type = s.decl(s.lookup({unit, 1}, "struct_R", {})).type;
    auto u32 = s.scalar(c::Kind::Unsigned, 4);
    std::vector<c::MemberLayout> members = {
        {s.scalar(c::Kind::Char, 1)}, {u32, 0, 3}, {u32, 0, 7}, {s.scalar(c::Kind::Signed, 8)}};
    auto h = s.record(members, 1, 0);
    auto &actual = s.type(h), &expected = s.type(c_type);
    if (actual.size != expected.size)
        throw std::runtime_error(
            std::to_string(actual.size) + " vs " + std::to_string(expected.size) + " fields " +
            std::to_string(actual.fields.size()) + " " + std::to_string(expected.fields.size()));
    CHECK(actual.size == expected.size);
    CHECK(actual.align == expected.align);
    CHECK(actual.fields.size() == expected.fields.size());
    for (size_t i = 0; i < members.size(); ++i)
        CHECK(actual.fields[i].bit_offset == expected.fields[i].bit_offset);
}

TEST(clang_variable_alignment) {
    Probe p(OptimizationLevel::O0);
    auto unit = p.parse("layout", {R"(
typedef short __attribute__((aligned(1))) Low;
extern Low low;
extern Low items[];
extern short regular[];
extern short raised[] __attribute__((aligned(8)));
)"});
    p.require_valid();
    for (auto [name, alignment] :
         {std::pair{"low", 1u}, {"items", 1u}, {"regular", 2u}, {"raised", 8u}}) {
        auto &var = p.session.decl(p.session.lookup({unit, 1}, name, {}));
        CHECK(var.alignment == alignment);
        CHECK(p.session.type(var.type).align == 2);
    }
}

TEST(clang_history_against_source_prefixes) {
    // Ask C at the end of each prefix, before C's end-of-unit rules
    // complete tentative arrays. The main session parses all blocks once.
    std::vector<std::string> blocks = {"struct Node; int changing[]; int tentative[];",
                                       "struct Node {int x;}; int changing[4];", "int late(void);"};
    Probe all(OptimizationLevel::O0);
    auto unit = all.parse("complete", blocks);
    auto consumer = all.parse("consumer", {}, {{unit}});
    auto &session = all.session;
    session.check_imports();
    all.require_valid();
    std::string prefix;
    for (uint32_t k = 1; k <= blocks.size(); ++k) {
        prefix += blocks[k - 1] + "\n";
        for (auto [name, query] :
             {std::pair{"struct_Node", "sizeof(struct Node)"},
              std::pair{"changing", "sizeof(changing)"},
              std::pair{"tentative", "sizeof(tentative)"}, std::pair{"late", "sizeof(&late)"}}) {
            Probe reference(OptimizationLevel::O0);
            reference.parse("reference", {prefix + "static_assert(" + query + ">0);"});
            auto pos = c::Position{unit, k};
            auto decl = session.lookup(pos, name, {}, false);
            bool usable = decl && session.complete(session.decl(decl).type, pos);
            CHECK(usable == !reference.diags.failed());
        }
    }
    auto imported = session.lookup({consumer, 0}, "tentative", {});
    CHECK(imported && session.type(session.decl(imported).type).count == 1);
    all.require_valid();
}
