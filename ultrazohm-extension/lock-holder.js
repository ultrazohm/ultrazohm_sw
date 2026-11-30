'use strict';
// Holds an OS file lock through a helper process (uz_cpld programmer.hold or
// hardware-lock.py). Node cannot take flock/LockFileEx locks itself; the OS
// releases the lock when the helper exits, so crashes never leave stale locks.
const { spawn } = require('node:child_process');

function holdLock(command, args, { cwd, env, log = () => {}, timeout = 60000, busy = 'Lock is held by another process.' } = {}) {
  const child = spawn(command, args, { cwd, env, windowsHide: true, stdio: ['pipe', 'pipe', 'pipe'] });
  return new Promise((resolve, reject) => {
    let buffer = '', settled = false, released = false, onLost = () => {};
    const handle = {
      release() { if (!released) { released = true; child.stdin.end(); } },
      onLost(fn) { onLost = fn; },
    };
    const done = (error, value) => { if (settled) return; settled = true; clearTimeout(timer); error ? reject(error) : resolve(value); };
    const timer = setTimeout(() => { child.kill(); done(new Error('Timed out acquiring a lock.')); }, timeout);
    child.stderr.on('data', text => log(String(text)));
    child.stdout.on('data', chunk => {
      if (settled) return;
      buffer += chunk;
      const end = buffer.indexOf('\n');
      if (end < 0) return;
      let message;
      try { message = JSON.parse(buffer.slice(0, end)); } catch { message = {}; }
      if (message.locked === true) done(null, handle);
      else { handle.release(); done(new Error(message.message || busy)); }
    });
    child.stdin.on('error', () => {});
    child.on('error', error => done(new Error('Could not start lock helper: ' + error.message)));
    child.on('exit', code => {
      if (!settled) done(new Error(`Lock helper exited (${code}) before acquiring the lock.`));
      else if (!released) { released = true; onLost(code); }
    });
  });
}

module.exports = { holdLock };
