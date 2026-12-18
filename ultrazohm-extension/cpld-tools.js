'use strict';
// Pure CPLD programmer host logic; vscode glue lives in cpld-host.js.
// Contract: uz_cpld docs/programmer_web.rst (host/worker protocol 1).
const { randomUUID } = require('node:crypto');

// Major bumps of ultrazohm-cpld-user may break the CLI, --describe, protocols or locks.
const CPLD_REQUIREMENT = 'ultrazohm-cpld-user>=0.6.0.dev0,<1';
const PROTOCOL = 1;
const HARDWARE_ACTIONS = new Set(['scan', 'identify', 'execute']);
// Actions the bundled web frontend uses. `program` skips the reviewed plan and
// `drivers` needs a terminal for elevation; both are rejected.
const ALLOWED_ACTIONS = new Set(['load', 'select', 'releases', 'download', 'scan', 'identify', 'save', 'prepare', 'execute']);
const REQUEST_FIELDS = new Set(['action', 'firmware', 'expected_sha256', 'selection', 'device_id', 'target', 'backend', 'serial',
  'cable', 'probe_index', 'release', 'release_id', 'release_commit', 'override', 'build_backend', 'source', 'plan_id', 'review_sha256']);
const MAX_MESSAGE = 1024 * 1024;

function uvArgs(channel, ...rest) {
  if (!['stable', 'prerelease'].includes(channel)) throw new Error('Invalid CPLD application channel.');
  return ['tool', 'run', '--isolated', '--python', '3.12', '--prerelease', channel === 'prerelease' ? 'allow' : 'disallow',
    '--from', CPLD_REQUIREMENT, 'ultrazohm-cpld-user', ...rest];
}

function parseDescribe(stdout) {
  const line = String(stdout).trim().split(/\r?\n/).pop();
  let info;
  try { info = JSON.parse(line); } catch { throw new Error('The CPLD application returned no installation description. Update Python packages.'); }
  if (info?.host_protocol !== PROTOCOL || info?.worker_protocol !== PROTOCOL) {
    throw new Error(`Unsupported CPLD programmer protocol (host ${info?.host_protocol}, worker ${info?.worker_protocol}); this extension needs ${PROTOCOL}. Update the extension or Python packages.`);
  }
  for (const key of ['asset_root', 'entry', 'workspace', 'command_cwd']) {
    if (typeof info[key] !== 'string' || !info[key]) throw new Error(`Invalid CPLD installation description: ${key}`);
  }
  for (const key of ['application_command', 'worker_command', 'demo_worker_command']) {
    if (!Array.isArray(info[key]) || !info[key].length || info[key].some(part => typeof part !== 'string')) throw new Error(`Invalid CPLD installation description: ${key}`);
  }
  if (info.session_lock_command !== undefined && (!Array.isArray(info.session_lock_command) || info.session_lock_command.some(part => typeof part !== 'string'))) {
    throw new Error('Invalid CPLD installation description: session_lock_command');
  }
  if (!/^[\w.-]+\.html$/.test(info.entry)) throw new Error('Invalid CPLD installation description: entry');
  return info;
}

// Validates a webview `start` request. `plans` maps plan_id -> review returned by
// prepare in this session; execute must reference one of them unchanged.
function filterRequest(request, plans) {
  if (!request || typeof request !== 'object' || Array.isArray(request)) throw new Error('Supply an operation request.');
  if (JSON.stringify(request).length > MAX_MESSAGE) throw new Error('Operation request is too large.');
  const { action } = request;
  if (action === 'drivers') throw new Error('Use Setup CPLD USB Access in the UltraZohm sidebar; driver setup needs a terminal.');
  if (!ALLOWED_ACTIONS.has(action)) throw new Error(`Operation ${String(action)} is not available in VS Code.`);
  const unknown = Object.keys(request).filter(key => !REQUEST_FIELDS.has(key));
  if (unknown.length) throw new Error('Unsupported request fields: ' + unknown.join(', '));
  if (action === 'execute') {
    const review = plans.get(request.plan_id);
    if (!review || review.review_sha256 !== request.review_sha256) throw new Error('Prepare and review the programming plan again before programming.');
  }
  return { ...request };
}

function reviewText(review) {
  const summary = review?.summary || {};
  const lines = [`Target: ${String(summary.target || '?').toUpperCase()} · release ${summary.release || '?'} · ${String(summary.backend || '?').toUpperCase()}`];
  for (const item of Array.isArray(summary.assignments) ? summary.assignments : []) lines.push(`${item.position}: ${item.program || '(unchanged)'}`);
  for (const item of Array.isArray(review?.firmware) ? review.firmware : []) if (item?.label) lines.push(`Firmware: ${item.label}`);
  return lines.join('\n');
}

// Owned by the extension, never by a disposable webview panel.
class Jobs {
  constructor() { this.items = new Map(); this.active = null; this.latest = null; }
  clear() {
    if (this.active) throw new Error('Wait for the active operation to finish.');
    this.items = new Map(); this.latest = null;
  }
  start(request) {
    if (this.active) throw new Error('Another programmer operation is still running.');
    const id = randomUUID();
    while (this.items.size >= 20) this.items.delete([...this.items.keys()].find(key => key !== this.latest));
    this.items.set(id, { action: request.action, events: [], cursor: 0, done: false });
    this.active = id;
    if (request.action !== 'load') this.latest = id;
    return id;
  }
  event(id, event) {
    const job = this.items.get(id);
    if (!job) return;
    job.events.push([++job.cursor, event]);
    if (job.events.length > 2000) job.events.shift();
  }
  finish(id, result) {
    const job = this.items.get(id);
    if (job) Object.assign(job, { done: true, result });
    if (this.active === id) this.active = null;
  }
  snapshot(id, cursor = 0) {
    const job = this.items.get(id);
    if (!job) throw new Error('Unknown operation.');
    return { action: job.action, cursor: job.cursor, done: job.done, result: job.result,
      events: job.events.filter(([n]) => n > cursor).map(([, event]) => event) };
  }
}

// Incremental parser for one worker's stdout (newline-delimited JSON).
class WorkerStream {
  constructor(operationId, onEvent) { Object.assign(this, { operationId, onEvent, buffer: '', result: undefined, error: undefined }); }
  push(chunk) {
    this.buffer += chunk;
    if (this.buffer.length > MAX_MESSAGE) { this.error ||= 'Worker message exceeds size limit'; this.buffer = ''; }
    let end;
    while ((end = this.buffer.indexOf('\n')) >= 0) {
      const line = this.buffer.slice(0, end); this.buffer = this.buffer.slice(end + 1);
      if (!line.trim()) continue;
      try {
        const message = JSON.parse(line);
        if (message.version !== PROTOCOL || message.id !== this.operationId) throw new Error('Worker protocol version or operation ID mismatch');
        if (this.result) throw new Error('Worker sent data after its terminal result');
        if (message.type === 'event' && message.event && typeof message.event === 'object') this.onEvent(message.event);
        else if (message.type === 'result' && typeof message.ok === 'boolean') this.result = message;
        else throw new Error('Invalid worker message');
      } catch (error) { this.error ||= error.message; }
    }
  }
  // Missing or inconsistent completion is an unknown outcome, never a retry reason.
  outcome(code) {
    if (this.error || this.buffer.trim() || (this.result?.ok && code !== 0)) {
      return { ok: false, unknown: true, message: 'Worker outcome unknown: ' + (this.error || `inconsistent termination (exit ${code})`) + '. Identify the devices before retrying.' };
    }
    if (!this.result) return { ok: false, unknown: true, message: `Worker exited (${code}) without a result. Identify the devices before retrying.` };
    return this.result;
  }
}

function webviewHtml(template, { style, script, nonce, cspSource }) {
  const attribute = value => String(value).replaceAll('&', '&amp;').replaceAll('"', '&quot;').replaceAll('<', '&lt;');
  return template.replaceAll('__STYLE__', attribute(style)).replaceAll('__SCRIPT__', attribute(script))
    .replaceAll('__NONCE__', nonce)
    .replaceAll('__CSP__', attribute(`default-src 'none'; style-src ${cspSource}; script-src 'nonce-${nonce}';`))
    .replaceAll('__TOKEN__', '');
}

module.exports = { CPLD_REQUIREMENT, PROTOCOL, HARDWARE_ACTIONS, uvArgs, parseDescribe, filterRequest, reviewText, Jobs, WorkerStream, webviewHtml };
