'use strict';
// CPLD programmer editor tab: hosts the uz_cpld web frontend in a webview and
// runs one uz_cpld worker process per operation. The frontend is installed from
// PyPI and treated as untrusted: requests are filtered and Flash writes need a
// native confirmation. Contract: uz_cpld docs/programmer_web.rst.
const vscode = require('vscode');
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const { spawn, execFile } = require('node:child_process');
const { holdLock } = require('./lock-holder');
const { uvArgs, parseDescribe, filterRequest, reviewText, Jobs, WorkerStream, webviewHtml, HARDWARE_ACTIONS } = require('./cpld-tools');

const SAFETY = 'Programming rewrites the CPLD Flash on the selected chain. Its outputs change while it is erased and programmed. '
  + 'Disable the power stage and make sure the system is in a safe state. Do not close or reload VS Code until verification finishes.';

function createCpldHost(context, deps) {
  // deps: runtime() -> {uv, env, storage}; channel(); reserve() throws on hardware conflicts;
  // standaloneActive(); changed() notifies the extension about reservation changes.
  const output = vscode.window.createOutputChannel('UltraZohm CPLD');
  const jobs = new Jobs();
  const plans = new Map();
  let installation, discovering, panel, session, hardwareJob = null, statusItem;

  function invalidate() {
    if (panel || jobs.active) throw new Error('Close the CPLD Programmer tab before updating packages.');
    installation = undefined;
  }

  async function discover() {
    const channel = deps.channel();
    if (installation?.channel === channel) return installation.info;
    if (discovering?.channel === channel) return discovering.promise;
    const { uv, env, storage } = deps.runtime();
    const promise = vscode.window.withProgress({ location: vscode.ProgressLocation.Notification, title: 'Preparing CPLD programmer…' },
      () => new Promise((resolve, reject) => execFile(uv, uvArgs(channel, 'programmer_web', '--describe'),
        { cwd: storage, env, timeout: 600000, maxBuffer: 4 * 1024 * 1024, windowsHide: true }, (error, stdout, stderr) => {
          if (error) {
            output.appendLine(String(stderr || error.message));
            return reject(new Error(`Could not prepare the CPLD application (${channel} channel). `
              + (channel === 'stable' ? 'No stable release may exist yet; select the prerelease application channel. ' : '')
              + 'See the UltraZohm CPLD output for details.'));
          }
          try { resolve(parseDescribe(stdout)); } catch (e) { reject(e); }
        })));
    discovering = { channel, promise };
    try {
      const info = await promise;
      installation = { channel, info };
      output.appendLine(`CPLD application ${info.application_version} (${channel}) at ${info.command_cwd}`);
      return info;
    } finally { discovering = undefined; }
  }

  // Holds <workspace>/.programmer-session.lock through uz_cpld while the tab is
  // open, excluding a standalone GUI started inside or outside VS Code.
  async function acquireSession(info, env) {
    if (!info.session_lock_command?.length) return null;
    const [command, ...args] = info.session_lock_command;
    const handle = await holdLock(command, [...args, '--session', info.workspace], { cwd: info.command_cwd, env,
      log: text => output.append(text), busy: 'The CPLD programmer is already open (VS Code tab or standalone app).' });
    handle.onLost(code => { output.appendLine(`CPLD session lock ended unexpectedly (${code}).`); if (session === handle) session = null; });
    return handle;
  }
  function releaseSession() {
    if (panel || jobs.active || !session) return;
    session.release();
    session = null;
  }

  function setHardware(job) {
    hardwareJob = job;
    statusItem?.dispose();
    statusItem = undefined;
    deps.changed();
  }

  function run(request, job, info, env) {
    const hardware = HARDWARE_ACTIONS.has(request.action);
    if (hardware) setHardware(job);
    if (request.action === 'execute') {
      statusItem = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 1000);
      statusItem.text = '$(warning) CPLD programming – do not close VS Code';
      statusItem.tooltip = 'Closing or reloading this window interrupts Flash programming.';
      statusItem.show();
    }
    output.appendLine(`\n${request.action} · ${info.workspace}`);
    const finish = result => {
      jobs.finish(job, result);
      if (request.action === 'prepare' && result.ok && result.result?.plan_id) plans.set(result.result.plan_id, result.result);
      if (hardware) setHardware(null);
      if (!panel && request.action !== 'load') {
        const message = `CPLD ${request.action}: ${result.result?.message || result.message || (result.ok ? 'complete' : 'failed')}`;
        (result.ok ? vscode.window.showInformationMessage : vscode.window.showErrorMessage)(message);
      }
      releaseSession();
    };
    const operationId = crypto.randomUUID();
    const stream = new WorkerStream(operationId, event => {
      if (event.text) output.append(String(event.text));
      jobs.event(job, event);
    });
    const [command, ...args] = info.worker_command;
    let child;
    try {
      child = spawn(command, args, { cwd: info.command_cwd, env, windowsHide: true, stdio: ['pipe', 'pipe', 'pipe'] });
    } catch (error) { finish({ ok: false, message: error.message }); return Promise.resolve(); }
    const work = new Promise(resolve => {
      let started = true;
      child.stdout.setEncoding('utf8');
      child.stderr.setEncoding('utf8');
      child.stdout.on('data', chunk => stream.push(chunk));
      child.stderr.on('data', text => { output.append(text); jobs.event(job, { phase: 'log', text }); });
      child.stdin.on('error', error => { stream.error ||= error.message; });
      child.on('error', error => { if (started) { started = false; finish({ ok: false, message: 'Could not start the CPLD worker: ' + error.message }); resolve(); } });
      // Keep draining and holding the reservation until the child exits.
      child.on('close', code => { if (started) { started = false; finish(stream.outcome(code)); resolve(); } });
      child.stdin.end(JSON.stringify({ version: 1, id: operationId, request: { ...request, workspace: info.workspace } }));
    });
    if (request.action === 'execute') {
      vscode.window.withProgress({ location: vscode.ProgressLocation.Window, title: 'CPLD: programming and verifying', cancellable: false }, () => work);
    }
    return work;
  }

  async function start(raw) {
    const info = installation?.info;
    if (!info) throw new Error('The CPLD programmer is not ready.');
    const request = filterRequest(raw, plans);
    if (jobs.active) throw new Error('Another programmer operation is still running.');
    const hardware = HARDWARE_ACTIONS.has(request.action);
    if (hardware) await deps.reserve();
    if (request.action === 'execute') {
      const review = plans.get(request.plan_id);
      const choice = await vscode.window.showWarningMessage('Program CPLD Flash?', { modal: true, detail: `${reviewText(review)}\n\n${SAFETY}` }, 'Program');
      // A reviewed plan is single-use, also when the confirmation is declined.
      if (!plans.delete(request.plan_id)) throw new Error('Prepare and review the programming plan again before programming.');
      if (choice !== 'Program') throw new Error('Programming canceled.');
    }
    // Re-check after awaits; deps.reserve() ends with synchronous checks, so
    // nothing can start between them and jobs.start().
    if (jobs.active) throw new Error('Another programmer operation is still running.');
    if (hardware && request.action === 'execute') await deps.reserve();
    if (jobs.active) throw new Error('Another programmer operation is still running.');
    const job = jobs.start(request);
    void run(request, job, info, deps.runtime().env);
    return { id: job };
  }

  let opening;
  function open() {
    if (panel) { panel.reveal(); return Promise.resolve(); }
    opening ||= openPanel().finally(() => { opening = undefined; });
    return opening;
  }
  async function openPanel() {
    if (deps.standaloneActive()) throw new Error('Close the standalone CPLD app before opening the CPLD Programmer tab.');
    const info = await discover();
    if (panel) { panel.reveal(); return; }
    if (!session) session = await acquireSession(info, deps.runtime().env);
    if (panel) { panel.reveal(); return; }
    if (deps.standaloneActive()) { releaseSession(); throw new Error('Close the standalone CPLD app before opening the CPLD Programmer tab.'); }
    const assets = vscode.Uri.file(info.asset_root);
    const owner = vscode.window.createWebviewPanel('ultrazohm.cpldProgrammer', 'CPLD Programmer', vscode.ViewColumn.Active,
      { enableScripts: true, retainContextWhenHidden: true, localResourceRoots: [assets] });
    panel = owner;
    deps.changed();
    const asset = name => owner.webview.asWebviewUri(vscode.Uri.file(path.join(info.asset_root, name))).toString();
    owner.webview.html = webviewHtml(fs.readFileSync(path.join(info.asset_root, info.entry), 'utf8'),
      { style: asset('style.css'), script: asset('app.js'), nonce: crypto.randomBytes(24).toString('hex'), cspSource: owner.webview.cspSource });
    let disposed = false;
    const reply = message => { if (!disposed) owner.webview.postMessage(message); };
    // Closing the tab neither kills the worker nor stops draining its output.
    owner.onDidDispose(() => { disposed = true; if (panel === owner) panel = undefined; releaseSession(); deps.changed(); });
    owner.webview.onDidReceiveMessage(async message => {
      const id = message?.id;
      try {
        if (!vscode.workspace.isTrusted || vscode.env.remoteName) throw new Error('Use a trusted local VS Code window.');
        let result;
        if (message?.type === 'init') result = { workspace: info.workspace, demo: false, busy: !!jobs.active, platform: process.platform,
          host: 'vscode', active_job: jobs.active, latest_job: jobs.latest };
        else if (message?.type === 'logs') { output.show(true); result = {}; }
        else if (message?.type === 'job') result = jobs.snapshot(message.job, Number(message.cursor) || 0);
        else if (message?.type === 'pick') {
          if (message.kind !== 'firmware') throw new Error('The VS Code programmer uses the default CPLD workspace.');
          if (jobs.active) throw new Error('Wait for the active operation to finish.');
          const picked = await vscode.window.showOpenDialog({ canSelectFiles: true, canSelectFolders: false, canSelectMany: false,
            filters: { 'Firmware ZIP': ['zip'] }, title: 'Select CPLD firmware ZIP' });
          if (disposed) return;
          result = { path: picked?.[0]?.scheme === 'file' ? picked[0].fsPath : null };
        } else if (message?.type === 'start') result = await start(message.request);
        else throw new Error('Unknown host request.');
        reply({ type: 'response', id, ok: true, result });
      } catch (error) { reply({ type: 'response', id, ok: false, message: error.message }); }
    });
  }

  context.subscriptions.push(output, {
    dispose: () => {
      if (jobs.active) output.appendLine('VS Code closed during a CPLD operation; its outcome is unknown. Identify the devices before retrying.');
      statusItem?.dispose();
      session?.release();
    },
  });
  return {
    open, discover, invalidate,
    hardwareActive: () => !!hardwareJob,
    sessionActive: () => !!panel || !!jobs.active,
  };
}

module.exports = { createCpldHost };
