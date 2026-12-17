"""Exercise process identity, command parsing, trace and sandbox in QEMU."""
import argparse
from pathlib import Path
import subprocess

from integration import Qemu, disk_image, make_guest_command


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cpus', type=int, default=4)
    parser.add_argument('--sched', default='mlfq')
    parser.add_argument('--superpages', type=int, default=1)
    parser.add_argument('--log-dir', type=Path, required=True)
    args = parser.parse_args()
    args.log_dir.mkdir(parents=True, exist_ok=True)
    image = disk_image(1)
    subprocess.run(make_guest_command(args.cpus, args.superpages, args.sched, 1,
                                      'identity') + ['kernel/kernel', image], check=True)
    with (args.log_dir / 'serial.log').open('wb') as log:
        q = Qemu(args.cpus, args.superpages, log, args.sched, 1, 'identity', image)
        try:
            boot = q.expect(b'\n$ ', 60)
            if 'boot integrity: passed ' not in boot or 'init: starting sh' not in boot:
                raise RuntimeError(boot)
            q.execute('whoami', r'^uid=0 gid=0$')
            q.execute('identitytest', r'^ALL IDENTITY TESTS PASSED$', forbidden=(r'FAIL',), timeout=90)
            for uid, gid in ((1001, 100), (1002, 100), (1003, 200), (1, 65534), (65534, 1)):
                q.execute(f'runas {uid} {gid} whoami', rf'^uid={uid} gid={gid}$')
            q.execute('runas 1001 100 echo first second', r'^first second$')
            q.execute('whoami', r'^uid=0 gid=0$')
            for uid, gid in (('0', '1'), ('1', '0'), ('65535', '1'), ('1', '65536'),
                             ('-1', '1'), ('1x', '1'), ('999999999999999999999', '1')):
                q.execute(f'runas {uid} {gid} echo SHOULD_NOT_RUN', r'^runas: invalid UID or GID$',
                          forbidden=(r'^SHOULD_NOT_RUN$',))
            q.execute('trace 105553116266496 runas 1001 100 whoami',
                      r'syscall dropidentity -> 0', r'syscall getidentity -> 0',
                      r'^uid=1001 gid=100$')
            q.execute('sandbox 70368744177664 - runas 1001 100 echo SHOULD_NOT_RUN',
                      r'^runas: dropidentity failed$', forbidden=(r'^SHOULD_NOT_RUN$',))
            q.check_audit(1)
            q.execute('runas 1001 100 runas 1002 100 echo SHOULD_NOT_RUN',
                      r'^runas: dropidentity failed$', forbidden=(r'^SHOULD_NOT_RUN$',))
        finally:
            q.close()
    print('ALL IDENTITY TESTS PASSED', flush=True)


if __name__ == '__main__':
    main()
