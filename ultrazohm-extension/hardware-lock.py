"""Hold the UltraZohm hardware lock shared with uz_cpld until stdin closes.

Prints one JSON line: {"locked": true} or {"locked": false, "message": ...} (exit 3).
The OS releases the lock when this process ends, so a crashed extension host
never leaves a stale lock.

Cross-repository contract (uz_cpld cpld_toolchain/toolchain/hardware_locks.py,
docs/programmer_web.rst): settings.user_directory('data') / 'locks' /
'uz-hardware.lock', exclusive lock on byte 0. Never derived from TMP/TEMP.
"""
import json
import os
from pathlib import Path
import sys


def lock_path():
    override = os.environ.get('UZ_CPLD_DATA_DIR')
    if override:
        base = Path(override).expanduser().resolve()
    elif sys.platform == 'win32':
        base = Path(os.environ.get('LOCALAPPDATA') or Path.home() / 'AppData/Local') / 'uz_cpld'
    else:
        base = Path(os.environ.get('XDG_DATA_HOME') or Path.home() / '.local/share') / 'uz_cpld'
    return base / 'locks' / 'uz-hardware.lock'


def acquire(fd):
    if sys.platform == 'win32':
        import msvcrt
        os.lseek(fd, 0, os.SEEK_SET)
        msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)  # Same byte range as uz_cpld's LockFileEx.
    else:
        import fcntl
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)


def main():
    path = lock_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_symlink():
        print(json.dumps({'locked': False, 'message': f'Lock file must not be a symlink: {path}'}), flush=True)
        return 3
    fd = os.open(path, os.O_CREAT | os.O_RDWR | getattr(os, 'O_NOFOLLOW', 0), 0o600)
    try:
        try:
            acquire(fd)
        except OSError:
            print(json.dumps({'locked': False, 'message': 'UltraZohm hardware is in use by a CPLD programmer operation. '
                              'Wait for it to finish, then retry.'}), flush=True)
            return 3
        print(json.dumps({'locked': True}), flush=True)
        while sys.stdin.buffer.read(65536):
            pass
        return 0
    finally:
        os.close(fd)


if __name__ == '__main__':
    sys.exit(main())
