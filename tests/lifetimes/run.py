#!/usr/bin/env python3
"""Check HUC lifetime diagnostics against fixed expectations and independent models."""
from collections import Counter
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
import argparse
import itertools
import json
import re
import shlex
import subprocess
import sys
import tempfile

# Isolated Python ignores the caller's module search path. Import this suite only.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import arrays
import cases
import ordinary


@dataclass
class Answer:
    code: str
    line: int
    note: str
    cause: int


def check_batch(probe, batch):
    data = bytearray()
    for n, case in enumerate(batch):
        source = case.source.encode()
        data.extend(f'{n} {len(source)}\n'.encode())
        data.extend(source)
    result = subprocess.run([probe, '--lifetime-batch'], input=data,
                            capture_output=True, timeout=120)
    if result.returncode:
        details = result.stderr.decode(errors='replace')
        raise RuntimeError(f'analysis exited {result.returncode}\n{details}')
    rows = result.stdout.decode().splitlines()
    if len(rows) != len(batch):
        raise RuntimeError(f'expected {len(batch)} answers, got {len(rows)}')
    answers = []
    for n, row in enumerate(rows):
        index, code, line, note, cause = row.split()
        if int(index) != n:
            raise RuntimeError(f'unexpected answer order at {row}')
        answers.append(Answer(code, int(line), note, int(cause)))
    return answers


def judge(case, answer):
    if answer.code == cases.EMPTY:
        if answer.note not in ('note-ended', 'note-moved') or not answer.cause:
            raise ValueError('missing lifetime cause')
        lines = len(case.source.splitlines())
        if not 1 <= answer.line <= lines or not 1 <= answer.cause <= lines:
            raise ValueError('invalid diagnostic location')
    if case.model is None or case.model == 'possible':
        if case.model == 'possible' and answer.code == 'ok':
            return 'model_only_miss'
        expected = case.code if case.line else 'ok'
        if (answer.code, answer.line) != (expected, case.line):
            raise ValueError(f'expected {expected} at line {case.line}')
        if case.cause and answer.cause != case.cause:
            raise ValueError(f'expected cause at line {case.cause}')
        return 'diagnosed' if case.line else 'accepted'

    if answer.code not in ('ok', cases.EMPTY):
        raise ValueError('unexpected error in a generated function')
    if case.model == 'state-limit':
        return 'state_limit'
    good, causes, absent = case.model
    if answer.code == 'ok':
        return 'model_only_miss' if absent else 'accepted'
    if answer.line not in good:
        return 'unreached'
    if good[answer.line]:
        raise ValueError('the model reached this use with a live value')
    if causes.get(answer.line) and answer.cause not in causes[answer.line]:
        raise ValueError(f'expected one of the causes {sorted(causes[answer.line])}')
    return 'diagnosed'


def execute(huc, out, case):
    if not case.native:
        return
    with tempfile.TemporaryDirectory(dir=out) as directory:
        directory = Path(directory)
        source = directory / 'test.huc0'
        source.write_text(case.source)
        for level in case.native:
            program = directory / f'program-{level}'
            build = [huc, 'build', source, f'-O{level}', '--out-dir', directory / f'out-{level}',
                     '-o', program]
            for command in (build, [program]):
                result = subprocess.run(command, cwd=directory, capture_output=True, timeout=60)
                if result.returncode:
                    text = (result.stdout + result.stderr).decode(errors='replace')
                    reason = f'{command[0]} at -O{level} exited {result.returncode}'
                    raise RuntimeError(f'{reason}\n{text}')


def generate(args):
    if args.tier == 'fixed':
        yield from cases.fixed()
        return
    if args.tier == 'nightly':
        yield from cases.containers()
        yield from arrays.grid()
        yield from arrays.dynamic()
        yield from arrays.branches()
    if args.tier == 'weekly':
        import weekly
        yield from weekly.generate(args.seed)
    count = args.count or (400 if args.tier == 'nightly' else 3000)
    yield from arrays.varied(args.seed, count, args.case)
    yield from ordinary.generate(args.seed, count, args.case)


def report_failure(args, case, message):
    name = re.sub('[^a-zA-Z0-9_.-]', '_', case.name)
    seed = re.sub('[^a-zA-Z0-9_-]', '_', args.seed)[:48] or 'default'
    folder = args.out / f'{args.tier}-{seed}'
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / f'{name}.huc0'
    path.write_text(case.source)
    command = [sys.executable, '-I', '-B', str(Path(__file__).resolve()), args.tier,
               '--probe', str(args.probe), '--huc', str(args.huc), '--out', str(args.out),
               '--seed', args.seed, '--case', case.name]
    if args.count:
        command += ['--count', str(args.count)]
    replay = shlex.join(command)
    print(f'FAIL {case.name}\n{message}\nSource {path}\nReplay {replay}', file=sys.stderr)
    return {'name': case.name, 'message': message, 'source': str(path), 'replay': replay}


def run(args):
    args.out.mkdir(parents=True, exist_ok=True)
    counts = Counter()
    issues = []
    limits = {}
    names = set()
    stream = (case for case in generate(args) if not args.case or case.name == args.case)
    while True:
        batch = list(itertools.islice(stream, 32))
        if not batch:
            break
        for c in batch:
            if c.name in names:
                raise ValueError(f'duplicate test {c.name}')
            names.add(c.name)
        try:
            answers = check_batch(args.probe, batch)
        except (RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
            # A crashed batch must never become a sequence of missing results.
            # Preserve the batch and isolate the first individually reproducible case.
            for c in batch:
                try:
                    check_batch(args.probe, [c])
                except (RuntimeError, ValueError, subprocess.TimeoutExpired) as single:
                    issues.append(report_failure(args, c, str(single)))
                    break
            else:
                batch_path = args.out / (args.tier + '-batch.json')
                batch_path.write_text(json.dumps([(c.name, c.source) for c in batch]))
                issues.append(report_failure(args, batch[0], f'{error}\nBatch {batch_path}'))
            break
        for c, answer in zip(batch, answers):
            try:
                verdict = judge(c, answer)
                execute(args.huc, args.out, c)
                counts[verdict] += 1
                counts['executions'] += len(c.native)
                if verdict in ('model_only_miss', 'unreached', 'state_limit'):
                    limits[c.name] = verdict
            except (RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
                issues.append(report_failure(args, c, f'{error}\nReceived {answer}'))
        if len(issues) >= 10:
            break
    if not names:
        raise SystemExit(f'no cases selected for {args.case or args.tier}')
    report = {'tier': args.tier, 'seed': args.seed, 'cases': len(names),
              'counts': dict(counts), 'failures': issues, 'limits': limits}
    report_file = args.out / (args.tier + ('-replay' if args.case else '') + '.json')
    report_file.write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')
    print(f'{args.tier} seed {args.seed}, {len(names)} cases, {len(issues)} failures')
    print(' '.join(f'{k}={n}' for k, n in sorted(counts.items())))
    print('Report', report_file)
    return int(bool(issues))


def default_seed(tier, day):
    if tier == 'fixed':
        return 'fixed'
    if tier == 'nightly':
        return day.isoformat()
    year, week, _ = day.isocalendar()
    return f'{year}-W{week:02d}'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('tier', choices=('fixed', 'nightly', 'weekly'))
    parser.add_argument('--probe', type=Path, required=True, help='path to huc_tests')
    parser.add_argument('--huc', type=Path, required=True, help='path to huc')
    parser.add_argument('--out', type=Path, required=True, help='reports and failures directory')
    parser.add_argument('--seed', help='reproducible generator seed')
    parser.add_argument('--count', type=int, help='number of functions per random generator')
    parser.add_argument('--case', help='run a single named case')
    args = parser.parse_args()
    if args.count is not None and args.count < 1:
        parser.error('--count must be positive')
    args.seed = args.seed or default_seed(args.tier, datetime.now(timezone.utc).date())
    args.probe = args.probe.resolve(strict=True)
    args.huc = args.huc.resolve(strict=True)
    args.out = args.out.resolve()
    return run(args)


if __name__ == '__main__':
    sys.exit(main())
