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
                            [](const Message &m) { return m.kind == Kind::DefaultWarning; }) == 6);
static_assert(lookup(Id::warn_discarded_value).kind == Kind::DefaultWarning);

constexpr auto &empty = lookup(Id::err_empty_slot);
static_assert(empty.code == "err-empty-slot");
static_assert(empty.phase == Phase::Shared && empty.kind == Kind::Error);
static_assert(empty.arguments.size() == 3 && empty.arguments[1] == "place" &&
              empty.arguments[2] == "reason");
static_assert(std::find(empty.notes.begin(), empty.notes.end(), Id::note_ended) !=
              empty.notes.end());

constexpr auto &guard = lookup(Id::err_guarded_old);
static_assert(guard.kind == Kind::Error && guard.phase == Phase::Shared);
static_assert(guard.arguments.size() == 2 && guard.arguments[0] == "operand" &&
              guard.arguments[1] == "operator");

constexpr auto &list_use = lookup(Id::err_list_use);
static_assert(list_use.phase == Phase::Staging && list_use.kind == Kind::Error);
static_assert(list_use.arguments.size() == 2 && list_use.arguments[0] == "name" &&
              list_use.arguments[1] == "role");
static_assert(std::find(list_use.notes.begin(), list_use.notes.end(), Id::note_insertion) !=
              list_use.notes.end());
static_assert(lookup(Id::err_list_index).phase == Phase::Staging);

static_assert(lookup(Id::note_active_flag).phase == Phase::Shared);
static_assert([] {
    for (auto code : {Id::err_inactive_root, Id::err_partial_object, Id::err_destination_root}) {
        const auto notes = lookup(code).notes;
        if (std::find(notes.begin(), notes.end(), Id::note_active_flag) == notes.end())
            return false;
    }
    return true;
}());

constexpr auto &executed = lookup(Id::err_eval_empty_drop);
static_assert(executed.kind == Kind::Error);
static_assert(executed.phase == Phase::Evaluator);
static_assert(lookup(Id::err_user).text == "{message}");
} // namespace
