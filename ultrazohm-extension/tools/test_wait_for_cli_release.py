"""The extension must test against the CLI released from the same push, never an older one."""
import io
import unittest
import urllib.error
from contextlib import redirect_stdout

import wait_for_cli_release as waiter

SHA = 'a' * 40
PUSH = {'GITHUB_EVENT_NAME': 'push', 'GITHUB_REF': 'refs/heads/main', 'GITHUB_SHA': SHA,
        'GITHUB_REPOSITORY': 'ultrazohm/ultrazohm_sw'}


def run(status, conclusion=None, sha=SHA, event='push', run_id=1):
    return {'id': run_id, 'head_sha': sha, 'event': event, 'status': status,
            'conclusion': conclusion, 'html_url': f'https://example.invalid/runs/{run_id}'}


class Clock:
    def __init__(self):
        self.now = 0.0

    def __call__(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


def simulate(env, responses):
    """Each poll consumes one response; the last one repeats."""
    clock, calls = Clock(), []
    def fetch(_env):
        calls.append(clock.now)
        response = responses[min(len(calls), len(responses)) - 1]
        if isinstance(response, Exception):
            raise response
        return response
    with redirect_stdout(io.StringIO()) as output:
        code = waiter.wait(env, fetch=fetch, sleep=clock.sleep, clock=clock)
    return code, calls, output.getvalue()


class WaitForCliReleaseTest(unittest.TestCase):
    def test_only_branch_pushes_wait(self):
        for env in [{**PUSH, 'GITHUB_EVENT_NAME': 'pull_request'},
                    {**PUSH, 'GITHUB_EVENT_NAME': 'workflow_dispatch', 'GITHUB_REF': 'refs/heads/develop'},
                    {**PUSH, 'GITHUB_REF': 'refs/heads/feature/vscode-extension'}]:
            with self.subTest(env=env):
                code, calls, _ = simulate(env, [[]])
                self.assertEqual((code, calls), (0, []))
        self.assertTrue(waiter.applies({**PUSH, 'GITHUB_REF': 'refs/heads/develop'}))

    def test_waits_until_the_same_commit_is_released(self):
        code, calls, _ = simulate(PUSH, [[run('queued')], [run('in_progress')], [run('completed', 'success')]])
        self.assertEqual((code, len(calls)), (0, 3))

    def test_failed_or_cancelled_release_fails(self):
        for conclusion in ['failure', 'cancelled', 'timed_out']:
            with self.subTest(conclusion=conclusion):
                code, _, output = simulate(PUSH, [[run('completed', conclusion)]])
                self.assertEqual(code, 1)
                self.assertIn(conclusion, output)

    def test_other_commits_and_events_are_ignored(self):
        others = [run('completed', 'success', sha='b' * 40), run('completed', 'success', event='pull_request')]
        self.assertIsNone(waiter.select_run(others, SHA))
        code, calls, output = simulate(PUSH, [others])
        self.assertEqual(code, 0)
        self.assertGreaterEqual(calls[-1], waiter.DISCOVERY_SECONDS)
        self.assertIn('started no CLI', output)

    def test_newest_run_of_the_commit_counts(self):
        selected = waiter.select_run([run('completed', 'failure', run_id=1), run('in_progress', run_id=2)], SHA)
        self.assertEqual(selected['id'], 2)

    def test_api_errors_are_retried(self):
        code, calls, _ = simulate(PUSH, [urllib.error.URLError('down'), [run('completed', 'success')]])
        self.assertEqual((code, len(calls)), (0, 2))

    def test_pending_release_times_out(self):
        code, calls, output = simulate(PUSH, [[run('in_progress')]])
        self.assertEqual(code, 1)
        self.assertGreaterEqual(calls[-1], waiter.TIMEOUT_SECONDS)
        self.assertIn('Timed out', output)

    def test_api_errors_never_pass_as_absent(self):
        code, _, _ = simulate(PUSH, [urllib.error.URLError('down')])
        self.assertEqual(code, 1)


if __name__ == '__main__':
    unittest.main()
