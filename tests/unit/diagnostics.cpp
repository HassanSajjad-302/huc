// Compile after generating DiagnosticMessages.hpp with tools/diagnostics.py.
#include "DiagnosticMessages.hpp"

#include <algorithm>
#include <iterator>

namespace {
using namespace huc::diag;

constexpr bool consistent_table() {
    for (const auto &message : messages) {
        if (&lookup(message.id) != &message || message.text.empty()) {
            return false;
        }
        for (const auto note : message.notes) {
            if (lookup(note).kind != Kind::Note) {
                return false;
            }
        }
    }
    return true;
}

static_assert(consistent_table());
static_assert(std::count_if(std::begin(messages), std::end(messages),
                            [](const Message &m) { return m.kind == Kind::DefaultWarning; }) == 5);

constexpr auto &empty = lookup(Id::err_empty_slot);
static_assert(empty.code == "err-empty-slot");
static_assert(empty.phase == Phase::Shared && empty.kind == Kind::Error);
static_assert(empty.arguments.size() == 2 && empty.arguments[1] == "place");
static_assert(std::find(empty.notes.begin(), empty.notes.end(), Id::note_ended) !=
              empty.notes.end());

constexpr auto &guard = lookup(Id::err_guarded_old);
static_assert(guard.kind == Kind::Error && guard.phase == Phase::Shared);
static_assert(guard.arguments.size() == 2 && guard.arguments[0] == "operand" &&
              guard.arguments[1] == "operator");

constexpr auto &executed = lookup(Id::err_eval_empty_drop);
static_assert(executed.kind == Kind::Error);
static_assert(executed.phase == Phase::Evaluator);
static_assert(lookup(Id::err_user).text == "{message}");
} // namespace
