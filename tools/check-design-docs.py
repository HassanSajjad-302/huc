"""Check documentation links, section numbers, grammar references and examples."""

from collections import Counter
from pathlib import Path
import re
import sys
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parents[1]
DOCS = ROOT / "docs"
HUC0, HUC1 = DOCS / "huc0", DOCS / "huc1"
OBSOLETE = re.compile(
    r"--(?:flattened|full)\b|bool flattened\s*=|\bfull_preprocessing\b|"
    r"c-integration-proposal\.md|huc0-full-proposal\.md"
)
REMOVED = re.compile(
    r'"(?:auto|is_basic|is_copyable|is_relocatable|is_default_initializable|\+\+|--)"'
    r"|layout-expression-0"
)


def source_lines(file, text, report):
    """Number each line once and tell whether it stands inside a code fence."""
    fenced = False
    # Only a newline ends a line, so the numbers match those of an editor.
    for number, line in enumerate(text.split("\n"), 1):
        if line.lstrip().startswith("```"):
            fenced = not fenced
        else:
            yield number, line, fenced
    if fenced:
        report(file, 1, "unclosed code fence")


def index_headings(file, lines, report):
    repeats = Counter()
    anchors, sections = set(), set()
    for number, line, fenced in lines:
        heading = None if fenced else re.match(r"^#{1,6}\s+(.+)", line)
        if not heading:
            continue
        slug = re.sub(r"[^\w\s-]", "", heading[1].lower())
        slug = re.sub(r"\s", "-", slug)
        anchors.add(f"{slug}-{repeats[slug]}" if repeats[slug] else slug)
        repeats[slug] += 1
        section = re.match(r"^(\d+(?:\.\d+)*)\.?\s", heading[1])
        if section:
            if section[1] in sections:
                report(file, number, f"duplicate section {section[1]}")
            sections.add(section[1])
    return anchors, sections


def check_links(file, lines, headings, report):
    for number, line, fenced in lines:
        # Code is not prose, so a fenced line has no links to check.
        plain = "" if fenced else re.sub(r"`[^`]*`", "", line)
        for label, link in re.findall(r"\[([^\]]*)\]\(([^)]+)\)", plain):
            target, _, fragment = link.partition("#")
            if re.match(r"^[a-z]+:", target, re.I):
                continue
            dest = (file.parent / target).resolve() if target else file
            if (dest.name == "diagnostics.md" and re.match(r"(err|warn|note)-", fragment)
                    and label != fragment):
                report(file, number, f"link text must match {fragment}")
            if not dest.exists():
                report(file, number, f"missing link {link}")
            elif fragment and dest in headings and unquote(fragment) not in headings[dest]:
                report(file, number, f"missing anchor {link}")


def check_sections(file, text, sections, report):
    # References can wrap within a paragraph, including in code comments.
    for match in re.finditer(r"HUC([01])\s+specification\s+section\s+(\d+(?:\.\d+)*)", text):
        if re.search(r"\n\s*\n", match[0]):
            continue
        language, section = match.groups()
        spec = DOCS / f"huc{language}" / f"huc{language}-specification.md"
        if section not in sections[spec]:
            number = text.count("\n", 0, match.start()) + 1
            report(file, number, f"missing HUC{language} specification section {section}")


def grammar(file, text, report):
    source = re.sub(r"\(\*.*?\*\)", " ", text, flags=re.S)
    if file.parent == HUC0 and REMOVED.search(source):
        report(file, 1, "removed syntax remains in grammar")
    # Terminals and special sequences contain words that are not references.
    source = re.sub(r'"[^"]*"|\?[^?]*\?', " ", source)
    definitions = re.findall(r"\b([A-Za-z][A-Za-z0-9-]*)\s*=", source)
    if len(set(definitions)) != len(definitions):
        report(file, 1, "duplicate grammar production")
    return set(definitions), set(re.findall(r"[A-Za-z][A-Za-z0-9-]*", source))


def check_grammars(texts, report):
    runtime, staged = HUC0 / "huc0.ebnf", HUC1 / "huc1.ebnf"
    defs0, refs0 = grammar(runtime, texts[runtime], report)
    defs1, refs1 = grammar(staged, texts[staged], report)
    for name in sorted(refs0 - defs0):
        report(runtime, 1, f"undefined production {name}")
    for name in sorted(refs1 - defs0 - defs1):
        report(staged, 1, f"undefined production {name}")
    for name in sorted(defs0 & defs1):
        report(staged, 1, f"duplicate shared production {name}")
    return len(defs0), len(defs1)


def check_example(file, language, report):
    if file.suffix != "." + language:
        report(file, 1, "example in the wrong language directory")
    if language != "huc0":
        return
    text = file.read_text(encoding="utf-8")
    if re.search(r":\s*auto\b|\bis_(?:basic|relocatable|copyable|default_initializable)\s*<", text):
        report(file, 1, "HUC1-only local inference or property query in runtime fixture")
    if re.search(r"\[align\(align_of|\[[^\]\n]*size_of", text):
        report(file, 1, "nonliteral layout argument in runtime fixture")


def main():
    issues = []

    def report(file, line, message):
        issues.append(f"{file.relative_to(ROOT)}:{line}: {message}")

    documents = [ROOT / "README.md", DOCS / "README.md", DOCS / "compiler-architecture.md",
                 DOCS / "implementation-plan.md", DOCS / "formatting.md"]
    examples = []
    for directory in (HUC0, HUC1):
        for file in sorted(directory.rglob("*")):
            if not file.is_file():
                continue
            if file.suffix in (".md", ".ebnf"):
                documents.append(file)
            if directory / "examples" in file.parents:
                examples.append((file, directory.name))

    texts = {file: file.read_text(encoding="utf-8") for file in documents}
    lines, headings, sections = {}, {}, {}
    for file, text in texts.items():
        lines[file] = list(source_lines(file, text, report))
        headings[file], sections[file] = index_headings(file, lines[file], report)
    for file, text in texts.items():
        if HUC0 in file.parents and ("HUC1" in text or "huc1/" in text):
            report(file, 1, "runtime documentation refers to staging")
        if OBSOLETE.search(text):
            report(file, 1, "obsolete proposal or input-mode reference")
        check_links(file, lines[file], headings, report)
        check_sections(file, text, sections, report)

    runtime, staged = check_grammars(texts, report)
    for file, language in examples:
        check_example(file, language, report)
    if issues:
        sys.exit("\n".join(issues))
    print(f"PASS: {len(documents)} design documents; links, anchors, section references, "
          "grammar closure,")
    print(f"      {runtime} HUC0 + {staged} HUC1 productions, runtime isolation, "
          f"and {len(examples)} examples.")
    print("These are static checks. They do not compile or execute HUC.")


if __name__ == "__main__":
    try:
        main()
    except OSError as error:
        sys.exit(str(error))
