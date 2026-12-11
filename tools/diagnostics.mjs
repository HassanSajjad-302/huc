// Read TableGen's resolved records. No LLVM headers are needed by the consumer.
import {execFileSync} from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const root = path.resolve(import.meta.dirname, '..');
const source = 'include/huc/common/Diagnostics.td';
const guides = ['docs/huc0/diagnostics.md', 'docs/huc1/diagnostics.md'];
const sections = new Map([
  ['Default warnings', 'DefaultWarning'],
  ['Other warnings', 'RecommendedWarning'],
  ['Optional warnings', 'OptionalWarning'],
  ['Related locations', 'Note'],
  ['Origins and evaluation notes', 'Note']
]);
const kinds = ['Error', 'DefaultWarning', 'RecommendedWarning',
               'OptionalWarning', 'Note'];
const phases = ['Shared', 'Staging', 'Evaluator', 'Build'];
const read = file => fs.readFileSync(path.join(root, file), 'utf8');
const fail = message => { throw new Error(message); };

function loadMessages(fromStdin) {
  const command = process.env.LLVM_TBLGEN || 'llvm-tblgen';
  const input = fromStdin ? fs.readFileSync(0, 'utf8')
    : execFileSync(command, ['--dump-json', source], {
        cwd: root, encoding: 'utf8', maxBuffer: 16 * 1024 * 1024
      });
  const table = JSON.parse(input);
  const records = table['!instanceof']?.Message;
  if (!records?.length) fail('expected a TableGen dump with Message records');
  const messages = new Map();
  for (const name of records.toSorted()) {
    const {Code: code, Kind: kind, Text: text, Phase: phase} = table[name];
    if (!kinds.includes(kind) || !phases.includes(phase)) {
      fail(name + ': invalid kind or phase');
    }
    const prefix = kind === 'Error' ? 'err' : kind === 'Note' ? 'note' : 'warn';
    if (!/^[a-z]+(?:_[a-z][a-z0-9]*)+$/.test(name) ||
        !name.startsWith(prefix + '_') ||
        code !== name.replaceAll('_', '-') || messages.has(code)) {
      fail(name + ': invalid code');
    }
    const field = /\{([a-z][a-z0-9_]*)\}/g;
    if (!text.trim() || /[{}\x00-\x1f]/.test(text.replace(field, ''))) {
      fail(code + ': invalid template');
    }
    const args = [...new Set([...text.matchAll(field)].map(m => m[1]))];
    const notes = (table[name].Notes ?? []).map(n => table[n.def]?.Code);
    if (new Set(notes).size !== notes.length) fail(code + ': duplicate note');
    const staged = phase === 'Staging' || phase === 'Evaluator';
    const guide = staged ? guides[1] : guides[0];
    messages.set(code, {code, name, kind, phase, text, args, notes, guide});
  }
  for (const {code, notes, guide} of messages.values()) {
    for (const id of notes) {
      const note = messages.get(id);
      if (note?.kind !== 'Note' ||
          (guide === guides[0] && note.guide !== guide)) {
        fail(code + ': invalid note ' + id);
      }
    }
  }
  return messages;
}

function wrap(words, prefix = '') {
  const lines = [prefix];
  for (const word of words) {
    const line = lines.at(-1);
    if (line !== prefix && line.length + 1 + word.length > 78) {
      lines.push(prefix + word);
    } else {
      lines[lines.length - 1] += (line === prefix ? '' : ' ') + word;
    }
  }
  return lines.join('\n');
}

// The first quote and final note links are mechanical. Keep examples intact.
function renderEntry(messages, entry, heading, part) {
  const body = part.slice(heading.length).trim()
    .replace(/^(?:> [^\n]*\n)+\n/, '')
    .replace(/\n\n\*\*Notes\*\*\s+\[note-.*(?:\n\[note-.*)*$/, '');
  if (!body || body.startsWith('>') || body.startsWith('**Notes**')) {
    fail(entry.code + ': missing explanation');
  }
  if (entry.kind.endsWith('Warning') && !body.includes('`')) {
    fail(entry.code + ': missing example');
  }
  const notes = entry.notes.map((id, index) => {
    const local = messages.get(id).guide === entry.guide;
    const target = local ? '' : '../huc0/diagnostics.md';
    const comma = index + 1 < entry.notes.length ? ',' : '';
    return '[' + id + '](' + target + '#' + id + ')' + comma;
  });
  const next = [heading, wrap(entry.text.split(' '), '> '), body];
  if (notes.length) next.push(wrap(['**Notes**', ...notes]));
  return next.join('\n\n');
}

function checkGuides(messages, write) {
  const seen = new Set(), pending = [];
  for (const file of guides) {
    const original = read(file);
    let section;
    const parts = original.split(/(?=^##(?:#)? )/m);
    for (const [i, part] of parts.entries()) {
      const heading = part.split('\n', 1)[0];
      if (heading.startsWith('## ')) section = heading.slice(3);
      const code = heading.match(/^### ((?:err|warn|note)-\S+)$/)?.[1];
      if (!code) continue;
      const entry = messages.get(code);
      if (!entry || entry.guide !== file || seen.has(code)) {
        fail(file + ': unexpected ' + code);
      }
      seen.add(code);
      if ((sections.get(section) ?? 'Error') !== entry.kind) {
        fail(code + ': wrong section ' + section);
      }
      const end = i + 1 === parts.length ? '\n' : '\n\n';
      parts[i] = renderEntry(messages, entry, heading, part) + end;
      if (parts[i] !== part && !write) {
        fail(code + ': stale text or notes, run with --sync');
      }
    }
    const revised = parts.join('');
    if (revised !== original) pending.push([file, revised]);
  }
  for (const code of messages.keys()) {
    if (!seen.has(code)) fail('missing guide entry for ' + code);
  }
  const defaults = [...messages.values()]
    .filter(d => d.kind === 'DefaultWarning').map(d => d.code).sort();
  for (const [file, heading] of [
    ['docs/huc0/huc0-specification.md', '### 8.4 '],
    [guides[1], '### Default warnings'],
    ['docs/implementation-plan.md', '#### Diagnostic cases']
  ]) {
    const section = read(file).split('\n' + heading)[1]?.split('\n#')[0];
    if (!section) fail(file + ': missing ' + heading);
    const rows = section.split('\n').filter(l => l.startsWith('| [warn-'));
    const names = rows.map(l => l.match(/^\| \[(warn-[a-z0-9-]+)\]/)?.[1]);
    if (names.sort().join() !== defaults.join()) {
      fail(file + ': default warning table differs from TableGen');
    }
  }
  for (const [file, contents] of pending) {
    fs.writeFileSync(path.join(root, file), contents);
  }
  console.log('PASS: ' + messages.size + ' message definitions, both guides' +
              ' and ' + defaults.length + ' default warnings.');
}

// Ordinals are local to this build. Only the hyphenated code is public.
function cpp(messages) {
  const all = [...messages.values()];
  const quote = s => JSON.stringify(s);
  const out = [
    '// Generated from ' + source + ' by tools/diagnostics.mjs.',
    '#pragma once', '#include <cstddef>', '#include <span>',
    '#include <string_view>',
    '', 'namespace huc::diag {',
    'enum class Kind { ' + kinds.join(', ') + ' };',
    'enum class Phase { ' + phases.join(', ') + ' };',
    'enum class Id {', ...all.map(m => '    ' + m.name + ','), '};', '',
    'struct Message {',
    '    Id id;', '    Kind kind;', '    Phase phase;',
    '    std::string_view code;', '    std::string_view text;',
    '    std::span<const std::string_view> arguments;',
    '    std::span<const Id> notes;',
    '};', '', 'namespace detail {'
  ];
  const rows = [];
  for (const m of all) {
    const list = (type, suffix, items) => {
      if (!items.length) return '{}';
      const name = m.name + suffix;
      out.push('inline constexpr ' + type + ' ' + name + '[] = {' +
               items.join(', ') + '};');
      return 'detail::' + name;
    };
    const args = list('std::string_view', '_args', m.args.map(quote));
    const notes = list('Id', '_notes',
      m.notes.map(code => 'Id::' + messages.get(code).name));
    const fields = ['Id::' + m.name, 'Kind::' + m.kind, 'Phase::' + m.phase,
                    quote(m.code), quote(m.text), args, notes];
    rows.push('    {' + fields.join(', ') + '},');
  }
  out.push('} // namespace detail', '',
    'inline constexpr Message messages[] = {', ...rows, '};', '',
    '[[nodiscard]] constexpr const Message& lookup(Id id) noexcept {',
    '    return messages[static_cast<std::size_t>(id)];',
    '}', '} // namespace huc::diag', '');
  return out.join('\n');
}

try {
  const mode = process.argv[2] ?? '--check';
  const fromStdin = process.argv[3] === '--stdin';
  if (!['--check', '--sync', '--emit-cpp'].includes(mode) ||
      process.argv.length > 3 + Number(fromStdin)) {
    fail('usage: node tools/diagnostics.mjs ' +
         '[--check | --sync | --emit-cpp] [--stdin]');
  }
  const messages = loadMessages(fromStdin);
  if (mode === '--emit-cpp') process.stdout.write(cpp(messages));
  else checkGuides(messages, mode === '--sync');
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
