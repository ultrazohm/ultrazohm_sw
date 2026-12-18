const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const Module = require('node:module');
const tools = require('../cpld-tools');

const describe = (extra = {}) => ({ host_protocol: 1, worker_protocol: 1, application_version: '0.6.0', asset_root: '/a', entry: 'index.html',
  workspace: '/w', command_cwd: '/c', application_command: ['py'], worker_command: ['py', 'w'], demo_worker_command: ['py', 'd'], ...extra });

test('uv arguments pin the compatible major version and the selected channel', () => {
  assert.equal(tools.CPLD_REQUIREMENT, 'ultrazohm-cpld-user>=0.6.0.dev0,<1');
  assert.deepEqual(tools.uvArgs('prerelease', 'doctor'), ['tool', 'run', '--isolated', '--python', '3.12', '--prerelease', 'allow',
    '--from', tools.CPLD_REQUIREMENT, 'ultrazohm-cpld-user', 'doctor']);
  assert.equal(tools.uvArgs('stable')[6], 'disallow');
  assert.throws(() => tools.uvArgs('nightly'), /Invalid/);
});

test('describe output requires protocol 1 and well-formed fields', () => {
  assert.equal(tools.parseDescribe('noise\n' + JSON.stringify(describe()) + '\n').workspace, '/w');
  assert.throws(() => tools.parseDescribe(JSON.stringify(describe({ host_protocol: 2 }))), /Unsupported CPLD programmer protocol/);
  assert.throws(() => tools.parseDescribe('usage: error'), /no installation description/);
  assert.throws(() => tools.parseDescribe(JSON.stringify(describe({ worker_command: 'py w' }))), /worker_command/);
  assert.throws(() => tools.parseDescribe(JSON.stringify(describe({ entry: '../x.html' }))), /entry/);
  assert.throws(() => tools.parseDescribe(JSON.stringify(describe({ session_lock_command: 'hold' }))), /session_lock_command/);
  assert.deepEqual(tools.parseDescribe(JSON.stringify(describe({ session_lock_command: ['py', 'h'] }))).session_lock_command, ['py', 'h']);
});

test('webview requests are allowlisted and execute needs a reviewed plan from this session', () => {
  const plans = new Map([['p1', { review_sha256: 'abc' }]]);
  assert.equal(tools.filterRequest({ action: 'scan', target: null, backend: 'foss' }, plans).action, 'scan');
  assert.throws(() => tools.filterRequest({ action: 'program', selection: {} }, plans), /not available/);
  assert.throws(() => tools.filterRequest({ action: 'drivers' }, plans), /Setup CPLD USB Access/);
  assert.throws(() => tools.filterRequest({ action: 'download_firmware' }, plans), /not available/);
  assert.throws(() => tools.filterRequest({ action: 'save', destination: '/etc/x' }, plans), /destination/);
  assert.throws(() => tools.filterRequest({ action: 'load', workspace: '/elsewhere' }, plans), /workspace/);
  assert.throws(() => tools.filterRequest({ action: 'execute', plan_id: 'p2', review_sha256: 'abc' }, plans), /review the programming plan/);
  assert.throws(() => tools.filterRequest({ action: 'execute', plan_id: 'p1', review_sha256: 'other' }, plans), /review the programming plan/);
  assert.equal(tools.filterRequest({ action: 'execute', plan_id: 'p1', review_sha256: 'abc' }, plans).plan_id, 'p1');
  assert.throws(() => tools.filterRequest(null, plans), /Supply/);
  assert.throws(() => tools.filterRequest({ action: 'load', firmware: 'x'.repeat(1024 * 1024) }, plans), /too large/);
});

test('worker stream accepts one result and reports inconsistent completion as unknown', () => {
  const events = [];
  const line = message => JSON.stringify({ version: 1, id: 'op', ...message }) + '\n';
  let stream = new tools.WorkerStream('op', event => events.push(event));
  stream.push(line({ type: 'event', event: { phase: 'log', text: 'a' } }).slice(0, 10));
  stream.push(line({ type: 'event', event: { phase: 'log', text: 'a' } }).slice(10) + line({ type: 'result', ok: true, result: { message: 'ok' } }));
  assert.equal(events.length, 1);
  assert.deepEqual(stream.outcome(0).result, { message: 'ok' });
  assert.equal(stream.outcome(1).unknown, true, 'success with nonzero exit is unknown');
  stream = new tools.WorkerStream('op', () => {});
  stream.push(line({ type: 'result', ok: false, message: 'busy' }));
  assert.equal(stream.outcome(2).message, 'busy');
  stream = new tools.WorkerStream('op', () => {});
  stream.push(JSON.stringify({ version: 1, id: 'other', type: 'result', ok: true }) + '\n');
  assert.match(stream.outcome(0).message, /outcome unknown.*operation ID/);
  stream = new tools.WorkerStream('op', () => {});
  stream.push(line({ type: 'result', ok: true }) + line({ type: 'result', ok: true }));
  assert.match(stream.outcome(0).message, /after its terminal result/);
  assert.match(new tools.WorkerStream('op', () => {}).outcome(0).message, /without a result/);
});

test('jobs keep bounded history and a single active operation', () => {
  const jobs = new tools.Jobs();
  const id = jobs.start({ action: 'scan' });
  assert.throws(() => jobs.start({ action: 'load' }), /still running/);
  assert.throws(() => jobs.clear(), /Wait/);
  jobs.event(id, { text: 'x' });
  assert.deepEqual(jobs.snapshot(id, 0).events, [{ text: 'x' }]);
  assert.deepEqual(jobs.snapshot(id, 1).events, []);
  jobs.finish(id, { ok: true });
  assert.equal(jobs.active, null); assert.equal(jobs.latest, id);
  const load = jobs.start({ action: 'load' }); jobs.finish(load, { ok: true });
  assert.equal(jobs.latest, id, 'background load does not replace the latest job');
  for (let i = 0; i < 25; i++) jobs.finish(jobs.start({ action: 'scan' }), { ok: true });
  assert.ok(jobs.items.size <= 20);
});

test('webview template gets nonce, CSP and escaped asset URIs', () => {
  const html = tools.webviewHtml('<meta content="__CSP__"><link href="__STYLE__"><script nonce="__NONCE__" src="__SCRIPT__"></script>__TOKEN__',
    { style: 'vscode://s"x', script: 'vscode://a.js', nonce: 'n1', cspSource: 'vscode-resource:' });
  assert.match(html, /default-src 'none'; style-src vscode-resource:; script-src 'nonce-n1';/);
  assert.match(html, /href="vscode:\/\/s&quot;x"/);
  assert.doesNotMatch(html, /__/);
});

// cpld-host with real child processes standing in for uv, the worker and the lock holder.
function fixture() {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'uz-cpld-host-'));
  const assets = path.join(root, 'web'); fs.mkdirSync(assets);
  fs.writeFileSync(path.join(assets, 'index.html'), '<meta content="__CSP__"><script nonce="__NONCE__" src="__SCRIPT__"></script>');
  const worker = path.join(root, 'worker.js');
  fs.writeFileSync(worker, `let input = '';
process.stdin.on('data', d => input += d).on('end', () => {
  const { id, request } = JSON.parse(input);
  const send = m => process.stdout.write(JSON.stringify({ version: 1, id, ...m }) + '\\n');
  require('fs').appendFileSync(${JSON.stringify(path.join(root, 'requests.jsonl'))}, JSON.stringify(request) + '\\n');
  send({ type: 'event', event: { phase: 'log', text: request.action + '\\n' } });
  if (request.action === 'prepare') send({ type: 'result', ok: true, result: { plan_id: 'a'.repeat(32), review_sha256: 'b'.repeat(64), summary: { target: 's3c', release: 'r1', backend: 'foss', assignments: [{ position: 'S3C', program: 'p' }] } } });
  else if (request.action === 'scan' && request.target === 'crash') process.exit(5);
  else send({ type: 'result', ok: true, result: { message: request.action + ' done' } });
});`);
  const hold = path.join(root, 'hold.js');
  fs.writeFileSync(hold, `const busy = require('fs').existsSync(${JSON.stringify(path.join(root, 'busy'))});
process.stdout.write(JSON.stringify(busy ? { locked: false, message: 'already open elsewhere' } : { locked: true }) + '\\n');
if (busy) process.exit(3);
process.stdin.resume(); process.stdin.on('end', () => { require('fs').writeFileSync(${JSON.stringify(path.join(root, 'released'))}, ''); process.exit(0); });`);
  const info = describe({ asset_root: assets, workspace: path.join(root, 'workspace'), command_cwd: root,
    worker_command: [process.execPath, worker], session_lock_command: [process.execPath, hold] });
  const uv = path.join(root, 'uv.js');
  fs.writeFileSync(uv, `#!${process.execPath}\nrequire('fs').appendFileSync(${JSON.stringify(path.join(root, 'uv.log'))}, process.argv.slice(2).join(' ') + '\\n');\nconsole.log(${JSON.stringify(JSON.stringify(info))});\n`);
  fs.chmodSync(uv, 0o755);
  return { root, uv, read: name => fs.existsSync(path.join(root, name)) ? fs.readFileSync(path.join(root, name), 'utf8') : '' };
}

function host(f, overrides = {}) {
  const state = { modal: 'Program', messages: [], warnings: [], panels: [], reserved: 0, changed: 0, conflict: false, standalone: false, ...overrides };
  const disposable = { dispose() {} };
  const vscode = {
    Uri: { file: fsPath => ({ scheme: 'file', fsPath }) },
    ViewColumn: { Active: -1 }, ProgressLocation: { Notification: 15, Window: 10 }, StatusBarAlignment: { Left: 1 },
    workspace: { isTrusted: true }, env: {},
    window: {
      createOutputChannel: () => ({ append() {}, appendLine() {}, show() {}, dispose() {} }),
      withProgress: async (_, task) => task({ report() {} }),
      showWarningMessage: async (...args) => { state.warnings.push(args); return state.modal; },
      showInformationMessage: () => {}, showErrorMessage: () => {},
      showOpenDialog: async () => [{ scheme: 'file', fsPath: '/fw.zip' }],
      createStatusBarItem: () => ({ show() {}, dispose() { state.statusDisposed = true; } }),
      createWebviewPanel: (...args) => {
        const listeners = {};
        const panel = { args, reveal() { state.revealed = true; },
          onDidDispose: fn => { listeners.dispose = fn; return disposable; },
          dispose() { listeners.dispose(); },
          webview: { cspSource: 'vscode-resource:', asWebviewUri: uri => ({ toString: () => 'vscode-resource:' + uri.fsPath }),
            onDidReceiveMessage: fn => { listeners.message = fn; return disposable; },
            postMessage: message => state.messages.push(message) } };
        panel.send = async message => { await listeners.message(message); return state.messages.findLast(m => m.id === message.id); };
        state.panels.push(panel); return panel;
      },
    },
  };
  const original = Module._load;
  Module._load = function (request, ...rest) { return request === 'vscode' ? vscode : original.call(this, request, ...rest); };
  delete require.cache[require.resolve('../cpld-host')];
  let created;
  const context = { subscriptions: [] };
  state.dispose = () => context.subscriptions.forEach(item => item.dispose());
  try { created = require('../cpld-host').createCpldHost(context, {
    runtime: () => ({ uv: f.uv, env: process.env, storage: f.root }), channel: () => 'prerelease',
    changed: () => state.changed++, standaloneActive: () => state.standalone,
    reserve: async () => { state.reserved++; if (state.conflict) throw new Error('CPLD needs exclusive hardware access.'); },
  }); } finally { Module._load = original; }
  return { host: created, state };
}

async function finished(panel, id) {
  for (let i = 0; i < 200; i++) {
    const { result } = await panel.send({ type: 'job', id: 9000 + i, job: id, cursor: 0 });
    if (result.done) return result;
    await new Promise(resolve => setTimeout(resolve, 20));
  }
  throw new Error('job did not finish');
}

test('cpld host discovers once, holds the session lock, filters requests and confirms execute natively', { skip: process.platform === 'win32' }, async t => {
  const f = fixture();
  const { host: h, state } = host(f);
  t.after(state.dispose);
  await Promise.all([h.open(), h.open()]);
  assert.equal(state.panels.length, 1, 'concurrent opens create one tab');
  assert.equal(f.read('uv.log').trim().split('\n').length, 1);
  assert.match(f.read('uv.log'), /--prerelease allow --from ultrazohm-cpld-user>=0.6.0.dev0,<1 ultrazohm-cpld-user programmer_web --describe/);
  const panel = state.panels[0];
  assert.deepEqual(panel.args[3].localResourceRoots.map(uri => uri.fsPath), [path.join(f.root, 'web')]);
  assert.equal(h.sessionActive(), true);
  assert.throws(() => h.invalidate(), /Close the CPLD Programmer tab/);

  const init = await panel.send({ type: 'init', id: 1 });
  assert.equal(init.result.workspace, path.join(f.root, 'workspace'));
  assert.equal((await panel.send({ type: 'pick', id: 2, kind: 'workspace' })).ok, false);
  assert.equal((await panel.send({ type: 'pick', id: 3, kind: 'firmware' })).result.path, '/fw.zip');
  assert.match((await panel.send({ type: 'start', id: 4, request: { action: 'program', selection: {} } })).message, /not available/);
  assert.match((await panel.send({ type: 'start', id: 5, request: { action: 'execute', plan_id: 'a'.repeat(32), review_sha256: 'b'.repeat(64) } })).message, /review the programming plan/);

  const scan = await panel.send({ type: 'start', id: 6, request: { action: 'scan', target: null } });
  assert.equal(h.hardwareActive(), true);
  assert.equal((await finished(panel, scan.result.id)).result.ok, true);
  assert.equal(h.hardwareActive(), false);
  assert.equal(state.reserved, 1);

  const prepared = await finished(panel, (await panel.send({ type: 'start', id: 7, request: { action: 'prepare', target: 's3c' } })).result.id);
  const plan = prepared.result.result;
  state.modal = undefined;
  assert.match((await panel.send({ type: 'start', id: 8, request: { action: 'execute', plan_id: plan.plan_id, review_sha256: plan.review_sha256 } })).message, /canceled/);
  assert.match(state.warnings.at(-1)[1].detail, /S3C · release r1[\s\S]*power stage/);
  assert.match((await panel.send({ type: 'start', id: 9, request: { action: 'execute', plan_id: plan.plan_id, review_sha256: plan.review_sha256 } })).message, /review the programming plan/, 'a cancelled plan is consumed');

  const again = await finished(panel, (await panel.send({ type: 'start', id: 10, request: { action: 'prepare', target: 's3c' } })).result.id);
  state.modal = 'Program'; state.conflict = true;
  assert.match((await panel.send({ type: 'start', id: 11, request: { action: 'execute', plan_id: again.result.result.plan_id, review_sha256: again.result.result.review_sha256 } })).message, /exclusive hardware/);
  state.conflict = false;
  const third = await finished(panel, (await panel.send({ type: 'start', id: 12, request: { action: 'prepare', target: 's3c' } })).result.id);
  const execute = await panel.send({ type: 'start', id: 13, request: { action: 'execute', plan_id: third.result.result.plan_id, review_sha256: third.result.result.review_sha256 } });
  assert.equal((await finished(panel, execute.result.id)).result.result.message, 'execute done');
  assert.equal(state.statusDisposed, true);
  const requests = f.read('requests.jsonl').trim().split('\n').map(JSON.parse);
  assert(requests.every(request => request.workspace === path.join(f.root, 'workspace')), 'host forces the workspace');
  assert.deepEqual(requests.map(request => request.action), ['scan', 'prepare', 'prepare', 'prepare', 'execute']);

  const crash = await finished(panel, (await panel.send({ type: 'start', id: 14, request: { action: 'scan', target: 'crash' } })).result.id);
  assert.match(crash.result.message, /without a result/);

  panel.dispose();
  for (let i = 0; i < 100 && !f.read('released') && !fs.existsSync(path.join(f.root, 'released')); i++) await new Promise(resolve => setTimeout(resolve, 20));
  assert.ok(fs.existsSync(path.join(f.root, 'released')), 'closing the tab releases the session lock');
  assert.equal(h.sessionActive(), false);
  h.invalidate();
});

test('cpld host refuses to open while another programmer holds the session or the standalone app runs', { skip: process.platform === 'win32' }, async t => {
  const f = fixture();
  fs.writeFileSync(path.join(f.root, 'busy'), '');
  const { host: h, state } = host(f);
  t.after(state.dispose);
  await assert.rejects(h.open(), /already open elsewhere/);
  assert.equal(state.panels.length, 0);
  const other = host(f, { standalone: true });
  await assert.rejects(other.host.open(), /Close the standalone CPLD app/);
});
