#include "huc/common/Options.h"
#include "support/Test.h"

using namespace huc;
TEST(source_overlay) {
    Sources s({{"example.huc0", "abc\nxyz"}});
    std::string err;
    auto id = s.load("example.huc0", err);
    CHECK(id);
    CHECK(s[id].locate(4).line == 2);
    CHECK(s[id].locate(6).column == 3);
    CHECK(s[id].line(1) == "abc");
    CHECK(s[id].offset({2, 2}) == 5);
    CHECK(s.text({id, 1, 3}) == "bc");
    s.set_module(id, "demo.main");
    CHECK(s[id].logical_name == "demo/main.huc0");
}
TEST(source_private_buffers) {
    Sources sources;
    auto input = sources.add("one.huc1", "original");
    auto a = sources.add_buffer("one.huc1", "first\nline");
    auto b = sources.add_buffer("one.huc1", "second");
    CHECK(a != b && a != input && b != input);
    CHECK(sources.find("one.huc1") == input);
    CHECK(sources[a].path.empty() && sources[a].line(2) == "line");
    CHECK(sources[b].logical_name == "one.huc1");
}
TEST(diagnostic_templates) {
    Diagnostics d;
    d.report(D::err_unknown_name, {}, {"{example}"}).note(D::note_source, {});
    CHECK(d.failed());
    CHECK(d.all().front().message() == "no declaration of '{example}' is visible here");
    CHECK(render(d.all().front(), Sources{}, true).find("\"name\":\"{example}\"") !=
          std::string::npos);
    d.report(D::warn_self_address, {}, {"x", "y"});
    CHECK(d.all().size() == 1);
}

TEST(diagnostic_json_encoding) {
    std::string invalid(1, static_cast<char>(0xff));
    CHECK(json_quote(invalid) == "\"\xef\xbf\xbd\"");
    CHECK(json_quote("é\n") == "\"é\\u000a\"");
}

TEST(internal_report_owns_context) {
    CompilerError error("fixture", "bad operation");
    {
        Sources files;
        auto parent = files.add("author.huc0", "abc\ndef");
        auto origin = files.origins.add({Span{parent, 5, 6}, {}, "generated expression"});
        auto source = files.add("generated.huc0", "xyz", origin);
        error.where = {source, 2, 3};
        error.describe(files, "math::increment");
    }
    auto report = error.report();
    for (auto part :
         {"fixture", "bad operation", "math::increment", "generated.huc0:1:3", "author.huc0:2:2"})
        CHECK(report.find(part) != report.npos);
}
