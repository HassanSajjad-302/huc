#pragma once
#include "DiagnosticMessages.hpp"
#include "huc/common/Source.h"
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace huc {
using D = diag::Id;

struct WarningOptions {
    bool recommended = true;
    bool optional = false;
    bool as_errors = false;
    std::map<std::string, bool, std::less<>> overrides;
    bool enabled(D code) const;
};

struct Argument {
    std::string name;
    std::string value;
};

struct Diagnostic {
    D id;
    Span span;
    std::vector<Argument> arguments;
    std::string detail;
    std::vector<Diagnostic> notes;
    bool promoted = false;
    bool is_error() const;
    std::string_view severity() const;
    std::string message() const;
    Diagnostic &note(D id, Span span, std::vector<std::string> values = {});
    Diagnostic &explain(std::string explanation) {
        detail = std::move(explanation);
        return *this;
    }
};

class Diagnostics {
  public:
    explicit Diagnostics(WarningOptions options = {}) : options_(std::move(options)) {}
    // The first error stops the translation. Every pass returns early after
    // it, and anything reported on the way out is dropped.
    Diagnostic &report(D id, Span span = {}, std::vector<std::string> values = {});
    bool stopped() const { return stopped_; }
    // A warning promoted by -Werror fails the translation without stopping it.
    bool failed() const { return stopped_ || promoted_; }
    std::vector<Diagnostic> take() { return std::move(entries_); }
    const std::vector<Diagnostic> &all() const { return entries_; }
    // The error that stopped the translation. An outer pass can add notes.
    Diagnostic &error() { return entries_.back(); }
    bool enabled(D code) const { return options_.enabled(code); }

  private:
    WarningOptions options_;
    std::vector<Diagnostic> entries_;
    bool stopped_ = false;
    bool promoted_ = false;
    Diagnostic suppressed_{D::err_expected};
};

std::string json_quote(std::string_view text);
std::string render(const Diagnostic &, const Sources &, bool json = false);

// Internal failures have a different exit status. They must never masquerade as
// type errors or permit the driver to publish the results of the failed pass.
class CompilerError : public std::runtime_error {
  public:
    CompilerError(std::string pass, std::string message, Span where = {})
        : std::runtime_error(std::move(message)), pass(std::move(pass)), where(where) {}
    std::string pass;
    Span where;
    void describe(const Sources &, std::string_view item, Span fallback = {});
    std::string report() const;

  private:
    std::vector<std::string> context_;
};
} // namespace huc
