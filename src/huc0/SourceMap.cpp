#include "huc0/CodeGen.h"
#include "llvm/IR/AssemblyAnnotationWriter.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/Support/FormattedStream.h"
#include <sstream>
#include <unordered_map>

namespace huc::backend {
namespace {
constexpr char origin_tag[] = "huc.source";

// Use LLVM's actual printer, including multiline instructions, without
// adding comments to the IR. Pointers live only during this final print.
class RangeWriter final : public llvm::AssemblyAnnotationWriter {
    struct Attribution {
        Span site;
        bool fallback;
    };
    std::unordered_map<const llvm::Instruction *, Attribution> spans;
    std::map<std::string, Span, std::less<>> fallback;
    uint64_t start = 0;

  public:
    std::vector<InstructionRange> ranges;
    explicit RangeWriter(CodeGen &cg) {
        for (auto id : cg.p.functions)
            fallback.emplace(cg.mangle(id), cg.p.definition(id).name.span);
        for (auto &fn : cg.module) {
            auto found = fallback.find(fn.getName().str());
            auto name = found != fallback.end() ? found->second : Span{};
            for (auto &block : fn)
                for (auto &inst : block) {
                    Span span;
                    // Consume private metadata before emitting any artifact. LLVM
                    // can drop it for new instructions during optimization.
                    if (auto *node = inst.getMetadata(origin_tag)) {
                        auto integer = [&](unsigned i) {
                            return static_cast<uint32_t>(
                                llvm::mdconst::extract<llvm::ConstantInt>(node->getOperand(i))
                                    ->getZExtValue());
                        };
                        span = {FileId{integer(0)}, integer(1), integer(2)};
                        inst.setMetadata(origin_tag, nullptr);
                    }
                    if (!span)
                        span = name;
                    if (span)
                        spans.emplace(&inst, Attribution{span, span == name});
                }
        }
    }
    void emitInstructionAnnot(const llvm::Instruction *,
                              llvm::formatted_raw_ostream &out) override {
        start = out.tell();
    }
    void printInfoComment(const llvm::Value &value, llvm::formatted_raw_ostream &out) override {
        auto *ins = llvm::dyn_cast<llvm::Instruction>(&value);
        if (!ins)
            return;
        auto it = spans.find(ins);
        if (it != spans.end())
            ranges.push_back({start, out.tell(), it->second.site, it->second.fallback});
    }
};

std::string source_map(const CodeGen &cg, const std::vector<InstructionRange> &ranges) {
    auto &sources = cg.sources;
    // No symbol, syntax or pointer IDs escape a session. File numbers
    // index the list of normalized logical paths in this sidecar.
    std::ostringstream out;
    out << "{\"version\":1,\"files\":[";
    const char *sep = "";
    for (auto &f : sources.files()) {
        out << sep << json_quote(f.logical_name);
        sep = ",";
    }
    out << "],\"declarations\":[";
    sep = "";
    auto write_span = [&](Span site) {
        out << "\"file\":" << site.file.index << ",\"begin\":" << site.begin
            << ",\"end\":" << site.end;
    };
    for (auto &sym : cg.p.symbols)
        if (sym.span) {
            out << sep << "{\"name\":" << json_quote(sym.qualified) << ',';
            write_span(sym.span);
            out << '}';
            sep = ",";
        }
    out << "],\"origins\":[";
    sep = "";
    auto origin = [&](Span site, OriginId parent, std::string_view description) {
        out << sep << '{';
        write_span(site);
        if (parent)
            out << ",\"parent\":" << parent.index;
        if (!description.empty())
            out << ",\"description\":" << json_quote(description);
        out << '}';
        sep = ",";
    };
    for (auto &item : sources.origins)
        origin(item.site, item.parent, item.description);
    std::map<Span, size_t> index;
    for (auto &range : ranges) {
        if (index.emplace(range.site, sources.origins.size() + index.size()).second)
            origin(range.site, sources[range.site.file].origin, {});
    }
    out << "],\"instructions\":[";
    sep = "";
    for (auto &range : ranges) {
        out << sep << "{\"begin\":" << range.begin << ",\"end\":" << range.end
            << ",\"origin\":" << index.at(range.site) << '}';
        sep = ",";
    }
    out << "]}\n";
    return out.str();
}
} // namespace

void CodeGen::mark(llvm::Instruction *inst, Span site) {
    if (!options.source_maps || !site)
        return;
    auto tag = [&](uint32_t n) {
        return llvm::ConstantAsMetadata::get(
            llvm::ConstantInt::get(llvm::Type::getInt32Ty(ctx), n));
    };
    inst->setMetadata(
        origin_tag, llvm::MDNode::get(ctx, {tag(site.file.index), tag(site.begin), tag(site.end)}));
}

void CodeGen::write_ir(Output &output) {
    llvm::raw_string_ostream out(output.ir);
    if (!options.source_maps) {
        module.print(out, nullptr);
        return;
    }
    RangeWriter writer(*this);
    module.print(out, &writer);
    output.map = source_map(*this, writer.ranges);
    output.ranges = std::move(writer.ranges);
}
} // namespace huc::backend
