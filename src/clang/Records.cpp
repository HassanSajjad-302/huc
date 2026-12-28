#include "clang/Basic/TargetInfo.h"
#include "clang/Basic/Version.h"
#include "clang/Internal.h"
#include "clang/Lex/HeaderSearchOptions.h"
#include "clang/Lex/Preprocessor.h"
#include "llvm/Support/JSON.h"
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace huc::foreign {
namespace json = llvm::json;
namespace fs = std::filesystem;
namespace {
constexpr int format_version = 1;
CSettings normalized(CSettings s) {
    for (auto &path : s.include_paths)
        path = Sources::normalize(path);
    if (!s.sysroot.empty())
        s.sysroot = Sources::normalize(s.sysroot);
    return s;
}
struct InvalidRecord {
    std::string reason;
};

const json::Object &object(const json::Value &v) {
    if (auto *o = v.getAsObject())
        return *o;
    throw InvalidRecord{"expected an object"};
}
const json::Array &array(const json::Object &o, llvm::StringRef key) {
    if (auto *a = o.getArray(key))
        return *a;
    throw InvalidRecord{"missing array " + key.str()};
}
std::string str(const json::Object &o, llvm::StringRef key) {
    if (auto a = o.getString(key))
        return a->str();
    throw InvalidRecord{"missing string " + key.str()};
}
uint64_t integer(const json::Object &o, llvm::StringRef key) {
    if (auto n = o.getInteger(key); n && *n >= 0)
        return *n;
    throw InvalidRecord{"invalid number for " + key.str()};
}
std::vector<std::string> strings(const json::Object &o, llvm::StringRef key) {
    std::vector<std::string> result;
    for (auto &entry : array(o, key)) {
        auto s = entry.getAsString();
        if (!s)
            throw InvalidRecord{"invalid element of " + key.str()};
        result.push_back(s->str());
    }
    return result;
}
std::string toolchain() {
    return clang::getClangFullVersion() + ";LLVM " LLVM_VERSION_STRING;
}
std::vector<Input> entries(const json::Object &obj, llvm::StringRef name) {
    std::vector<Input> result;
    for (auto &v : array(obj, name)) {
        auto &item = object(v);
        result.push_back({str(item, "name"), str(item, "value")});
    }
    return result;
}
json::Array serialize_entries(const std::vector<Input> &items) {
    json::Array array;
    for (auto &item : items)
        array.emplace_back(json::Object{{"name", item.path}, {"value", item.digest}});
    return array;
}
} // namespace

// Take the language options from the pinned Clang table. Keeping a second
// list here would silently miss newly introduced language switches.
std::string configuration_key(clang::CompilerInstance &ci) {
    std::ostringstream key;
    auto &lang = ci.getLangOpts();
    auto &target = ci.getTargetOpts();
    key << target.Triple << '\n'
        << target.CPU << '\n'
        << target.TuneCPU << '\n'
        << target.ABI << '\n';
    for (auto &f : target.FeaturesAsWritten)
        key << f << '\n';
    auto &search = ci.getHeaderSearchOpts();
    key << search.ResourceDir << '\n' << search.Sysroot << '\n';
    for (auto &dir : search.UserEntries)
        key << dir.Path << ' ' << unsigned(dir.Group) << ' ' << dir.IgnoreSysRoot << ' '
            << dir.IsFramework << '\n';
#define OPTION_Benign(Name, Value)
#define OPTION_NotCompatible(Name, Value) key << #Name << '=' << Value << '\n';
#define OPTION_Compatible(Name, Value) OPTION_NotCompatible(Name, Value)
#define LANGOPT(Name, Bits, Default, Compatibility, Description)                                   \
    OPTION_##Compatibility(Name, lang.Name)
#define ENUM_LANGOPT(Name, Type, Bits, Default, Compatibility, Description)                        \
    OPTION_##Compatibility(Name, static_cast<unsigned>(lang.get##Name()))
#include "clang/Basic/LangOptions.def"
#undef OPTION_Benign
#undef OPTION_NotCompatible
#undef OPTION_Compatible
    key << ci.getPreprocessor().getPredefines();
    return key.str();
}

Options configuration(const AnalysisRequest &request, Diagnostics &d, bool emit, bool debug) {
    Options opts{request.target, normalized(request.c_settings.value_or(CSettings{})),
                 request.optimization.value_or(OptimizationLevel::O0), emit, debug};
    if (!request.dependency_record) {
        if (auto *epoch = std::getenv("SOURCE_DATE_EPOCH")) {
            std::string_view s = epoch;
            auto [last, err] = std::from_chars(s.data(), s.data() + s.size(), opts.epoch);
            if (err != std::errc{} || last != s.data() + s.size() || opts.epoch > 253402300799ULL)
                d.report(D::err_input, {},
                         {"SOURCE_DATE_EPOCH", "expected a valid UNIX timestamp"});
        }
        return opts;
    }
    auto &path = *request.dependency_record;
    try {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            throw InvalidRecord{"cannot open dependency record"};
        std::string bytes((std::istreambuf_iterator<char>(in)), {});
        auto parsed = json::parse(bytes);
        if (!parsed)
            throw InvalidRecord{llvm::toString(parsed.takeError())};
        auto &obj = object(*parsed);
        if (integer(obj, "version") != format_version)
            throw InvalidRecord{"unsupported dependency record version"};
        if (toolchain() != str(obj, "toolchain"))
            d.report(D::err_c_input_changed, {}, {"toolchain"});
        if (opts.target.triple != str(obj, "triple") || opts.target.cpu != str(obj, "cpu"))
            d.report(D::err_c_input_changed, {}, {"target"});
        auto level = integer(obj, "optimization");
        if (level > 3)
            throw InvalidRecord{"invalid optimization level"};
        if (!request.optimization)
            opts.optimization = static_cast<OptimizationLevel>(level);
        else if ((level == 0) != (opts.optimization == OptimizationLevel::O0))
            d.report(D::err_c_input_changed, {}, {"optimization level"})
                .explain("regenerate the dependency record at the selected level");
        opts.epoch = integer(obj, "epoch");
        if (opts.epoch > 253402300799ULL)
            throw InvalidRecord{"invalid recorded time"};
        CSettings recorded;
        for (auto &path : strings(obj, "include_paths"))
            recorded.include_paths.emplace_back(path);
        recorded.definitions = strings(obj, "definitions");
        recorded.sysroot = str(obj, "sysroot");
        if (request.c_settings && recorded != opts.settings)
            d.report(D::err_c_input_changed, {}, {"explicit C settings"});
        opts.settings = std::move(recorded);
        auto record = std::make_shared<Record>();
        std::set<std::string> names;
        for (auto &v : array(obj, "modules")) {
            auto &entry = object(v);
            Dependency unit;
            unit.module = str(entry, "name");
            unit.directory = str(entry, "directory");
            if (!unit.directory.is_absolute())
                throw InvalidRecord{"module directory must be absolute"};
            unit.configuration = str(entry, "configuration");
            unit.files = entries(entry, "files");
            unit.queries = entries(entry, "queries");
            std::set<std::string> imports;
            for (auto &item : array(entry, "imports")) {
                auto &edge = object(item);
                auto target = str(edge, "name");
                auto reexport = edge.getBoolean("public");
                if (!reexport || !names.contains(target) || !imports.insert(target).second)
                    throw InvalidRecord{"invalid import edge from " + unit.module + " to " +
                                        target};
                unit.imports.push_back({std::move(target), *reexport});
            }
            if (!names.insert(unit.module).second)
                throw InvalidRecord{"duplicate C unit " + unit.module};
            record->units.push_back(std::move(unit));
        }
        opts.record = std::move(record);
    } catch (const InvalidRecord &err) {
        d.report(D::err_input, {}, {path.string(), err.reason});
    }
    return opts;
}
const Options &Session::options() const {
    return impl_->options;
}
std::string Session::serialize() const {
    auto &o = options();
    json::Array modules, includes, defines;
    for (auto &inc : o.settings.include_paths)
        includes.push_back(inc.string());
    for (auto &def : o.settings.definitions)
        defines.push_back(def);
    for (auto &u : impl_->units) {
        auto &dep = u->dependency;
        json::Array imports;
        for (auto &edge : dep.imports)
            imports.emplace_back(json::Object{{"name", edge.module}, {"public", edge.reexport}});
        modules.emplace_back(json::Object{{"name", dep.module},
                                          {"directory", dep.directory.string()},
                                          {"imports", std::move(imports)},
                                          {"files", serialize_entries(dep.files)},
                                          {"queries", serialize_entries(dep.queries)},
                                          {"configuration", dep.configuration}});
    }
    json::Value value = json::Object{{"version", format_version},
                                     {"toolchain", toolchain()},
                                     {"triple", o.target.triple},
                                     {"cpu", o.target.cpu},
                                     {"optimization", static_cast<int>(o.optimization)},
                                     {"epoch", o.epoch},
                                     {"include_paths", std::move(includes)},
                                     {"definitions", std::move(defines)},
                                     {"sysroot", o.settings.sysroot.string()},
                                     {"modules", std::move(modules)}};
    std::string output;
    llvm::raw_string_ostream out(output);
    out << llvm::formatv("{0:2}", value) << "\n";
    return output;
}
void Session::validate() const {
    auto &opts = options();
    if (!opts.record)
        return;
    auto &d = impl_->diagnostics;
    auto &refs = opts.record->units;
    if (refs.size() != unit_count()) {
        d.report(D::err_c_input_changed, {}, {"C module graph"});
        return;
    }
    for (size_t i = 0; i < refs.size(); ++i) {
        auto &ref = refs[i];
        auto &unit = *impl_->units[i];
        auto &actual = unit.dependency;
        if (ref == actual)
            continue;
        std::string reason = actual.module;
        if (ref.files != actual.files) {
            auto [a, b] = std::mismatch(ref.files.begin(), ref.files.end(), actual.files.begin(),
                                        actual.files.end());
            reason = a != ref.files.end() ? a->path : b->path;
        } else if (ref.queries != actual.queries)
            reason += " file probes";
        else if (ref.configuration != actual.configuration)
            reason += " C configuration";
        d.report(D::err_c_input_changed,
                 unit.input.blocks.empty() ? Span{} : unit.input.blocks.front(), {reason});
        return;
    }
}
} // namespace huc::foreign
