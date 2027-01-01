#include "driver/Command.h"
#include "driver/Link.h"
#include "huc/huc0/Compiler.h"
#include "huc/huc1/Compiler.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/TargetParser/Host.h"
#include <algorithm>
#include <ostream>

namespace huc::driver {
namespace {
namespace fs = std::filesystem;
constexpr auto usage = R"(Usage: huc <command> <root.huc0|root.huc1> [options]

  stage                 Expand HUC1 to checked HUC0, a map and C input record
  check                 Analyze a program without emitting machine code
  lower                 Write .ll and .huc.map, optionally .bc and .o
  build                 Compile and link a native executable

  --out-dir PATH        Artifact directory (default: build)
  --import-root PATH    Add a HUC module search root
  --target TRIPLE       Select the target (x86_64-unknown-linux-gnu)
  --cpu CPU             Select the target CPU (default: x86-64)
  -O0, -O1, -O2, -O3    Optimization level for HUC and C code
  -I PATH, -D NAME[=V]  Include path or preprocessor definition for C blocks
  --dep-record PATH     Load and validate C inputs and module dependencies
  --write-dep-record PATH  Save a dependency record for later lowering
  --sysroot PATH        Target sysroot for headers and linking
  -g                    Emit DWARF debug information
  --emit-bc, --emit-obj Emit LLVM bitcode or a native object
  --no-source-map       Omit the instruction source map
  -o PATH               Executable path for build
  -l LIB, -L DIR        Link a library or add a library directory
  --object PATH         Link an additional object file
  --diagnostics=json    Write structured diagnostics to standard error
  -Werror, -Wall        Treat warnings as errors, or enable optional warnings
  -W[no-]NAME           Enable or suppress a specific warning
  --dump-ast, --dump-hir, --dump-mir
  --version, --help
)";

int command(std::span<const std::string> args, std::ostream &output, std::ostream &errors) {
    if (args.empty()) {
        errors << usage;
        return 2;
    }
    const auto &cmd = args.front();
    if (cmd == "--version") {
        output << "huc " HUC_VERSION " (HUC0 and HUC1 staging, LLVM/Clang " HUC_LLVM_VERSION
                  ")\ntarget: x86_64-unknown-linux-gnu\n";
        return 0;
    }
    if (cmd == "--help" || cmd == "-h") {
        output << usage;
        return 0;
    }
    auto fail = [&](std::string message) {
        errors << "huc: " << message << '\n';
        return 2;
    };
    if (cmd != "stage" && cmd != "build" && cmd != "lower" && cmd != "check")
        return fail("unknown command '" + cmd + "'");
    Huc0CompileRequest r;
    fs::path out = "build", exe;
    driver::LinkOptions options;
    bool json = false, ast = false, hir = false, mir = false;
    bool end_options = false;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto &arg = args[i];
        auto value = [&]() {
            if (i + 1 >= args.size())
                throw std::invalid_argument("missing value for " + arg);
            return args[++i];
        };
        auto settings = [&]() -> CSettings & {
            if (!r.c_settings)
                r.c_settings.emplace();
            return *r.c_settings;
        };
        if (end_options) {
            if (!r.root.empty())
                return fail("expected one root file");
            r.root = arg;
            continue;
        }
        if (arg == "--") {
            end_options = true;
            continue;
        }
        if (arg == "--help") {
            output << usage;
            return 0;
        }
        if (arg == "--out-dir")
            out = value();
        else if (arg == "-o")
            exe = value();
        else if (arg == "--target")
            r.target.triple = value();
        else if (arg == "--cpu") {
            r.target.cpu = value();
            // HUC and C code have to agree, and only Clang knows this word.
            if (r.target.cpu == "native")
                r.target.cpu = llvm::sys::getHostCPUName();
        } else if (arg == "--import-root")
            r.import_roots.emplace_back(value());
        else if (arg == "--dep-record")
            r.dependency_record = value();
        else if (arg == "--write-dep-record")
            r.write_dependency_record = value();
        else if (arg == "--sysroot")
            settings().sysroot = value();
        else if (arg.starts_with("-I"))
            settings().include_paths.emplace_back(arg.size() == 2 ? value() : arg.substr(2));
        else if (arg.starts_with("-D"))
            settings().definitions.push_back(arg.size() == 2 ? value() : arg.substr(2));
        else if (arg.starts_with("-l") || arg.starts_with("-L"))
            options.libraries.push_back(arg.size() == 2 ? arg + value() : arg);
        else if (arg == "--object")
            options.libraries.push_back(fs::absolute(value()).string());
        else if (arg == "-g")
            r.debug_info = true;
        else if (arg == "--no-source-map")
            r.write_source_maps = false;
        else if (arg == "--emit-bc")
            r.emit_bitcode = true;
        else if (arg == "--emit-obj")
            r.emit_object = true;
        else if (arg.size() == 3 && arg.starts_with("-O") && arg[2] >= '0' && arg[2] <= '3')
            r.optimization = static_cast<OptimizationLevel>(arg[2] - '0');
        else if (arg == "--diagnostics=json")
            json = true;
        else if (arg == "--dump-ast")
            ast = true;
        else if (arg == "--dump-hir")
            hir = true;
        else if (arg == "--dump-mir")
            mir = true;
        else if (arg == "-Wall")
            r.warnings.optional = true;
        else if (arg == "-Werror")
            r.warnings.as_errors = true;
        else if (arg.starts_with("-W")) {
            bool enable = !arg.starts_with("-Wno-");
            std::string name = arg.substr(enable ? 2 : 5);
            if (!name.starts_with("warn-"))
                name = "warn-" + name;
            bool valid = false;
            for (auto &msg : diag::messages)
                if (msg.code == name)
                    valid = true;
            if (!valid)
                return fail("unknown warning " + arg);
            r.warnings.overrides[name] = enable;
        } else if (arg.starts_with("-"))
            return fail("unknown option " + arg);
        else if (r.root.empty())
            r.root = arg;
        else
            return fail("expected one root file");
    }
    if (r.root.empty())
        return fail("expected a root file");
    bool staging = r.root.extension() == ".huc1";
    if (cmd == "stage" && !staging)
        return fail("stage expects a .huc1 file");
    if (cmd == "lower" && staging)
        return fail("lower expects a .huc0 file, use stage first");
    if (!staging && r.root.extension() != ".huc0")
        return fail("expected a .huc0 or .huc1 file");
    if (cmd == "stage" && (r.emit_object || r.emit_bitcode || r.write_dependency_record))
        return fail("stage writes the HUC0 source and its sidecars");
    if (cmd == "check" && (r.emit_bitcode || r.emit_object || r.write_dependency_record))
        return fail("emitting artifacts requires lower or build");
    r.require_entry = cmd == "build";
    r.emit_object |= r.require_entry;
    r.output_directory = r.require_entry ? out / "llvm" : out;
    if (!r.require_entry && (!exe.empty() || !options.libraries.empty()))
        return fail("link options require build");
    auto executable = exe.empty() ? out / "bin" / r.root.stem() : exe;
    auto show = [&](const Analysis &analysis) {
        for (auto &diag : analysis.diagnostics())
            if (!staging || diag.is_error())
                errors << render(diag, analysis.sources(), json) << (json ? "\n" : "");
        if (ast)
            output << analysis.syntax_dump();
        if (hir)
            output << analysis.hir_dump();
        if (mir)
            output << analysis.mir_dump();
        return analysis.succeeded();
    };
    auto available = [&](const fs::path &name, const auto &input, const auto &artifacts,
                         std::string_view kind) {
        auto path = Sources::normalize(name);
        if (!input.is_input(path) &&
            std::none_of(artifacts.begin(), artifacts.end(),
                         [&](const auto &file) { return path == Sources::normalize(file.path); }))
            return true;
        Diagnostics d;
        auto &message = d.report(
            D::err_output, {},
            {name.string(), std::string(kind) + " would replace a compiler input or output"});
        errors << render(message, input.sources(), json) << (json ? "\n" : "");
        return false;
    };
    if (staging) {
        Huc1ExpandRequest request;
        static_cast<AnalysisRequest &>(request) = r;
        request.write_source_maps = r.write_source_maps;
        if (cmd != "check")
            request.output_directory = cmd == "stage" ? out : out / "huc0";
        auto expansion = huc1_expand(request);
        for (auto &diag : expansion.diagnostics())
            errors << render(diag, expansion.sources(), json) << (json ? "\n" : "");
        if (!expansion.succeeded())
            return 1;
        if (cmd != "build")
            return show(*expansion.generated()) ? 0 : 1;
        // Check the explicit outputs while the original inputs are known.
        // Only the handoff paths survive into the separate HUC0 compilation.
        if (!available(executable, expansion, expansion.artifacts(), "executable") ||
            (r.write_dependency_record && !available(*r.write_dependency_record, expansion,
                                                     expansion.artifacts(), "dependency record")))
            return 1;
        r.root = expansion.find(ArtifactKind::Huc0Source).value();
        r.dependency_record = expansion.find(ArtifactKind::DependencyRecord);
        r.import_roots.clear();
        r.overlays.clear();
    }
    if (cmd == "check")
        return show(huc0_analyze(r)) ? 0 : 1;
    auto result = huc0_compile(r);
    if (!show(result.analysis))
        return 1;
    if (cmd == "build") {
        options.target = r.target;
        options.sysroot = result.c_settings.sysroot;
        options.object = *result.find(ArtifactKind::Object);
        options.output = executable;
        if (!available(options.output, result.analysis, result.artifacts, "executable"))
            return 1;
        auto link = driver::link(options);
        if (link.status) {
            Diagnostics d;
            auto &message =
                d.report(D::err_link, {}, {options.output.string()}).explain(link.message);
            errors << render(message, result.analysis.sources(), json) << (json ? "\n" : "");
            return 1;
        }
    }
    return 0;
}
} // namespace

int run(std::span<const std::string> args, std::ostream &output, std::ostream &errors) {
    try {
        return command(args, output, errors);
    } catch (const std::invalid_argument &e) {
        errors << "huc: " << e.what() << '\n';
        return 2;
    } catch (const CompilerError &e) {
        errors << "huc: " << e.report() << '\n';
    } catch (const std::exception &e) {
        errors << "huc: internal compiler error: " << e.what() << '\n';
    }
    return 3;
}
} // namespace huc::driver
