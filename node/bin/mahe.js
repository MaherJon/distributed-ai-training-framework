#!/usr/bin/env node
'use strict';

const { main } = require('../src/cli');

main(process.argv.slice(2)).catch((err) => {
  process.stderr.write(`[ERROR] ${err && err.message ? err.message : err}\n`);
  process.exitCode = 1;
});
