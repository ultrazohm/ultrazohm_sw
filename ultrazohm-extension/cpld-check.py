"""Check the published CPLD package using the extension's private runtime."""
import argparse
import json
import subprocess
import sys

PROTOCOL = 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--uv', required=True)
    parser.add_argument('--channel', choices=['stable', 'prerelease'], required=True)
    parser.add_argument('--spec', required=True, help='Version requirement, e.g. ultrazohm-cpld-user>=0.6.0.dev0,<1')
    args = parser.parse_args()
    selection = [args.uv, 'tool', 'run', '--isolated', '--python', '3.12',
                 '--prerelease', 'allow' if args.channel == 'prerelease' else 'disallow',
                 '--from', args.spec, 'ultrazohm-cpld-user']
    result = 0
    for command in [['doctor'], ['programmer_gui', '--check']]:
        print('+ ultrazohm-cpld-user ' + ' '.join(command), flush=True)
        code = subprocess.run([*selection, *command]).returncode
        result = result or code
    print('+ ultrazohm-cpld-user programmer_web --describe', flush=True)
    described = subprocess.run([*selection, 'programmer_web', '--describe'], stdout=subprocess.PIPE, text=True)
    try:
        info = json.loads(described.stdout.strip().splitlines()[-1])
        if (info['host_protocol'], info['worker_protocol']) != (PROTOCOL, PROTOCOL):
            raise ValueError(f"host {info['host_protocol']}, worker {info['worker_protocol']}")
        print(f"CPLD application {info['application_version']}: VS Code tab protocol {PROTOCOL} supported"
              f"{'' if info.get('session_lock_command') else ' (no session lock; standalone exclusion is limited to this window)'}.", flush=True)
    except (IndexError, KeyError, ValueError) as exc:
        print(f'VS Code tab unsupported by this CPLD application: {exc or described.returncode}', file=sys.stderr, flush=True)
        result = result or described.returncode or 1
    return result


if __name__ == '__main__':
    sys.exit(main())
