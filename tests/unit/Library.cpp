#include "huc/front/Syntax.h"
#include "support/Programs.h"

using namespace huc;

namespace {
// Until staging exists, exercise the actual std bodies in a HUC0 overlay.
// Only the four known guards and the test element types are supported.
std::string native_std(std::string source, std::string_view element,
                       std::string *private_headers = nullptr) {
    Sources sources;
    Diagnostics diags;
    syntax::File file{.id = sources.add("std.huc1", std::move(source))};
    syntax::lex(file, sources, diags);
    CHECK(!diags.failed());
    auto &tokens = file.tokens;
    auto after_block = [&](size_t i) {
        CHECK(tokens.at(i).text == "{");
        int depth = 1;
        while (depth) {
            auto word = tokens.at(++i).text;
            depth += (word == "{") - (word == "}");
        }
        return i + 1;
    };
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].text != "if1")
            continue;
        size_t open = i + 1;
        std::string guard;
        while (tokens.at(open).text != "{")
            guard += tokens[open++].text;
        bool keep = guard == "(meta::emitting())";
        if (guard == "(is_basic<T>())")
            keep = element == "c8";
        else if (guard == "(is_copyable<T>())")
            keep = element != "Ticket";
        else
            CHECK(keep || guard == "(!is_relocatable<T>())");
        size_t end = after_block(open);
        size_t next = tokens.at(end).text == "else" ? after_block(end + 1) : end;
        CHECK(keep || next == end);
        for (size_t j = i; j < next; ++j)
            if (!keep || j <= open || j >= end - 1)
                tokens[j].text = {};
    }
    std::string_view original = *sources[file.id].buffer;
    std::string out;
    size_t cursor = 0;
    for (size_t i = 0; i < tokens.size(); ++i) {
        out += original.substr(cursor, tokens[i].span.begin - cursor);
        cursor = tokens[i].span.end;
        auto word = tokens[i].text;
        if (word.empty())
            continue;
        // Ordinary HUC0 imports share C declarations. Model the special
        // visibility of std with a private import of its actual C block.
        if (word == "extern") {
            CHECK(private_headers && private_headers->empty());
            CHECK(tokens.at(i + 1).text == "\"C\"");
            CHECK(tokens.at(i + 2).kind == syntax::TokenKind::CBlock);
            i += 2;
            cursor = tokens[i].span.end;
            *private_headers = "module std_headers;\nextern \"C\" ";
            *private_headers += tokens[i].text;
            out += "import std_headers as _;";
            continue;
        }
        out += word == "T" ? element : word;
        if (word == "Slice" || word == "Vector" || word == "allocate" || word == "deallocate") {
            CHECK(tokens.at(++i).text == "<");
            auto arg = tokens.at(++i).text;
            CHECK(arg == "T" || arg == "c8");
            out += '_';
            out += arg == "T" ? element : arg;
            if (tokens.at(i + 1).text == ":") {
                i += 2;
                CHECK(tokens.at(i).text == "auto");
            }
            CHECK(tokens.at(++i).text == ">");
            cursor = tokens[i].span.end;
        }
    }
    return out;
}

void bind_std(test::Program &p) {
    p.request.import_roots = {p.tmp.path};
    std::string headers;
    p.request.overlays[p.tmp.path / "std.huc0"] =
        native_std(test::read(HUC_TEST_ROOT "/lib/std.huc1"), "c8", &headers);
    CHECK(!headers.empty());
    p.request.overlays[p.tmp.path / "std_headers.huc0"] = std::move(headers);
}

void bind_vectors(test::Program &p) {
    bind_std(p);
    auto src = test::read(HUC_TEST_ROOT "/lib/std.huc1");
    auto begin = src.find("pub fn allocate<");
    auto end = src.find("fn length_of(");
    CHECK(begin < end && end != src.npos);
    auto families = src.substr(begin, end - begin);
    auto &library = p.request.overlays.at(p.tmp.path / "std.huc0");
    library += native_std(families, "String");
    library += R"(
pub struct [nocopy, align(64)] Ticket {
    let id: i32;
    let trace: mut i32*;
    fn [fieldwise] init(&mut self, id: i32, trace: mut i32*);
    fn drop(&mut self) -> void { *self.trace = *self.trace * 10 + self.id; }
}
)";
    library += native_std(families, "Ticket");
}

// Exercise the library bodies with the current HUC0 compiler. Leave out
// frame queries and module actions. The fixture supplies stable bytes,
// distinct origin records and a failure exit. It cannot interpret HUC1.
void bind_builders(test::Program &p) {
    bind_std(p);
    std::string src = test::read(HUC_TEST_ROOT "/lib/meta.huc1");
    auto queries = src.find("pub fn emitting<>()");
    CHECK(queries != src.npos);
    src.erase(queries);
    // The remaining functions have no type parameters. HUC0 string
    // literals bind to c8* instead of receiving HUC1's contextual Text.
    for (auto pos = src.find("<>("); pos != src.npos; pos = src.find("<>(", pos))
        src.erase(pos, 2);
    constexpr std::string_view error = "error(message: Text)";
    CHECK(src.find(error) != src.npos);
    src.replace(src.find(error), error.size(), "error(message: c8*)");
    src += R"(
extern "C" {
    #include <stdio.h>
    #include <stdlib.h>
}
let mut pool: c8[4096];
let mut used: usize;
pub struct Origin {
    let mut length: usize;
    let mut left: Origin*;
    let mut right: Origin*;
    fn [fieldwise] init(&mut self);
}
let mut origins: Origin[64];
let mut count: usize;

// Test host cleanup, outside the lifetime of all simulated snapshots.
pub fn clear_fixture() -> void {
    while (count != 0) {
        count -= 1;
        origins[count] = Origin();
    }
    while (used != 0) {
        used -= 1;
        pool[used] = 0;
    }
}
pub fn error(message: c8*) -> never {
    c::puts(message);
    clear_fixture();
    c::exit(17);
}
fn snapshot(bytes: std::StringView) -> std::StringView {
    if (bytes.size() > 4096 - used) { error("fixture full"); }
    let first: usize = used;
    for (let mut i: usize = 0; i < bytes.size(); i += 1) {
        if (pool[used] != 0) { error("stale snapshot byte"); }
        pool[used] = bytes.at(i);
        used += 1;
    }
    return std::StringView(&pool[first], bytes.size());
}
fn concatenate(left: Text, right: Text) -> Text {
    let mut buffer: std::String = std::String(left.view());
    buffer.append(right.view());
    return Text(buffer.view());
}
fn record(source: Text, left: Origin*, right: Origin*) -> Origin* {
    if (count == 64) { error("fixture full"); }
    if ((left == null) != (right == null)) { error("missing origin"); }
    if (left && left->length + right->length != source.size()) { error("wrong origin sizes"); }
    let entry: mut Origin* = &origins[count];
    if (entry->length != 0 || entry->left || entry->right) { error("stale origin"); }
    count += 1;
    entry->length = source.size();
    entry->left = left;
    entry->right = right;
    return entry;
}
)";
    p.request.overlays[p.tmp.path / "meta.huc0"] = std::move(src);
}
} // namespace

TEST(library_private_c_headers) {
    for (auto module : {"std", "facade"}) {
        test::Program p(OptimizationLevel::O0);
        bind_std(p);
        p.request.overlays[p.tmp.path / "facade.huc0"] = "module facade; pub import std;";
        auto imports = std::string("module app; import ") + module + ";\n";
        p.source(imports + R"(fn main() -> i32 { return c::puts("hidden"); })");
        auto analysis = huc0_analyze(p.request);
        CHECK(analysis.diagnostics().size() == 1);
        CHECK(analysis.diagnostics().front().id == D::err_c_name);

        p.source(imports + R"(extern "C" {
#if defined(EOF) || defined(EXIT_FAILURE)
#error "std exposed its headers"
#endif
#include <stdio.h>
#ifndef EOF
#error "the application's own include was suppressed"
#endif
}
fn main() -> i32 {
    let text: std::String = std::String("visible");
    return c::puts(text.data()) < 0 ? 1 : 0;
}
)");
        auto record = p.tmp.path / "inputs.json";
        p.request.write_dependency_record = record;
        p.compile();
        p.request.write_dependency_record.reset();
        p.request.dependency_record = record;
        p.compile();
        CHECK(p.run() == "visible\n");
    }
}

TEST(library_text) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program p(level);
        p.request.root = HUC_TEST_ROOT "/tests/library/text.huc0";
        bind_std(p);
        p.compile();
        CHECK(p.run().empty());
    }
}

TEST(library_vectors) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program p(level);
        p.request.root = HUC_TEST_ROOT "/tests/library/vectors.huc0";
        bind_vectors(p);
        p.compile();
        CHECK(p.run().empty());
    }
}

TEST(library_noncopyable_vector) {
    test::Program p(OptimizationLevel::O0);
    bind_vectors(p);
    p.source(R"(module test.bad;
import std;
fn main() -> i32 {
    let tickets: std::Vector_Ticket = std::Vector_Ticket();
    let duplicate: std::Vector_Ticket = copy tickets;
    return 0;
}
)");
    auto result = huc0_analyze(p.request);
    CHECK(!result.succeeded());
    CHECK(result.diagnostics().size() == 1);
    CHECK(result.diagnostics().front().id == D::err_copy_unavailable);
}

TEST(library_builders) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program p(level);
        p.request.root = HUC_TEST_ROOT "/tests/library/builders.huc0";
        bind_builders(p);
        p.compile();
        CHECK(p.run().empty());
    }
}

TEST(library_bad_holes) {
    auto check = [](std::string expression, std::string message) {
        test::Program p(OptimizationLevel::O0);
        bind_builders(p);
        p.source(R"(module test.bad;
import std;
import meta;
fn main() -> i32 {
    let text: meta::Text = meta::Text(std::StringView("é"));
    let hole: meta::Code = meta::around(text, text);
    )" + expression +
                 R"(;
    return 0;
}
)");
        p.compile();
        test::success(driver::link(p.options));
        auto result = driver::execute({"timeout", "10s", p.options.output.string()});
        CHECK(result.status == 17);
        CHECK(result.message == message + "\n");
    };
    check("meta::join(hole, hole)", "joined code has two holes");
    check("meta::Code(text, true, 1, null, null)", "code hole must be on a UTF-8 boundary");
    check("meta::Code(text, true, 3, null, null)", "code hole must be on a UTF-8 boundary");
}
