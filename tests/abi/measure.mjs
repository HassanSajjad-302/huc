// Measure final HUC0 objects. See README.md for the counting boundaries.
import {execFileSync} from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {parseArgs} from 'node:util';

const sources = path.join(import.meta.dirname, 'costs');
const baseline = JSON.parse(fs.readFileSync(path.join(sources, 'x86_64.json'), 'utf8'));

function run(tool, args) {
  return execFileSync(tool, args, {encoding: 'utf8', stdio: ['ignore', 'pipe', 'inherit']});
}

// A disassembly label can include padding up to the next function. Instead
// use the ELF symbol's exact range and account for every byte in that range.
function readFunctions(listing, module) {
  if (!listing.includes('file format elf64-x86-64')) throw Error('expected an x86-64 ELF object');
  const symbols = new Map();
  const instructions = new Map();
  const prefix = '__huc.' + module + '::';
  let inText = false;
  let last;
  for (const line of listing.split('\n')) {
    const symbol = line.match(/^([0-9a-f]+)\s+\w+\s+F\s+\.text\s+([0-9a-f]+)\s+(\S+)$/i);
    if (symbol && symbol[3].startsWith(prefix)) {
      const name = symbol[3].slice(prefix.length);
      if (symbols.has(name)) throw Error('duplicate symbol ' + name);
      symbols.set(name, {start: parseInt(symbol[1], 16), size: parseInt(symbol[2], 16)});
    }
    if (line.startsWith('Disassembly of section ')) inText = line === 'Disassembly of section .text:';
    if (!inText) continue;
    // Require encoded bytes. Relocation lines contain addresses too.
    const ins = line.match(/^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2}\s+)+)(\S.*)$/i);
    if (ins) {
      const pc = parseInt(ins[1], 16);
      if (instructions.has(pc)) throw Error('duplicate instruction at ' + ins[1]);
      last = {pc, length: ins[2].trim().split(/\s+/).length, text: ins[3]};
      instructions.set(pc, last);
    } else if (last) {
      // External calls in an object file name the callee in a relocation.
      const reloc = line.match(/^\s*([0-9a-f]+):\s+R_X86_64_\w+\s+([\w.$]+)/i);
      if (reloc) {
        const pc = parseInt(reloc[1], 16);
        if (pc >= last.pc && pc < last.pc + last.length) last.target = reloc[2];
      }
    }
  }
  return name => {
    const range = symbols.get(name);
    if (!range?.size) throw Error('missing or empty function ' + prefix + name);
    const body = [];
    const end = range.start + range.size;
    for (let pc = range.start; pc < end;) {
      const ins = instructions.get(pc);
      if (!ins || pc + ins.length > end || ins.text.includes('<unknown>'))
        throw Error('incomplete disassembly of ' + prefix + name + ' at 0x' + pc.toString(16));
      body.push(ins);
      pc += ins.length;
    }
    return body;
  };
}

// R3 counts one iteration, from the branch target through the back edge.
// Refuse an ambiguous loop or a missing helper call.
function loopLength(body, name, helper) {
  const loops = [];
  for (const [end, ins] of body.entries()) {
    const branch = ins.text.match(/^j(?!mp)[a-z]+\s+0x([0-9a-f]+)\b/i);
    if (!branch) continue;
    const target = parseInt(branch[1], 16);
    if (target >= ins.pc) continue;
    const start = body.findIndex(op => op.pc === target);
    if (start < 0) throw Error('invalid backward branch in ' + name);
    loops.push(body.slice(start, end + 1));
  }
  const calls = ins => /^callq?\s/.test(ins.text) && ins.target === helper;
  if (loops.length !== 1 || loops[0].filter(calls).length !== 1) {
    const listing = body.map(ins => ins.pc.toString(16) + ': ' + ins.text).join('\n');
    throw Error(name + ': expected one loop with one call to ' + helper + '\n' + listing);
  }
  return loops[0].length;
}

function measure(options, output) {
  const {target, cpu, optimization, modules} = baseline;
  const huc = options.huc ?? process.env.HUC ?? 'huc';
  const dump = options.objdump ?? process.env.LLVM_OBJDUMP ?? 'llvm-objdump';
  const compiler = run(huc, ['--version']).split('\n')[0];
  const versions = run(dump, ['--version']).split('\n');
  const disassembler = (versions.find(line => line.includes('LLVM version')) ?? versions[0]).trim();
  const rows = [];
  const differences = [];
  for (const [module, cases] of Object.entries(modules)) {
    const parts = module.split('.');
    const source = path.join(sources, parts.at(-1) + '.huc0');
    run(huc, ['lower', source, '--target', target, '--cpu', cpu, optimization,
              '--emit-obj', '--out-dir', output]);
    const base = path.join(output, ...parts);
    const listing = run(dump, ['-drt', base + '.o']);
    if (options.keep) fs.writeFileSync(base + '.asm', listing);
    const body = readFunctions(listing, module);
    for (const [row, expected] of Object.entries(cases)) {
      const loopCall = baseline.loopCalls?.[row];
      const functions = {};
      let actual = 0;
      let reference = 0;
      for (const [name, count] of Object.entries(expected)) {
        const instructions = body(name);
        const n = loopCall ? loopLength(instructions, name, loopCall) : instructions.length;
        functions[name] = n;
        actual += n;
        reference += count;
        if (n !== count) differences.push(row + ' ' + name + ': expected ' + count + ', got ' + n);
      }
      rows.push({row, functions, reference, actual, delta: actual - reference, loopCall});
    }
  }
  const report = {compiler, disassembler, target, cpu, optimization, rows, differences};
  const json = JSON.stringify(report, null, 2);
  if (options.keep) fs.writeFileSync(path.join(output, 'counts.json'), json + '\n');
  if (options.json) console.log(json);
  else {
    console.log(compiler + ' | ' + disassembler);
    console.log(target, cpu, optimization, '| baseline LLVM', baseline.llvm);
    console.log('Row          Expected   Actual   Delta   Functions');
    for (const {row, functions, reference, actual, delta, loopCall} of rows) {
      const parts = Object.entries(functions).map(([name, n]) => name + ' ' + n);
      console.log(row.padEnd(12), String(reference).padStart(8), String(actual).padStart(8),
                  String(delta).padStart(7), ' ', parts.join(' + ') + (loopCall ? ' (loop)' : ''));
    }
    if (options.keep) console.log('Artifacts in', output);
  }
  if (differences.length) {
    if (!options.json) console.error(differences.join('\n'));
    if (options.check) process.exitCode = 1;
  }
}

function main() {
  const {values} = parseArgs({options: {
    huc: {type: 'string'}, objdump: {type: 'string'}, keep: {type: 'string'},
    check: {type: 'boolean'}, json: {type: 'boolean'}, help: {type: 'boolean'},
  }});
  if (values.help) {
    console.log('node tests/abi/measure.mjs [--huc PATH] [--objdump PATH] [--keep DIR] [--json] [--check]');
    return;
  }
  const parent = values.keep ? path.resolve(values.keep) : os.tmpdir();
  if (values.keep) fs.mkdirSync(parent, {recursive: true});
  const output = fs.mkdtempSync(path.join(parent, 'huc-abi-'));
  try {
    measure(values, output);
  } finally {
    if (!values.keep) fs.rmSync(output, {recursive: true, force: true});
  }
}

try {
  main();
} catch (error) {
  console.error('ABI measurement failed:', error.message);
  process.exitCode = 2;
}
