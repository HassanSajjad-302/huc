"""Generate the C++ diagnostic catalog and check the two reference guides."""

import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from textwrap import fill

ROOT = Path(__file__).resolve().parents[1]
SOURCE = "include/huc/common/Diagnostics.td"
GUIDES = ("docs/huc0/diagnostics.md", "docs/huc1/diagnostics.md")
SECTIONS = {
    "Default warnings": "DefaultWarning",
    "Other warnings": "RecommendedWarning",
    "Optional warnings": "OptionalWarning",
    "Related locations": "Note",
    "Origins and evaluation notes": "Note",
}
KINDS = ("Error", "DefaultWarning", "RecommendedWarning", "OptionalWarning", "Note")
PHASES = ("Shared", "Staging", "Evaluator", "Build")
FIELD = re.compile(r"\{([a-z][a-z0-9_]*)\}")


@dataclass(frozen=True)
class Message:
    name: str
    code: str
    kind: str
    phase: str
    text: str
    arguments: tuple
    notes: tuple

    @property
    def guide(self):
        return GUIDES[1] if self.phase in ("Staging", "Evaluator") else GUIDES[0]


def load_messages(table):
    index = table.get("!instanceof") if isinstance(table, dict) else None
    records = index.get("Message") if isinstance(index, dict) else None
    if not isinstance(records, list) or not records:
        raise ValueError("expected a TableGen dump with Message records")

    messages = {}
    for name in sorted(records):
        record = table[name]
        code, kind, phase = record["Code"], record["Kind"], record["Phase"]
        if kind not in KINDS or phase not in PHASES:
            raise ValueError(f"{name}: invalid kind or phase")
        prefix = {"Error": "err", "Note": "note"}.get(kind, "warn")
        if (not re.fullmatch(r"[a-z]+(?:_[a-z][a-z0-9]*)+", name)
                or not name.startswith(prefix + "_")
                or code != name.replace("_", "-") or code in messages):
            raise ValueError(f"{name}: invalid code")
        text = record["Text"]
        if not text.strip() or re.search(r"[{}\x00-\x1f]", FIELD.sub("", text)):
            raise ValueError(f"{code}: invalid template")
        # A repeated field uses the same argument, in order of first occurrence.
        arguments = tuple(dict.fromkeys(FIELD.findall(text)))
        notes = tuple(table[n["def"]]["Code"] for n in record.get("Notes", []))
        if len(set(notes)) != len(notes):
            raise ValueError(f"{code}: duplicate note")
        messages[code] = Message(name, code, kind, phase, text, arguments, notes)

    for message in messages.values():
        for code in message.notes:
            note = messages.get(code)
            if (not note or note.kind != "Note"
                    or (message.guide == GUIDES[0] and note.guide != message.guide)):
                raise ValueError(f"{message.code}: invalid note {code}")
    return messages


def wrap(text, prefix=""):
    return fill(text, 78, initial_indent=prefix, subsequent_indent=prefix,
                break_long_words=False, break_on_hyphens=False)


def render_entry(messages, entry, heading, part):
    # Only the first quote and final note links come from the catalog.
    body = part[len(heading):].strip()
    body = re.sub(r"^(?:> [^\n]*\n)+\n", "", body)
    body = re.sub(r"\n\n\*\*Notes\*\*\s+\[note-.*(?:\n\[note-.*)*$", "", body)
    if not body or body.startswith((">", "**Notes**")):
        raise ValueError(f"{entry.code}: missing explanation")
    if entry.kind.endswith("Warning") and "`" not in body:
        raise ValueError(f"{entry.code}: missing example")

    # The evaluator guide still quotes the previous wording alongside its replacement.
    text = entry.text
    change = re.search(r"^> (.+)\n\nThe specified message is `([^`]+)`\.", part, re.M)
    if change:
        if text != change[2]:
            raise ValueError(f"{entry.code}: stale specified message")
        text = change[1]

    parts = [heading, wrap(text, "> "), body]
    links = []
    for code in entry.notes:
        target = "" if messages[code].guide == entry.guide else "../huc0/diagnostics.md"
        links.append(f"[{code}]({target}#{code})")
    if links:
        parts.append(wrap("**Notes** " + ", ".join(links)))
    return "\n\n".join(parts)


def check_guide(file, messages, seen, sync):
    def lookup(code):
        entry = messages.get(code)
        if not entry or entry.guide != file or code in seen:
            raise ValueError(f"{file}: unexpected {code}")
        seen.add(code)
        return entry

    original = (ROOT / file).read_text(encoding="utf-8")
    # Check entries still in tables or inline quotes without rewriting their prose.
    for pattern in (r"^\| `((?:err|warn|note)-[\w-]+)` \| (.+?) \| ",
                    r"`(err-eval-[\w-]+)`\.[^`]*?message catalog is pending\.\n\n> ([^\n]+)"):
        for code, text in re.findall(pattern, original, re.M):
            if lookup(code).text != text:
                raise ValueError(f"{code}: stale diagnostic text")

    section = ""
    parts = re.split(r"(?=^#{2,3} )", original, flags=re.M)
    for i, part in enumerate(parts):
        heading = part.partition("\n")[0]
        if heading.startswith("## "):
            section = heading[3:]
        match = re.fullmatch(r"### ((?:err|warn|note)-\S+)", heading)
        if not match:
            continue
        entry = lookup(match[1])
        if SECTIONS.get(section, "Error") != entry.kind:
            raise ValueError(f"{entry.code}: wrong section {section}")
        end = "\n" if i + 1 == len(parts) else "\n\n"
        parts[i] = render_entry(messages, entry, heading, part) + end
        if parts[i] != part and not sync:
            raise ValueError(f"{entry.code}: stale text or notes, run with --sync")
    revised = "".join(parts)
    return revised if revised != original else None


def check_guides(messages, sync):
    seen = set()
    revisions = {file: check_guide(file, messages, seen, sync) for file in GUIDES}
    for code in messages:
        if code not in seen:
            raise ValueError(f"missing guide entry for {code}")

    defaults = sorted(m.code for m in messages.values() if m.kind == "DefaultWarning")
    for file, heading in (
        ("docs/huc0/huc0-specification.md", "### 8.4 "),
        (GUIDES[1], "### Default warnings"),
        ("docs/implementation-plan.md", "#### Diagnostic cases"),
    ):
        text = (ROOT / file).read_text(encoding="utf-8")
        section = text.partition("\n" + heading)[2].partition("\n#")[0]
        if not section:
            raise ValueError(f"{file}: missing {heading}")
        names = []
        for line in section.splitlines():
            if line.startswith("| [warn-"):
                name = re.match(r"\| \[(warn-[a-z0-9-]+)\]", line)
                names.append(name[1] if name else "")
        if sorted(names) != defaults:
            raise ValueError(f"{file}: default warning table differs from TableGen")

    # Validate both guides and every warning table before writing either file.
    for file, revised in revisions.items():
        if revised is not None:
            (ROOT / file).write_text(revised, encoding="utf-8")
    print(f"PASS: {len(messages)} message definitions, both guides and "
          f"{len(defaults)} default warnings.")


def cpp(messages):
    """Ordinals are local to this build. Only hyphenated codes are public."""
    arrays = []
    rows = []

    def array(kind, name, items):
        if not items:
            return "{}"
        arrays.append(f"inline constexpr {kind} {name}[] = {{{', '.join(items)}}};")
        return "detail::" + name

    def quote(text):
        return json.dumps(text, ensure_ascii=False)

    for entry in messages.values():
        args = array("std::string_view", entry.name + "_args",
                     [quote(arg) for arg in entry.arguments])
        notes = array("Id", entry.name + "_notes",
                      ["Id::" + messages[code].name for code in entry.notes])
        fields = (f"Id::{entry.name}", f"Kind::{entry.kind}", f"Phase::{entry.phase}",
                  quote(entry.code), quote(entry.text), args, notes)
        rows.append("    {" + ", ".join(fields) + "},")

    return "\n".join([
        f"// Generated from {SOURCE} by tools/diagnostics.py.",
        "#pragma once",
        "#include <cstddef>",
        "#include <span>",
        "#include <string_view>",
        "",
        "namespace huc::diag {",
        f"enum class Kind {{ {', '.join(KINDS)} }};",
        f"enum class Phase {{ {', '.join(PHASES)} }};",
        "enum class Id {",
        *(f"    {m.name}," for m in messages.values()),
        "};",
        "",
        "struct Message {",
        "    Id id;",
        "    Kind kind;",
        "    Phase phase;",
        "    std::string_view code;",
        "    std::string_view text;",
        "    std::span<const std::string_view> arguments;",
        "    std::span<const Id> notes;",
        "};",
        "",
        "namespace detail {",
        *arrays,
        "} // namespace detail",
        "",
        "inline constexpr Message messages[] = {",
        *rows,
        "};",
        "",
        "[[nodiscard]] constexpr const Message& lookup(Id id) noexcept {",
        "    return messages[static_cast<std::size_t>(id)];",
        "}",
        "} // namespace huc::diag",
        "",
    ])


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="validate both guides (default)")
    mode.add_argument("--sync", action="store_true", help="refresh quotes and note links")
    mode.add_argument("--emit-cpp", action="store_true", help="write the header to stdout")
    parser.add_argument("--stdin", action="store_true", help="read TableGen JSON from stdin")
    args = parser.parse_args()

    if args.stdin:
        table = json.load(sys.stdin.buffer)
    else:
        tool = os.environ.get("LLVM_TBLGEN") or "llvm-tblgen"
        table = json.loads(subprocess.check_output([tool, "--dump-json", SOURCE], cwd=ROOT))
    messages = load_messages(table)
    if args.emit_cpp:
        sys.stdout.buffer.write(cpp(messages).encode("utf-8"))
    else:
        check_guides(messages, args.sync)


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.CalledProcessError, ValueError, KeyError) as error:
        sys.exit(str(error))
