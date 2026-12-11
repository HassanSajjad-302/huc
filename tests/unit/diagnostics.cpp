// Compile after generating DiagnosticMessages.hpp with tools/diagnostics.mjs.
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
                            [](const Message &m) {
                                return m.kind == Kind::DefaultWarning;
                            }) == 10);

constexpr auto &move = lookup(Id::warn_old_move);
static_assert(move.code == "warn-old-move");
static_assert(move.phase == Phase::Shared && move.kind == Kind::DefaultWarning);
static_assert(move.arguments.size() == 1 && move.arguments[0] == "place");
static_assert(std::find(move.notes.begin(), move.notes.end(), Id::note_cleanup)
              != move.notes.end());

constexpr auto &guard = lookup(Id::err_guarded_old);
static_assert(guard.kind == Kind::Error && guard.phase == Phase::Shared);
static_assert(guard.arguments.size() == 2 && guard.arguments[0] == "operand"
              && guard.arguments[1] == "operator");

constexpr auto &executed = lookup(Id::err_eval_empty_drop);
static_assert(executed.kind == Kind::Error);
static_assert(executed.phase == Phase::Evaluator);
static_assert(lookup(Id::err_user).text == "{message}");
} // namespace
