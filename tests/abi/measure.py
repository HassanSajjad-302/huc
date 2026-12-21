"""Count instructions in HUC0 objects. See README.md for the counting boundaries."""

import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

SOURCES = Path(__file__).resolve().parent / "costs"
SYMBOL = re.compile(r"^([0-9a-f]+)\s+\w+\s+F\s+\.text\s+([0-9a-f]+)\s+(\S+)$", re.I)
INSTRUCTION = re.compile(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2}\s+)+)(\S.*)$", re.I)
RELOCATION = re.compile(r"^\s*([0-9a-f]+):\s+R_X86_64_\w+\s+([\w.$]+)", re.I)


@dataclass
class Instruction:
    pc: int
    size: int
    text: str
    target: str = ""


def run(*command):
    return subprocess.check_output(command, stdin=subprocess.DEVNULL, encoding="utf-8")


def read_functions(listing, module, inlined=()):
    if "file format elf64-x86-64" not in listing:
        raise ValueError("expected an x86-64 ELF object")
    symbols = {}
    instructions = {}
    prefix = f"__huc.{module}::"
    in_text = False
    last = None
    for line in listing.splitlines():
        if line.startswith("Disassembly of section "):
            in_text = line == "Disassembly of section .text:"
            last = None
            continue
        if not in_text:
            symbol = SYMBOL.match(line)
            if symbol and symbol[3].startswith(prefix):
                name = symbol[3][len(prefix):]
                if name in symbols:
                    raise ValueError(f"duplicate symbol {name}")
                symbols[name] = int(symbol[1], 16), int(symbol[2], 16)
            continue

        # Require encoded bytes. Relocation lines contain addresses too.
        ins = INSTRUCTION.match(line)
        if ins:
            pc = int(ins[1], 16)
            if pc in instructions:
                raise ValueError(f"duplicate instruction at {ins[1]}")
            last = Instruction(pc, len(ins[2].split()), ins[3])
            instructions[pc] = last
        elif last:
            reloc = RELOCATION.match(line)
            if reloc and last.pc <= int(reloc[1], 16) < last.pc + last.size:
                last.target = reloc[2]

    for name in inlined:
        if name in symbols:
            raise ValueError(f"expected {prefix}{name} to be fully inlined")

    def body(name):
        # A label may include padding. Account for every byte in the ELF symbol only.
        start, size = symbols.get(name, (0, 0))
        if not size:
            raise ValueError(f"missing or empty function {prefix}{name}")
        result = []
        pc, end = start, start + size
        while pc < end:
            ins = instructions.get(pc)
            if not ins or pc + ins.size > end or "<unknown>" in ins.text:
                raise ValueError(f"incomplete disassembly of {prefix}{name} at {pc:#x}")
            result.append(ins)
            pc += ins.size
        return result

    return body


def loop_body(body, name, helper):
    """R3 counts one iteration, from the branch target through the back edge."""
    positions = {ins.pc: i for i, ins in enumerate(body)}
    loops = []
    for end, ins in enumerate(body):
        branch = re.match(r"^j(?!mp)[a-z]+\s+0x([0-9a-f]+)\b", ins.text, re.I)
        if not branch:
            continue
        target = int(branch[1], 16)
        if target >= ins.pc:
            continue
        if target not in positions:
            raise ValueError(f"invalid backward branch in {name}")
        loops.append(body[positions[target]:end + 1])

    def calls_helper(ins):
        return ins.target == helper and re.match(r"^callq?\s", ins.text)

    if len(loops) != 1 or sum(1 for ins in loops[0] if calls_helper(ins)) != 1:
        listing = "\n".join(f"{ins.pc:x}: {ins.text}" for ins in body)
        raise ValueError(f"{name}: expected one loop with one call to {helper}\n{listing}")
    return loops[0]


def buffer_variant(module, output):
    """Keep the measured callers visible but make all calls to consume and keep direct."""
    text = (SOURCES / "buffers.huc0").read_text(encoding="utf-8")
    text = text.replace("module buffers;", f"module {module};", 1)
    for callee in ("consume", "keep"):
        address = f"return ptr_as<usize>({callee});"
        if text.count(address) != 1:
            raise ValueError(f"expected one address lookup for {callee}")
        text = "".join(line for line in text.splitlines(keepends=True) if address not in line)
        if module == "buffers_inline":
            text = text.replace(f"fn [noinline] {callee}(", f"fn {callee}(")
    source = output / f"{module}.huc0"
    source.write_text(text, encoding="utf-8")
    return source


def measure(args, baseline, output):
    target, cpu, level = baseline["target"], baseline["cpu"], baseline["optimization"]
    compiler = run(args.huc, "--version").partition("\n")[0]
    versions = run(args.objdump, "--version").split("\n")
    disassembler = next((line for line in versions if "LLVM version" in line), versions[0])
    rows, differences = [], []
    for module, cases in baseline["modules"].items():
        parts = module.split(".")
        source = SOURCES / (parts[-1] + ".huc0")
        if module in ("buffers_private", "buffers_inline"):
            source = buffer_variant(module, output)
        run(args.huc, "lower", source, "--target", target, "--cpu", cpu, level,
            "--emit-obj", "--out-dir", output)
        base = output.joinpath(*parts)
        listing = run(args.objdump, "-drt", base.with_suffix(".o"))
        if args.keep:
            base.with_suffix(".asm").write_text(listing, encoding="utf-8")
        inlined = ("consume", "keep") if module == "buffers_inline" else ()
        body = read_functions(listing, module, inlined)
        for row, expected in cases.items():
            helper = baseline.get("loopCalls", {}).get(row)
            counts = {}
            code_bytes = 0
            for name, count in expected.items():
                instructions = body(name)
                if helper:
                    instructions = loop_body(instructions, name, helper)
                code_bytes += sum(ins.size for ins in instructions)
                n = len(instructions)
                counts[name] = n
                if n != count:
                    differences.append(f"{row} {name}: expected {count}, got {n}")
            actual, reference = sum(counts.values()), sum(expected.values())
            result = dict(row=row, functions=counts, reference=reference, actual=actual,
                          delta=actual - reference, codeBytes=code_bytes)
            if helper:
                result["loopCall"] = helper
            rows.append(result)

    return dict(compiler=compiler, disassembler=disassembler.strip(), target=target,
                cpu=cpu, optimization=level, rows=rows, differences=differences)


def report(args, output):
    baseline = json.loads((SOURCES / "x86_64.json").read_text(encoding="utf-8"))
    data = measure(args, baseline, output)
    contents = json.dumps(data, indent=2, ensure_ascii=False) + "\n"
    if args.keep:
        (output / "counts.json").write_text(contents, encoding="utf-8")
    if args.json:
        sys.stdout.write(contents)
    else:
        print(data["compiler"], "|", data["disassembler"])
        print(data["target"], data["cpu"], data["optimization"],
              "| baseline LLVM", baseline["llvm"])
        print("Row          Expected   Actual   Delta   Bytes   Functions")
        for row in data["rows"]:
            parts = " + ".join(f"{name} {count}" for name, count in row["functions"].items())
            if "loopCall" in row:
                parts += " (loop)"
            print(f"{row['row']:<12} {row['reference']:8} {row['actual']:8} "
                  f"{row['delta']:7} {row['codeBytes']:7}   {parts}")
        if args.keep:
            print("Artifacts in", output)
        for difference in data["differences"]:
            print(difference, file=sys.stderr)
    return 1 if args.check and data["differences"] else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--huc", metavar="PATH", default=os.environ.get("HUC", "huc"))
    parser.add_argument("--objdump", metavar="PATH",
                        default=os.environ.get("LLVM_OBJDUMP", "llvm-objdump"))
    parser.add_argument("--keep", type=Path, metavar="DIR",
                        help="keep artifacts in a new directory under DIR")
    parser.add_argument("--check", action="store_true", help="fail on any change from the baseline")
    parser.add_argument("--json", action="store_true", help="print the report as JSON")
    args = parser.parse_args()
    if args.keep:
        args.keep.mkdir(parents=True, exist_ok=True)
        return report(args, Path(tempfile.mkdtemp(prefix="huc-abi-", dir=args.keep.resolve())))
    with tempfile.TemporaryDirectory(prefix="huc-abi-") as directory:
        return report(args, Path(directory))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, subprocess.CalledProcessError, ValueError, KeyError) as error:
        print(f"ABI measurement failed: {error}", file=sys.stderr)
        sys.exit(2)
