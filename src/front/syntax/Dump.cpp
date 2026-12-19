#include "huc/front/Syntax.h"
#include <sstream>

namespace huc::syntax {
namespace {
constexpr const char *expressions[] = {"symbol",      "literal", "unary",  "binary", "assignment",
                                       "conditional", "call",    "member", "index",  "active",
                                       "intrinsic",   "old",     "array",  "error"};
constexpr const char *statements[] = {"block", "binding", "expression", "if",    "for",
                                      "while", "return",  "drop",       "break", "continue",
                                      "goto",  "switch",  "error"};
constexpr const char *decls[] = {"module", "import", "extern",     "type",  "struct", "impl",
                                 "fn",     "init",   "copy",       "drop",  "field",  "parameter",
                                 "let",    "enum",   "enumerator", "union", "error"};
constexpr const char *types[] = {"named", "pointer", "array", "fn", "error"};
} // namespace
std::string dump(const Tree &tree, const File &f) {
    std::ostringstream out;
    out << "file " << f.module << '\n';
    auto pos = [&](Span span) { out << " @" << span.begin << ".." << span.end << '\n'; };
    auto link = [&](std::string_view role, auto id) {
        if (id)
            out << ' ' << role << id.index;
    };
    auto attrs = [&](const Attributes &as) {
        for (auto &a : as) {
            out << " [" << a.name.text;
            for (auto &arg : a.args)
                out << ' ' << arg.text;
            out << ']';
        }
    };
    unsigned n = 0;
    for (auto &d : tree.decls) {
        auto idx = n++;
        if (d.span.file != f.id)
            continue;
        out << 'd' << idx << ' ' << decls[d.kind] << ' ' << d.name.text << d.path.str();
        if (d.published)
            out << " pub";
        if (d.mut)
            out << " mut";
        if (d.forward)
            out << " forward";
        if (d.alias)
            out << " as " << d.alias.text;
        attrs(d.attributes);
        link("t", d.type);
        link("e", d.value);
        link("s", d.body);
        for (auto member : d.members)
            link("d", member);
        for (auto &init : d.initializers) {
            out << " init=" << init.field.text;
            link("e", init.value);
        }
        pos(d.span);
    }
    n = 0;
    for (auto &t : tree.types) {
        auto idx = n++;
        if (t.span.file != f.id)
            continue;
        out << 't' << idx << ' ' << types[t.kind] << ' ' << t.name.str() << t.count.text;
        if (t.writable)
            out << " mut";
        attrs(t.attributes);
        for (auto arg : t.params)
            link("t", arg);
        link("element=t", t.element);
        pos(t.span);
    }
    n = 0;
    for (auto &s : tree.statements) {
        auto idx = n++;
        if (s.span.file != f.id)
            continue;
        out << 's' << idx << ' ' << statements[s.kind];
        if (s.label)
            out << " label " << s.label.text;
        if (s.root)
            out << ' ' << s.root.text;
        attrs(s.attributes);
        link("d", s.binding);
        link("s", s.init);
        link("e", s.expr);
        for (auto update : s.updates)
            link("update=e", update);
        link("body=s", s.body);
        attrs(s.else_attributes);
        link("else=s", s.otherwise);
        for (auto &arm : s.arms) {
            out << (arm.values.empty() ? " else" : " case");
            attrs(arm.attributes);
            for (auto value : arm.values)
                link("e", value);
            link("body=s", arm.body);
        }
        for (auto item : s.statements)
            link("s", item);
        pos(s.span);
    }
    n = 0;
    for (auto &e : tree.exprs) {
        auto idx = n++;
        if (e.span.file != f.id)
            continue;
        out << 'e' << idx << ' ' << expressions[e.kind] << ' ';
        if (e.kind == Expr::Intrinsic && !e.path.parts.empty())
            out << json_quote(e.op.text) << " ." << e.path.str(".");
        else
            out << json_quote(e.path.parts.empty() ? e.op.text : e.path.str());
        link("t", e.target);
        for (auto arg : e.args)
            link("e", arg);
        pos(e.span);
    }
    return out.str();
}
} // namespace huc::syntax
