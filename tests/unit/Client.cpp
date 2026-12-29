#include "huc/common/Numbers.h"
#include "huc/huc0/Compiler.h"
#include "support/Test.h"

using namespace huc;

// This target gets the pinned LLVM headers only through the public HUC API.
TEST(public_client_numbers) {
    auto wide = Integer("1").shift("<<", 64);
    CHECK(wide.str() == "18446744073709551616");
}

TEST(public_client) {
    test::Directory temp;
    Huc0CompileRequest request;
    request.root = temp.path / "demo.huc0";
    request.output_directory = temp.path / "output";
    request.overlays[request.root] =
        "module demo; import lib; fn main()->i32{return lib::answer();}";
    request.overlays[temp.path / "lib.huc0"] = "module lib; pub fn answer()->i32{return 0;}";
    auto snapshot = huc0_analyze(request);
    CHECK(snapshot.succeeded());
    CHECK(snapshot.dependencies().modules.size() == 2);
    CHECK(!std::filesystem::exists(request.output_directory));
    request.emit_object = true;
    auto compiled = huc0_compile(request);
    CHECK(compiled.succeeded());
    CHECK(compiled.analysis.diagnostics().empty());
    CHECK(compiled.artifacts.size() == 3);
    CHECK(!compiled.find(ArtifactKind::Bitcode));
    CHECK(std::filesystem::exists(compiled.find(ArtifactKind::Object).value()));
    CHECK(compiled.analysis.hir_dump() == snapshot.hir_dump());
    CHECK(compiled.analysis.mir_dump() == snapshot.mir_dump());
}

TEST(public_editor_queries) {
    AnalysisRequest request{.root = "edit.huc0", .revision = 9};
    auto &source = request.overlays[request.root];
    source = R"(module edit;
enum Tag : i8 { low = -1, high = 1, alias = Tag::high }
union Cell {let mut value:i32; let mut ratio:f32;}
struct [base] Header {let kind:Tag;}
struct Row : Header {let cell:Cell;}
fn read(p:Row*)->i32 {
    let again:i32=0;
    label again: switch(p->kind) {
        case Tag::low { return again; }
        case Tag::alias { return p->cell.value; }
    }
})";
    auto a = huc0_analyze(request);
    CHECK(a.succeeded());
    auto file = a.sources().find(request.root).value();
    auto list = a.declarations(file);
    CHECK(!list.empty());
    uint32_t next = 0;
    unsigned labels = 0, locals = 0;
    for (auto &item : list) {
        CHECK(item.is_declaration);
        CHECK(item.occurrence.begin >= next);
        next = item.occurrence.end;
        CHECK(a.sources().text(item.occurrence) == item.name);
        if (item.name == "again") {
            labels += item.kind == SymbolInfo::Kind::Label;
            locals += item.kind == SymbolInfo::Kind::Local;
        }
    }
    CHECK(labels == 1 && locals == 1);
    CHECK(!a.type_at(file, source.find("again: switch")));
    auto tag = a.layout_at(file, source.find("Tag")).value();
    CHECK(tag.kind == TypeLayout::Kind::Enum && tag.representation == "i8");
    CHECK(tag.enumerators.size() == 3 && tag.enumerators[0].constant_value == "-1");
    auto alias = a.symbol_at(file, source.rfind("alias")).value();
    CHECK(alias.kind == SymbolInfo::Kind::Enumerator && !alias.is_declaration);
    CHECK(alias.constant_value == "1" && a.sources().text(alias.original) == "high");
    CHECK(a.sources().text(alias.definition) == "alias");
    auto record = a.layout_at(file, source.find("Row")).value();
    CHECK(record.size == 8 && record.alignment == 4 && record.fields.size() == 2);
    CHECK(record.fields[0].symbol.name == "kind" && record.fields[1].bit_offset == 32);
    auto cell = a.layout_at(file, record.fields[1].symbol.declaration.begin).value();
    CHECK(cell.kind == TypeLayout::Kind::Union && cell.fields.size() == 2);
    CHECK(cell.fields[0].bit_offset == 0 && cell.fields[1].bit_offset == 0);
    auto flow = a.control_flow_at(file, source.find("return again")).value();
    CHECK(flow.function.name == "read");
    unsigned switches = 0;
    for (auto &block : flow.blocks) {
        if (block.exit == ControlFlow::Block::Exit::Switch) {
            ++switches;
            CHECK(block.successors.size() == 2 && block.reachable);
            for (auto edge : block.successors)
                CHECK(flow.blocks[edge].exit == ControlFlow::Block::Exit::Return);
        }
    }
    CHECK(switches == 1);
    CHECK(!a.control_flow_at(file, source.find("Cell")));
    CHECK(!a.layout_at(file, UINT32_MAX));
    CHECK(a.declarations(FileId{123456}).empty());

    // A new, incomplete edit cannot invalidate an earlier snapshot.
    ++request.revision;
    source = "module edit; union Cell; fn broken()->i32 { return ;";
    auto b = huc0_analyze(request);
    CHECK(!b.succeeded() && b.revision() == 10);
    auto here = b.sources().find(request.root).value();
    CHECK(!b.symbol_at(here, source.find("Cell")));
    CHECK(!b.layout_at(here, source.find("Cell")));
    CHECK(!b.control_flow_at(here, source.find("return")));
    CHECK(a.revision() == 9 && a.sources().text(alias.original) == "high");
}

TEST(public_invalid_impl_target) {
    AnalysisRequest r{.root = "edit.huc0"};
    auto &src = r.overlays[r.root];
    for (auto declaration : {"type T=i32;", "let mut T:i32;", "struct T;"}) {
        src = std::string("module edit; ") + declaration + " impl T{}";
        auto a = huc0_analyze(r);
        auto file = a.sources().find(r.root).value();
        CHECK(a.diagnostics().size() == 1);
        auto &target = a.diagnostics().front();
        CHECK(target.id == D::err_impl_target && target.span.begin == src.rfind("T"));
        auto use = a.symbol_at(file, target.span.begin).value();
        CHECK(!use.is_declaration && use.declaration.begin == src.find("T"));
        CHECK(target.notes.at(0).id == D::note_declaration);
        CHECK(target.notes.at(0).span == use.declaration);
        CHECK(a.references(file, use.declaration.begin).size() == 2);
    }
}

TEST(public_instruction_queries) {
    test::Directory work;
    Huc0CompileRequest request;
    request.root = work.path / "twice.huc0";
    request.output_directory = work.path / "out";
    auto &source = request.overlays[request.root];
    source = R"(module twice;
fn [noinline] sum(x:i32)->i32 {
    let mut total:i32=0;
    total += x;
    total += x;
    return total;
}
fn main()->i32 { return sum(21)-42; }
)";
    request.debug_info = true;
    auto compiled = huc0_compile(request);
    CHECK(compiled.succeeded());
    auto file = compiled.analysis.sources().find(request.root).value();
    auto &map = compiled.instructions;
    CHECK(!map.ranges().empty() && !map.at(0) && !map.at(UINT64_MAX));
    auto span = [&](size_t at) {
        return Span{file, static_cast<uint32_t>(at), static_cast<uint32_t>(at + 2)};
    };
    auto a = span(source.find("+=")), b = span(source.rfind("+="));
    auto first = map.for_source(a), second = map.for_source(b);
    CHECK(!first.empty() && !second.empty());
    for (auto &r : first) {
        CHECK(r.site.begin < a.end && r.site.end > a.begin);
        CHECK(map.at(r.begin) == r && map.at(r.end - 1) == r);
        CHECK(map.at(r.end) != r);
    }
    for (auto &r : second) {
        CHECK(r.site.begin < b.end && r.site.end > b.begin);
        CHECK(!r.function_fallback);
    }
    CHECK(first.back().end <= second.front().begin);
    CHECK(map.for_source({file, b.begin, b.begin}).empty());
    CHECK(map.for_source({FileId{100}, 0, 123}).empty());
    request.write_source_maps = false;
    auto plain = huc0_compile(request);
    CHECK(plain.succeeded() && plain.instructions.ranges().empty());
    CHECK(plain.instructions.for_source(a).empty());
}

TEST(public_c_layout_queries) {
    AnalysisRequest request{.root = "edit.huc0"};
    auto &source = request.overlays[request.root];
    source = R"(module edit;
extern "C" { struct Event; }
type Pending = c::struct_Event;
type Handle = Pending*;
extern "C" {
    struct Event { char kind; unsigned int old; unsigned int ready : 1; };
}
let n:usize = offset_of<c::struct_Event>(.old);
)";
    auto snapshot = huc0_analyze(request);
    CHECK(snapshot.succeeded());
    auto file = snapshot.sources().find(request.root).value();
    CHECK(!snapshot.layout_at(file, source.find("struct_Event")));
    CHECK(!snapshot.layout_at(file, source.find("Pending")));
    CHECK(!snapshot.layout_at(file, source.rfind("Pending")));
    CHECK(snapshot.layout_at(file, source.find("Handle"))->kind == TypeLayout::Kind::Pointer);
    auto event = snapshot.layout_at(file, source.rfind("struct_Event")).value();
    CHECK(snapshot.sources().text(event.declaration) == "Event");
    CHECK(event.kind == TypeLayout::Kind::Structure && event.fields.size() == 3);
    CHECK(event.fields[1].bit_offset == 32);
    CHECK(event.fields[2].bit_width == 1);
    auto field = snapshot.symbol_at(file, source.rfind("old")).value();
    CHECK(field.kind == SymbolInfo::Kind::Field);
    CHECK(snapshot.sources().text(field.declaration) == "old");
    CHECK(snapshot.references(file, source.find("old")).size() == 2);
}

TEST(public_init_links) {
    AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    src = R"(module app;
struct Item {
    fn init(&mut self, x:i32);
    fn init(&mut self, x:i64);
    let x:i32;
}
impl Item {fn init(&mut self, value:i32) : x=value {}}
impl Item {fn init(&mut self, value:i64) : x=as<i32>(value) {}}
)";
    auto a = huc0_analyze(r);
    CHECK(a.succeeded());
    auto file = a.sources().find(r.root).value();
    for (std::string type : {"i32", "i64"}) {
        auto decl = src.find("init(&mut self, x:" + type);
        auto definition = src.find("init(&mut self, value:" + type);
        CHECK(a.symbol_at(file, decl).value().definition.begin == definition);
        CHECK(a.symbol_at(file, definition).value().declaration.begin == decl);
        CHECK(a.references(file, decl).size() == 2);
    }
    auto local = a.symbol_at(file, src.find("value {}")).value();
    CHECK(local.declaration.begin == src.find("value:i32"));
    CHECK(a.references(file, src.find("let x:") + 4).size() == 3);
}
