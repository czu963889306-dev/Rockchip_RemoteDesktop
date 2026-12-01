"""Optionally boost desktop processing clocks while a desktop capture unit is running."""
import json
import sys
from pathlib import Path

STATE = Path('/run/qtremotedesktop-power/governors.json')


def controls():
    for policy in Path('/sys/devices/system/cpu/cpufreq').glob('policy[0-9]*'):
        yield policy/'scaling_governor', policy/'scaling_available_governors'
    # The memory controller and Mali are board-specific. Other devfreq devices
    # such as the NPU and VOP stay under their platform governors.
    for device in Path('/sys/class/devfreq').glob('*'):
        if device.name == 'dmc' or device.name.endswith('.gpu') or device.name == 'gpu':
            yield device/'governor', device/'available_governors'


def apply():
    saved = {}
    for governor, available in controls():
        try:
            if 'performance' in available.read_text().split():
                original = governor.read_text().strip()
                if original != 'performance':
                    saved[str(governor)] = original
        except OSError:
            continue
    STATE.write_text(json.dumps(saved))
    for name in saved:
        try:
            Path(name).write_text('performance')
        except OSError as error:
            print(error, file=sys.stderr)


def restore():
    if not STATE.exists():
        return
    for name, original in json.loads(STATE.read_text()).items():
        governor = Path(name)
        try:
            if governor.read_text().strip() == 'performance':
                governor.write_text(original)
        except OSError as error:
            print(error, file=sys.stderr)


if __name__ == '__main__':
    if sys.argv[1:] == ['apply']:
        apply()
    elif sys.argv[1:] == ['restore']:
        restore()
    else:
        sys.exit(2)
