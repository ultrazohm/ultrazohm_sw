"""Wait for this commit's CLI and Data Viewer release before testing published packages.

A push to main or develop that touches both the CLI and the extension starts both
workflows at once. The extension's smoke test resolves the newest ultrazohm-cli of
its channel from PyPI, so without waiting it tests (and releases against) the
previous CLI release, or finds none at all on the first stable release.
Pull requests and manual runs publish no CLI for their commit: they do not wait.
"""
import json
import os
import sys
import time
import urllib.error
import urllib.request

WORKFLOW = 'uz_cli.yml'
BRANCHES = {'refs/heads/main', 'refs/heads/develop'}
# Runs of one push event are created together; this only covers API lag.
DISCOVERY_SECONDS = 90
POLL_SECONDS = 30
TIMEOUT_SECONDS = 75 * 60


def applies(env):
    return env.get('GITHUB_EVENT_NAME') == 'push' and env.get('GITHUB_REF') in BRANCHES


def select_run(runs, sha):
    """The CLI run started by the push of this commit, if the push triggered one."""
    matching = [run for run in runs if run.get('head_sha') == sha and run.get('event') == 'push']
    return max(matching, key=lambda run: run['id'], default=None)


def state(run):
    if run is None:
        return 'absent'
    if run.get('status') != 'completed':
        return 'pending'
    return 'success' if run.get('conclusion') == 'success' else 'failed'


def fetch_runs(env):
    api = env.get('GITHUB_API_URL', 'https://api.github.com')
    url = (f"{api}/repos/{env['GITHUB_REPOSITORY']}/actions/workflows/{WORKFLOW}/runs"
           f"?event=push&head_sha={env['GITHUB_SHA']}&per_page=20")
    request = urllib.request.Request(url, headers={
        'Accept': 'application/vnd.github+json', 'X-GitHub-Api-Version': '2022-11-28',
        **({'Authorization': f"Bearer {env['GH_TOKEN']}"} if env.get('GH_TOKEN') else {})})
    with urllib.request.urlopen(request, timeout=30) as response:
        return json.load(response)['workflow_runs']


def wait(env, fetch=fetch_runs, sleep=time.sleep, clock=time.monotonic):
    if not applies(env):
        print('No CLI release belongs to this event; testing the published packages as they are.')
        return 0
    start = clock()
    while True:
        try:
            run = select_run(fetch(env), env['GITHUB_SHA'])
        except (urllib.error.URLError, TimeoutError, KeyError, ValueError) as error:
            print(f'GitHub API query failed, retrying: {error}', flush=True)
            run = 'error'
        current = 'pending' if run == 'error' else state(run)
        elapsed = clock() - start
        if current == 'success':
            print(f"CLI release run {run['html_url']} succeeded.")
            return 0
        if current == 'failed':
            print(f"::error::The CLI and Data Viewer run {run['html_url']} for this commit concluded "
                  f"'{run.get('conclusion')}', so its packages are not on PyPI. Re-run or fix it, "
                  'then re-run the failed jobs of this workflow.')
            return 1
        if current == 'absent' and elapsed >= DISCOVERY_SECONDS:
            print('This push started no CLI and Data Viewer run; testing the published packages as they are.')
            return 0
        if elapsed >= TIMEOUT_SECONDS:
            where = run['html_url'] if isinstance(run, dict) else 'the CLI and Data Viewer workflow'
            print(f'::error::Timed out waiting for {where}. Re-run the failed jobs once it has finished.')
            return 1
        if isinstance(run, dict):
            print(f"Waiting for {run['html_url']} ({run.get('status')})", flush=True)
        sleep(POLL_SECONDS if current == 'pending' else 15)


if __name__ == '__main__':
    sys.exit(wait(os.environ))
