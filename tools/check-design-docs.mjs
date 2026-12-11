// Run with: node tools/check-design-docs.mjs
// Static documentation checks, not a HUC parser or compiler test suite.
import fs from 'node:fs';
import path from 'node:path';

const root = path.resolve(import.meta.dirname, '..');
const issues = [];
const report = (file, line, message) => issues.push(`${file}:${line}: ${message}`);
const collect = dir => fs.readdirSync(path.join(root, dir), {withFileTypes:true})
  .flatMap(entry => entry.isDirectory() ? collect(`${dir}/${entry.name}`) : [`${dir}/${entry.name}`]);
const documents = ['README.md', 'docs/README.md', 'docs/compiler-architecture.md',
  'docs/implementation-plan.md', 'docs/formatting.md',
  ...[...collect('docs/huc0'), ...collect('docs/huc1')]
    .filter(file => /\.(?:md|ebnf)$/.test(file))];
const examples = [...collect('docs/huc0/examples'), ...collect('docs/huc1/examples')];
const texts = new Map(documents.map(file => [file, fs.readFileSync(path.join(root, file), 'utf8')]));
const headings = new Map(), sections = new Map();
const slug = text => text.toLowerCase().replace(/[`*]/g, '')
  .replace(/[^\p{L}\p{N}_\-\s]/gu, '').replace(/\s/g, '-');
for (const [file, text] of texts) {
  const names = new Set(), nums = new Set(), repeats = new Map();
  let fenced = false;
  for (const [i, line] of text.split('\n').entries()) {
    if (/^\s*```/.test(line)) { fenced = !fenced; continue; }
    if (fenced) continue;
    const heading = line.match(/^#{1,6}\s+(.+)/);
    if (heading) {
      const base = slug(heading[1]), count = repeats.get(base) || 0;
      repeats.set(base, count + 1); names.add(base + (count ? `-${count}` : ''));
      const number = heading[1].match(/^(\d+(?:\.\d+)*)(?:\.)?\s/);
      if (number) {
        if (nums.has(number[1])) report(file, i + 1, `duplicate section ${number[1]}`);
        nums.add(number[1]);
      }
    }
  }
  if (fenced) report(file, 1, 'unclosed code fence');
  headings.set(file, names); sections.set(file, nums);
}

for (const [file, text] of texts) {
  if (file.startsWith('docs/huc0/') && /HUC1|huc1\//.test(text))
    report(file, 1, 'runtime documentation refers to staging');
  if (/--(?:flattened|full)\b|bool flattened\s*=|\bfull_preprocessing\b|c-integration-proposal\.md|huc0-full-proposal\.md/.test(text))
    report(file, 1, 'obsolete proposal or input-mode reference');
  let fenced = false;
  for (const [i, line] of text.split('\n').entries()) {
    if (/^\s*```/.test(line)) { fenced = !fenced; continue; }
    const prose = fenced ? '' : line.replace(/`[^`]*`/g, '');
    for (const match of prose.matchAll(/\[[^\]]*\]\(([^)]+)\)/g)) {
      const [target, fragment] = match[1].split('#');
      if (/^[a-z]+:/i.test(target)) continue;
      const dest = target ? path.normalize(path.join(path.dirname(file), target)) : file;
      if (path.basename(dest) === 'diagnostics.md' &&
          /^(err|warn|note)-/.test(fragment) &&
          !match[0].startsWith('[' + fragment + ']')) {
        report(file, i + 1, 'link text must match ' + fragment);
      }
      if (!fs.existsSync(path.join(root, dest))) report(file, i + 1, `missing link ${match[1]}`);
      else if (fragment && headings.has(dest) && !headings.get(dest).has(decodeURIComponent(fragment)))
        report(file, i + 1, `missing anchor ${match[1]}`);
    }
    for (const match of line.matchAll(/HUC([01]) specification section (\d+(?:\.\d+)*)/g)) {
      const dest = `docs/huc${match[1]}/huc${match[1]}-specification.md`;
      if (!sections.get(dest)?.has(match[2])) report(file, i + 1, `missing specification section ${match[0]}`);
    }
  }
}

function grammar(file) {
  const source = texts.get(file);
  const stripped = source.replace(/\(\*[\s\S]*?\*\)/g, ' ')
    .replace(/"[^"]*"/g, ' ').replace(/\?[^?]*\?/g, ' ');
  const defs = [...stripped.matchAll(/\b([A-Za-z][A-Za-z0-9-]*)\s*=/g)].map(m => m[1]);
  if (new Set(defs).size !== defs.length) report(file, 1, 'duplicate grammar production');
  return {defs: new Set(defs), refs: new Set(stripped.match(/[A-Za-z][A-Za-z0-9-]*/g) || [])};
}
const g0 = grammar('docs/huc0/huc0.ebnf'), g1 = grammar('docs/huc1/huc1.ebnf');
for (const ref of g0.refs) if (!g0.defs.has(ref)) report('docs/huc0/huc0.ebnf', 1, `undefined production ${ref}`);
for (const ref of g1.refs) if (!g0.defs.has(ref) && !g1.defs.has(ref)) report('docs/huc1/huc1.ebnf', 1, `undefined production ${ref}`);
for (const ref of g1.defs) if (g0.defs.has(ref)) report('docs/huc1/huc1.ebnf', 1, `duplicate shared production ${ref}`);
const h0Grammar = texts.get('docs/huc0/huc0.ebnf').replace(/\(\*[\s\S]*?\*\)/g, '');
if (/"(?:auto|is_basic|is_copyable|is_relocatable|is_default_initializable|\+\+|--)"|layout-expression-0/.test(h0Grammar))
  report('docs/huc0/huc0.ebnf', 1, 'removed syntax remains in grammar');

for (const file of examples) {
  const language = file.startsWith('docs/huc0/') ? 'huc0' : 'huc1';
  if (!file.endsWith('.' + language)) report(file, 1, 'example in the wrong language directory');
}
for (const file of examples.filter(file => file.endsWith('.huc0'))) {
  const text = fs.readFileSync(path.join(root, file), 'utf8');
  if (/:\s*auto\b|\bis_(?:basic|relocatable|copyable|default_initializable)\s*</.test(text))
    report(file, 1, 'HUC1-only local inference or property query in runtime fixture');
  if (/\[align\(align_of|\[[^\]\n]*size_of</.test(text))
    report(file, 1, 'nonliteral layout argument in runtime fixture');
}
if (issues.length) {
  process.stderr.write(issues.join('\n') + '\n');
  process.exitCode = 1;
} else {
  console.log(`PASS: ${documents.length} design documents; links, anchors, section references, grammar closure,`);
  console.log(`      ${g0.defs.size} HUC0 + ${g1.defs.size} HUC1 productions, runtime isolation, and ${examples.length} examples.`);
  console.log('These are static checks. They do not compile or execute HUC.');
}
