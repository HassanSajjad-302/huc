#include "huc1/Workspace.h"

namespace huc::stage {
// Select a nested call while its angle arguments are in scope. Only the
// chosen MIR path executes the builder. An ordinary local of the outer
// call contributes its current value, an incoming capture its expression.
Tokens Session::nested_call(View v, Context &ctx) {
    BuilderCall call;
    Tokens unused;
    auto used = resolve(v.subspan(1), ctx, unused, nullptr, nullptr, &call);
    if (diag.stopped())
        return {};
    if (!call.target || used + 1 != v.size()) {
        diag.report(D::err_builder_call, v[0].site, {spelling(v), "expected a visible builder"});
        return {};
    }
    struct Input {
        size_t operand, word;
        front::TypeId type;
    };
    std::vector<Input> inputs;
    std::vector<std::string> params;
    Tokens arguments;
    for (size_t i = 0; i < call.operands.size(); ++i) {
        auto &arg = call.operands[i];
        if (arg.supplied)
            continue;
        if (arg.code_input) {
            if (!arguments.empty())
                arguments.push_back(generated(v[0], ","));
            rewrite(arg.words, ctx, arguments);
            if (diag.stopped())
                return {};
            params.emplace_back("meta::Code");
            inputs.push_back({i, 0, {}});
            continue;
        }
        for (size_t j = 0; j < arg.words.size(); ++j) {
            auto &word = arg.words[j];
            if (!word.bound && !word.input)
                continue;
            auto id = word.input ? word.input : local_type(ctx, word.text, word.site);
            if (diag.stopped() || !id)
                return {};
            auto &type = workspace->program.types[id];
            if (type.aggregate()) {
                diag.report(D::err_materialize, word.site, {workspace->spelling(id)});
                return {};
            }
            if (!arguments.empty())
                arguments.push_back(generated(word, ","));
            arguments.push_back(word);
            params.push_back(workspace->spell(ctx.module, id, word.site));
            inputs.push_back({i, j, id});
        }
    }
    auto name = builtin(ctx.module, v[0], std::move(params), "meta::Code",
                        [this, call = std::move(call),
                         inputs = std::move(inputs)](auto values, Span site, Diagnostics &d) {
                            auto invocation = call;
                            for (size_t i = 0; i < values.size(); ++i) {
                                auto &in = inputs[i];
                                auto &arg = invocation.operands[in.operand];
                                if (arg.code_input) {
                                    auto part = read_handle(values[i], Binding::Form::Code,
                                                            arg.words.front().site);
                                    arg.supplied = std::make_shared<Binding>(std::move(part));
                                    continue;
                                }
                                auto &word = arg.words[in.word];
                                Binding input;
                                input.data = values[i];
                                input.identity = in.type;
                                input.type = workspace->spelling(in.type);
                                input.site = word.site;
                                name_values(input);
                                auto spelling = materialize(input, invocation.scope, word);
                                if (spelling.empty()) {
                                    d.report(D::err_materialize, word.site, {input.type});
                                    return interp::Value{};
                                }
                                word.text = std::move(spelling);
                                word.bound = {};
                                word.input = {};
                                word.materialized = true;
                            }
                            Binding result;
                            if (!diag.stopped())
                                build_fragment(*invocation.target, invocation.scope,
                                               invocation.operands, result, invocation.site);
                            if (diag.stopped()) {
                                d.report(D::err_insertion_type, site, {"invalid nested builder"});
                                return interp::Value{};
                            }
                            return save_handle(std::move(result));
                        });
    Tokens result{generated(v[0], name, Kind::Name), generated(v[0], "(")};
    append(result, arguments);
    result.push_back(generated(v[0], ")"));
    return result;
}
} // namespace huc::stage
