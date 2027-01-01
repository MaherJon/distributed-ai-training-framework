'use strict';

const util = require('node:util');

let sink = (line) => process.stderr.write(line + '\n');

function setSink(fn) {
  sink = typeof fn === 'function'
    ? fn
    : (line) => process.stderr.write(line + '\n');
}

function stamp() {
  const d = new Date();
  const p = (n, w = 2) => String(n).padStart(w, '0');
  return `${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`;
}

function formatArgs(args) {
  if (!args.length) return '';
  const fmt = String(args[0]);
  let idx = 0;
  const out = fmt.replace(/%([.\d]*[fdsj%])/g, (match, spec) => {
    if (spec === '%') return '%';
    idx += 1;
    if (idx >= args.length) return match;
    const value = args[idx];
    const type = spec[spec.length - 1];
    if (type === 'f') {
      const prec = spec.startsWith('.') ? Number(spec.slice(1, -1)) || 0 : 6;
      return Number(value).toFixed(prec);
    }
    if (type === 'd') return String(Math.trunc(Number(value)));
    if (type === 'j') return JSON.stringify(value);
    return String(value);
  });
  if (idx < args.length - 1) {
    const rest = args.slice(idx + 1).map((a) =>
      typeof a === 'string' ? a : util.inspect(a),
    );
    return `${out} ${rest.join(' ')}`;
  }
  return out;
}

function emit(level, name, args) {
  let msg;
  try {
    msg = formatArgs(args);
  } catch {
    msg = args.map(String).join(' ');
  }
  sink(`${stamp()} ${level} ${name}: ${msg}`);
}

function createLogger(name) {
  return {
    debug: (...a) => emit('DEBUG', name, a),
    info: (...a) => emit('INFO', name, a),
    warn: (...a) => emit('WARN', name, a),
    error: (...a) => emit('ERROR', name, a),
  };
}

module.exports = { createLogger, setSink, emit };
